#pragma once

#include <QDir>
#include <QString>

// The GnuPG folder a Flatpak keeps for this app (--persist=.gnupg):
// `~/.var/app/<id>/.gnupg`, which is `~/.gnupg` inside the sandbox. Always named by
// the first path, so that code here can never reach a `~/.gnupg` that is the user's:
// with `flatpak override --filesystem=home` the second path is their own keyring.
//
// Empty outside a Flatpak: the app uses the user's keyring and has no folder.
QString appKeyFolder(const QString& home = QDir::homePath(),
                     const QString& flatpakInfo = QStringLiteral("/.flatpak-info"));

// Install once at the composition root, before the network worker starts. `gnupgHome`
// is the folder gpg uses.
void useAppKeyFolder(const QString& folder, const QString& gnupgHome = QDir::homePath() + QStringLiteral("/.gnupg"));
QString appKeyFolderInUse();

// Whether a key may go into GnuPG. False only when it would go into the app's own
// folder and that is not a real directory, owned by this user, that nobody else can
// enter. Closes the folder first if it can. Asked again before every import.
[[nodiscard]] bool gnupgMayTakeKeys();

// Deletes every file in `folder`; false when one stays, or when `folder` is not a real
// directory. No folder: true. The directories stay: gpg-agent makes private-keys-v1.d
// only when it starts, and one that is still running could store no new key without it.
// The agent is not stopped, because it may be the computer's.
[[nodiscard]] bool clearAppKeyFolder(const QString& folder);
