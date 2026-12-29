#pragma once

#include <QDir>
#include <QString>

// The GnuPG folder a Flatpak keeps for this app (--persist=.gnupg):
// `~/.var/app/<id>/.gnupg`, which is `~/.gnupg` inside the sandbox. Always named by
// the first path, so that code here can never reach a `~/.gnupg` that is the user's:
// with `flatpak override --filesystem=home` the second path is their own keyring.
//
// Empty outside a Flatpak: the app uses the user's keyring and has no folder. In a
// Flatpak with another id than the manifest's, a path that everything below refuses.
QString appKeyFolder(const QString& home = QDir::homePath(),
                     const QString& flatpakInfo = QStringLiteral("/.flatpak-info"));

// Install once at the composition root, before the network worker starts. `gnupgHome`
// is the folder gpg uses.
void useAppKeyFolder(const QString& folder, const QString& gnupgHome = QDir::homePath() + QStringLiteral("/.gnupg"));
QString appKeyFolderInUse();

// Whether a key may go into GnuPG. False only when it would go into the app's own
// folder and that is not a real directory, reached without a link or a mount of
// somebody else, with nothing mounted in it, owned by this user, that nobody else can
// enter: only then can an erase find the key again. Closes the folder first if it can.
// Asked again before every import.
[[nodiscard]] bool gnupgMayTakeKeys();

// False when `folder` is not the app's own or cannot be told from the user's: another
// name than appKeyFolder() gives, a link anywhere below the home folder, a `~/.gnupg`
// that leads to it, or a mount in its path, on it or in it that Flatpak didn't make.
// Nothing behind that is ever deleted or changed.
bool appKeyFolderIsTheApps(const QString& folder);

// Makes the directory 0700; false when it is not this user's or stays open. Here for its test.
[[nodiscard]] bool closeToOthers(int fd);

// Deletes every file in `folder`; false when one stays, when something is mounted in it,
// or, with nothing deleted, when it is not the app's (see above). Waits for an import that is running. No folder: true. The
// directories stay: gpg-agent makes private-keys-v1.d
// only when it starts, and one that is still running could store no new key without it.
// The agent is not stopped, because it may be the computer's.
[[nodiscard]] bool clearAppKeyFolder(const QString& folder);
