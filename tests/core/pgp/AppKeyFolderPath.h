#pragma once

#include <QDir>
#include <QString>

// Where the app's key folder is below `home`; nothing else is ever erased.
inline QString appKeyFolderIn(const QString& home)
{
    return home + QStringLiteral("/.var/app/com.kysecurity.mail/.gnupg");
}

inline QString makeAppKeyFolder(const QString& home)
{
    const QString folder = appKeyFolderIn(home);
    return QDir().mkpath(folder) ? folder : QString();
}
