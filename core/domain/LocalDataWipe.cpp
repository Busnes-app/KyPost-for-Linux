#include "domain/LocalDataWipe.h"

#include "db/Database.h"
#include "db/ProfileDatabase.h"
#include "db/SecurityWipe.h"
#include "domain/PairingStore.h"
#include "pgp/AppKeyFolder.h"
#include "pgp/GoPgpBackend.h"
#include "security/AppLockStore.h"
#include "security/DatabaseKeyStore.h"
#include "stores/CursorStore.h"
#include "stores/SettingsStore.h"
#include "stores/StoreGate.h"

#include <QFile>
#include <QFileInfo>
#include <QSqlDatabase>

LocalDataWipe::LocalDataWipe(Database& database, DatabaseKeyStore& databaseKeyStore,
                              PairingStore& pairingStore, AppLockStore& appLockStore,
                              SettingsStore& settingsStore, CursorStore& cursorStore,
                              const QString& dataDir, const QString& currentDatabasePath,
                              const QStringList& legacyDatabasePaths, const QString& appKeyFolder)
    : m_database(database)
    , m_databaseKeyStore(databaseKeyStore)
    , m_pairingStore(pairingStore)
    , m_appLockStore(appLockStore)
    , m_settingsStore(settingsStore)
    , m_cursorStore(cursorStore)
    , m_dataDir(dataDir)
    , m_currentDatabasePath(currentDatabasePath)
    , m_legacyDatabasePaths(legacyDatabasePaths)
    , m_appKeyFolder(appKeyFolder)
{
}

LocalDataWipeResult LocalDataWipe::wipeCaches(bool removeCurrentDatabase, bool keepContacts)
{
    LocalDataWipeResult result;

    // Tables FIRST, always, even when the file is about to be unlinked. The
    // connection is still open, so the unlink cannot be relied on -- and
    // emptying the tables means the content is gone even if the removal
    // loses a race with a straggling writer.
    result.tablesWiped = m_database.wipeAllTables(
        keepContacts ? QStringList{ QStringLiteral("contacts"), QStringLiteral("pending_contact_changes"),
                                    QStringLiteral("native_contact_links") }
                     : QStringList{});

    // Both wipe paths unlink the live database; only account replacement
    // keeps it, because the app goes on using that connection for the new
    // account.
    if (removeCurrentDatabase && !m_currentDatabasePath.isEmpty())
        result.currentDatabaseRemoved = SecurityWipe::removeDatabaseFiles(m_currentDatabasePath);

    // The encryption migration's copies go on BOTH paths, including the one
    // that keeps the live file. `<db>.plaintext-old` is a whole readable mail
    // store in its own right, and wipeAllTables() cannot reach it.
    result.currentDatabaseRemoved =
        SecurityWipe::removeMigrationCopies(m_currentDatabasePath) && result.currentDatabaseRemoved;

    // The file FIRST, then the key that decrypts it. A process death between
    // the two leaves a key and no database, which the next launch opens as a
    // fresh profile. The reverse leaves an encrypted file whose key exists
    // nowhere, which openProfileDatabase() can only answer with FailedToOpen
    // -- and main() makes that fatal, on every launch, permanently.
    //
    // So the gate is the FILE, not the flag: QFile::remove() genuinely fails
    // (a non-writable profile directory, an EPERM unlink), and a wipe that
    // could not unlink is already reported incomplete through
    // currentDatabaseRemoved. Keeping the key in that case is what makes the
    // state recoverable -- the surviving database still opens, and the next
    // attempt can finish the job -- instead of bricking the profile.
    //
    // m_currentDatabasePath itself rather than currentDatabaseRemoved:
    // that flag is false when only a -wal or -shm sidecar resisted, and the
    // database proper being gone is what decides the key's fate.
    //
    // Reported as NOT cleared when it is deliberately kept, because it is
    // not cleared: the key is still in the secret store next to a database
    // file that survived, which is precisely what that field warns about.
    if (removeCurrentDatabase) {
        result.databaseKeyCleared =
            !QFileInfo::exists(m_currentDatabasePath) && m_databaseKeyStore.clear();
    }

    // The pre-rename profiles are separate FILES, which wipeAllTables()
    // cannot reach -- it scrubs one connection. They were missing from both
    // callers for months, so each reported a completed wipe while a
    // byte-identical plaintext copy of the same mail and contacts sat on
    // disk. Named explicitly, and each one's sidecars with it.
    for (const QString& legacyDbPath : m_legacyDatabasePaths) {
        if (QFile::exists(legacyDbPath))
            result.legacyDatabasesRemoved = SecurityWipe::removeDatabaseFiles(legacyDbPath)
                && result.legacyDatabasesRemoved;
    }

    result.photoCacheCleared =
        SecurityWipe::clearCacheDirectory(m_dataDir + QStringLiteral("/contact-photos"));

    // cursors.ini survived every wipe path until now: CursorStore::reset()
    // existed but had no caller anywhere in the app. It is not mail content,
    // but it is a separate file naming the subscriber id and every mailbox
    // this device synced -- and since mail cursors became per (subscriber,
    // folder) it names strictly more of them than it used to. A wipe that
    // leaves behind "this machine synced INBOX, Work/Legal and Archive for
    // subscriber X" has not wiped.
    //
    // It must also go for a correctness reason, not only a privacy one: the
    // wipe empties the mail tables, so a surviving cursor would have the next
    // sync ask for a delta against a cache that no longer exists, and the
    // messages before that cursor would never be re-fetched.
    result.syncCursorsCleared = m_cursorStore.wipeAll();
    // Kept contacts wait, unsynced, for the user's answer (owner decision Q3).
    if (keepContacts)
        result.syncCursorsCleared = m_cursorStore.setContactCarryPending(true) && result.syncCursorsCleared;
    // The cache it named is gone, so there is nobody left to replace.
    m_settingsStore.clearUnpairedCacheOwner();

    return result;
}

LocalDataWipeResult LocalDataWipe::wipeCachedAccountData(bool keepContacts)
{
    // The database FILE stays, and so does its key: the app keeps running on
    // this connection and is about to sync the new account into it.
    // wipeAllTables() empties the rows, which is what "the previous account's
    // data is gone" means here.
    return wipeCaches(/*removeCurrentDatabase=*/false, keepContacts);
}

bool LocalDataWipe::databaseIsLiveOnDisk() const
{
    // databaseName() is the path the connection was opened on: ":memory:"
    // for the two in-memory startup branches, m_currentDatabasePath for an
    // ordinary session.
    return !m_currentDatabasePath.isEmpty()
        && m_database.handle().databaseName() == m_currentDatabasePath;
}

LocalDataWipeResult LocalDataWipe::wipeEverything()
{
    // First of all. Every step below may run an event loop, and what arrives in one -- the answer
    // to a registration, a sync, an import, a click -- would be stored in a place that was cleared
    // already. TrackedWipe opens it again; otherwise only a new start of the app does.
    StoreGate::close();
    m_database.refuseWrites();
    // Asked BEFORE the file is unlinked -- see databaseIsLiveOnDisk().
    m_reopenAfterwards = databaseIsLiveOnDisk();

    // Before the first deletion, like WipeTripwire's marker. Three records in different places,
    // because any of them may fail: the disk is full, or the secret store doesn't answer.
    const bool inSettings = m_settingsStore.setDeviceErased(true);
    // Waits for an import that is running.
    const bool inSecretStore = beginGoPgpErase();
    // Before the first removal, or a write that is still under way comes back after it.
    const bool secretWritesEnded = m_pairingStore.waitForSecretWrites();

    LocalDataWipeResult result = wipeCaches(/*removeCurrentDatabase=*/true);
    result.secretWritesEnded = secretWritesEnded;
    result.recorded = inSettings || inSecretStore;

    // Every result checked and aggregated, because all of these genuinely
    // fail: SecureStore writes fail on any machine with no reachable Secret
    // Service. A silently-failed removal here means the device secret
    // survives a wipe the app has already told the user it performed.
    result.pairingCleared = m_pairingStore.clear();
    const bool folderCleared = clearAppKeyFolder(m_appKeyFolder);
    result.mailKeysCleared = folderCleared;
    result.mailKeysCleared = clearGoPgpKeys(result.complete()) && folderCleared;
    // The lock LAST, and only when nothing else is left. A wipe that stops anywhere, even one
    // that no record tells of, then leaves the PIN in front of the rest; the count of wrong
    // PINs goes with the lock, so the next wrong one wipes again.
    //
    // Without a lock (a wipe because the previous account's data would not go) the records and
    // AppRelauncher start it again. If none of them could be saved: a pairing that is left
    // still names its account, and one that is gone leaves "nobody known", so the next pairing
    // purges the mail and contacts that are left before it is stored
    // (PairingController::capturePreviousAccount). Mail keys are not part of that purge.
    result.lockCleared = result.complete() && m_appLockStore.clear();

    // Not part of the result: this is a preference, not a secret, and a
    // failure to reset it leaks nothing.
    m_settingsStore.setDeliveryMode(QString());
    m_settingsStore.clearAppLockOffered();
    // Which keys enrollment added to GnuPG: it names the account. The keys stay.
    m_settingsStore.forgetAddedPgpKeys();
    if (result.complete()) // every part, not only the keys
        m_settingsStore.setEraseFinished(); // failing costs one more wipe of an erased device

    return result;
}

std::optional<ProfileDatabaseMode> LocalDataWipe::reopenDatabase()
{
    if (!m_reopenAfterwards) {
        m_database.refuseWrites(false); // still the session's own, in memory
        return std::nullopt;
    }
    // Something is left, so this session stores nothing.
    if (StoreGate::closed())
        return ProfileDatabaseMode::FailedToOpen;
    // openProfileDatabase() rather than Database::open(): whether the key
    // was erased a moment ago depends on whether the file actually went, so
    // this has to mint a new one or reuse the surviving one, and every
    // decision about how a profile may be opened already lives there.
    return openProfileDatabase(m_database, m_databaseKeyStore, m_currentDatabasePath);
}

bool LocalDataWipe::eraseUnfinished() const
{
    return m_settingsStore.deviceErased() && !m_settingsStore.eraseFinished();
}

QString LocalDataWipe::settingsPath() const
{
    return m_settingsStore.filePath();
}

bool LocalDataWipe::clearLateKeys()
{
    if (!m_settingsStore.deviceErased())
        return true;
    const bool storeCleared = clearGoPgpKeys();
    return clearAppKeyFolder(m_appKeyFolder) && storeCleared;
}

LocalDataWipeResult LocalDataWipe::wipeOnDiskDataOnly()
{
    LocalDataWipeResult result = wipeCaches(/*removeCurrentDatabase=*/true);
    // Files on this disk, unlike the keys in the secret store, which stay. No import may
    // follow: this session ends now, unless the erase failed.
    MailKeyGate gate;
    result.mailKeysCleared = clearAppKeyFolder(m_appKeyFolder);
    if (result.complete())
        gate.refuseKeys();
    return result;
}
