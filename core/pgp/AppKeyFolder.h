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

// Where Flatpak shows the app's data, which tells the app's folder from any other. Tests only.
void useFlatpakData(const QString& folder);

// Whether a key may go into GnuPG. Outside a Flatpak always. In one only when the folder gpg
// uses is the very folder that an erase empties, with nothing mounted in it, and it belongs
// to this user and nobody else can enter it. Closes the folder first if it can. So not with
// `--filesystem=home`: gpg then uses the user's own keyring. Asked again before every import.
[[nodiscard]] bool gnupgMayTakeKeys();

// False when `folder` is not proven to be the app's own: it must be in the folder that holds
// what Flatpak shows at /var/data, with no link below the home folder, nothing mounted on it
// or in it, and no `~/.gnupg` that is a link to it. False too when gpg uses another folder.
// Nothing outside a proven folder is ever deleted or changed.
bool appKeyFolderIsTheApps(const QString& folder);

// Whether the gpg-agent listening on `socket` with process id `pid` (its GETINFO pid) is the one
// gpg started in this sandbox for the app's folder. True outside a Flatpak. False when its socket
// or a folder above it below $XDG_RUNTIME_DIR is mounted in, as --socket=gpg-agent shows the
// computer's agent; when `pid` is not a gpg-agent of this user here, started for gpg's folder;
// and when anything can't be told.
[[nodiscard]] bool agentIsTheApps(const QByteArray& socket, qint64 pid);

// Makes the directory 0700; false when it is not this user's or stays open. Here for its test.
[[nodiscard]] bool closeToOthers(int fd);

// Deletes every file in `folder`. False when one stays, when something is mounted in it or gpg
// uses another folder, whose keys stay, or, with nothing deleted, when it is not proven to be
// the app's (see above). Waits for an import that is running. No folder: true. The
// directories stay: gpg-agent makes private-keys-v1.d only when it starts, and one that is
// still running could store no new key without it. The agent is not stopped, because it may
// be the computer's.
[[nodiscard]] bool clearAppKeyFolder(const QString& folder);
