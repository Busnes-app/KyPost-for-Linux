#include "pgp/AppKeyFolder.h"

#include "pgp/GoPgpBackend.h"

#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QStringList>

#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {

QString installedFolder;
QString installedGnupgHome;

// The id in packaging/flatpak, exactly: what is below this path gets erased.
#define KYPOST_APP_ID "com.kysecurity.mail"
constexpr char kAppId[] = KYPOST_APP_ID;
constexpr QLatin1String kBelowHome("/.var/app/" KYPOST_APP_ID "/.gnupg");

enum class Folder { Open, Missing, NotTheApps, Failed };

// The mount `fd` is on; empty when the kernel doesn't tell. Not st_dev: a bind mount of a
// folder on the same file system has the same one.
QByteArray mountOf(int fd)
{
    QFile info(QStringLiteral("/proc/self/fdinfo/%1").arg(fd));
    if (!info.open(QIODevice::ReadOnly))
        return {};
    const QByteArray name = QByteArrayLiteral("mnt_id:");
    for (const QByteArray& line : info.readAll().split('\n'))
        if (line.startsWith(name))
            return line.mid(name.size()).trimmed();
    return {};
}

struct Mount
{
    QByteArray id;
    QByteArray root; // which folder of its file system it shows
    QByteArray where;
    QByteArray type;
};

// False when the kernel doesn't tell.
bool readMounts(std::vector<Mount>* mounts)
{
    QFile info(QStringLiteral("/proc/self/mountinfo"));
    if (!info.open(QIODevice::ReadOnly))
        return false;
    const auto path = [](QByteArray text) {
        return text.replace("\\040", " ").replace("\\011", "\t").replace("\\012", "\n").replace("\\134", "\\");
    };
    for (const QByteArray& line : info.readAll().split('\n')) {
        const QList<QByteArray> fields = line.split(' ');
        const auto dash = fields.indexOf("-", 6); // the fields before it vary in number
        if (dash >= 0)
            mounts->push_back({ fields.at(0), path(fields.at(3)), path(fields.at(4)), fields.value(dash + 1) });
    }
    return !mounts->empty();
}

// The one mount with this id; an empty one when there is none.
Mount mountWithId(const QByteArray& id)
{
    std::vector<Mount> mounts;
    if (!id.isEmpty() && readMounts(&mounts))
        for (const Mount& mount : mounts)
            if (mount.id == id)
                return mount;
    return {};
}

// Opened step by step below the home folder, never through a link and never into a mount
// that Flatpak didn't make, so that the descriptor is the app's folder whatever is renamed
// meanwhile. The home folder itself may be behind a link, as /home is on some systems.
//
// Flatpak's own mounts (1.16): the folder of this app, whose mount shows a folder of that
// name, and with --filesystem=home a tmpfs on ~/.var/app that hides the other apps.
Folder openFolder(const QString& folder, int* opened)
{
    if (!folder.endsWith(kBelowHome))
        return Folder::NotTheApps;
    const QString home = folder.chopped(kBelowHome.size());
    // Not by inode: inside the sandbox both names are the same folder.
    const QString keyring = QFileInfo(home + QStringLiteral("/.gnupg")).canonicalFilePath();
    if (!keyring.isEmpty() && keyring == QFileInfo(folder).canonicalFilePath())
        return Folder::NotTheApps;

    int fd = open(QFile::encodeName(home).constData(), O_PATH | O_DIRECTORY | O_CLOEXEC);
    bool hidden = false; // the step before was the tmpfs: only a mount in it is the app's
    const QStringList steps = QString(kBelowHome).split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString& step : steps) {
        if (fd < 0)
            break;
        const int access = step == steps.last() ? O_RDONLY : O_PATH;
        const int next = openat(fd, QFile::encodeName(step).constData(), access | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        const int reason = errno;
        const QByteArray before = mountOf(fd), after = next >= 0 ? mountOf(next) : QByteArray();
        close(fd);
        fd = next;
        bool allowed = !hidden;
        hidden = false;
        if (next >= 0 && (before.isEmpty() || after.isEmpty())) {
            allowed = false;
        } else if (next >= 0 && after != before) {
            const Mount mount = mountWithId(after);
            hidden = step == QLatin1String("app") && mount.type == "tmpfs";
            allowed = hidden || (step == QLatin1String(kAppId) && mount.root.endsWith(QByteArray("/") + kAppId));
        }
        if (!allowed) {
            if (fd >= 0)
                close(fd);
            return Folder::NotTheApps;
        }
        errno = reason;
    }
    if (fd >= 0) {
        *opened = fd;
        return Folder::Open;
    }
    if (errno == ENOENT)
        return Folder::Missing;
    return errno == ENOTDIR || errno == ELOOP ? Folder::NotTheApps : Folder::Failed;
}

bool sameFolder(const QString& one, const QString& other)
{
    struct stat a{}, b{};
    return stat(QFile::encodeName(one).constData(), &a) == 0 && stat(QFile::encodeName(other).constData(), &b) == 0
        && a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

// Whether anything is mounted below `folder`. What is behind it is not the app's. Inside
// the sandbox gpg reaches the folder as ~/.gnupg, and a mount below that shows only there.
bool holdsAMount(const QString& folder)
{
    std::vector<Mount> mounts;
    if (!readMounts(&mounts))
        return true;
    QStringList names{ folder };
    if (sameFolder(folder, installedGnupgHome))
        names << installedGnupgHome;
    for (const QString& name : names) {
        const QByteArray inside = QFile::encodeName(QFileInfo(name).canonicalFilePath()) + '/';
        for (const Mount& mount : mounts)
            if (mount.where.startsWith(inside))
                return true;
    }
    return false;
}

// Whether gpg's folder is the one Flatpak keeps for the app. If that is not the folder an
// erase finds, no key may go there.
bool gnupgHomeIsPersisted()
{
    const int fd = open(QFile::encodeName(installedGnupgHome).constData(), O_PATH | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        return false;
    const QByteArray root = mountWithId(mountOf(fd)).root;
    close(fd);
    return root.endsWith(kBelowHome.data());
}

// Everything below `fd` on `mount` but the directories; closes `fd`.
bool deleteFiles(int fd, const QByteArray& mount)
{
    DIR* dir = fdopendir(fd);
    if (!dir) {
        close(fd);
        return false;
    }
    // Listed first: deleting while reading may skip entries.
    std::vector<std::string> names;
    errno = 0;
    while (const dirent* entry = readdir(dir)) {
        const std::string name = entry->d_name;
        if (name != "." && name != "..")
            names.push_back(name);
        errno = 0;
    }
    bool ok = errno == 0;
    for (const std::string& name : names) {
        const int inner = openat(fd, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (inner >= 0 && mountOf(inner) != mount) { // somebody else's folder, mounted here
            close(inner);
            ok = false; // it stays, so the erase is not done
        } else if (inner >= 0)
            ok = deleteFiles(inner, mount) && ok;
        else if (unlinkat(fd, name.c_str(), 0) != 0 && errno != ENOENT) // already gone is no error
            ok = false;
    }
    closedir(dir);
    return ok;
}

} // namespace

QString appKeyFolder(const QString& home, const QString& flatpakInfo)
{
    const QString id = qEnvironmentVariable("FLATPAK_ID");
    if (id.isEmpty() || !QFileInfo::exists(flatpakInfo))
        return {};
    // One name, so that no id can lead to another folder; openFolder() takes ours only.
    return home + QStringLiteral("/.var/app/") + QString(id).replace(QLatin1Char('/'), QLatin1Char('_'))
        + QStringLiteral("/.gnupg");
}

bool closeToOthers(int fd)
{
    struct stat info{};
    if (fstat(fd, &info) != 0 || info.st_uid != geteuid())
        return false;
    if ((info.st_mode & 0777) == 0700)
        return true;
    (void)fchmod(fd, 0700); // some file systems report success and change nothing
    return fstat(fd, &info) == 0 && (info.st_mode & 0777) == 0700;
}

void useAppKeyFolder(const QString& folder, const QString& gnupgHome)
{
    installedFolder = folder;
    installedGnupgHome = gnupgHome;
}

QString appKeyFolderInUse()
{
    return installedFolder;
}

bool gnupgMayTakeKeys()
{
    if (installedFolder.isEmpty())
        return true;
    int fd = -1;
    const Folder folder = openFolder(installedFolder, &fd);
    const auto done = qScopeGuard([&] {
        if (fd >= 0)
            close(fd);
    });
    if (folder == Folder::Missing)
        return true; // Flatpak makes it unless the user's whole home is open to the app
    struct stat own{}, used{};
    if (lstat(QFile::encodeName(installedFolder).constData(), &own) == 0 && S_ISDIR(own.st_mode)
        && stat(QFile::encodeName(installedGnupgHome).constData(), &used) == 0
        && (own.st_dev != used.st_dev || own.st_ino != used.st_ino))
        return !gnupgHomeIsPersisted(); // the user's own keyring, as in the other packages
    // A key behind a mount in the folder would outlive every erase.
    if (folder != Folder::Open || holdsAMount(installedFolder))
        return false;
    return closeToOthers(fd);
}

bool appKeyFolderIsTheApps(const QString& folder)
{
    int fd = -1;
    const bool theApps = openFolder(folder, &fd) != Folder::NotTheApps && !(fd >= 0 && holdsAMount(folder));
    if (fd >= 0)
        close(fd);
    return theApps;
}

bool clearAppKeyFolder(const QString& folder)
{
    if (folder.isEmpty())
        return true;
    const MailKeyGate gate;
    int fd = -1;
    switch (openFolder(folder, &fd)) {
    case Folder::Open: {
        // Asked first: what a mount hides can't be seen from inside the folder.
        const bool all = !holdsAMount(folder);
        return deleteFiles(fd, mountOf(fd)) && all;
    }
    case Folder::Missing: return true;
    case Folder::NotTheApps: // it may lead to a keyring that is not the app's
    case Folder::Failed: break;
    }
    return false;
}
