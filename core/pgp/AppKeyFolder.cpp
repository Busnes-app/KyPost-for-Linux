#include "pgp/AppKeyFolder.h"

#include <QFile>
#include <QFileInfo>

#include <filesystem>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

QString appKeyFolder(const QString& home, const QString& flatpakInfo)
{
    const QString id = qEnvironmentVariable("FLATPAK_ID");
    if (id.isEmpty() || !QFileInfo::exists(flatpakInfo))
        return {};
    const QString folder = home + QStringLiteral("/.gnupg");
    const QString kept = home + QStringLiteral("/.var/app/") + id + QStringLiteral("/.gnupg");
    // The same directory under both names, or it is not the app's.
    std::error_code error;
    const bool same = fs::equivalent(QFile::encodeName(folder).toStdString(), QFile::encodeName(kept).toStdString(), error);
    return same && !error ? folder : QString();
}

bool clearAppKeyFolder(const QString& folder)
{
    if (folder.isEmpty())
        return true;
    const fs::path root = QFile::encodeName(folder).toStdString();
    std::error_code error;
    if (!fs::exists(root, error))
        return !error;

    // Listed first: deleting while walking may skip entries. Links are not followed.
    std::vector<fs::path> files;
    fs::recursive_directory_iterator it(root, error);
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
