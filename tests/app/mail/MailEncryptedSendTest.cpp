#include "MailPgpHarness.h"

#include "pgp/AppKeyFolder.h"
#include "pgp/OpenPgpDecryptor.h"
#include "pgp/OpenPgpEncryptor.h"
#include "pgp/OpenPgpKeyImporter.h"

#include "../../core/pgp/GnupgFixture.h"

#include "../../core/pgp/AppKeyFolderPath.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

namespace {

const char* const kSecret = "the-body-that-must-not-travel-in-clear";

QByteArray bootstrapResponse(const QString& address)
{
    const QJsonObject body{
        { QStringLiteral("hasIdentity"), true },
        { QStringLiteral("fingerprint"), ownKeyFingerprint(address) },
        { QStringLiteral("protection"), QStringLiteral("client") },
        { QStringLiteral("suggestedUserIDs"), QJsonArray{ address } },
    };
    return httpResponse(200, "OK", QJsonDocument(body).toJson(QJsonDocument::Compact));
}

QByteArray resolveResponse(const QString& address, const QByteArray& armoredKey,
                            const QString& fingerprint, bool usable = true)
{
    const QJsonObject entry{
        { QStringLiteral("address"), address },
        { QStringLiteral("publicKey"), QString::fromUtf8(armoredKey) },
        { QStringLiteral("fingerprint"), fingerprint },
        { QStringLiteral("tier"), QStringLiteral("verified") },
        { QStringLiteral("usable"), usable },
    };
    const QJsonObject body{ { QStringLiteral("results"), QJsonArray{ entry } } };
    return httpResponse(200, "OK", QJsonDocument(body).toJson(QJsonDocument::Compact));
}

QJsonObject sendRequestBodyOf(const QList<QByteArray>& requests)
{
    for (const QByteArray& request : requests) {
        if (!request.startsWith("POST /api/mail/send-pgp"))
            continue;
        const int headerEnd = request.indexOf("\r\n\r\n");
        if (headerEnd < 0)
            return {};
        return QJsonDocument::fromJson(request.mid(headerEnd + 4)).object();
    }
    return {};
}

} // namespace

class MailEncryptedSendTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    void theRelayOnlyEverSeesCiphertext();
    void theRecipientCanOpenWhatTheRelayRelayed();
    void aRecipientWithNoUsableKeyStopsTheSendAndIsNamed();
    void anOpenKeyFolderStopsTheSendAndSaysWhy();
    void aKeyTheRelaySaysIsUnusableIsNotUsedEvenThoughItLooksFine();
    void unsafeDiscoveryTierNeverSends_data();
    void unsafeDiscoveryTierNeverSends();
    void anAttachmentTravelsInsideTheCiphertext();
    void aSendForAReplacedAccountIsNotReportedAsSent();
    void aScheduledSendStaysEncryptedEndToEnd();
    void aRelayThatCannotScheduleGetsNoCiphertext();
    void aFailedBccDeliveryIsNotReportedAsAPlainSuccess_data();
    void aFailedBccDeliveryIsNotReportedAsAPlainSuccess();
    void theEnrolledKeyGenerationIsAsserted();
    void anEncryptedReplyIsThreaded();
    void aKeyGnupgRefusesSendsNothing_data();
    void aKeyGnupgRefusesSendsNothing();
    void anEncryptedReplyTheRelayCannotThreadAsksFirst();

private:
    GnupgFixture m_sender;
    GnupgFixture m_recipient;
    QString m_recipientFingerprint;
    QByteArray m_recipientKey;
};

void MailEncryptedSendTest::initTestCase()
{
    if (!OpenPgpDecryptor::engineAvailable())
        QSKIP("no usable gpg on this system -- client-encrypted sending is NOT covered");
    if (!m_sender.build(QStringLiteral("Sender <me@example.com>"))
        || !m_recipient.build(QStringLiteral("Recipient <you@example.com>"))) {
        QSKIP("could not build throwaway GnuPG keyrings -- client-encrypted sending is NOT covered");
    }

    // The controller signs with the USER's keyring, which is what GNUPGHOME
    // redirects. Production takes no home-directory argument on that path and
    // should not: it must not be pointable somewhere else.
    qputenv("GNUPGHOME", m_sender.path().toUtf8());

    m_recipientKey = m_recipient.exportPublicKey(QStringLiteral("you@example.com"));
    m_recipientFingerprint = m_recipient.fingerprintOf(QStringLiteral("you@example.com"));
    QVERIFY(!m_recipientKey.isEmpty());
    QVERIFY(!m_recipientFingerprint.isEmpty());
}

void MailEncryptedSendTest::cleanupTestCase()
{
    GnupgFixture::killAgent(m_sender.path());
    GnupgFixture::killAgent(m_recipient.path());
}

// The whole point of the path. Everything the relay receives about this
// message -- body and subject alike -- must be ciphertext.
void MailEncryptedSendTest::theRelayOnlyEverSeesCiphertext()
{
    FakeRelayServer fake(httpResponse(200, "OK", R"({"ok":true,"sentSaved":true})"));
    fake.setResponseForPath("/api/pgp/bootstrap", bootstrapResponse(QStringLiteral("me@example.com")));
    fake.setResponseForPath("/api/pgp/recipients/resolve",
                             resolveResponse(QStringLiteral("you@example.com"), m_recipientKey,
                                              m_recipientFingerprint));

    DecryptHarness harness;
    QVERIFY(harness.build(fake));

    QSignalSpy completed(harness.controller.get(), &MailController::sendCompleted);
    harness.controller->sendClientEncrypted(QStringLiteral("you@example.com"), QString(), QString(),
                                             QStringLiteral("Redundancies confirmed"),
                                             QString::fromUtf8(kSecret), {});
    QTRY_VERIFY_WITH_TIMEOUT(completed.count() == 1, 30000);
    QVERIFY2(completed.at(0).at(1).toBool(), qPrintable(harness.controller->lastError()));

    const QJsonObject body = sendRequestBodyOf(fake.receivedRequests());
    QVERIFY2(!body.isEmpty(), "no send request reached the relay");

    const QByteArray raw = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QVERIFY2(!raw.contains(kSecret), "the body reached the relay in clear");
    QVERIFY2(!raw.contains("Redundancies"), "the real subject reached the relay in clear");
    QCOMPARE(body.value(QStringLiteral("subject")).toString(),
             QStringLiteral("[Encrypted] Email sent by Krotri Mail"));
    QCOMPARE(body.value(QStringLiteral("deliveries")).toArray().size(), 1);
}

// And it is not merely opaque -- the intended reader can actually open it.
void MailEncryptedSendTest::theRecipientCanOpenWhatTheRelayRelayed()
{
    FakeRelayServer fake(httpResponse(200, "OK", R"({"ok":true,"sentSaved":true})"));
    fake.setResponseForPath("/api/pgp/bootstrap", bootstrapResponse(QStringLiteral("me@example.com")));
    fake.setResponseForPath("/api/pgp/recipients/resolve",
                             resolveResponse(QStringLiteral("you@example.com"), m_recipientKey,
                                              m_recipientFingerprint));

    DecryptHarness harness;
    QVERIFY(harness.build(fake));

    QSignalSpy completed(harness.controller.get(), &MailController::sendCompleted);
    harness.controller->sendClientEncrypted(QStringLiteral("you@example.com"), QString(), QString(),
                                             QStringLiteral("Subject"), QString::fromUtf8(kSecret), {});
    QTRY_VERIFY_WITH_TIMEOUT(completed.count() == 1, 30000);
    QVERIFY(completed.at(0).at(1).toBool());

    const QJsonObject body = sendRequestBodyOf(fake.receivedRequests());
    const QString delivery =
        body.value(QStringLiteral("deliveries")).toArray().at(0).toObject()
            .value(QStringLiteral("ciphertext")).toString();
    const QByteArray bytes = delivery.toUtf8();

    const qsizetype begin = bytes.indexOf("-----BEGIN PGP MESSAGE-----");
    const qsizetype end = bytes.indexOf("-----END PGP MESSAGE-----");
    QVERIFY2(begin >= 0 && end > begin, "the delivery carries no OpenPGP message");
    const QByteArray armor = bytes.mid(begin, end - begin + qstrlen("-----END PGP MESSAGE-----"));

    const PgpDecryptResult opened = OpenPgpDecryptor().decrypt(armor, m_recipient.path());
    QCOMPARE(opened.status, PgpDecryptStatus::Decrypted);
    QVERIFY2(opened.plaintext.contains(kSecret), "the recipient cannot read the message sent to them");
    // Compose sends its editor HTML; a text/plain label showed recipients the markup.
    QVERIFY2(opened.plaintext.contains("Content-Type: text/html; charset=utf-8"),
             "the composer's HTML body is not labelled as HTML");
}

// No downgrade, and no anonymous failure: the user is told who could not be
// written to. Sending it unencrypted is not offered -- the relay's own
// plaintext fallback stores the message on the relay, which is what this mode
// exists to prevent.
void MailEncryptedSendTest::aRecipientWithNoUsableKeyStopsTheSendAndIsNamed()
{
    FakeRelayServer fake(httpResponse(200, "OK", R"({"ok":true})"));
    fake.setResponseForPath("/api/pgp/bootstrap", bootstrapResponse(QStringLiteral("me@example.com")));
    fake.setResponseForPath("/api/pgp/recipients/resolve",
                             resolveResponse(QStringLiteral("stranger@example.com"), {}, {},
                                              /*usable=*/false));

    DecryptHarness harness;
    QVERIFY(harness.build(fake));

    QSignalSpy completed(harness.controller.get(), &MailController::sendCompleted);
    harness.controller->sendClientEncrypted(QStringLiteral("stranger@example.com"), QString(),
                                             QString(), QStringLiteral("Subject"),
                                             QString::fromUtf8(kSecret), {});
    QTRY_VERIFY_WITH_TIMEOUT(completed.count() == 1, 30000);

    QVERIFY2(!completed.at(0).at(1).toBool(), "a message with no usable recipient key was sent");
    QVERIFY2(harness.controller->lastError().contains(QStringLiteral("stranger@example.com")),
             "the user is not told which recipient has no key");
    QVERIFY2(sendRequestBodyOf(fake.receivedRequests()).isEmpty(),
             "a send request was made for a message that cannot be encrypted");
}

// In the Flatpak a recipient's key goes into the app's own folder.
void MailEncryptedSendTest::anOpenKeyFolderStopsTheSendAndSaysWhy()
{
    FakeRelayServer fake(httpResponse(200, "OK", R"({"ok":true})"));
    fake.setResponseForPath("/api/pgp/bootstrap", bootstrapResponse(QStringLiteral("me@example.com")));
    fake.setResponseForPath("/api/pgp/recipients/resolve",
                             resolveResponse(QStringLiteral("you@example.com"), m_recipientKey, m_recipientFingerprint));
    QTemporaryDir dir;
    const QString folder = appKeyFolderIn(dir.path());
    QVERIFY(QDir().mkpath(QFileInfo(folder).path()) && QFile::link(dir.path(), folder));
    useAppKeyFolder(folder, folder);
    const auto uninstall = qScopeGuard([] { useAppKeyFolder({}); });

    DecryptHarness harness;
    QVERIFY(harness.build(fake));
    QSignalSpy completed(harness.controller.get(), &MailController::sendCompleted);
    harness.controller->sendClientEncrypted(QStringLiteral("you@example.com"), QString(), QString(),
                                             QStringLiteral("Subject"), QString::fromUtf8(kSecret), {});
    QTRY_VERIFY_WITH_TIMEOUT(completed.count() == 1, 30000);
    QVERIFY(!completed.at(0).at(1).toBool());
    QVERIFY2(harness.controller->lastError().contains(folder), qPrintable(harness.controller->lastError()));
    QVERIFY(sendRequestBodyOf(fake.receivedRequests()).isEmpty());
}

// The `usable` flag is the relay's verdict on a key it CAN produce -- revoked,
// expired, wrong capability. The key here is valid and imports cleanly, so
// nothing downstream would object to it; only obeying the flag stops it.
//
// The sibling test above uses an absent key, which the importer rejects on its
// own, so it cannot tell whether this flag is doing anything. This one can.
void MailEncryptedSendTest::unsafeDiscoveryTierNeverSends_data()
{
    QTest::addColumn<QByteArray>("tier");
    for (const auto* tier : {"expired", "revoked", "future-tier", "keyserver_confirm", "key_changed", "none", ""})
        QTest::newRow(*tier ? tier : "missing") << QByteArray(tier);
}
void MailEncryptedSendTest::unsafeDiscoveryTierNeverSends()
{
    QFETCH(QByteArray, tier);
    FakeRelayServer fake(httpResponse(200, "OK", R"({"ok":true})"));
    fake.setResponseForPath("/api/pgp/bootstrap", bootstrapResponse(QStringLiteral("me@example.com")));
    auto response = resolveResponse(QStringLiteral("you@example.com"), m_recipientKey, m_recipientFingerprint);
    // Build the replacement body before wrapping it, so Content-Length stays accurate.
    auto json = QJsonDocument::fromJson(response.mid(response.indexOf("\r\n\r\n") + 4)).object();
    auto entry = json.value(QStringLiteral("results")).toArray().first().toObject();
    entry.insert(QStringLiteral("tier"), QString::fromLatin1(tier));
    json.insert(QStringLiteral("results"), QJsonArray{entry});
    fake.setResponseForPath("/api/pgp/recipients/resolve", httpResponse(200, "OK", QJsonDocument(json).toJson()));
    DecryptHarness harness;
    QVERIFY(harness.build(fake));
    QSignalSpy completed(harness.controller.get(), &MailController::sendCompleted);
    harness.controller->sendClientEncrypted(QStringLiteral("you@example.com"), {}, {}, {}, QString::fromUtf8(kSecret), {});
    QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 10000);
    QVERIFY(!completed.first().at(1).toBool());
    QVERIFY(sendRequestBodyOf(fake.receivedRequests()).isEmpty());
}

void MailEncryptedSendTest::aKeyTheRelaySaysIsUnusableIsNotUsedEvenThoughItLooksFine()
{
    FakeRelayServer fake(httpResponse(200, "OK", R"({"ok":true})"));
    fake.setResponseForPath("/api/pgp/bootstrap", bootstrapResponse(QStringLiteral("me@example.com")));
    fake.setResponseForPath("/api/pgp/recipients/resolve",
                             resolveResponse(QStringLiteral("you@example.com"), m_recipientKey,
                                              m_recipientFingerprint, /*usable=*/false));

    DecryptHarness harness;
    QVERIFY(harness.build(fake));

    QSignalSpy completed(harness.controller.get(), &MailController::sendCompleted);
    harness.controller->sendClientEncrypted(QStringLiteral("you@example.com"), QString(), QString(),
                                             QStringLiteral("Subject"), QString::fromUtf8(kSecret), {});
    QTRY_VERIFY_WITH_TIMEOUT(completed.count() == 1, 30000);

    QVERIFY2(!completed.at(0).at(1).toBool(), "a key the relay marked unusable was encrypted to");
    QVERIFY2(sendRequestBodyOf(fake.receivedRequests()).isEmpty(), "the message was sent anyway");
}

// Attachments travel INSIDE the encrypted part, so the relay never learns the
// filename -- which for mail somebody chose to encrypt is often the most
// telling thing about it.
void MailEncryptedSendTest::anAttachmentTravelsInsideTheCiphertext()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("redundancy-list.txt"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("everyone in row three\n");
    file.close();

    FakeRelayServer fake(httpResponse(200, "OK", R"({"ok":true,"sentSaved":true})"));
    fake.setResponseForPath("/api/pgp/bootstrap", bootstrapResponse(QStringLiteral("me@example.com")));
    fake.setResponseForPath("/api/pgp/recipients/resolve",
                             resolveResponse(QStringLiteral("you@example.com"), m_recipientKey,
                                              m_recipientFingerprint));

    DecryptHarness harness;
    QVERIFY(harness.build(fake));

    QSignalSpy completed(harness.controller.get(), &MailController::sendCompleted);
    harness.controller->sendClientEncrypted(QStringLiteral("you@example.com"), QString(), QString(),
                                             QStringLiteral("Subject"), QString::fromUtf8(kSecret),
                                             { path });
    QTRY_VERIFY_WITH_TIMEOUT(completed.count() == 1, 30000);
    QVERIFY2(completed.at(0).at(1).toBool(), qPrintable(harness.controller->lastError()));

    const QJsonObject body = sendRequestBodyOf(fake.receivedRequests());
    const QByteArray raw = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QVERIFY2(!raw.contains("redundancy-list"), "the attachment's filename reached the relay in clear");
    QVERIFY2(!raw.contains("everyone in row three"), "the attachment's bytes reached the relay in clear");

    // And the recipient really gets it.
    const QString delivery =
        body.value(QStringLiteral("deliveries")).toArray().at(0).toObject()
            .value(QStringLiteral("ciphertext")).toString();
    const QByteArray bytes = delivery.toUtf8();
    const qsizetype begin = bytes.indexOf("-----BEGIN PGP MESSAGE-----");
    const qsizetype end = bytes.indexOf("-----END PGP MESSAGE-----");
    QVERIFY(begin >= 0 && end > begin);
    const PgpDecryptResult opened = OpenPgpDecryptor().decrypt(
        bytes.mid(begin, end - begin + qstrlen("-----END PGP MESSAGE-----")), m_recipient.path());

    QCOMPARE(opened.status, PgpDecryptStatus::Decrypted);
    QVERIFY2(opened.plaintext.contains("redundancy-list.txt"),
             "the attachment did not reach the recipient");
    QVERIFY2(opened.plaintext.contains("Content-Disposition: attachment"),
             "the part is not marked as an attachment");
    QVERIFY2(opened.plaintext.contains(QByteArray("everyone in row three\n").toBase64()),
             "the attachment's bytes are not in the encrypted part");
}

// pinentry waits for the user indefinitely, so this window is wider here than
// anywhere else. Reporting the old account's send into the new account's
// compose screen would read as "your message was sent".
void MailEncryptedSendTest::aSendForAReplacedAccountIsNotReportedAsSent()
{
    FakeRelayServer fake(httpResponse(200, "OK", R"({"ok":true,"sentSaved":true})"));
    fake.setResponseForPath("/api/pgp/bootstrap", bootstrapResponse(QStringLiteral("me@example.com")));
    fake.setResponseForPath("/api/pgp/recipients/resolve",
                             resolveResponse(QStringLiteral("you@example.com"), m_recipientKey,
                                              m_recipientFingerprint));

    DecryptHarness harness;
    QVERIFY(harness.build(fake));

    QSignalSpy completed(harness.controller.get(), &MailController::sendCompleted);
    harness.controller->sendClientEncrypted(QStringLiteral("you@example.com"), QString(), QString(),
                                             QStringLiteral("Subject"), QString::fromUtf8(kSecret), {});

    // Synchronously, before the event loop runs: the reply is queued, so this
    // is guaranteed to land first.
    DevicePairing replacement;
    replacement.subscriberId = QStringLiteral("sub-2");
    replacement.deviceSecret = QStringLiteral("secret-2");
    replacement.serverBaseUrl = QStringLiteral("http://127.0.0.1:%1").arg(fake.port());
    replacement.deviceId = QStringLiteral("dev-2");
    QVERIFY(harness.pairingStore->save(replacement));

    QTRY_VERIFY_WITH_TIMEOUT(completed.count() == 1, 30000);
    QVERIFY2(!completed.at(0).at(1).toBool(),
             "a send belonging to a replaced account was reported as sent");
}

namespace {

QByteArray armorIn(const QByteArray& message)
{
    const qsizetype begin = message.indexOf("-----BEGIN PGP MESSAGE-----");
    const qsizetype end = message.indexOf("-----END PGP MESSAGE-----");
    if (begin < 0 || end < begin)
        return {};
    return message.mid(begin, end - begin + qstrlen("-----END PGP MESSAGE-----"));
}

} // namespace

// Scheduling must not cost the encryption: the relay holds ciphertext dated
// for later, and the copy it returns to Drafts on failure opens only for the
// sender.
void MailEncryptedSendTest::aScheduledSendStaysEncryptedEndToEnd()
{
    FakeRelayServer fake(httpResponse(202, "Accepted",
                                      R"({"scheduled":true,"id":"s1","sendAt":"2030-01-01T08:00:00Z"})"));
    fake.setResponseForPath("/api/pgp/bootstrap", bootstrapResponse(QStringLiteral("me@example.com")));
    fake.setResponseForPath("/api/pgp/recipients/resolve",
                             resolveResponse(QStringLiteral("you@example.com"), m_recipientKey,
                                              m_recipientFingerprint));
    fake.setResponseForPath("/api/scheduled", httpResponse(200, "OK", R"({"scheduled":[]})"));

    DecryptHarness harness;
    QVERIFY(harness.build(fake));

    QSignalSpy completed(harness.controller.get(), &MailController::sendCompleted);
    QSignalSpy notice(harness.controller.get(), &MailController::sendWarning);
    const QDateTime at = QDateTime::currentDateTime().addDays(1);
    const QDateTime atWhole = QDateTime::fromSecsSinceEpoch(at.toSecsSinceEpoch());
    harness.controller->sendClientEncrypted(QStringLiteral("you@example.com"), QString(), QString(),
                                             QStringLiteral("Redundancies confirmed"),
                                             QString::fromUtf8(kSecret), {}, {}, at.toMSecsSinceEpoch());
    QTRY_VERIFY_WITH_TIMEOUT(completed.count() == 1, 30000);
    QVERIFY2(completed.at(0).at(1).toBool(), qPrintable(harness.controller->lastError()));
    QCOMPARE(notice.count(), 1);

    const QJsonObject body = sendRequestBodyOf(fake.receivedRequests());
    const QByteArray raw = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QVERIFY2(!raw.contains(kSecret), "the body reached the relay in clear");
    QVERIFY2(!raw.contains("Redundancies"), "the real subject reached the relay in clear");
    QCOMPARE(body.value(QStringLiteral("sendAt")).toString(), sendAtWireValue(at));

    // validateScheduledPGP: every delivery is dated the send time.
    const QByteArray delivery =
        body.value(QStringLiteral("deliveries")).toArray().at(0).toObject().value(QStringLiteral("ciphertext"))
            .toString().toUtf8();
    QVERIFY2(delivery.contains("Date: " + atWhole.toString(Qt::RFC2822Date).toUtf8()), delivery.left(400).constData());

    const QByteArray draftCopy = body.value(QStringLiteral("draftCopy")).toString().toUtf8();
    QVERIFY2(draftCopy.contains("multipart/encrypted"), "the Drafts copy is not PGP/MIME");
    const QByteArray draftArmor = armorIn(draftCopy);
    QVERIFY(!draftArmor.isEmpty());
    const PgpDecryptResult mine = OpenPgpDecryptor().decrypt(draftArmor, m_sender.path());
    QCOMPARE(mine.status, PgpDecryptStatus::Decrypted);
    QVERIFY(mine.plaintext.contains(kSecret));
    QVERIFY2(OpenPgpDecryptor().decrypt(draftArmor, m_recipient.path()).status != PgpDecryptStatus::Decrypted,
             "the recipient can open the sender's Drafts copy");
}

void MailEncryptedSendTest::aRelayThatCannotScheduleGetsNoCiphertext()
{
    FakeRelayServer fake(httpResponse(200, "OK", R"({"ok":true,"sentSaved":true})"));
    fake.setResponseForPath("/api/pgp/bootstrap", bootstrapResponse(QStringLiteral("me@example.com")));
    fake.setResponseForPath("/api/pgp/recipients/resolve",
                             resolveResponse(QStringLiteral("you@example.com"), m_recipientKey,
                                              m_recipientFingerprint));
    fake.setResponseForPath("/api/scheduled", httpResponse(404, "Not Found", "404 page not found", "text/plain"));

    DecryptHarness harness;
    QVERIFY(harness.build(fake));

    QSignalSpy completed(harness.controller.get(), &MailController::sendCompleted);
    harness.controller->sendClientEncrypted(QStringLiteral("you@example.com"), QString(), QString(),
                                             QStringLiteral("Subject"), QString::fromUtf8(kSecret), {}, {},
                                             QDateTime::currentDateTime().addDays(1).toMSecsSinceEpoch());
    QTRY_VERIFY_WITH_TIMEOUT(completed.count() == 1, 30000);

    QVERIFY(!completed.at(0).at(1).toBool());
    QVERIFY(!harness.controller->lastError().isEmpty());
    QVERIFY2(sendRequestBodyOf(fake.receivedRequests()).isEmpty(), "ciphertext went to a relay that would send it now");
}

// The relay sends each Bcc on its own and reports a failed one only as a
// warning on a 200. The composer closes on success, so the warning has to
// reach the app-level notice, or the sender believes everyone got it. A
// message with no Bcc is never said to have lost one.
void MailEncryptedSendTest::aFailedBccDeliveryIsNotReportedAsAPlainSuccess_data()
{
    QTest::addColumn<QString>("to");
    QTest::addColumn<QString>("bcc");
    QTest::addColumn<QByteArray>("reply");
    QTest::addColumn<int>("bccWarnings");
    const QByteArray bccFailed = R"({"ok":true,"sentSaved":true,"warning":"delivery could not be confirmed for 1 of 1 blind copies; some may already have arrived; check provider evidence before retrying to avoid duplicates"})";
    QTest::newRow("with a Bcc") << QString() << QStringLiteral("you@example.com") << bccFailed << 1;
    QTest::newRow("without a Bcc") << QStringLiteral("you@example.com") << QString() << bccFailed << 0;
    // Only Sent filing failed: the Bcc went, so it is not questioned.
    QTest::newRow("Sent copy only") << QString() << QStringLiteral("you@example.com")
        << QByteArray(R"({"ok":true,"sentSaved":false,"warning":"email sent but could not be saved to Sent folder"})") << 0;
    // A native mailbox words both differently (native_outbound.go).
    QTest::newRow("native: Bcc pending, Sent pending") << QString() << QStringLiteral("you@example.com")
        << QByteArray(R"({"ok":true,"sentSaved":false,"warning":"some follow-on deliveries are pending or unconfirmed; inspect the outbox before resubmitting email accepted but Sent filing remains pending; sending it again will not repair Sent"})") << 1;
    QTest::newRow("native: completion only") << QString() << QStringLiteral("you@example.com")
        << QByteArray(R"({"ok":true,"sentSaved":true,"warning":"relay accepted the primary message but completion failed; do not resubmit it"})") << 0;
    QTest::newRow("Sent copy and a Bcc") << QString() << QStringLiteral("you@example.com")
        << QByteArray(R"({"ok":true,"sentSaved":false,"warning":"email sent but could not be saved to Sent folder delivery could not be confirmed for 1 of 1 blind copies; some may already have arrived"})") << 1;
}

void MailEncryptedSendTest::aFailedBccDeliveryIsNotReportedAsAPlainSuccess()
{
    QFETCH(QString, to);
    QFETCH(QString, bcc);
    QFETCH(QByteArray, reply);
    QFETCH(int, bccWarnings);
    FakeRelayServer fake(httpResponse(200, "OK", reply));
    fake.setResponseForPath("/api/pgp/bootstrap", bootstrapResponse(QStringLiteral("me@example.com")));
    fake.setResponseForPath("/api/pgp/recipients/resolve",
                             resolveResponse(QStringLiteral("you@example.com"), m_recipientKey,
                                              m_recipientFingerprint));
    DecryptHarness harness;
    QVERIFY(harness.build(fake));

    QSignalSpy completed(harness.controller.get(), &MailController::sendCompleted);
    QSignalSpy warned(harness.controller.get(), &MailController::sendWarning);
    harness.controller->sendClientEncrypted(to, QString(), bcc, QStringLiteral("Hello"), QStringLiteral("Hi"), {});
    QTRY_VERIFY_WITH_TIMEOUT(completed.count() == 1, 30000);
    QVERIFY(completed.at(0).at(1).toBool());
    int mentions = 0;
    for (const QList<QVariant>& signal : warned)
        mentions += signal.at(0).toString().contains(QStringLiteral("Bcc")) ? 1 : 0;
    QCOMPARE(mentions, bccWarnings);
}

// A converted account's relay refuses (409 pgpStateChanged) every
// client-encrypted send that does not assert the enrolled key generation.
// It is sent, and a refusal says to enroll again rather than "try again".
void MailEncryptedSendTest::theEnrolledKeyGenerationIsAsserted()
{
    FakeRelayServer fake(httpResponse(409, "Conflict",
        R"({"error":"the account's key material changed; reload and send again","pgpStateChanged":true,"materialGeneration":8})"));
    fake.setResponseForPath("/api/pgp/bootstrap", bootstrapResponse(QStringLiteral("me@example.com")));
    fake.setResponseForPath("/api/pgp/recipients/resolve",
                             resolveResponse(QStringLiteral("you@example.com"), m_recipientKey,
                                              m_recipientFingerprint));
    DecryptHarness harness;
    QVERIFY(harness.build(fake));
    QVERIFY(harness.settingsStore->setPgpMaterialGeneration(
        QStringLiteral("sub-1"), QStringLiteral("http://127.0.0.1:%1").arg(fake.port()), 7));

    QSignalSpy completed(harness.controller.get(), &MailController::sendCompleted);
    harness.controller->sendClientEncrypted(QStringLiteral("you@example.com"), QString(), QString(),
                                             QStringLiteral("Hello"), QStringLiteral("Hi"), {});
    QTRY_VERIFY_WITH_TIMEOUT(completed.count() == 1, 30000);
    QVERIFY(!completed.at(0).at(1).toBool());
    const QJsonObject body = sendRequestBodyOf(fake.receivedRequests());
    QCOMPARE(body.value(QStringLiteral("materialGeneration")).toInteger(), 7);
    QVERIFY2(harness.controller->lastError().contains(QStringLiteral("Enroll")),
             qPrintable(harness.controller->lastError()));
}

// Reply on a client-custody account: the relay threads it (send-pgp's
// replyToMessageId, KyPost-Server ca5f0b52), as it does a plain reply.
void MailEncryptedSendTest::aKeyGnupgRefusesSendsNothing_data()
{
    QTest::addColumn<bool>("scheduled");
    QTest::newRow("now") << false;
    QTest::newRow("scheduled") << true;
}

void MailEncryptedSendTest::aKeyGnupgRefusesSendsNothing()
{
    QFETCH(bool, scheduled);
    GnupgFixture refused;
    QVERIFY(refused.build(QStringLiteral("Sender <me@example.com>")));
    const auto cleanup = qScopeGuard([&] {
        qputenv("GNUPGHOME", m_sender.path().toUtf8());
        GnupgFixture::killAgent(refused.path());
    });
    qputenv("GNUPGHOME", refused.path().toUtf8());
    FakeRelayServer fake(httpResponse(200, "OK", R"({"ok":true,"sentSaved":true})"));
    fake.setResponseForPath("/api/pgp/bootstrap", bootstrapResponse(QStringLiteral("me@example.com")));
    fake.setResponseForPath("/api/pgp/recipients/resolve",
                             resolveResponse(QStringLiteral("you@example.com"), m_recipientKey,
                                              m_recipientFingerprint));
    fake.setResponseForPath("/api/scheduled", httpResponse(200, "OK", R"({"scheduled":[]})"));
    QVERIFY(GnupgFixture::refuseSecretKeys(refused.path()));

    DecryptHarness harness;
    QVERIFY(harness.build(fake));
    QSignalSpy completed(harness.controller.get(), &MailController::sendCompleted);
    harness.controller->sendClientEncrypted(QStringLiteral("you@example.com"), {}, {}, QStringLiteral("Subject"),
                                             QString::fromUtf8(kSecret), {}, {},
                                             scheduled ? QDateTime::currentDateTime().addDays(1).toMSecsSinceEpoch() : 0);
    QTRY_VERIFY_WITH_TIMEOUT(completed.count() == 1, 30000);
    QVERIFY(!completed.at(0).at(1).toBool());
    QVERIFY2(harness.controller->lastError().contains(QStringLiteral("refused to use your key")),
             qPrintable(harness.controller->lastError()));
    for (const QByteArray& request : fake.receivedRequests())
        QVERIFY2(!request.startsWith("POST /api/mail/"), request.left(80).constData());
}

void MailEncryptedSendTest::anEncryptedReplyIsThreaded()
{
    FakeRelayServer fake(httpResponse(200, "OK", R"({"ok":true,"sentSaved":true,"warning":""})"));
    fake.setResponseForPath("/api/pgp/bootstrap", bootstrapResponse(QStringLiteral("me@example.com")));
    fake.setResponseForPath("/api/pgp/recipients/resolve",
                             resolveResponse(QStringLiteral("you@example.com"), m_recipientKey,
                                              m_recipientFingerprint));
    DecryptHarness harness;
    QVERIFY(harness.build(fake));

    QSignalSpy completed(harness.controller.get(), &MailController::sendCompleted);
    harness.controller->sendClientEncrypted(QStringLiteral("you@example.com"), QString(), QString(),
                                            QStringLiteral("Re: Hello"), QStringLiteral("Hi"), {}, QString(), 0,
                                            QStringLiteral("n1:7:42"), QStringLiteral("INBOX"));
    QTRY_VERIFY_WITH_TIMEOUT(completed.count() == 1, 30000);
    QVERIFY(completed.at(0).at(1).toBool());
    const QJsonObject body = sendRequestBodyOf(fake.receivedRequests());
    QCOMPARE(body.value(QStringLiteral("replyToMessageId")).toString(), QStringLiteral("n1:7:42"));
    QCOMPARE(body.value(QStringLiteral("replyToMailbox")).toString(), QStringLiteral("INBOX"));
}

// The relay could not find the original: nothing was sent, and the composer is
// told so it can ask "Send without threading?" (DECISIONS.md).
void MailEncryptedSendTest::anEncryptedReplyTheRelayCannotThreadAsksFirst()
{
    FakeRelayServer fake(httpResponse(404, "Not Found",
                                      "the message being replied to was not found; nothing was sent\n"));
    fake.setResponseForPath("/api/pgp/bootstrap", bootstrapResponse(QStringLiteral("me@example.com")));
    fake.setResponseForPath("/api/pgp/recipients/resolve",
                             resolveResponse(QStringLiteral("you@example.com"), m_recipientKey,
                                              m_recipientFingerprint));
    DecryptHarness harness;
    QVERIFY(harness.build(fake));

    QSignalSpy completed(harness.controller.get(), &MailController::sendCompleted);
    QSignalSpy refused(harness.controller.get(), &MailController::replyThreadingRefused);
    const quint64 token = harness.controller->sendClientEncrypted(
        QStringLiteral("you@example.com"), QString(), QString(), QStringLiteral("Re: Hello"), QStringLiteral("Hi"),
        {}, QString(), 0, QStringLiteral("n1:7:42"), QStringLiteral("INBOX"));
    QTRY_VERIFY_WITH_TIMEOUT(completed.count() == 1, 30000);
    QVERIFY(!completed.at(0).at(1).toBool());
    QCOMPARE(refused.count(), 1);
    QCOMPARE(refused.at(0).at(0).toULongLong(), token);
}

QTEST_GUILESS_MAIN(MailEncryptedSendTest)
#include "MailEncryptedSendTest.moc"
