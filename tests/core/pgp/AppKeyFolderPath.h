#pragma once

#include "pgp/AppKeyFolder.h"

#include <QDir>
#include <QString>

// Where the app's key folder is below `home`; nothing else is ever erased.
inline QString appKeyFolderIn(const QString& home)
{
    return home + QStringLiteral("/.var/app/com.kysecurity.mail/.gnupg");
}

inline QString flatpakDataIn(const QString& home)
{
    return home + QStringLiteral("/.var/app/com.kysecurity.mail/data");
}

// With what Flatpak makes beside it, which tells that it is the app's.
inline QString makeAppKeyFolder(const QString& home)
{
    const QString folder = appKeyFolderIn(home);
    useFlatpakData(flatpakDataIn(home));
    return QDir().mkpath(flatpakDataIn(home)) && QDir().mkpath(folder) ? folder : QString();
}
