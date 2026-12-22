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
#include "stores/SecureStoreFile.h"
#include "stores/SettingsStore.h"

#include <QDir>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <memory>

namespace {
struct Device
{
    QTemporaryDir dir;
    FakeRelayServer relay{httpResponse(404, "Not Found", "{}")};
    SecureStoreFile secureStore{dir.path()};
    PairingStore pairingStore{secureStore};
    SettingsStore settings{dir.filePath(QStringLiteral("settings.ini"))};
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
        const bool cleared = pairingStore.clear();
        controller.pairingMayHaveChanged();
        controller.unpaired(removeKey);
        return cleared;
    }
};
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
    void pairingAgainEndsTheRetry();
    void aKeyTheUserChangedStaysAndSaysSo();
    void aKeyInUseIsNotRemoved();
    void anImportFinishedForAReplacedAccountIsNotRecorded();

private:
    void enroll(Device& device, bool complete = true);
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

void PgpEnrollmentControllerTest::enroll(Device& device, bool complete)
{
    device.relay.setResponseForPath("/api/pgp/bootstrap", httpResponse(200, "OK",
        "{\"hasIdentity\":true,\"protection\":\"client\",\"fingerprint\":\"" + m_fingerprint.toUtf8() + "\"}"));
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
    const auto sealed = goPgpCall(7, m_donor->exportSecretKeys({m_fingerprint}), deviceKey,
                                  deviceEnvelopeV3Aad(QStringLiteral("dev-1"), m_fingerprint, 6));
    QCOMPARE(sealed.status, 0); // one framing byte, then enc and ct
    const QJsonObject envelope{{QStringLiteral("v"), 6},
        {QStringLiteral("alg"), QStringLiteral("HPKE-Base-XWing-SHA256-A256GCM")},
        {QStringLiteral("enc"), QString::fromLatin1(sealed.data.bytes().mid(1, 1120).toBase64())},
        {QStringLiteral("ct"), QString::fromLatin1(sealed.data.bytes().mid(1121).toBase64())}};
    device.relay.setResponse(httpResponse(200, "OK", QJsonDocument(QJsonObject{{QStringLiteral("version"), 6},
        {QStringLiteral("fingerprint"), m_fingerprint},
        {QStringLiteral("envelope"), QString::fromUtf8(QJsonDocument(envelope).toJson(QJsonDocument::Compact))}})
        .toJson(QJsonDocument::Compact)));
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
    QTRY_VERIFY(device.settings.pgpKeysAwaitingRemoval().isEmpty());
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
    QTRY_VERIFY(device.settings.pgpKeysAwaitingRemoval().isEmpty());
}

void PgpEnrollmentControllerTest::pairingAgainEndsTheRetry()
{
    Device device;
    QVERIFY(device.settings.recordAddedPgpKeys(QStringLiteral("sub-1"), device.server(), {{m_fingerprint, {QStringLiteral("not-a-keygrip")}}}));
    device.controller.unpaired(/*removeKey=*/true);
    QTRY_VERIFY(device.controller.canRetryKeyRemoval());
    QVERIFY(device.pair(QStringLiteral("sub-1")));
    QVERIFY(!device.controller.canRetryKeyRemoval());
    QVERIFY(device.controller.keyRemovalStatus().isEmpty());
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
    device.settings.setPgpKeysAwaitRemoval(true); // as if the app stopped halfway through an unpair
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

QTEST_GUILESS_MAIN(PgpEnrollmentControllerTest)
#include "PgpEnrollmentControllerTest.moc"
