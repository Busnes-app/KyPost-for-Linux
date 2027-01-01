// Which mail key unpair may remove, through the controller QML talks to: a
// real enrollment against a fake relay, then unpair, against a throwaway
// GnuPG home. The keyring rules themselves are OpenPgpKeyringTest's.
#include "pgp/PgpEnrollmentController.h"

#include "../../core/net/FakeRelayServer.h"
#include "../../core/pgp/GnupgFixture.h"
#include "domain/PairingStore.h"
#include "net/NetworkExecutor.h"
#include "pgp/GoPgpBackend.h"
#include "pgp/OpenPgpKeyImporter.h"
#include "stores/SecureStore.h"
#include "stores/SecureStoreFile.h"
#include "stores/SettingsStore.h"

#include <QDir>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <atomic>
#include <memory>
#include <unistd.h>

namespace {
// The app's own keys: in memory, never the machine's Secret Service.
class KeyStore : public SecureStore
{
public:
    bool write(const QString& key, const QString& value) override { m_text[key] = value; return true; }
    std::optional<QString> get(const QString& key) const override
    {
        return m_text.contains(key) ? std::optional<QString>(m_text[key]) : std::nullopt;
    }
    bool remove(const QString& key) override
    {
        if (!removable)
            return false;
        m_text.remove(key);
        blobs.remove(key);
        return true;
    }
    bool contains(const QString& key) const override { return m_text.contains(key); }
    bool writeBytes(const QString& key, const QByteArray& value) override
    {
        blobs[key] = QByteArray(value.constData(), value.size());
        return true;
    }
    BytesResult readBytes(const QString& key) const override
    {
        if (!blobs.contains(key))
            return {ReadStatus::Absent, {}};
        return {ReadStatus::Found, SecureBytes(QByteArray(blobs[key].constData(), blobs[key].size()))};
    }
    bool removable = true;
    QMap<QString, QByteArray> blobs;

private:
    QMap<QString, QString> m_text;
};

// The pairing's store, which a test can lock: reads then fail.
struct LockableStore : SecureStoreFile
{
    using SecureStoreFile::SecureStoreFile;
    ReadResult read(const QString& key) const override { return locked ? ReadResult{} : SecureStoreFile::read(key); }
    bool locked = false;
};

struct Device
{
    KeyStore keyStore;
    Device() { setGoPgpSecretStore(&keyStore); }
    ~Device() { setGoPgpSecretStore(nullptr); }
    QTemporaryDir dir;
    FakeRelayServer relay{httpResponse(404, "Not Found", "{}")};
    LockableStore secureStore{dir.path()};
    PairingStore pairingStore{secureStore};
    // In a folder of its own, which a test can make unwritable.
    SettingsStore settings{dir.filePath(QStringLiteral("config/settings.ini"))};
    NetworkExecutor executor{3000};
    PgpEnrollmentController controller{pairingStore, settings, executor};

    QString server() const { return QStringLiteral("http://127.0.0.1:%1").arg(relay.port()); }

    bool pair(const QString& subscriber)
    {
        DevicePairing pairing;
        pairing.subscriberId = subscriber;
        pairing.serverBaseUrl = server();
        pairing.deviceId = QStringLiteral("dev-1");
        pairing.deviceSecret = QStringLiteral("secret-1");
        const bool saved = pairingStore.save(pairing);
        controller.pairingMayHaveChanged();
        return saved;
    }

    bool unpair(bool removeKey)
    {
        controller.canRemoveAccountKey(); // the dialog asks before it opens
        if (!controller.unpairing(removeKey))
            return false;
        const bool cleared = pairingStore.clear();
        controller.pairingMayHaveChanged();
        controller.unpaired(removeKey);
        return cleared;
    }

    bool replace(const QString& subscriber) // ticked
    {
        const bool offered = controller.canRemoveAccountKey();
        return controller.replacing(/*removeKey=*/true) && pair(subscriber) && offered;
    }
};

// What the next launch finds: what is on the disk now. QSettings shares one
// copy in memory per file name, so the same path would prove nothing.
struct NextLaunch
{
    explicit NextLaunch(Device& device)
        : settings(copyOf(device)), controller(device.pairingStore, settings, device.executor) {}
    QTemporaryDir dir;
    SettingsStore settings;
    PgpEnrollmentController controller;

private:
    QString copyOf(const Device& device) const
    {
        const QString copy = dir.filePath(QStringLiteral("settings.ini"));
        QFile::copy(device.settings.filePath(), copy);
        return copy;
    }
};

constexpr auto kReadOnly = QFileDevice::ReadOwner | QFileDevice::ExeOwner;
constexpr auto kWritable = kReadOnly | QFileDevice::WriteOwner;
}

class PgpEnrollmentControllerTest : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();
    void enrollmentRecordsTheKeyAndUnpairRemovesIt();
    void aKeyThatWasThereBeforeIsNeverOffered();
    void onlyTheAccountThatAddedTheKeyIsOffered();
    void keepingTheKeyMakesItTheUsersOwn();
    void aFailedRemovalIsShownAndCanBeRetriedAfterARestart();
    void aRemovalThatFailsWhileReplacingCanBeRetriedAfterARestart();
    void theRequestIsOnDiskBeforeAnythingIsRemoved();
    void aRequestThatCannotBeSavedRemovesNothing();
    void theRequestIsOnDiskBeforeThePairingGoes();
    void aCertificateThatWasThereStaysWithoutItsPrivateKey();
    void keysThatCannotBeRecordedAreTakenOutAgain();
    void aKeyTheNextAccountEnrolledIsNoLongerRemoved();
    void pairingAgainEndsTheRetry();
    void aKeyTheUserChangedStaysAndSaysSo();
    void theComputersAgentKeepsTheKeyAndSaysSo();
    void aKeyInUseIsNotRemoved();
    void anImportFinishedForAReplacedAccountIsNotRecorded();
    void anImportFinishedWhileUnpairingIsRemovedToo();
    void aLateKeyThatCannotBeSavedGoesAtOnce();
    void theKeysAreRecordedBeforeTheServerIsTold();
    void aKeyThatCannotBeRecordedAgainKeepsItsRequest();
    void aStoredKeyStaysWithItsAccountUntilItIsRemoved();
    void aStoredKeyThatCannotBeRemovedCanBeRetried();
    void replacingAnAccountRemovesItsKeyOnlyWhenTickedAndPaired();
    void aReplacementWhoseRequestCannotBeSavedDoesNotGoOn();
    void aPairingThatCannotBeReadKeepsItsKey();
    void anOlderRemovalLeavesANewerRequest();

private:
    void enroll(Device& device, bool complete = true);
    void deliver(Device& device, const QByteArray& secretKey, const QString& fingerprint);
    void enrollStored(Device& device); // a v6 key: GnuPG never sees it
    QStringList inGnupg() const { return GnupgFixture::fingerprintsIn(m_home->path()); }

    std::unique_ptr<GnupgFixture> m_donor;
    std::unique_ptr<QTemporaryDir> m_home;
    QString m_fingerprint;
};

void PgpEnrollmentControllerTest::init()
{
    m_donor = std::make_unique<GnupgFixture>();
    QVERIFY(m_donor->build());
    m_fingerprint = m_donor->fingerprintOf(QStringLiteral("test@example.com"));
    m_home = std::make_unique<QTemporaryDir>();
    // The controller uses the user's own keyring; here that is a throwaway.
    qputenv("GNUPGHOME", GnupgFixture::emptyHome(*m_home).toUtf8());
}

void PgpEnrollmentControllerTest::cleanup()
{
    GnupgFixture::killAgent(m_home->path());
    GnupgFixture::killAgent(m_donor->path());
    qunsetenv("GNUPGHOME");
}

void PgpEnrollmentControllerTest::deliver(Device& device, const QByteArray& secretKey, const QString& fingerprint)
{
    device.relay.setResponseForPath("/api/pgp/bootstrap", httpResponse(200, "OK",
        "{\"hasIdentity\":true,\"protection\":\"client\",\"fingerprint\":\"" + fingerprint.toUtf8() + "\"}"));
    device.relay.setResponse(httpResponse(404, "Not Found", "{}")); // no envelope yet, also not an earlier one
    device.relay.setResponseForPath("/enrollment-key", httpResponse(200, "OK", "{}"));
    device.relay.setResponseForPath("/enrollment-state", httpResponse(200, "OK", "{}"));
    device.controller.start();
    QTRY_COMPARE(device.controller.state(), int(PgpEnrollmentController::Waiting));

    QByteArray deviceKey;
    for (const QByteArray& request : device.relay.receivedRequests()) {
        const auto body = QJsonDocument::fromJson(request.mid(request.indexOf("\r\n\r\n") + 4)).object();
        if (request.startsWith("PUT") || request.startsWith("POST"))
            deviceKey = QByteArray::fromBase64(body.value(QStringLiteral("publicKey")).toString().toUtf8());
    }
    QCOMPARE(deviceKey.size(), 1216);
    const auto sealed = goPgpCall(7, secretKey, deviceKey,
                                  deviceEnvelopeV3Aad(QStringLiteral("dev-1"), fingerprint, 6));
    QCOMPARE(sealed.status, 0); // one framing byte, then enc and ct
    const QJsonObject envelope{{QStringLiteral("v"), 6},
        {QStringLiteral("alg"), QStringLiteral("HPKE-Base-XWing-SHA256-A256GCM")},
        {QStringLiteral("enc"), QString::fromLatin1(sealed.data.bytes().mid(1, 1120).toBase64())},
        {QStringLiteral("ct"), QString::fromLatin1(sealed.data.bytes().mid(1121).toBase64())}};
    device.relay.setResponse(httpResponse(200, "OK", QJsonDocument(QJsonObject{{QStringLiteral("version"), 6},
        {QStringLiteral("fingerprint"), fingerprint},
        {QStringLiteral("envelope"), QString::fromUtf8(QJsonDocument(envelope).toJson(QJsonDocument::Compact))}})
        .toJson(QJsonDocument::Compact)));
}

void PgpEnrollmentControllerTest::enrollStored(Device& device)
{
    QFile file(QStringLiteral(KYPOST_GO_TESTDATA "/openpgp-v6/v6-pqc.sec.asc")); // public test key
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray key = file.readAll();
    deliver(device, key, goKeyInfo(key).value(QStringLiteral("fingerprint")).toString());
    QTRY_VERIFY2_WITH_TIMEOUT(device.controller.state() == int(PgpEnrollmentController::Enrolled),
                              qPrintable(device.controller.status()), 20000);
    QVERIFY(inGnupg().isEmpty());
}

void PgpEnrollmentControllerTest::enroll(Device& device, bool complete)
{
    deliver(device, m_donor->exportSecretKeys({m_fingerprint}), m_fingerprint);
    if (!complete)
        return;
    QTRY_VERIFY2_WITH_TIMEOUT(device.controller.state() == int(PgpEnrollmentController::Enrolled),
                              qPrintable(device.controller.status()), 20000);
    QCOMPARE(inGnupg(), QStringList{m_fingerprint});
}

void PgpEnrollmentControllerTest::enrollmentRecordsTheKeyAndUnpairRemovesIt()
{
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    QVERIFY(!device.controller.canRemoveAccountKey());
    enroll(device);
    QVERIFY(device.controller.canRemoveAccountKey());

    QVERIFY(device.unpair(/*removeKey=*/true));
    QVERIFY(!device.controller.canRetryKeyRemoval()); // running
    QTRY_VERIFY(inGnupg().isEmpty());
    QTRY_VERIFY(device.settings.pgpKeyRemovalRequests().isEmpty());
    QVERIFY(!device.controller.canRetryKeyRemoval());
}

void PgpEnrollmentControllerTest::aKeyThatWasThereBeforeIsNeverOffered()
{
    QCOMPARE(importPrivateKey(SecureBytes(m_donor->exportSecretKeys({m_fingerprint})), m_fingerprint, m_home->path()).status,
             PgpImportStatus::Imported);
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enroll(device);
    QVERIFY(!device.controller.canRemoveAccountKey());
}

void PgpEnrollmentControllerTest::onlyTheAccountThatAddedTheKeyIsOffered()
{
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    QVERIFY(device.settings.recordAddedPgpKeys(QStringLiteral("sub-1"), device.server(), {{m_fingerprint, {}}}));
    QVERIFY(device.controller.canRemoveAccountKey());
    QVERIFY(device.pair(QStringLiteral("sub-2")));
    QVERIFY(!device.controller.canRemoveAccountKey());
}

void PgpEnrollmentControllerTest::keepingTheKeyMakesItTheUsersOwn()
{
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enroll(device);
    QVERIFY(device.unpair(/*removeKey=*/false));
    QVERIFY(device.controller.keyRemovalStatus().isEmpty());

    QVERIFY(device.pair(QStringLiteral("sub-1")));
    QVERIFY(!device.controller.canRemoveAccountKey());
    QCOMPARE(inGnupg(), QStringList{m_fingerprint});
}

void PgpEnrollmentControllerTest::aFailedRemovalIsShownAndCanBeRetriedAfterARestart()
{
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enroll(device);
    const QString keys = m_home->filePath(QStringLiteral("private-keys-v1.d"));
    QVERIFY(QFile::setPermissions(keys, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    const auto restore = qScopeGuard([&] {
        QFile::setPermissions(keys, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    });
    QVERIFY(device.unpair(/*removeKey=*/true)); // the unpair itself completes
    QTRY_VERIFY(device.controller.canRetryKeyRemoval());
    QVERIFY(!device.controller.keyRemovalStatus().isEmpty());
    QCOMPARE(inGnupg(), QStringList{m_fingerprint});

    PgpEnrollmentController restarted(device.pairingStore, device.settings, device.executor);
    QVERIFY(restarted.canRetryKeyRemoval());
    QCOMPARE(restarted.keyRemovalStatus(), device.controller.keyRemovalStatus());
    QVERIFY(QFile::setPermissions(keys, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    restarted.retryKeyRemoval();
    QTRY_VERIFY(inGnupg().isEmpty());
    QTRY_VERIFY(device.settings.pgpKeyRemovalRequests().isEmpty());
}

void PgpEnrollmentControllerTest::aRemovalThatFailsWhileReplacingCanBeRetriedAfterARestart()
{
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enroll(device);
    const QString keys = m_home->filePath(QStringLiteral("private-keys-v1.d"));
    const auto restore = qScopeGuard([&] { QFile::setPermissions(keys, kWritable); });
    QVERIFY(QFile::setPermissions(keys, kReadOnly));
    QVERIFY(device.replace(QStringLiteral("sub-2")));
    QTRY_VERIFY(device.controller.canRetryKeyRemoval());
    QVERIFY(!device.controller.keyRemovalStatus().isEmpty());
    QCOMPARE(inGnupg(), QStringList{m_fingerprint});
    // What the new account adds is recorded beside it.
    const AddedPgpKey own{QString(40, QLatin1Char('A')), {QString(40, QLatin1Char('B'))}};
    QVERIFY(device.settings.recordAddedPgpKeys(QStringLiteral("sub-2"), device.server(), {own}));

    NextLaunch next(device);
    QVERIFY(next.controller.canRetryKeyRemoval());
    QCOMPARE(next.controller.keyRemovalStatus(), device.controller.keyRemovalStatus());
    QVERIFY(QFile::setPermissions(keys, kWritable));
    next.controller.retryKeyRemoval();
    QTRY_VERIFY(next.controller.keyRemovalStatus().contains(QStringLiteral("was removed")));
    QVERIFY(inGnupg().isEmpty());
    QVERIFY(!next.controller.canRetryKeyRemoval());
    QCOMPARE(next.settings.addedPgpKeys(QStringLiteral("sub-2"), device.server()).size(), 1);
}

void PgpEnrollmentControllerTest::theRequestIsOnDiskBeforeAnythingIsRemoved()
{
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enroll(device);
    QVERIFY(device.unpair(/*removeKey=*/true));
    NextLaunch afterUnpair(device); // stopped right here
    QVERIFY(afterUnpair.controller.canRetryKeyRemoval());
    QVERIFY(!afterUnpair.controller.keyRemovalStatus().isEmpty());
    QTRY_VERIFY(inGnupg().isEmpty());
    QTRY_VERIFY(device.controller.keyRemovalStatus().contains(QStringLiteral("was removed")));

    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enroll(device);
    QVERIFY(device.replace(QStringLiteral("sub-2")));
    NextLaunch afterReplacing(device);
    QVERIFY(afterReplacing.controller.canRetryKeyRemoval());
    QTRY_VERIFY(inGnupg().isEmpty());
    QTRY_VERIFY(device.controller.keyRemovalStatus().contains(QStringLiteral("was removed")));
    QVERIFY(!NextLaunch(device).controller.canRetryKeyRemoval()); // and it is over on the disk too
}

void PgpEnrollmentControllerTest::aRequestThatCannotBeSavedRemovesNothing()
{
    if (::geteuid() == 0)
        QSKIP("running as root: directory permissions do not apply");
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enroll(device);
    const QString config = device.dir.filePath(QStringLiteral("config"));
    const auto restore = qScopeGuard([&] { QFile::setPermissions(config, kWritable); });
    QVERIFY(QFile::setPermissions(config, kReadOnly));
    QVERIFY(!device.unpair(/*removeKey=*/true)); // the pairing stays
    QVERIFY(device.pairingStore.load().has_value());
    const QString unsaved = device.controller.keyRemovalStatus();
    QVERIFY2(unsaved.contains(QStringLiteral("could not be saved")), qPrintable(unsaved));
    QVERIFY(!device.controller.canRetryKeyRemoval());
    bool idle = false;
    device.executor.run(&device.controller, [](HttpClient&) { return true; }, [&idle](bool) { idle = true; });
    QTRY_VERIFY(idle);
    QCOMPARE(inGnupg(), QStringList{m_fingerprint});

    QVERIFY(QFile::setPermissions(config, kWritable));
    QVERIFY(device.unpair(/*removeKey=*/true));
    QTRY_VERIFY(inGnupg().isEmpty());
    QTRY_VERIFY(device.controller.keyRemovalStatus().contains(QStringLiteral("was removed")));
    QVERIFY(!NextLaunch(device).controller.canRetryKeyRemoval());
}

void PgpEnrollmentControllerTest::theRequestIsOnDiskBeforeThePairingGoes()
{
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enroll(device);
    QVERIFY(device.controller.canRemoveAccountKey());
    QVERIFY(device.controller.unpairing(/*removeKey=*/true));
    // The pairing could not be removed: the key is the account's again, and nothing goes.
    device.controller.pairingMayHaveChanged();
    QVERIFY(!device.controller.canRetryKeyRemoval());
    QVERIFY(device.controller.canRemoveAccountKey());
    QCOMPARE(inGnupg(), QStringList{m_fingerprint});

    QVERIFY(device.controller.unpairing(/*removeKey=*/true));
    QVERIFY(device.pairingStore.clear()); // and the app stops here
    NextLaunch next(device);
    QVERIFY(next.controller.canRetryKeyRemoval());
    next.controller.retryKeyRemoval();
    QTRY_VERIFY(inGnupg().isEmpty());
}

void PgpEnrollmentControllerTest::aCertificateThatWasThereStaysWithoutItsPrivateKey()
{
    QCOMPARE(importPublicKey(m_donor->exportPublicKeys({QStringLiteral("test@example.com")}), m_fingerprint,
                             m_home->path()).status,
             PgpImportStatus::Imported);
    QVERIFY(GnupgFixture::fingerprintsIn(m_home->path(), /*secret=*/true).isEmpty());
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enroll(device);
    QCOMPARE(GnupgFixture::fingerprintsIn(m_home->path(), /*secret=*/true), QStringList{m_fingerprint});
    QVERIFY(device.controller.canRemoveAccountKey());
    QVERIFY(device.unpair(/*removeKey=*/true));
    QTRY_VERIFY(device.controller.keyRemovalStatus().contains(QStringLiteral("was removed")));
    QVERIFY(GnupgFixture::fingerprintsIn(m_home->path(), /*secret=*/true).isEmpty());
    QCOMPARE(inGnupg(), QStringList{m_fingerprint});
}

void PgpEnrollmentControllerTest::keysThatCannotBeRecordedAreTakenOutAgain()
{
    if (::geteuid() == 0)
        QSKIP("running as root: directory permissions do not apply");
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    const QString config = device.dir.filePath(QStringLiteral("config"));
    QVERIFY(QDir().mkpath(config));
    const auto restore = qScopeGuard([&] { QFile::setPermissions(config, kWritable); });
    QVERIFY(QFile::setPermissions(config, kReadOnly));
    enroll(device, /*complete=*/false);
    QTRY_VERIFY2_WITH_TIMEOUT(device.controller.status().contains(QStringLiteral("taken out again")),
                              qPrintable(device.controller.status()), 20000);
    QVERIFY(device.controller.state() != int(PgpEnrollmentController::Enrolled));
    QVERIFY(inGnupg().isEmpty()); // gone before the enrollment said it ended
    QVERIFY(device.settings.addedPgpKeys(QStringLiteral("sub-1"), device.server()).isEmpty());

    // Nothing names the key afterwards: the user's own import of it is never offered.
    QVERIFY(QFile::setPermissions(config, kWritable));
    QCOMPARE(importPrivateKey(SecureBytes(m_donor->exportSecretKeys({m_fingerprint})), m_fingerprint, m_home->path()).status,
             PgpImportStatus::Imported);
    QVERIFY(!device.controller.canRemoveAccountKey());
    QVERIFY(!NextLaunch(device).controller.canRemoveAccountKey());
    // And once the folder is writable, recording works again without a restart.
    QVERIFY(device.settings.recordAddedPgpKeys(QStringLiteral("sub-1"), device.server(), {{m_fingerprint, {}}}));
    QVERIFY(NextLaunch(device).controller.canRemoveAccountKey());
}

void PgpEnrollmentControllerTest::aKeyTheNextAccountEnrolledIsNoLongerRemoved()
{
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enroll(device);
    const QString keys = m_home->filePath(QStringLiteral("private-keys-v1.d"));
    const auto restore = qScopeGuard([&] { QFile::setPermissions(keys, kWritable); });
    QVERIFY(QFile::setPermissions(keys, kReadOnly));
    QVERIFY(device.replace(QStringLiteral("sub-2")));
    QTRY_VERIFY(device.controller.canRetryKeyRemoval());
    QVERIFY(QFile::setPermissions(keys, kWritable));

    enroll(device); // the same key, now this account's
    QVERIFY(!device.controller.canRetryKeyRemoval());
    QVERIFY(device.controller.keyRemovalStatus().isEmpty());
    QVERIFY(!NextLaunch(device).controller.canRetryKeyRemoval());
    QCOMPARE(inGnupg(), QStringList{m_fingerprint});
}

void PgpEnrollmentControllerTest::pairingAgainEndsTheRetry()
{
    Device device;
    QVERIFY(device.settings.recordAddedPgpKeys(QStringLiteral("sub-1"), device.server(), {{m_fingerprint, {QStringLiteral("not-a-keygrip")}}}));
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    QVERIFY(device.unpair(/*removeKey=*/true));
    QTRY_VERIFY(device.controller.canRetryKeyRemoval());
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    QVERIFY(!device.controller.canRetryKeyRemoval());
    QVERIFY(device.controller.keyRemovalStatus().isEmpty());
}

// A Flatpak that uses the computer's agent offers no removal from GnuPG, and one that was
// asked for before removes nothing there.
void PgpEnrollmentControllerTest::theComputersAgentKeepsTheKeyAndSaysSo()
{
    const auto answer = qScopeGuard([] { useAgentAnswer(std::nullopt); });
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enroll(device);
    useAgentAnswer(false);
    QVERIFY(!device.controller.canRemoveAccountKey());
    QVERIFY(device.controller.accountKeyStaysInGnupg());

    useAgentAnswer(true);
    QVERIFY(device.controller.canRemoveAccountKey());
    QVERIFY(!device.controller.accountKeyStaysInGnupg());
    useAgentAnswer(false);
    QVERIFY(device.controller.unpairing(/*removeKey=*/true));
    QVERIFY(device.pairingStore.clear());
    device.controller.pairingMayHaveChanged();
    device.controller.unpaired(/*removeKey=*/true);
    QTRY_VERIFY(device.controller.keyRemovalStatus().contains(QStringLiteral("GnuPG agent")));
    QVERIFY(!device.controller.canRetryKeyRemoval());
    QCOMPARE(inGnupg(), QStringList{m_fingerprint});
}

void PgpEnrollmentControllerTest::aKeyTheUserChangedStaysAndSaysSo()
{
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enroll(device);
    QCOMPARE(QProcess::execute(QStringLiteral("gpg"), {QStringLiteral("--batch"), QStringLiteral("--pinentry-mode"),
        QStringLiteral("loopback"), QStringLiteral("--passphrase"), QString(), QStringLiteral("--quick-add-key"),
        m_fingerprint, QStringLiteral("default"), QStringLiteral("sign"), QStringLiteral("never")}), 0);
    QVERIFY(device.unpair(/*removeKey=*/true));
    QTRY_VERIFY(device.controller.keyRemovalStatus().contains(QStringLiteral("stays")));
    QVERIFY(!device.controller.canRetryKeyRemoval());
    QCOMPARE(inGnupg(), QStringList{m_fingerprint});
}

void PgpEnrollmentControllerTest::aKeyInUseIsNotRemoved()
{
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enroll(device);
    QVERIFY(device.settings.requestPgpKeyRemoval(QStringLiteral("sub-1"), device.server())); // as if the app stopped halfway through an unpair
    device.controller.retryKeyRemoval();
    QVERIFY(device.controller.keyRemovalStatus().isEmpty());
    bool idle = false;
    device.executor.run(&device.controller, [](HttpClient&) { return true; }, [&idle](bool) { idle = true; });
    QTRY_VERIFY(idle);
    QCOMPARE(inGnupg(), QStringList{m_fingerprint});
}

void PgpEnrollmentControllerTest::anImportFinishedForAReplacedAccountIsNotRecorded()
{
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    connect(&device.controller, &PgpEnrollmentController::changed, this, [&device] {
        if (device.controller.state() == PgpEnrollmentController::Importing)
            QMetaObject::invokeMethod(&device.controller, [&device] { device.pair(QStringLiteral("sub-2")); }, Qt::QueuedConnection);
    });
    enroll(device, /*complete=*/false);
    QTRY_COMPARE_WITH_TIMEOUT(device.controller.state(), int(PgpEnrollmentController::Idle), 20000); // cancelled
    bool idle = false;
    device.executor.run(&device.controller, [](HttpClient&) { return true; }, [&idle](bool) { idle = true; });
    QTRY_VERIFY_WITH_TIMEOUT(idle, 20000);
    QCOMPARE(inGnupg(), QStringList{m_fingerprint});
    QVERIFY(device.settings.addedPgpKeys(QStringLiteral("sub-1"), device.server()).isEmpty());
}

void PgpEnrollmentControllerTest::anImportFinishedWhileUnpairingIsRemovedToo()
{
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    // A made-up earlier key of the account: the tick is offered. GnuPG never had it,
    // so its part of the removal fails and waits for Try again.
    QVERIFY(device.settings.recordAddedPgpKeys(QStringLiteral("sub-1"), device.server(),
                                               { { QStringLiteral("0000000000000000000000000000000000000000"), {} } }));
    bool unpaired = false;
    connect(&device.controller, &PgpEnrollmentController::changed, this, [&device, &unpaired] {
        if (device.controller.state() == PgpEnrollmentController::Importing && !std::exchange(unpaired, true))
            QMetaObject::invokeMethod(&device.controller, [&device] { QVERIFY(device.unpair(/*removeKey=*/true)); },
                                      Qt::QueuedConnection);
    });
    enroll(device, /*complete=*/false);
    QTRY_VERIFY_WITH_TIMEOUT(unpaired, 20000);
    QTRY_VERIFY_WITH_TIMEOUT(inGnupg().isEmpty(), 20000);
    QTRY_VERIFY_WITH_TIMEOUT(device.controller.canRetryKeyRemoval(), 20000);
    QVERIFY(device.settings.addedPgpKeys(QStringLiteral("sub-1"), device.server()).isEmpty());
}

void PgpEnrollmentControllerTest::aLateKeyThatCannotBeSavedGoesAtOnce()
{
    if (::geteuid() == 0)
        QSKIP("running as root: directory permissions do not apply");
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    // As above: a made-up earlier key, whose removal waits for Try again.
    QVERIFY(device.settings.recordAddedPgpKeys(QStringLiteral("sub-1"), device.server(),
                                               { { QStringLiteral("0000000000000000000000000000000000000000"), {} } }));
    const QString config = device.dir.filePath(QStringLiteral("config"));
    const auto restore = qScopeGuard([&] { QFile::setPermissions(config, kWritable); });
    bool unpaired = false;
    connect(&device.controller, &PgpEnrollmentController::changed, this, [&] {
        if (device.controller.state() == PgpEnrollmentController::Importing && !std::exchange(unpaired, true))
            QMetaObject::invokeMethod(&device.controller, [&] {
                QVERIFY(device.unpair(/*removeKey=*/true));
                QVERIFY(QFile::setPermissions(config, kReadOnly)); // the late key's request can't be saved
            }, Qt::QueuedConnection);
    });
    enroll(device, /*complete=*/false);
    QTRY_VERIFY_WITH_TIMEOUT(unpaired, 20000);
    QTRY_VERIFY_WITH_TIMEOUT(inGnupg().isEmpty(), 20000);
    QTRY_VERIFY_WITH_TIMEOUT(device.controller.canRetryKeyRemoval(), 20000);
}

// The app can stop while the server is told: the imported key must already be on the disk.
void PgpEnrollmentControllerTest::theKeysAreRecordedBeforeTheServerIsTold()
{
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    device.relay.holdNextForPath("/enrollment-state");
    enroll(device, /*complete=*/false);
    QTRY_VERIFY_WITH_TIMEOUT(device.relay.hasHeldResponse() && !inGnupg().isEmpty(), 20000);
    QCOMPARE(device.controller.state(), int(PgpEnrollmentController::Importing));
    QVERIFY(NextLaunch(device).controller.canRemoveAccountKey());
    QVERIFY(device.relay.releaseHeldResponse(httpResponse(200, "OK", "{}")));
    QTRY_VERIFY2_WITH_TIMEOUT(device.controller.state() == int(PgpEnrollmentController::Enrolled),
                              qPrintable(device.controller.status()), 20000);
}

// A request for the paired account that can't be turned back into a record stays, and
// nothing of that account is removed.
void PgpEnrollmentControllerTest::aKeyThatCannotBeRecordedAgainKeepsItsRequest()
{
    if (::geteuid() == 0)
        QSKIP("running as root: directory permissions do not apply");
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enroll(device);
    QVERIFY(device.settings.requestPgpKeyRemoval(QStringLiteral("sub-1"), device.server())); // as if the app stopped halfway through an unpair
    const QString config = device.dir.filePath(QStringLiteral("config"));
    const auto restore = qScopeGuard([&] { QFile::setPermissions(config, kWritable); });
    QVERIFY(QFile::setPermissions(config, kReadOnly));
    device.controller.retryKeyRemoval();
    const QString unsaved = device.controller.keyRemovalStatus();
    QVERIFY2(unsaved.contains(QStringLiteral("could not be saved")), qPrintable(unsaved));
    bool idle = false;
    device.executor.run(&device.controller, [](HttpClient&) { return true; }, [&idle](bool) { idle = true; });
    QTRY_VERIFY(idle);
    QCOMPARE(inGnupg(), QStringList{m_fingerprint});
    QVERIFY(!device.settings.pgpKeyRemovalRequests().isEmpty());

    QVERIFY(QFile::setPermissions(config, kWritable));
    device.controller.retryKeyRemoval();
    QVERIFY(device.settings.pgpKeyRemovalRequests().isEmpty());
    QVERIFY(NextLaunch(device).controller.canRemoveAccountKey());
    QCOMPARE(inGnupg(), QStringList{m_fingerprint});
}

void PgpEnrollmentControllerTest::aStoredKeyStaysWithItsAccountUntilItIsRemoved()
{
    Device device;
    const auto one = goPgpAccount(QStringLiteral("sub-1"), device.server());
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enrollStored(device);
    QVERIFY(device.controller.canRemoveAccountKey());

    QVERIFY(device.unpair(/*removeKey=*/false));
    QCOMPARE(device.keyStore.blobs.size(), 1);
    QVERIFY(device.pair(QStringLiteral("sub-2")));
    QVERIFY(!device.controller.canRemoveAccountKey()); // not this account's to offer
    QVERIFY(device.unpair(/*removeKey=*/true));
    QCOMPARE(device.keyStore.blobs.size(), 1);

    QVERIFY(device.pair(QStringLiteral("sub-1")));
    QCOMPARE(goPgpAccountHasPrivateKey(one), std::optional<bool>(true)); // works again
    QVERIFY(device.controller.canRemoveAccountKey());
    QVERIFY(device.unpair(/*removeKey=*/true));
    QTRY_VERIFY(device.settings.pgpKeyRemovalRequests().isEmpty());
    QVERIFY(device.keyStore.blobs.isEmpty());
}

void PgpEnrollmentControllerTest::aStoredKeyThatCannotBeRemovedCanBeRetried()
{
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enrollStored(device);
    device.keyStore.removable = false;
    QVERIFY(device.unpair(/*removeKey=*/true));
    QTRY_VERIFY(device.controller.canRetryKeyRemoval());
    QVERIFY(!device.controller.keyRemovalStatus().isEmpty());

    device.keyStore.removable = true;
    PgpEnrollmentController restarted(device.pairingStore, device.settings, device.executor);
    QVERIFY(restarted.canRetryKeyRemoval());
    restarted.retryKeyRemoval();
    QTRY_VERIFY(device.settings.pgpKeyRemovalRequests().isEmpty());
    QVERIFY(device.keyStore.blobs.isEmpty());
}

void PgpEnrollmentControllerTest::replacingAnAccountRemovesItsKeyOnlyWhenTickedAndPaired()
{
    Device device;
    const auto idle = [&device] {
        bool done = false;
        device.executor.run(&device.controller, [](HttpClient&) { return true; }, [&done](bool) { done = true; });
        return QTest::qWaitFor([&done] { return done; }, 20000);
    };
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enrollStored(device);

    // Not ticked: the key stays, for sub-1 only.
    QVERIFY(device.controller.canRemoveAccountKey());
    device.controller.replacing(/*removeKey=*/false);
    QVERIFY(device.pair(QStringLiteral("sub-2")));
    QVERIFY(idle());
    QCOMPARE(device.keyStore.blobs.size(), 1);

    // Ticked, but the new account was never paired.
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    QVERIFY(device.controller.canRemoveAccountKey());
    device.controller.replacing(/*removeKey=*/true);
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    QVERIFY(idle());
    QCOMPARE(device.keyStore.blobs.size(), 1);
    // That answer dies with the next one.
    QVERIFY(device.unpair(/*removeKey=*/false));
    QVERIFY(device.pair(QStringLiteral("sub-2")));
    QVERIFY(idle());
    QCOMPARE(device.keyStore.blobs.size(), 1);

    QVERIFY(device.pair(QStringLiteral("sub-1")));
    QVERIFY(device.controller.canRemoveAccountKey());
    device.controller.replacing(/*removeKey=*/true);
    QVERIFY(device.pair(QStringLiteral("sub-2")));
    QTRY_VERIFY(device.controller.keyRemovalStatus().contains(QStringLiteral("removed")));
    QVERIFY(device.keyStore.blobs.isEmpty());
    QVERIFY(!device.controller.canRetryKeyRemoval());
}

QTEST_GUILESS_MAIN(PgpEnrollmentControllerTest)
// The request is on the disk before the pairing changes, or the pairing does not change.
void PgpEnrollmentControllerTest::aReplacementWhoseRequestCannotBeSavedDoesNotGoOn()
{
    if (::geteuid() == 0)
        QSKIP("running as root: directory permissions do not apply");
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enroll(device);
    const QString config = device.dir.filePath(QStringLiteral("config"));
    const auto restore = qScopeGuard([&] { QFile::setPermissions(config, kWritable); });
    QVERIFY(QFile::setPermissions(config, kReadOnly));
    QVERIFY(device.controller.canRemoveAccountKey());
    QVERIFY(!device.controller.replacing(/*removeKey=*/true));
    const QString unsaved = device.controller.keyRemovalStatus();
    QVERIFY2(unsaved.contains(QStringLiteral("could not be saved")), qPrintable(unsaved));

    QVERIFY(QFile::setPermissions(config, kWritable));
    QVERIFY(device.replace(QStringLiteral("sub-2")));
    QTRY_VERIFY(inGnupg().isEmpty());
    QTRY_VERIFY(device.controller.keyRemovalStatus().contains(QStringLiteral("was removed")));
}

// A saved request for an account that is still paired, and a secret store that cannot be read:
// the key stays and so does the request.
void PgpEnrollmentControllerTest::aPairingThatCannotBeReadKeepsItsKey()
{
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enroll(device);
    QVERIFY(device.controller.canRemoveAccountKey());
    QVERIFY(device.controller.unpairing(/*removeKey=*/true)); // and the app stops here

    device.secureStore.locked = true;
    PairingStore locked(device.secureStore); // the next start: nothing read yet
    PgpEnrollmentController restarted(locked, device.settings, device.executor);
    QVERIFY(restarted.canRetryKeyRemoval());
    restarted.retryKeyRemoval();
    bool idle = false;
    device.executor.run(&restarted, [](HttpClient&) { return true; }, [&idle](bool) { idle = true; });
    QTRY_VERIFY(idle);
    QCOMPARE(inGnupg(), QStringList{m_fingerprint});
    QVERIFY(!device.settings.pgpKeyRemovalRequests().isEmpty());
    QVERIFY2(restarted.keyRemovalStatus().contains(QStringLiteral("Unlock")), qPrintable(restarted.keyRemovalStatus()));
}

// A removal that ends while the next account is being unpaired takes out only what it had.
void PgpEnrollmentControllerTest::anOlderRemovalLeavesANewerRequest()
{
    Device device;
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    enrollStored(device);
    device.keyStore.removable = false;
    QVERIFY(device.unpair(/*removeKey=*/true));
    QTRY_VERIFY(device.controller.canRetryKeyRemoval()); // sub-1's waits
    device.keyStore.removable = true;
    QVERIFY(device.pair(QStringLiteral("sub-2")));
    const QString newer = QStringLiteral("0123456789ABCDEF0123456789ABCDEF01234567");
    QVERIFY(device.settings.recordAddedPgpKeys(QStringLiteral("sub-2"), device.server(), {{newer, {QStringLiteral("not-a-keygrip")}}}));

    std::atomic_bool release = false;
    const auto go = qScopeGuard([&release] { release = true; });
    device.executor.run(&device.controller, [&release](HttpClient&) {
        while (!release)
            QThread::msleep(5);
        return true;
    }, [](bool) {});
    device.controller.retryKeyRemoval(); // sub-1's, behind the held one
    QVERIFY(device.controller.canRemoveAccountKey());
    QVERIFY(device.controller.unpairing(/*removeKey=*/true)); // sub-2's, saved meanwhile
    bool idle = false;
    device.executor.run(&device.controller, [](HttpClient&) { return true; }, [&idle](bool) { idle = true; });
    release = true;
    QTRY_VERIFY_WITH_TIMEOUT(idle, 20000); // sub-1's run has ended
    QVERIFY(device.keyStore.blobs.isEmpty());

    auto knows = [&device, &newer](const SettingsStore& settings) {
        for (const auto& request : settings.pgpKeyRemovalRequests())
            for (const auto& key : request.keys)
                if (key.fingerprint == newer)
                    return true;
        for (const auto& key : settings.addedPgpKeys(QStringLiteral("sub-2"), device.server()))
            if (key.fingerprint == newer)
                return true;
        return false;
    };
    QVERIFY2(knows(device.settings), "sub-2's key is no longer known");
    QVERIFY(knows(NextLaunch(device).settings));
}

#include "PgpEnrollmentControllerTest.moc"
