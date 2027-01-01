#include "domain/TrackedWipe.h"

#include "../pgp/AppKeyFolderPath.h"
#include "../pgp/GnupgFixture.h"

#include "db/Database.h"
#include "domain/DevicePairing.h"
#include "domain/PairingStore.h"
#include "pgp/GoPgpBackend.h"
#include "security/AppLockStore.h"
#include "security/DatabaseKeyStore.h"
#include "security/LockoutPolicy.h"
#include "security/WebPushCrypto.h"
#include "security/WipeTripwire.h"
#include "stores/ContactPhotoCache.h"
#include "stores/CursorStore.h"
#include "stores/SecureStore.h"
#include "stores/SecureStoreFile.h"
#include "stores/SettingsStore.h"
#include "stores/StoreGate.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSettings>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>

#include <functional>
#include <utility>

namespace {

// Removals silently fail -- a locked wallet, or no Secret Service provider.
// The wipe notices (LocalDataWipe reports pairingCleared/lockCleared false),
// which is what makes an INCOMPLETE wipe reachable in a test at all.
struct Stopped
{
}; // the process ended here

class UnremovableSecureStore : public SecureStore
{
public:
    bool write(const QString& key, const QString& value) override
    {
        if (key.startsWith(QLatin1String("applock.")))
            step();
        if (!full.isEmpty() && key.startsWith(full))
            return false;
        m_values.insert(key, value);
        return true;
    }
    std::optional<QString> get(const QString& key) const override
    {
        const auto it = m_values.constFind(key);
        return it == m_values.constEnd() ? std::nullopt : std::optional<QString>(*it);
    }
    bool remove(const QString& key) override
    {
        step();
        if (!removable && key.startsWith(refusedPrefix))
            return false;
        m_values.remove(key);
        blobs.remove(key);
        return true;
    }
    bool contains(const QString& key) const override { return m_values.contains(key); }
    bool writeBytes(const QString& key, const QByteArray& value) override
    {
        blobs.insert(key, QByteArray(value.constData(), value.size()));
        return true;
    }
    BytesResult readBytes(const QString& key) const override
    {
        if (!blobs.contains(key))
            return { ReadStatus::Absent, {} };
        const QByteArray held = blobs.value(key);
        return { ReadStatus::Found, SecureBytes(QByteArray(held.constData(), held.size())) };
    }

    bool waitForWrites() override
    {
        if (const auto once = std::exchange(onWait, nullptr))
            once();
        return !writing;
    }

    // Counts down the changes a wipe makes; the one at zero never happens.
    void step()
    {
        if (const auto now = std::exchange(onStep, nullptr)) {
            now();
            onStep = now;
        }
        if (stopBefore >= 0 && stopBefore-- == 0)
            throw Stopped{};
    }
    QStringList entries() const { return m_values.keys() + blobs.keys(); }
    int stopBefore = -1;
    std::function<void()> onStep; // before every change
    QString full; // no entry that begins like this can be written
    std::function<void()> onWait;
    bool writing = false;
    bool removable = false;
    QString refusedPrefix; // empty: every key is refused
    QHash<QString, QByteArray> blobs;

private:
    QHash<QString, QString> m_values;
};

// A public test key, stored the way an enrollment stores one.
bool storeTestMailKey()
{
    QFile file(QStringLiteral(KYPOST_GO_TESTDATA "/openpgp-v6/v6-pqc.sec.asc"));
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray key = file.readAll();
    const GoPgpAccountScope scope(goPgpAccount(QStringLiteral("sub-1"), QStringLiteral("https://a.example")));
    return storeGoPgpKey(key, goKeyInfo(key).value(QStringLiteral("fingerprint")).toString());
}

// Everything LocalDataWipe needs, plus a seeded row so "the tables were
// wiped" is an observable change rather than a no-op.
struct WipeFixture
{
    QTemporaryDir dataDir;
    QTemporaryDir secureDir;
    QTemporaryDir settingsDir;
    Database database;
    std::unique_ptr<SecureStore> secureStore;
    std::unique_ptr<DatabaseKeyStore> databaseKeyStore;
    std::unique_ptr<PairingStore> pairingStore;
    std::unique_ptr<AppLockStore> appLockStore;
    std::unique_ptr<SettingsStore> settingsStore;
    std::unique_ptr<CursorStore> cursorStore;
    std::unique_ptr<LocalDataWipe> wipe;
    QString appKeyFolder; // set before build(): the Flatpak case

    // `databasePath` empty keeps the session in memory, which is what main()
    // does under Hostile Location Protection. Passing a path is the ordinary
    // session, and the only shape in which "the wipe unlinked the file this
    // connection is bound to" is reachable at all.
    bool build(bool secureStoreRefusesRemovals, const QString& databasePath = QString())
    {
        if (!dataDir.isValid() || !secureDir.isValid() || !settingsDir.isValid())
            return false;
        if (!database.open(databasePath.isEmpty() ? QStringLiteral(":memory:") : databasePath))
            return false;

        QSqlQuery seed(database.handle());
        if (!seed.exec(QStringLiteral(
                "INSERT INTO emails (message_id, folder, at_utc) VALUES ('m1', 'INBOX', '2026-01-01')"))) {
            return false;
        }

        if (secureStoreRefusesRemovals)
            secureStore = std::make_unique<UnremovableSecureStore>();
        else
            secureStore = std::make_unique<SecureStoreFile>(secureDir.path());

        databaseKeyStore = std::make_unique<DatabaseKeyStore>(*secureStore);
        pairingStore = std::make_unique<PairingStore>(*secureStore);
        DevicePairing pairing;
        pairing.subscriberId = QStringLiteral("sub-1");
        pairing.deviceId = QStringLiteral("dev-1");
        pairing.deviceSecret = QStringLiteral("secret-1");
        if (!pairingStore->save(pairing))
            return false;

        appLockStore = std::make_unique<AppLockStore>(*secureStore);
        settingsStore = std::make_unique<SettingsStore>(settingsDir.filePath(QStringLiteral("settings.ini")));
        cursorStore = std::make_unique<CursorStore>(dataDir.filePath(QStringLiteral("cursors.ini")));
        wipe = std::make_unique<LocalDataWipe>(database, *databaseKeyStore, *pairingStore, *appLockStore,
                                                *settingsStore, *cursorStore, dataDir.path(), databasePath,
                                                QStringList{}, appKeyFolder);
        return true;
    }

    bool emailsRemain()
    {
        QSqlQuery count(database.handle());
        if (!count.exec(QStringLiteral("SELECT COUNT(*) FROM emails")) || !count.next())
            return true; // cannot tell: report the unsafe answer
        return count.value(0).toInt() > 0;
    }
};

// Tries every store there is and names those that took something.
QStringList storesThatTake(WipeFixture& f, const ContactPhotoCache& photos)
{
    QStringList took;
    const auto tried = [&took](const char* store, bool taken) {
        if (taken)
            took += QString::fromLatin1(store);
    };
    DevicePairing late;
    late.subscriberId = QStringLiteral("sub-late");
    late.deviceId = QStringLiteral("dev-late");
    late.deviceSecret = QStringLiteral("secret-late");
    tried("pairing", f.pairingStore->save(late));
    tried("push keys", f.pairingStore->savePushKeys(WebPushCrypto::generate().value()));
    tried("lock", f.appLockStore->setBackgroundGraceSeconds(60));
    tried("database key", !f.databaseKeyStore->create().isEmpty());
    tried("secret", f.secureStore->set(QStringLiteral("late"), QStringLiteral("x")));
    tried("binary secret", f.secureStore->setBytes(QStringLiteral("late"), "x"));
    tried("mail key", storeTestMailKey());
    tried("GnuPG import", !MailKeyGate().refusesKeys());

    // A value of its own each time: one that an earlier call left would look like a write.
    static int calls = 0;
    const QString fresh = QStringLiteral("late%1").arg(++calls);
    SettingsStore& settings = *f.settingsStore;
    tried("erased flag", settings.setDeviceErased(false));
    tried("mode", settings.setPreferredMode(QStringLiteral("late")));
    tried("hostile location", settings.setHostileLocationProtectionEnabled(false));
    tried("lock offer", settings.setAppLockOffered());
    tried("cache owner", settings.setUnpairedCacheOwner(QStringLiteral("sub-late"), QStringLiteral("srv")));
    tried("key generation", settings.setPgpMaterialGeneration(QStringLiteral("sub-late"), QStringLiteral("srv"), 1));
    tried("key removal", settings.requestPgpKeyRemoval(QStringLiteral("sub-late"), QStringLiteral("srv")));
    tried("added keys", settings.recordAddedPgpKeys(QStringLiteral("sub-late"), QStringLiteral("srv"),
                                                    { { QStringLiteral("EE"), { QStringLiteral("FF") } } }));
    settings.setThemeId(fresh);
    tried("theme", settings.themeId() == fresh);
    const bool tray = settings.trayIconEnabled();
    settings.setTrayIconEnabled(!tray);
    tried("tray", settings.trayIconEnabled() != tray);
    const bool minimize = settings.minimizeToTrayOnClose();
    settings.setMinimizeToTrayOnClose(!minimize);
    tried("minimize", settings.minimizeToTrayOnClose() != minimize);
    settings.setDeliveryMode(fresh);
    tried("delivery", settings.deliveryMode() == fresh);
    settings.setPullEndpoint(fresh);
    tried("endpoint", settings.pullEndpoint() == fresh);
    settings.setTransport(fresh);
    tried("transport", settings.transport() == fresh);
    settings.setKeywordVisible(fresh, false);
    tried("keyword", !settings.keywordVisible(fresh));
    settings.setKeywordOrder({ fresh });
    tried("keyword order", settings.keywordOrder() == QStringList{ fresh });

    CursorStore& cursors = *f.cursorStore;
    tried("mail cursor", cursors.setMailCursor(QStringLiteral("sub-late"), QStringLiteral("INBOX"), QStringLiteral("1")));
    tried("contact cursor", cursors.setContactBaseCursor(QStringLiteral("1")));
    tried("notification cursor", cursors.setNotificationCursor(1));
    tried("carry mark", cursors.setContactCarryPending(true));
    tried("memory mark", cursors.setAdvancedPastTheDiskCache(true));
    tried("cache mark", cursors.setDiskCacheIsAnotherAccounts(true));

    tried("photo", !photos.store(QStringLiteral("late"), "x").isEmpty());
    tried("database", QSqlQuery(f.database.handle()).exec(QStringLiteral(
        "INSERT OR REPLACE INTO emails (message_id, folder, at_utc) VALUES ('late', 'INBOX', '2026-01-01')")));
    Database another;
    tried("database file", another.open(f.dataDir.filePath(QStringLiteral("another.db"))));
    return took;
}

} // namespace

class TrackedWipeTest : public QObject
{
    Q_OBJECT

private slots:
    void init() { StoreGate::open(); } // every test is a new start of the app
    void aCompleteWipeLeavesNoMarkerBehind();
    void anIncompleteWipeKeepsTheMarkerArmed();
    void anInterruptedWipeIsFinishedOnTheNextLaunch();
    void nothingIsRetriedWhenNoWipeWasEverStarted();
    void aRecoveryThatStillFailsStaysArmed();
    void aFinishedRecoveryLeavesASessionWhoseWritesSurvive();
    void aMailKeyThatStaysIsDeletedOnTheNextLaunch();
    void theUsersGnupgKeysStay();
    void theFlatpaksOwnGnupgKeysGo();
    void aKeyAddedWhileTheWipeRanGoesAtTheNextLaunch();
    void noKeyIsTakenDuringTheWipe();
    void replacingAnAccountKeepsTheMailKeys();
    void aWriteThatIsStillUnderWayKeepsTheWipeOwed();
    void aWipeWithoutAMarkerIsStillFinished();
    void aDatabaseThatStayedIsErasedAtALaterStart();
    void aWipeThatStopsAnywhereIsResumedOrLocked_data();
    void aWipeThatStopsAnywhereIsResumedOrLocked();
    void theLockStaysWhileAnythingIsLeft();
    void anEraseWithoutKeysInTheSecretStoreIsRemembered();
    void nothingNewIsTakenWhileARecordStays_data();
    void nothingNewIsTakenWhileARecordStays();
    void noStoreTakesAnythingFromTheWipeToTheNextStart();
    void onlyPreferencesStayInTheSettingsFile();
    void aRecoveredSessionInMemoryCanWriteAgain();
};

// The ordinary path: everything erased, marker gone, next launch has nothing
// to do.
void TrackedWipeTest::aCompleteWipeLeavesNoMarkerBehind()
{
    WipeFixture f;
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/false));

    WipeTripwire tripwire(f.dataDir.filePath(QStringLiteral("wipe-pending")));
    TrackedWipe tracked(tripwire, *f.wipe);

    const TrackedWipe::Outcome outcome = tracked.wipeEverything();

    QVERIFY(outcome.tripwireArmed);
    QVERIFY(outcome.erased());
    QVERIFY(outcome.tripwireDisarmed);
    QVERIFY(!tripwire.isArmed());
    QVERIFY(!f.emailsRemain());
}

// THE CASE THIS EXISTS FOR. The wipe runs, part of it fails, and the app
// relaunches anyway (correctly -- leaving the pre-wipe window open in front
// of whoever just failed ten PIN attempts would be worse). Before the
// tripwire the only record was a qCritical line in the journal, and the next
// launch came up looking perfectly ordinary on top of a pairing credential
// that was still in the keychain.
void TrackedWipeTest::anIncompleteWipeKeepsTheMarkerArmed()
{
    WipeFixture f;
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/true));

    WipeTripwire tripwire(f.dataDir.filePath(QStringLiteral("wipe-pending")));
    TrackedWipe tracked(tripwire, *f.wipe);

    const TrackedWipe::Outcome outcome = tracked.wipeEverything();

    QVERIFY(outcome.tripwireArmed);
    // The pairing credential could not be removed, so this is not a wipe.
    QVERIFY(!outcome.result.pairingCleared);
    QVERIFY(!outcome.erased());
    QVERIFY2(tripwire.isArmed(), "an incomplete wipe disarmed the tripwire and vanished without trace");
    QVERIFY(!outcome.tripwireDisarmed);
}

// A marker found at startup means the last wipe never reported completing --
// it failed, or the process died in the middle of it. Retrying is safe
// because every step of LocalDataWipe is idempotent.
void TrackedWipeTest::anInterruptedWipeIsFinishedOnTheNextLaunch()
{
    WipeFixture f;
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/false));

    // Arm it and erase nothing: the process died between the two.
    WipeTripwire tripwire(f.dataDir.filePath(QStringLiteral("wipe-pending")));
    QVERIFY(tripwire.arm());
    QVERIFY(f.emailsRemain());

    TrackedWipe tracked(tripwire, *f.wipe);
    const TrackedWipe::RecoveryOutcome recovery = tracked.recoverIfInterrupted();

    QVERIFY(recovery.wasInterrupted);
    QVERIFY(recovery.nowErased);
    QVERIFY2(!f.emailsRemain(), "the mail an interrupted wipe left behind survived the next launch");
    QVERIFY(!tripwire.isArmed());
}

void TrackedWipeTest::nothingIsRetriedWhenNoWipeWasEverStarted()
{
    WipeFixture f;
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/false));

    WipeTripwire tripwire(f.dataDir.filePath(QStringLiteral("wipe-pending")));
    TrackedWipe tracked(tripwire, *f.wipe);

    const TrackedWipe::RecoveryOutcome recovery = tracked.recoverIfInterrupted();

    QVERIFY(!recovery.wasInterrupted);
    QVERIFY(!recovery.nowErased);
    // An ordinary launch must not destroy the user's cached mail.
    QVERIFY2(f.emailsRemain(), "a launch with no armed tripwire wiped the profile anyway");
}

// The failure that broke the wipe is usually still there on the next launch
// -- a wallet that is still locked, a disk that is still read-only. Staying
// armed is what makes the launch after THAT try again.
void TrackedWipeTest::aRecoveryThatStillFailsStaysArmed()
{
    WipeFixture f;
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/true));

    WipeTripwire tripwire(f.dataDir.filePath(QStringLiteral("wipe-pending")));
    QVERIFY(tripwire.arm());

    TrackedWipe tracked(tripwire, *f.wipe);
    const TrackedWipe::RecoveryOutcome recovery = tracked.recoverIfInterrupted();

    QVERIFY(recovery.wasInterrupted);
    QVERIFY(!recovery.nowErased);
    QVERIFY(tripwire.isArmed());
    // What it COULD erase, it did: the retry is not all-or-nothing.
    QVERIFY(!f.emailsRemain());
}

// Recovery is the ONE wipeEverything() caller that does not relaunch: it runs
// at startup and returns straight into a full normal session. So the wipe's
// effect on the live database is load-bearing here in a way it is not for the
// ten-failed-PIN or account-replacement paths, both of which end in
// AppRelauncher::requestRelaunch().
//
// The failure this locks down: the wipe unlinks the database file and erases
// its key, and the session carries on through a connection whose file has no
// name. The user -- shown the pairing screen because the wipe cleared the
// pairing -- re-pairs and syncs, and that sync either fails at the first
// write or lands in an inode no later launch can open, while cursors.ini
// (erased by the same wipe, then repopulated by that sync) tells the next
// launch it is already up to date. The mail is then permanently absent
// locally with nothing left to force a resync.
//
// A SELECT through the old connection does NOT catch this -- it succeeds
// precisely because the unlinked inode is still alive. Writing and then
// reading back by NAME does.
void TrackedWipeTest::aFinishedRecoveryLeavesASessionWhoseWritesSurvive()
{
    WipeFixture f;
    QTemporaryDir profileDir;
    QVERIFY(profileDir.isValid());
    const QString dbPath = profileDir.filePath(QStringLiteral("kypost.db"));
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/false, dbPath));
    QVERIFY(!f.databaseKeyStore->create().isEmpty());

    WipeTripwire tripwire(f.dataDir.filePath(QStringLiteral("wipe-pending")));
    QVERIFY(tripwire.arm());

    TrackedWipe tracked(tripwire, *f.wipe);
    const TrackedWipe::RecoveryOutcome recovery = tracked.recoverIfInterrupted();

    QVERIFY(recovery.wasInterrupted);
    QVERIFY(recovery.nowErased);
    QVERIFY(!tripwire.isArmed());
    QVERIFY(!f.emailsRemain());

    // A session continues from here, so it needs a database it can actually
    // keep something in. Checked by writing and reading back rather than by
    // asking the wipe what it did -- the report is asserted afterwards.
    QSqlQuery insert(f.database.handle());
    QVERIFY(insert.exec(QStringLiteral("INSERT INTO emails (message_id, folder, at_utc) "
                                        "VALUES ('post-recovery', 'INBOX', '2026-01-01')")));

    const DatabaseKeyStore::Result key = f.databaseKeyStore->existing();
    Database nextLaunch;
    QVERIFY(nextLaunch.open(dbPath,
                             key.status == DatabaseKeyStore::Status::Found ? key.key : QByteArray()));
    QSqlQuery readBack(nextLaunch.handle());
    QVERIFY(readBack.exec(QStringLiteral("SELECT COUNT(*) FROM emails WHERE message_id = 'post-recovery'")));
    QVERIFY(readBack.next());
    QVERIFY2(readBack.value(0).toInt() == 1,
              "the session that finished an interrupted wipe was left writing to an unlinked file");

    QVERIFY(recovery.result.databaseReopenedAs.has_value());
    QVERIFY(*recovery.result.databaseReopenedAs != ProfileDatabaseMode::FailedToOpen);
}

// A v6 or ML-KEM private key is in the secret store, so the wipe that promises
// "all local data" owns it -- and owes it until the deletion has worked.
void TrackedWipeTest::aMailKeyThatStaysIsDeletedOnTheNextLaunch()
{
    WipeFixture f;
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/true));
    auto& store = static_cast<UnremovableSecureStore&>(*f.secureStore);
    setGoPgpSecretStore(&store);
    const auto uninstall = qScopeGuard([] { setGoPgpSecretStore(nullptr); });

    const GoPgpAccountScope scope(goPgpAccount(QStringLiteral("sub-1"), QStringLiteral("https://a.example")));

    QFile file(QStringLiteral(KYPOST_GO_TESTDATA "/openpgp-v6/v6-pqc.sec.asc")); // public test key
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray key = file.readAll();
    const QString fingerprint = goKeyInfo(key).value(QStringLiteral("fingerprint")).toString();
    QVERIFY(storeGoPgpKey(key, fingerprint));
    QCOMPARE(store.blobs.size(), 1);
    store.refusedPrefix = QStringLiteral("pgp.go."); // everything else goes

    WipeTripwire tripwire(f.dataDir.filePath(QStringLiteral("wipe-pending")));
    TrackedWipe tracked(tripwire, *f.wipe);
    const TrackedWipe::Outcome outcome = tracked.wipeEverything();
    QVERIFY(!outcome.result.mailKeysCleared);
    QVERIFY(outcome.result.pairingCleared);
    QVERIFY(!outcome.erased());
    QVERIFY(tripwire.isArmed());

    // The next launch. While the keyring still refuses, the wipe stays owed and
    // no new key is taken, because the launch after that would delete it.
    setGoPgpSecretStore(&store);
    QVERIFY(!tracked.recoverIfInterrupted().nowErased);
    QVERIFY(!storeGoPgpKey(key, fingerprint));

    store.removable = true;
    QVERIFY(tracked.recoverIfInterrupted().nowErased);
    QVERIFY(store.blobs.isEmpty());
    QVERIFY(!tripwire.isArmed());
    // This session goes on, so the device can be enrolled again.
    QVERIFY(storeGoPgpKey(key, fingerprint));
}

void TrackedWipeTest::theUsersGnupgKeysStay()
{
    GnupgFixture gnupg;
    QVERIFY(gnupg.build());
    const auto stopAgent = qScopeGuard([&] { GnupgFixture::killAgent(gnupg.path()); });
    const QByteArray previous = qgetenv("GNUPGHOME");
    qputenv("GNUPGHOME", gnupg.path().toUtf8());
    const auto restore = qScopeGuard([&] {
        if (previous.isEmpty())
            qunsetenv("GNUPGHOME");
        else
            qputenv("GNUPGHOME", previous);
    });

    WipeFixture f;
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/true));
    auto& store = static_cast<UnremovableSecureStore&>(*f.secureStore);
    store.removable = true;
    setGoPgpSecretStore(&store);
    const auto uninstall = qScopeGuard([] { setGoPgpSecretStore(nullptr); });
    QVERIFY(storeTestMailKey());
    WipeTripwire tripwire(f.dataDir.filePath(QStringLiteral("wipe-pending")));
    QVERIFY(TrackedWipe(tripwire, *f.wipe).wipeEverything().erased());
    QVERIFY(store.blobs.isEmpty());

    const QByteArray message = gnupg.encryptToTestKey("still readable");
    QVERIFY(!message.isEmpty());
    QCOMPARE(OpenPgpDecryptor().decrypt(message, gnupg.path()).plaintext, QByteArray("still readable"));
}

// In the Flatpak the GnuPG folder is the app's own, so its keys are erased and owed
// like the rest. The agent keeps running and takes the key of the next enrollment.
void TrackedWipeTest::theFlatpaksOwnGnupgKeysGo()
{
    GnupgFixture gnupg;
    gnupg.below = appKeyFolderIn({});
    QVERIFY(gnupg.build());
    QCOMPARE(makeAppKeyFolder(gnupg.path().chopped(gnupg.below.size())), gnupg.path());
    const auto stopAgent = qScopeGuard([&] { GnupgFixture::killAgent(gnupg.path()); });
    const QByteArray message = gnupg.encryptToTestKey("readable");
    const QByteArray copy = gnupg.exportSecretKeys({QStringLiteral("test@example.com")});
    QVERIFY(!copy.isEmpty());
    QCOMPARE(OpenPgpDecryptor().decrypt(message, gnupg.path()).plaintext, QByteArray("readable"));

    WipeFixture f;
    f.appKeyFolder = gnupg.path();
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/false));
    WipeTripwire tripwire(f.dataDir.filePath(QStringLiteral("wipe-pending")));
    TrackedWipe tracked(tripwire, *f.wipe);

    QVERIFY(f.wipe->wipeCachedAccountData().complete()); // another account: the keys stay
    QCOMPARE(OpenPgpDecryptor().decrypt(message, gnupg.path()).plaintext, QByteArray("readable"));

    const QString secrets = gnupg.path() + QStringLiteral("/private-keys-v1.d");
    QFile::setPermissions(secrets, QFileDevice::ReadOwner | QFileDevice::ExeOwner);
    if (QFileInfo(secrets).isWritable())
        QSKIP("root can delete from a read-only directory");
    const TrackedWipe::Outcome outcome = tracked.wipeEverything();
    QVERIFY(!outcome.result.mailKeysCleared);
    QVERIFY(!outcome.erased());
    QVERIFY(tripwire.isArmed());

    QFile::setPermissions(secrets, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    QVERIFY(tracked.recoverIfInterrupted().nowErased);
    QVERIFY(!tripwire.isArmed());
    QVERIFY(QDir(secrets).entryList(QDir::Files | QDir::Hidden).isEmpty());
    QVERIFY(OpenPgpDecryptor().decrypt(message, gnupg.path()).plaintext.isEmpty());

    gnupg.importKeys(copy);
    QVERIFY(!QDir(secrets).entryList(QDir::Files | QDir::Hidden).isEmpty());
    const auto again = OpenPgpDecryptor().decrypt(message, gnupg.path());
    // Only that error on only that version, as in OpenPgpKeyringTest.
    if (again.status == PgpDecryptStatus::KeyRefused && GnupgFixture::agentLibgcrypt() == "1.12.0")
        QSKIP("libgcrypt 1.12.0 refused a good key: https://dev.gnupg.org/T8094, fixed in 1.12.1");
    QCOMPARE(again.plaintext, QByteArray("readable"));
}

void TrackedWipeTest::aKeyAddedWhileTheWipeRanGoesAtTheNextLaunch()
{
    QTemporaryDir home;
    WipeFixture f;
    f.appKeyFolder = makeAppKeyFolder(home.path());
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/false));
    WipeTripwire tripwire(f.dataDir.filePath(QStringLiteral("wipe-pending")));
    TrackedWipe tracked(tripwire, *f.wipe);
    const QString late = f.appKeyFolder + QStringLiteral("/late.key");
    const auto write = [&] {
        QFile file(late);
        return file.open(QIODevice::WriteOnly) && file.write("x") == 1;
    };

    QVERIFY(tracked.wipeEverything().erased());
    QVERIFY(write()); // the import that was running ends now
    QVERIFY(!tracked.recoverIfInterrupted().wasInterrupted);
    QVERIFY(!QFileInfo::exists(late));

    StoreGate::open(); // that was the next start
    QVERIFY(f.settingsStore->setDeviceErased(false)); // paired again: the key is the new one
    QVERIFY(write());
    QVERIFY(!tracked.recoverIfInterrupted().wasInterrupted);
    QVERIFY(QFileInfo::exists(late));
}

// An enrollment that comes between two steps of the wipe would leave its key in a place that
// was cleared already, and the wipe would still report success.
void TrackedWipeTest::noKeyIsTakenDuringTheWipe()
{
    WipeFixture f;
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/true));
    auto& store = static_cast<UnremovableSecureStore&>(*f.secureStore);
    store.removable = true;
    setGoPgpSecretStore(&store);
    const auto uninstall = qScopeGuard([] { setGoPgpSecretStore(nullptr); });

    int tried = 0, taken = 0;
    store.onStep = [&] {
        ++tried;
        taken += storeTestMailKey();
    };
    WipeTripwire tripwire(f.dataDir.filePath(QStringLiteral("wipe-pending")));
    const TrackedWipe::Outcome outcome = TrackedWipe(tripwire, *f.wipe).wipeEverything();
    store.onStep = nullptr;

    QVERIFY(tried > 2);
    QCOMPARE(taken, 0);
    QVERIFY(outcome.erased());
    QVERIFY(store.blobs.isEmpty());
}

// Only the full wipe takes them: replacing an account and Hostile Location
// Protection clear caches, not keys.
void TrackedWipeTest::replacingAnAccountKeepsTheMailKeys()
{
    WipeFixture f;
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/true));
    auto& store = static_cast<UnremovableSecureStore&>(*f.secureStore);
    store.removable = true;
    setGoPgpSecretStore(&store);
    const auto uninstall = qScopeGuard([] { setGoPgpSecretStore(nullptr); });
    QVERIFY(storeTestMailKey());

    QVERIFY(f.wipe->wipeCachedAccountData().tablesWiped);
    QVERIFY(f.wipe->wipeOnDiskDataOnly().tablesWiped);
    QCOMPARE(store.blobs.size(), 1);
    const GoPgpAccountScope scope(goPgpAccount(QStringLiteral("sub-1"), QStringLiteral("https://a.example")));
    QVERIFY(!loadGoPgpKeys().isEmpty());
}

// The secret store may commit a write after its caller gave up on it. Waited for before
// the first removal, and while one is left the wipe is not done.
void TrackedWipeTest::aWriteThatIsStillUnderWayKeepsTheWipeOwed()
{
    WipeFixture f;
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/true));
    auto& store = static_cast<UnremovableSecureStore&>(*f.secureStore);
    store.removable = true;
    // Past the gate: it began before the wipe did.
    store.onWait = [&] { QVERIFY(store.write(QStringLiteral("sub"), QStringLiteral("sub-2"))); };
    WipeTripwire tripwire(f.dataDir.filePath(QStringLiteral("wipe-pending")));
    TrackedWipe tracked(tripwire, *f.wipe);
    QVERIFY(tracked.wipeEverything().erased());
    QVERIFY(!f.pairingStore->load().has_value());

    store.writing = true;
    const TrackedWipe::Outcome outcome = tracked.wipeEverything();
    QVERIFY(!outcome.result.secretWritesEnded);
    QVERIFY(!outcome.erased());
    QVERIFY(tripwire.isArmed());
    store.writing = false;
    QVERIFY(tracked.recoverIfInterrupted().nowErased);
}

// The marker is a file, and the disk may be full or read-only. What else says that a wipe
// is owed: the "erased" flag, the secret store's own list, and the process before this one.
void TrackedWipeTest::aWipeWithoutAMarkerIsStillFinished()
{
    WipeFixture f;
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/true));
    auto& store = static_cast<UnremovableSecureStore&>(*f.secureStore);
    setGoPgpSecretStore(&store);
    const auto uninstall = qScopeGuard([] { setGoPgpSecretStore(nullptr); });
    WipeTripwire tripwire(QStringLiteral("/proc/no-marker-here/wipe-pending"));
    TrackedWipe tracked(tripwire, *f.wipe);

    // Only the flag: the wipe never got to the keys.
    QVERIFY(storeTestMailKey());
    QVERIFY(f.settingsStore->setDeviceErased(true));
    store.removable = true;
    QVERIFY(tracked.recoverIfInterrupted().nowErased);
    QVERIFY(store.blobs.isEmpty());
    QVERIFY(storeTestMailKey()); // and this session may enroll

    // A key that came back after a finished wipe: it goes, and no wipe is owed.
    QVERIFY(f.settingsStore->eraseFinished());
    QVERIFY(!tracked.recoverIfInterrupted().wasInterrupted);
    QVERIFY(store.blobs.isEmpty());
    QVERIFY(storeTestMailKey());

    // Only the list.
    store.removable = false;
    store.refusedPrefix = QStringLiteral("pgp.go.");
    const TrackedWipe::Outcome outcome = tracked.wipeEverything();
    QVERIFY(!outcome.tripwireArmed);
    QVERIFY(!outcome.erased());
    setGoPgpSecretStore(&store); // the next launch
    QVERIFY(f.settingsStore->setDeviceErased(false)); // it could not be written either
    TrackedWipe::RecoveryOutcome recovery = tracked.recoverIfInterrupted();
    QVERIFY(recovery.wasInterrupted);
    QVERIFY(!recovery.nowErased);
    setGoPgpSecretStore(&store);
    QVERIFY(f.settingsStore->setDeviceErased(false));
    store.removable = true;
    recovery = tracked.recoverIfInterrupted();
    QVERIFY(recovery.wasInterrupted && recovery.nowErased);
    QVERIFY(store.blobs.isEmpty());

    // Only the word of the process that relaunched this one.
    QVERIFY(f.settingsStore->setDeviceErased(false));
    QVERIFY(!tracked.recoverIfInterrupted().wasInterrupted);
    QVERIFY(tracked.recoverIfInterrupted(/*owed=*/true).wasInterrupted);
}

// The keys go at the first try, the database doesn't, and there is no marker.
void TrackedWipeTest::aDatabaseThatStayedIsErasedAtALaterStart()
{
    WipeFixture f;
    const QString folder = f.dataDir.filePath(QStringLiteral("db"));
    QVERIFY(QDir().mkpath(folder));
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/false, folder + QStringLiteral("/kypost.db")));
    WipeTripwire tripwire(QStringLiteral("/proc/no-marker-here/wipe-pending"));
    TrackedWipe tracked(tripwire, *f.wipe);
    const auto locked = [&](bool lock) {
        const auto write = lock ? QFileDevice::Permissions() : QFileDevice::Permissions(QFileDevice::WriteOwner);
        return QFile::setPermissions(folder, QFileDevice::ReadOwner | QFileDevice::ExeOwner | write);
    };
    const auto unlock = qScopeGuard([&] { locked(false); });
    QVERIFY(locked(true));
    if (QFileInfo(folder).isWritable())
        QSKIP("root can delete from a read-only directory");

    TrackedWipe::Outcome outcome = tracked.wipeEverything();
    QVERIFY(!outcome.tripwireArmed);
    QVERIFY(outcome.result.mailKeysCleared);
    QVERIFY(!outcome.result.currentDatabaseRemoved);
    QVERIFY(!tracked.recoverIfInterrupted(/*owed=*/true).nowErased); // the relaunch
    const TrackedWipe::RecoveryOutcome still = tracked.recoverIfInterrupted(); // a later start
    QVERIFY(still.wasInterrupted && !still.nowErased);
    QVERIFY(f.emailsRemain());

    QVERIFY(locked(false));
    const TrackedWipe::RecoveryOutcome later = tracked.recoverIfInterrupted();
    QVERIFY(later.wasInterrupted && later.nowErased);
    QVERIFY(!f.emailsRemain());
    QVERIFY(!f.pairingStore->load().has_value());
    QVERIFY(f.settingsStore->deviceErased()); // the pairing page still says so
    QVERIFY(!tracked.recoverIfInterrupted().wasInterrupted);

    // What an earlier wipe finished says nothing about the next one.
    QVERIFY(locked(true));
    outcome = tracked.wipeEverything();
    QVERIFY(!outcome.erased());
    QVERIFY(tracked.recoverIfInterrupted().wasInterrupted);
}

void TrackedWipeTest::aWipeThatStopsAnywhereIsResumedOrLocked_data()
{
    QTest::addColumn<bool>("lock");
    QTest::addColumn<bool>("recorded"); // in the secret store; the marker and the settings never are
    QTest::newRow("no record, a lock") << true << false;
    QTest::newRow("a record, no lock") << false << true;
}

// The process may end between any two changes. What is left must not lie open at the next start.
void TrackedWipeTest::aWipeThatStopsAnywhereIsResumedOrLocked()
{
    QFETCH(bool, lock);
    QFETCH(bool, recorded);
    int stops = 0;
    for (bool finished = false; !finished; ++stops) {
        QVERIFY(stops < 100);
        QTemporaryDir home;
        WipeFixture f;
        f.appKeyFolder = makeAppKeyFolder(home.path());
        const QString folderKey = f.appKeyFolder + QStringLiteral("/A.key");
        QFile file(folderKey);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write("x") == 1);
        file.close();
        QVERIFY(f.build(/*secureStoreRefusesRemovals=*/true, f.dataDir.filePath(QStringLiteral("kypost.db"))));
        auto& store = static_cast<UnremovableSecureStore&>(*f.secureStore);
        store.removable = true;
        setGoPgpSecretStore(&store);
        const auto uninstall = qScopeGuard([] { setGoPgpSecretStore(nullptr); });
        QVERIFY(storeTestMailKey());
        if (lock) {
            QVERIFY(f.appLockStore->setPin(QStringLiteral("123456")));
            QVERIFY(f.appLockStore->setFailedAttemptCount(10));
        }
        if (!recorded)
            store.full = QStringLiteral("pgp.go.");
        QFile::setPermissions(f.settingsDir.path(), QFileDevice::ReadOwner | QFileDevice::ExeOwner);
        const auto writable = qScopeGuard([&] {
            QFile::setPermissions(f.settingsDir.path(),
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        });
        if (QFileInfo(f.settingsDir.path()).isWritable())
            QSKIP("root can write to a read-only directory");
        WipeTripwire tripwire(QStringLiteral("/proc/no-marker-here/wipe-pending"));
        TrackedWipe tracked(tripwire, *f.wipe);

        store.stopBefore = stops;
        try {
            const TrackedWipe::Outcome outcome = tracked.wipeEverything();
            QCOMPARE(outcome.result.recorded, recorded);
            QVERIFY(outcome.erased());
            finished = true;
        } catch (const Stopped&) {
        }
        store.stopBefore = -1;
        setGoPgpSecretStore(&store); // the next start

        const bool left = f.pairingStore->load().has_value() || !store.blobs.isEmpty() || QFileInfo::exists(folderKey);
        const bool locked = f.appLockStore->lockEnabled();
        if (locked) // the count stands too, so the next wrong PIN wipes again
            QVERIFY(LockoutPolicy::shouldWipe(f.appLockStore->failedAttemptCount() + 1, f.appLockStore->wipeAfterAttempts()));
        const bool resumed = tracked.recoverIfInterrupted().wasInterrupted;
        QVERIFY2(!left || locked || resumed, qPrintable(QStringLiteral("open after %1 changes").arg(stops)));
        QVERIFY(!recorded || !left || resumed);
        if (resumed) {
            QVERIFY(!f.pairingStore->load().has_value() && store.blobs.isEmpty() && !QFileInfo::exists(folderKey));
            QVERIFY(!f.appLockStore->lockEnabled());
        }
    }
    QVERIFY(stops > 10); // it did stop in between
}

// Something can't be deleted, and only the secret store knows of the wipe.
void TrackedWipeTest::theLockStaysWhileAnythingIsLeft()
{
    WipeFixture f;
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/true));
    auto& store = static_cast<UnremovableSecureStore&>(*f.secureStore);
    store.refusedPrefix = QStringLiteral("pairing.");
    setGoPgpSecretStore(&store);
    const auto uninstall = qScopeGuard([] { setGoPgpSecretStore(nullptr); });
    QVERIFY(f.appLockStore->setPin(QStringLiteral("123456")));
    WipeTripwire tripwire(QStringLiteral("/proc/no-marker-here/wipe-pending"));
    TrackedWipe tracked(tripwire, *f.wipe);

    const TrackedWipe::Outcome outcome = tracked.wipeEverything();
    QVERIFY(!outcome.result.pairingCleared && outcome.result.mailKeysCleared);
    QVERIFY(!outcome.result.lockCleared);
    QVERIFY(f.appLockStore->lockEnabled());

    setGoPgpSecretStore(&store);
    QVERIFY(f.settingsStore->setDeviceErased(false)); // it could not be written either
    store.removable = true;
    const TrackedWipe::RecoveryOutcome recovery = tracked.recoverIfInterrupted();
    QVERIFY(recovery.wasInterrupted && recovery.nowErased);
    QVERIFY(!f.pairingStore->load().has_value());
    QVERIFY(!f.appLockStore->lockEnabled());
}

// No lock, no v6 key, and neither the marker nor the settings can be written. The keys in the
// Flatpak's folder can't be deleted at first, not by the retry after the relaunch either.
void TrackedWipeTest::anEraseWithoutKeysInTheSecretStoreIsRemembered()
{
    QTemporaryDir home;
    WipeFixture f;
    f.appKeyFolder = makeAppKeyFolder(home.path());
    const QString key = f.appKeyFolder + QStringLiteral("/A.key");
    QFile file(key);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.write("x") == 1);
    file.close();
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/true));
    auto& store = static_cast<UnremovableSecureStore&>(*f.secureStore);
    store.removable = true;
    setGoPgpSecretStore(&store);
    const auto uninstall = qScopeGuard([] { setGoPgpSecretStore(nullptr); });
    const auto writable = [&](bool on) {
        const auto write = on ? QFileDevice::Permissions(QFileDevice::WriteOwner) : QFileDevice::Permissions();
        for (const QString& folder : { f.settingsDir.path(), f.appKeyFolder })
            QFile::setPermissions(folder, QFileDevice::ReadOwner | QFileDevice::ExeOwner | write);
    };
    const auto undo = qScopeGuard([&] { writable(true); });
    writable(false);
    if (QFileInfo(f.appKeyFolder).isWritable())
        QSKIP("root can delete from a read-only directory");
    WipeTripwire tripwire(QStringLiteral("/proc/no-marker-here/wipe-pending"));
    TrackedWipe tracked(tripwire, *f.wipe);

    const TrackedWipe::Outcome outcome = tracked.wipeEverything();
    QVERIFY(!outcome.tripwireArmed && outcome.result.recorded);
    QVERIFY(!outcome.erased());
    setGoPgpSecretStore(&store); // the relaunch
    QVERIFY(!tracked.recoverIfInterrupted(/*owed=*/true).nowErased);
    setGoPgpSecretStore(&store); // started by hand later
    TrackedWipe::RecoveryOutcome recovery = tracked.recoverIfInterrupted();
    QVERIFY(recovery.wasInterrupted && !recovery.nowErased);
    QVERIFY(!storeTestMailKey());
    QVERIFY(QFileInfo::exists(key));

    writable(true);
    setGoPgpSecretStore(&store);
    recovery = tracked.recoverIfInterrupted();
    QVERIFY(recovery.wasInterrupted && recovery.nowErased);
    QVERIFY(!QFileInfo::exists(key));
    QVERIFY(!tracked.recoverIfInterrupted().wasInterrupted);
}

void TrackedWipeTest::nothingNewIsTakenWhileARecordStays_data()
{
    QTest::addColumn<bool>("marker"); // the marker's folder is read-only, or the settings' one
    QTest::newRow("the marker") << true;
    QTest::newRow("the settings") << false;
}

// Everything is erased, but the note that it is owed can't be removed. The next start
// erases again, so what is set up until then would be lost.
void TrackedWipeTest::nothingNewIsTakenWhileARecordStays()
{
    QFETCH(bool, marker);
    QTemporaryDir markerDir;
    WipeFixture f;
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/true));
    auto& store = static_cast<UnremovableSecureStore&>(*f.secureStore);
    store.removable = true;
    setGoPgpSecretStore(&store);
    const auto uninstall = qScopeGuard([] { setGoPgpSecretStore(nullptr); });
    WipeTripwire tripwire(markerDir.filePath(QStringLiteral("wipe-pending")));
    TrackedWipe tracked(tripwire, *f.wipe);
    QVERIFY(marker ? tripwire.arm() : f.settingsStore->setDeviceErased(true));

    const QString folder = marker ? markerDir.path() : f.settingsDir.path();
    const auto writable = [&](bool on) {
        const auto write = on ? QFileDevice::Permissions(QFileDevice::WriteOwner) : QFileDevice::Permissions();
        QFile::setPermissions(folder, QFileDevice::ReadOwner | QFileDevice::ExeOwner | write);
    };
    const auto undo = qScopeGuard([&] { writable(true); });
    writable(false);
    if (QFileInfo(folder).isWritable())
        QSKIP("root can delete from a read-only directory");

    TrackedWipe::RecoveryOutcome recovery = tracked.recoverIfInterrupted();
    QVERIFY(recovery.result.complete());
    QVERIFY(!recovery.nowErased);
    QCOMPARE(recovery.recordLeft, marker ? tripwire.path() : f.settingsStore->filePath());
    QVERIFY(!storeTestMailKey());

    writable(true);
    setGoPgpSecretStore(&store); // the next start
    recovery = tracked.recoverIfInterrupted();
    QVERIFY(recovery.wasInterrupted && recovery.nowErased && recovery.recordLeft.isEmpty());
    QVERIFY(storeTestMailKey());
    QVERIFY(!tracked.recoverIfInterrupted().wasInterrupted);
}

// A wipe runs event loops, so anything can arrive between two of its steps and be stored in a
// place that was cleared already. Every store is tried at every step, and after the last one.
void TrackedWipeTest::noStoreTakesAnythingFromTheWipeToTheNextStart()
{
    WipeFixture f;
    const QString dbPath = f.dataDir.filePath(QStringLiteral("kypost.db"));
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/true, dbPath));
    auto& store = static_cast<UnremovableSecureStore&>(*f.secureStore);
    store.removable = true;
    setGoPgpSecretStore(&store);
    const auto uninstall = qScopeGuard([] { setGoPgpSecretStore(nullptr); });
    const QString photoFolder = ContactPhotoCache::directoryFor(f.dataDir.path(), true);
    const ContactPhotoCache photos(photoFolder);
    // Before the wipe all of them take something, or the rest of this proves nothing.
    const QStringList all = storesThatTake(f, photos);
    QCOMPARE(all.size(), 33);
    QVERIFY(f.appLockStore->setPin(QStringLiteral("123456")));
    QVERIFY(QFile::remove(f.dataDir.filePath(QStringLiteral("another.db"))));
    QVERIFY(store.remove(QStringLiteral("late"))); // no entry of the app's

    int steps = 0;
    QStringList took;
    const auto tryAll = [&] {
        ++steps;
        took += storesThatTake(f, photos);
    };
    store.onWait = tryAll;
    store.onStep = tryAll;
    WipeTripwire tripwire(f.dataDir.filePath(QStringLiteral("wipe-pending")));
    TrackedWipe tracked(tripwire, *f.wipe);
    const TrackedWipe::Outcome outcome = tracked.wipeEverything();
    store.onStep = nullptr;
    QVERIFY(steps > 20); // the pairing, the keys and the lock are cleared one entry at a time
    QCOMPARE(took, QStringList());
    QVERIFY(outcome.erased());
    // The wipe is through, the app has not started again yet.
    QCOMPARE(storesThatTake(f, photos), QStringList());

    QVERIFY2(store.entries().isEmpty(), qPrintable(store.entries().join(u' ')));
    QVERIFY(f.settingsStore->deviceErased() && f.settingsStore->eraseFinished());
    QVERIFY(f.settingsStore->deliveryMode().isEmpty());
    QCOMPARE(QDir(photoFolder).entryList(QDir::Files), QStringList());
    QCOMPARE(QDir(f.dataDir.path()).entryList({ QStringLiteral("*.db*") }, QDir::Files), QStringList());

    // While a wipe that was owed can't be finished, the session after it stores nothing either.
    setGoPgpSecretStore(&store); // the next start
    QVERIFY(f.database.open(dbPath));
    store.removable = false;
    store.refusedPrefix = QStringLiteral("deviceId");
    QVERIFY(tripwire.arm());
    TrackedWipe::RecoveryOutcome recovery = tracked.recoverIfInterrupted();
    QVERIFY(recovery.wasInterrupted && !recovery.nowErased);
    QCOMPARE(*recovery.result.databaseReopenedAs, ProfileDatabaseMode::FailedToOpen);
    QCOMPARE(storesThatTake(f, photos), QStringList());

    // The one that finishes it goes on as a normal session.
    store.removable = true;
    setGoPgpSecretStore(&store);
    QVERIFY(f.database.open(dbPath));
    recovery = tracked.recoverIfInterrupted();
    QVERIFY(recovery.nowErased);
    QCOMPARE(storesThatTake(f, ContactPhotoCache(photoFolder)), all);
}

// Everything a full wipe may leave in the settings file. A new setting that isn't here has to go.
void TrackedWipeTest::onlyPreferencesStayInTheSettingsFile()
{
    WipeFixture f;
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/false));
    storesThatTake(f, ContactPhotoCache(QString())); // sets every setting
    QVERIFY(f.settingsStore->recordAddedPgpKeys(QStringLiteral("sub-late"), QStringLiteral("srv"),
                                                { { QStringLiteral("AA"), { QStringLiteral("BB") } } }));
    QVERIFY(f.settingsStore->requestPgpKeyRemoval(QStringLiteral("sub-late"), QStringLiteral("srv")));
    QVERIFY(f.settingsStore->recordAddedPgpKeys(QStringLiteral("sub-late"), QStringLiteral("srv"),
                                                { { QStringLiteral("CC"), { QStringLiteral("DD") } } }));
    WipeTripwire tripwire(f.dataDir.filePath(QStringLiteral("wipe-pending")));
    QVERIFY(TrackedWipe(tripwire, *f.wipe).wipeEverything().erased());

    const QString path = f.settingsStore->filePath();
    f.settingsStore.reset(); // writes what it still holds
    QStringList left = QSettings(path, QSettings::IniFormat).allKeys();
    left.sort();
    QCOMPARE(left, (QStringList{ QStringLiteral("appearance/themeId"), QStringLiteral("general/minimizeToTrayOnClose"),
                                QStringLiteral("general/trayIconEnabled"), QStringLiteral("interface/preferredMode"),
                                QStringLiteral("security/deviceErased"), QStringLiteral("security/eraseFinished"),
                                QStringLiteral("security/hostileLocationProtection") }));
}

// Under Hostile Location Protection the database is in memory, and nothing is opened in its place.
void TrackedWipeTest::aRecoveredSessionInMemoryCanWriteAgain()
{
    WipeFixture f;
    QVERIFY(f.build(/*secureStoreRefusesRemovals=*/false));
    WipeTripwire tripwire(f.dataDir.filePath(QStringLiteral("wipe-pending")));
    QVERIFY(tripwire.arm());
    const TrackedWipe::RecoveryOutcome recovery = TrackedWipe(tripwire, *f.wipe).recoverIfInterrupted();
    QVERIFY(recovery.nowErased && !recovery.result.databaseReopenedAs);
    QVERIFY(!f.emailsRemain());
    QVERIFY(QSqlQuery(f.database.handle()).exec(QStringLiteral(
        "INSERT INTO emails (message_id, folder, at_utc) VALUES ('new', 'INBOX', '2026-01-01')")));
}

QTEST_GUILESS_MAIN(TrackedWipeTest)
#include "TrackedWipeTest.moc"
