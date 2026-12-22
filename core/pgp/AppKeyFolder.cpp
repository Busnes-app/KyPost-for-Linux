#include "pgp/AppKeyFolder.h"

#include <QFile>
#include <QFileInfo>

#include <cerrno>
#include <fcntl.h>
#include <filesystem>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

QString installedFolder;
QString installedGnupgHome;

// On one descriptor, so that every answer is about the same directory.
// PrivatePath::ensureDirectory() follows links, which its other callers rely on.
bool closeToOthers(const QByteArray& path)
{
    const int fd = open(path.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return false;
    struct stat info{};
    bool closed = fstat(fd, &info) == 0 && info.st_uid == geteuid();
    if (closed && (info.st_mode & 0777) != 0700) {
        (void)fchmod(fd, 0700); // some file systems report success and change nothing
        closed = fstat(fd, &info) == 0 && (info.st_mode & 0777) == 0700;
    }
    close(fd);
    return closed;
}

} // namespace

QString appKeyFolder(const QString& home, const QString& flatpakInfo)
{
    const QString id = qEnvironmentVariable("FLATPAK_ID");
    if (id.isEmpty() || !QFileInfo::exists(flatpakInfo))
        return {};
    return home + QStringLiteral("/.var/app/") + id + QStringLiteral("/.gnupg");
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
    const QByteArray folder = QFile::encodeName(installedFolder);
    struct stat own{}, used{};
    // Flatpak makes the folder unless the user's whole home is open to the app.
    if (lstat(folder.constData(), &own) != 0)
        return errno == ENOENT;
    if (S_ISDIR(own.st_mode) && stat(QFile::encodeName(installedGnupgHome).constData(), &used) == 0
        && (own.st_dev != used.st_dev || own.st_ino != used.st_ino))
        return true; // the user's own keyring, as in the other packages
    return closeToOthers(folder);
}

bool clearAppKeyFolder(const QString& folder)
{
    if (folder.isEmpty())
        return true;
    const QByteArray name = QFile::encodeName(folder);
    struct stat info{};
    if (lstat(name.constData(), &info) != 0)
        return errno == ENOENT;
    if (!S_ISDIR(info.st_mode))
        return false; // a link may lead to a keyring that is not the app's

    // Listed first: deleting while walking may skip entries. Links are not followed.
    std::vector<fs::path> files;
    std::error_code error;
    fs::recursive_directory_iterator it(fs::path(name.toStdString()), error);
    for (; !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        std::error_code unknown;
        if (it->symlink_status(unknown).type() != fs::file_type::directory)
            files.push_back(it->path());
    }
    bool ok = !error;
    for (const fs::path& file : files) {
        std::error_code failed;
        fs::remove(file, failed); // already gone is no error
        ok = ok && !failed;
    }
    return ok;
}
