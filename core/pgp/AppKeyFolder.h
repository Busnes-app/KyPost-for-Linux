#pragma once

#include <QDir>
#include <QString>

// The GnuPG folder that belongs to this app and not to the user: `~/.gnupg` of a
// Flatpak with --persist=.gnupg, which is `~/.var/app/<id>/.gnupg` outside. Empty
// everywhere else, and in a Flatpak the user opened to their own `~/.gnupg` (for
// example with `flatpak override --filesystem=home`): that keyring is theirs.
QString appKeyFolder(const QString& home = QDir::homePath(),
                     const QString& flatpakInfo = QStringLiteral("/.flatpak-info"));

// Deletes every file in `folder`; false when one stays. An empty name is no folder
// and nothing to delete. The directories stay: gpg-agent makes private-keys-v1.d only
// when it starts, and one that is still running could store no new key without it.
// The agent is not stopped, because it may be the computer's.
[[nodiscard]] bool clearAppKeyFolder(const QString& folder);
