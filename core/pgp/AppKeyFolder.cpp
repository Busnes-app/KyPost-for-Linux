#include "pgp/AppKeyFolder.h"

#include "pgp/GoPgpBackend.h"

#include <QDir>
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
QString flatpakData = QStringLiteral("/var/data");

// The id in packaging/flatpak, exactly: what is below this path gets erased.
#define KYPOST_APP_FOLDER "/.var/app/com.kysecurity.mail"
constexpr char kAppFolder[] = KYPOST_APP_FOLDER;
constexpr QLatin1String kBelowHome(KYPOST_APP_FOLDER "/.gnupg");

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
        if (fields.size() > 4)
            mounts->push_back({ fields.at(0), path(fields.at(3)), path(fields.at(4)) });
    }
    return !mounts->empty();
}

// Where the open folder is in its file system, whatever is mounted where; empty when unknown.
QByteArray placeOf(int fd)
{
    const QByteArray path = QFile::encodeName(QFile::symLinkTarget(QStringLiteral("/proc/self/fd/%1").arg(fd)));
    const QByteArray id = mountOf(fd);
    std::vector<Mount> mounts;
    if (!id.isEmpty() && readMounts(&mounts))
        for (const Mount& mount : mounts)
            if (mount.id == id && path.startsWith(mount.where))
                return mount.root + '/' + path.mid(mount.where.size());
    return {};
}

bool sameFolder(const struct stat& one, const struct stat& other)
{
    return S_ISDIR(one.st_mode) && one.st_dev == other.st_dev && one.st_ino == other.st_ino;
}

// Whether `fd` is the folder that Flatpak keeps for this app. A path, a name or a mount proves
// nothing: anybody's folder can be mounted anywhere. But Flatpak shows `data` in that folder
// at /var/data too, and a directory is in one other directory only. So the folder that holds
// this `data`, and holds it itself and not through a link or a mount, is the app's.
bool isFlatpaksOwn(int fd)
{
    const int data = openat(fd, "data", O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (data < 0)
        return false;
    struct stat inside{}, shown{};
    const QByteArray mount = mountOf(fd);
    const bool own = !mount.isEmpty() && mountOf(data) == mount && fstat(data, &inside) == 0
        && stat(QFile::encodeName(flatpakData).constData(), &shown) == 0 && sameFolder(inside, shown);
    close(data);
    return own;
}

// Opened step by step below the home folder and never through a link, so that the descriptor
// is the app's folder whatever is renamed meanwhile. The home folder itself may be behind a
// link, as /home is on some systems. Missing only when the app's folder is there without it.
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
    for (const QString& step : QString::fromLatin1(kAppFolder).split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        if (fd < 0)
            break;
        const int next = openat(fd, QFile::encodeName(step).constData(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(fd);
        fd = next;
    }
    if (fd < 0)
        return Folder::NotTheApps; // Flatpak makes it before the app starts
    const auto done = qScopeGuard([&] { close(fd); });
    if (!isFlatpaksOwn(fd))
        return Folder::NotTheApps;
    // Somebody may have mounted another folder there before Flatpak started, which then used
    // it. Its place can only speak against the folder here, never for it.
    if (!QDir::cleanPath(QFile::decodeName(placeOf(fd))).endsWith(QLatin1String(kAppFolder)))
        return Folder::NotTheApps;

    const int keys = openat(fd, ".gnupg", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (keys < 0) {
        if (errno == ENOENT)
            return Folder::Missing;
        return errno == ENOTDIR || errno == ELOOP ? Folder::NotTheApps : Folder::Failed;
    }
    if (mountOf(keys) != mountOf(fd)) {
        close(keys);
        return Folder::NotTheApps;
    }
    *opened = keys;
    return Folder::Open;
}

// The folder gpg uses while the app's is `folder`.
QString gnupgHomeFor(const QString& folder)
{
    return folder == installedFolder ? installedGnupgHome : folder.chopped(kBelowHome.size()) + QStringLiteral("/.gnupg");
}

enum class GnupgHome { TheApps, Another, None };

// Which folder that is: the one open as `fd` (-1: the app has none), or another one, whose
// keys no erase here would find.
GnupgHome gnupgHomeIs(int fd, const QString& gnupgHome)
{
    struct stat own{}, used{};
    const QByteArray name = QFile::encodeName(gnupgHome);
    if (lstat(name.constData(), &used) != 0 && errno == ENOENT)
        return GnupgHome::None;
    return fd >= 0 && fstat(fd, &own) == 0 && stat(name.constData(), &used) == 0 && sameFolder(own, used)
        ? GnupgHome::TheApps : GnupgHome::Another;
}

// Whether anything is mounted below `folder`, or below the name gpg has for it: a mount below
// ~/.gnupg shows only there. What is behind it is not the app's.
bool holdsAMount(const QString& folder)
{
    std::vector<Mount> mounts;
    if (!readMounts(&mounts))
        return true;
    for (const QString& name : { folder, gnupgHomeFor(folder) }) {
        const QString path = QFileInfo(name).canonicalFilePath();
        if (path.isEmpty())
            continue; // gpg has no folder
        const QByteArray inside = QFile::encodeName(path) + '/';
        for (const Mount& mount : mounts)
            if (mount.where.startsWith(inside))
                return true;
    }
    return false;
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

void useFlatpakData(const QString& folder)
{
    flatpakData = folder;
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
    if (openFolder(installedFolder, &fd) != Folder::Open)
        return false;
    const auto done = qScopeGuard([&] { close(fd); });
    // An erase must find the key: in the folder that it opens, and not behind a mount in it.
    if (gnupgHomeIs(fd, installedGnupgHome) != GnupgHome::TheApps || holdsAMount(installedFolder))
        return false;
    return closeToOthers(fd);
}

bool appKeyFolderIsTheApps(const QString& folder)
{
    int fd = -1;
    const Folder found = openFolder(folder, &fd);
    if (found == Folder::NotTheApps)
        return false;
    const bool theApps = gnupgHomeIs(fd, gnupgHomeFor(folder)) != GnupgHome::Another && !holdsAMount(folder);
    if (fd >= 0)
        close(fd);
    return theApps;
}

bool agentIsTheApps(const QByteArray& socket, qint64 pid)
{
    if (installedFolder.isEmpty())
        return true;
    const QByteArray runtime = QFile::encodeName(QDir::cleanPath(qEnvironmentVariable("XDG_RUNTIME_DIR")));
    std::vector<Mount> mounts;
    if (socket.isEmpty() || runtime.isEmpty() || !socket.startsWith(runtime + '/') || !gnupgMayTakeKeys()
        || !readMounts(&mounts))
        return false;
    for (const Mount& mount : mounts)
        if (mount.where.startsWith(runtime + '/') && (socket == mount.where || socket.startsWith(mount.where + '/')))
            return false; // the computer's agent, or whatever was mounted there
    // One that gpg started here runs in this sandbox, and is told gpg's folder (gnupg's
    // common/asshelp.c passes --homedir). The computer's has another process id space.
    const QString process = QStringLiteral("/proc/%1").arg(pid);
    struct stat owner{};
    QFile comm(process + QStringLiteral("/comm")), command(process + QStringLiteral("/cmdline"));
    if (stat(QFile::encodeName(process).constData(), &owner) != 0 || owner.st_uid != geteuid()
        || !comm.open(QIODevice::ReadOnly) || comm.readAll().trimmed() != "gpg-agent"
        || !command.open(QIODevice::ReadOnly))
        return false;
    const QList<QByteArray> arguments = command.readAll().split('\0');
    const qsizetype at = arguments.indexOf(QByteArrayLiteral("--homedir"));
    if (at < 0 || at + 1 >= arguments.size())
        return false;
    const QString used = QFileInfo(QFile::decodeName(arguments.at(at + 1))).canonicalFilePath();
    return !used.isEmpty() && used == QFileInfo(installedGnupgHome).canonicalFilePath();
}

bool clearAppKeyFolder(const QString& folder)
{
    if (folder.isEmpty())
        return true;
    const MailKeyGate gate;
    int fd = -1;
    const Folder found = openFolder(folder, &fd);
    if (found == Folder::NotTheApps || found == Folder::Failed)
        return false; // it may lead to a keyring that is not the app's
    // Asked first: what a mount hides can't be seen from inside the folder, and the keys in
    // another folder of gpg stay.
    const bool all = gnupgHomeIs(fd, gnupgHomeFor(folder)) != GnupgHome::Another && !holdsAMount(folder);
    return (found == Folder::Missing || deleteFiles(fd, mountOf(fd))) && all;
}
