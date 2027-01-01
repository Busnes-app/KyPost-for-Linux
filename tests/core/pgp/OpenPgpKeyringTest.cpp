#include "pgp/AppKeyFolder.h"
#include "pgp/OpenPgpKeyImporter.h"
#include "pgp/OpenPgpDecryptor.h"
#include "pgp/OpenPgpEncryptor.h"
#include "GnupgFixture.h"

#include "AppKeyFolderPath.h"
#include "pgp/GoPgpBackend.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTest>
#include <chrono>
#include <thread>
#include <unistd.h>

namespace {
PgpKeyringSnapshot snapshot(const QJsonObject& ring)
{
    PgpKeyringSnapshot out;
    out.activeFingerprint = ring["activeFingerprint"].toString();
    out.materialGeneration = qint64(ring["materialGeneration"].toDouble());
    for (const auto& value : ring["keyFingerprints"].toArray())
        out.keyFingerprints.append(value.toString());
    return out;
}
QStringList fingerprints(const QList<AddedPgpKey>& keys)
{
    QStringList out;
    for (const auto& key : keys)
        out.append(key.fingerprint);
    out.sort();
    return out;
}
int secretKeyFiles(const QString& home)
{
    return QDir(home + "/private-keys-v1.d").entryList({"*.key"}, QDir::Files).size();
}
QByteArray encoded(const QJsonObject& ring) { return QJsonDocument(ring).toJson(QJsonDocument::Compact); }
// All private keys handled by QJson in this test are PUBLIC synthetic fixtures.
QByteArray runGpg(const QString& home, const QStringList& arguments, const QByteArray& input = {})
{
    QProcess process;
    process.start("gpg", QStringList{"--homedir", home, "--batch", "--yes", "--pinentry-mode", "loopback"} + arguments);
    if (!process.waitForStarted(10000) || process.write(input) != input.size())
        return {};
    process.closeWriteChannel();
    if (!process.waitForFinished(30000) || process.exitCode() != 0)
        return {};
    return process.readAllStandardOutput();
}
}

class OpenPgpKeyringTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void freshImportSurvivesAgentRestartAndSelectsCurrentSigner();
    void malformedRingIsRejectedBeforeDestinationWrites_data();
    void malformedRingIsRejectedBeforeDestinationWrites();
    void snapshotBindingsAreRequired();
    void unpublishedCertificateIsNeverAppliedOrDiscarded();
    void cancellationAfterPartialImportCanBeRetried();
    void failedDestinationImportIsNotSuccess();
    void failureDuringSecondImportPreservesFirstAndRetries();
    void publicOnlyAndDummyPrimaryAreRejected();
    void protectedSecretPacketsAreRejected();
    void compressedKeyPacketsAreRefusedBeforeGpgExpansion();
    void jsonEscapesCaseAndNumberRepresentationsWork();
    void onlyKeysGnupgDidNotHaveAreReportedAsAdded();
    void removalTakesExactlyTheAddedKeysWithoutPrompting();
    void removalKeepsAKeyWithAnotherSecretSubkey();
    void removalKeepsAPrivateKeyAnotherCertificateUses();
    void theComputersAgentKeepsAKeyAnotherKeyringUses();
    void aKeyThatStaysKeepsWhatItSharesWithAnEarlierOne();
    void aFailedRemovalCanBeRepeated();
    void aFailedImportThatWroteNothingRecordsNothing();
    void recordedTextNeverReachesTheAgentUnchecked();
    void noKeyGoesIntoAnOpenAppFolder();
    void noKeyArrivesAfterAnErase();
private:
    QJsonObject m_fixture;
    QJsonObject m_ring;
};

void OpenPgpKeyringTest::initTestCase()
{
    QVERIFY2(OpenPgpDecryptor::engineAvailable(), "GnuPG is required to verify complete-ring custody");
    QFile file(QFINDTESTDATA("../../fixtures/pgp-keyring-v1.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    m_fixture = QJsonDocument::fromJson(file.readAll()).object();
    m_ring = m_fixture["ring"].toObject();
    QCOMPARE(m_ring["keys"].toArray().size(), 2);
}

void OpenPgpKeyringTest::freshImportSurvivesAgentRestartAndSelectsCurrentSigner()
{
    QTemporaryDir target;
    QVERIFY(target.isValid());
    const auto home = GnupgFixture::emptyHome(target);
    const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });
    const SecureBytes bytes(encoded(m_ring));
    const auto expected = snapshot(m_ring);
    QCOMPARE(importPrivateKeyring(bytes, expected, home), PgpKeyringImportStatus::Imported);
    QCOMPARE(GnupgFixture::fingerprintsIn(home).size(), 2);
    QCOMPARE(importPrivateKeyring(bytes, expected, home), PgpKeyringImportStatus::Unchanged);
    GnupgFixture::killAgent(home); // Next operations start fresh GnuPG/agent processes, reading disk.
    for (const auto* name : {"ciphertext", "hiddenCiphertext"}) {
        const auto decrypted = OpenPgpDecryptor().decrypt(m_fixture[name].toString().toUtf8(), home);
        QCOMPARE(decrypted.status, PgpDecryptStatus::Decrypted);
        QCOMPARE(decrypted.plaintext, m_fixture["plaintext"].toString().toUtf8());
    }
    const auto sent = signAndEncrypt("current signer", expected.activeFingerprint,
                                    {expected.activeFingerprint}, home);
    QCOMPARE(sent.status, PgpEncryptStatus::Encrypted);
    const auto read = OpenPgpDecryptor().decrypt(sent.armoredCiphertext.toUtf8(), home);
    // libgcrypt 1.12.0 refuses a good key now and then. Only that error on
    // only that version is excused; anything else fails below.
    if (read.status == PgpDecryptStatus::KeyRefused && GnupgFixture::agentLibgcrypt() == "1.12.0")
        QSKIP("libgcrypt 1.12.0 refused a good key: https://dev.gnupg.org/T8094, fixed in 1.12.1");
    QCOMPARE(read.status, PgpDecryptStatus::Decrypted);
    QCOMPARE(read.plaintext, QByteArray("current signer"));
    QVERIFY(read.signature.mathematicallyValid);
    QCOMPARE(read.signature.primaryFingerprint, expected.activeFingerprint);
}

void OpenPgpKeyringTest::malformedRingIsRejectedBeforeDestinationWrites_data()
{
    QTest::addColumn<QByteArray>("payload");
    QTest::addColumn<bool>("bindMutatedSnapshot");
    const auto original = encoded(m_ring);
    auto row = [&](const char* name, const QJsonObject& ring, bool bind = false) {
        QTest::newRow(name) << encoded(ring) << bind;
    };
    QTest::newRow("empty") << QByteArray() << false;
    QTest::newRow("oversized") << original.leftJustified(512 * 1024 + 1, ' ') << false;
    QTest::newRow("truncated") << original.left(original.size() - 1) << false;
    QTest::newRow("trailing-json") << original + "{}" << false;
    QTest::newRow("duplicate-field") << original.left(original.size() - 1) + ",\"format\":\"kypost-pgp-keyring-v1\"}" << false;
    auto ring = m_ring; ring["format"] = "kypost-pgp-keyring-v2"; row("unknown-format", ring);
    ring = m_ring; ring["extra"] = true; row("unknown-field", ring);
    ring = m_ring; ring["materialGeneration"] = 0; row("zero-generation", ring, true);
    ring = m_ring; ring["materialGeneration"] = 1.5; row("fractional-generation", ring, true);
    ring = m_ring; ring["materialGeneration"] = 9007199254740992.0; row("unsafe-generation", ring, true);
    ring = m_ring; ring["materialGeneration"] = "2"; row("string-generation", ring);
    ring = m_ring; ring.remove("activeFingerprint"); row("missing-active", ring);
    auto keys = m_ring["keys"].toArray();
    ring = m_ring; ring["keys"] = QJsonArray(); row("empty-keys", ring);
    ring = m_ring; ring["keys"] = QJsonArray{keys[0], keys[0]}; row("duplicate-primary", ring);
    auto first = keys[0].toObject(); first["fingerprint"] = first["fingerprint"].toString().toLower();
    ring = m_ring; ring["keys"] = QJsonArray{keys[0], first}; row("duplicate-normalized-primary", ring);
    QJsonArray many;
    for (int i = 0; i < 17; ++i) {
        auto key = keys[0].toObject(); key["fingerprint"] = QString::number(i, 16).rightJustified(40, '0');
        many.append(key);
    }
    ring = m_ring; ring["keys"] = many; row("too-many-primary-keys", ring);
    ring = m_ring; ring["keys"] = QJsonArray{keys[1]}; row("active-not-member", ring, true);
    first = keys[0].toObject(); first.remove("privateKey");
    ring = m_ring; ring["keys"] = QJsonArray{first, keys[1]}; row("missing-private-key", ring);
    first = keys[0].toObject(); first["privateKey"] = 42;
    ring["keys"] = QJsonArray{first, keys[1]}; row("private-key-wrong-type", ring);
    first = keys[0].toObject(); first["privateKey"] = first["privateKey"].toString() + keys[1].toObject()["privateKey"].toString();
    ring["keys"] = QJsonArray{first, keys[1]}; row("two-primaries-in-one-armor", ring);
    auto last = keys[1].toObject(); last["privateKey"] = "not an OpenPGP key";
    ring["keys"] = QJsonArray{keys[0], last}; row("invalid-last-member", ring);
    first = keys[0].toObject(); first["privateKey"] = keys[1].toObject()["privateKey"];
    ring["keys"] = QJsonArray{first, keys[1]}; row("packet-fingerprint-mismatch", ring);
    auto inventory = m_ring["keyFingerprints"].toArray();
    ring = m_ring; auto missing = inventory; missing.removeLast(); ring["keyFingerprints"] = missing;
    row("missing-subkey-inventory", ring, true);
    inventory.append(inventory[0].toString().toLower()); ring["keyFingerprints"] = inventory;
    row("duplicate-normalized-inventory", ring, true);
    many = {};
    for (int i = 0; i < 257; ++i) many.append(QString::number(i, 16).rightJustified(40, '0'));
    ring["keyFingerprints"] = many; row("too-many-fingerprints", ring, true);
    auto escaped = original; escaped.replace("-----BEGIN", "\\uD800-----BEGIN");
    QTest::newRow("surrogate-in-armor") << escaped << false;
    escaped = original; escaped.replace("-----BEGIN", "\\x-----BEGIN");
    QTest::newRow("invalid-json-escape") << escaped << false;
    escaped = original; escaped.replace("-----BEGIN", "\n-----BEGIN");
    QTest::newRow("unescaped-control") << escaped << false;
}

void OpenPgpKeyringTest::malformedRingIsRejectedBeforeDestinationWrites()
{
    QFETCH(QByteArray, payload);
    QFETCH(bool, bindMutatedSnapshot);
    QTemporaryDir target;
    QVERIFY(target.isValid());
    const auto home = GnupgFixture::emptyHome(target);
    const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });
    auto expected = snapshot(m_ring);
    if (bindMutatedSnapshot) expected = snapshot(QJsonDocument::fromJson(payload).object());
    QCOMPARE(importPrivateKeyring(SecureBytes(std::move(payload)), expected, home), PgpKeyringImportStatus::Rejected);
    QVERIFY(GnupgFixture::fingerprintsIn(home).isEmpty());
}

void OpenPgpKeyringTest::snapshotBindingsAreRequired()
{
    QTemporaryDir target;
    const auto home = GnupgFixture::emptyHome(target);
    const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });
    const SecureBytes bytes(encoded(m_ring));
    auto expected = snapshot(m_ring); ++expected.materialGeneration;
    QCOMPARE(importPrivateKeyring(bytes, expected, home), PgpKeyringImportStatus::Rejected);
    expected = snapshot(m_ring); expected.activeFingerprint = m_ring["keys"].toArray()[1].toObject()["fingerprint"].toString();
    QCOMPARE(importPrivateKeyring(bytes, expected, home), PgpKeyringImportStatus::Rejected);
    expected = snapshot(m_ring); expected.keyFingerprints.removeLast();
    QCOMPARE(importPrivateKeyring(bytes, expected, home), PgpKeyringImportStatus::Rejected);
    QVERIFY(GnupgFixture::fingerprintsIn(home).isEmpty());
}

void OpenPgpKeyringTest::unpublishedCertificateIsNeverAppliedOrDiscarded()
{
    auto ring = m_ring;
    auto keys = ring["keys"].toArray();
    auto key = keys[1].toObject(); key["revocationCertificate"] = "unpublished certificate";
    keys[1] = key; ring["keys"] = keys;
    QTemporaryDir target;
    const auto home = GnupgFixture::emptyHome(target);
    const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });
    QCOMPARE(importPrivateKeyring(SecureBytes(encoded(ring)), snapshot(ring), home),
             PgpKeyringImportStatus::UnsupportedRevocationCertificate);
    QVERIFY(GnupgFixture::fingerprintsIn(home).isEmpty());
}

void OpenPgpKeyringTest::cancellationAfterPartialImportCanBeRetried()
{
    QTemporaryDir target;
    const auto home = GnupgFixture::emptyHome(target);
    const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });
    // Retain an unrelated user's key as well as a partially imported ring.
    GnupgFixture existing;
    QVERIFY(existing.build());
    const auto existingCleanup = qScopeGuard([&] { GnupgFixture::killAgent(existing.path()); });
    const auto other = existing.fingerprintOf("test@example.com");
    QCOMPARE(importPrivateKey(SecureBytes(existing.exportSecretKeys({"test@example.com"})), other, home).status,
             PgpImportStatus::Imported);
    const SecureBytes bytes(encoded(m_ring));
    int checks = 0;
    QCOMPARE(importPrivateKeyring(bytes, snapshot(m_ring), home, [&] { return ++checks < 4; }),
             PgpKeyringImportStatus::Cancelled);
    auto present = GnupgFixture::fingerprintsIn(home);
    QCOMPARE(present.size(), 2); // Two validation checks, first import, then cancel.
    QVERIFY(present.contains(other));
    QVERIFY(present.contains(snapshot(m_ring).activeFingerprint));
    QCOMPARE(importPrivateKeyring(bytes, snapshot(m_ring), home), PgpKeyringImportStatus::Imported);
    QCOMPARE(GnupgFixture::fingerprintsIn(home).size(), 3);
    QCOMPARE(importPrivateKeyring(bytes, snapshot(m_ring), home, [] { return false; }),
             PgpKeyringImportStatus::Cancelled);
    checks = 0;
    QCOMPARE(importPrivateKeyring(bytes, snapshot(m_ring), home, [&] { return ++checks < 5; }),
             PgpKeyringImportStatus::Cancelled); // Last import completed but authority expired.
    QCOMPARE(importPrivateKeyring(bytes, snapshot(m_ring), home), PgpKeyringImportStatus::Unchanged);
}

void OpenPgpKeyringTest::failedDestinationImportIsNotSuccess()
{
    QTemporaryDir target;
    QVERIFY(target.isValid());
    const QString home = target.filePath("not-a-directory");
    QFile file(home); QVERIFY(file.open(QIODevice::WriteOnly)); file.close();
    QCOMPARE(importPrivateKeyring(SecureBytes(encoded(m_ring)), snapshot(m_ring), home),
             PgpKeyringImportStatus::ImportFailed);
    QVERIFY(QFileInfo(home).isFile());
}

void OpenPgpKeyringTest::failureDuringSecondImportPreservesFirstAndRetries()
{
    QTemporaryDir target;
    const auto home = GnupgFixture::emptyHome(target);
    const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });
    QDir directory(home);
    const auto privatePath = directory.filePath("private-keys-v1.d");
    int checks = 0;
    bool faultInstalled = false;
    const SecureBytes bytes(encoded(m_ring));
    const auto result = importPrivateKeyring(bytes, snapshot(m_ring), home, [&] {
        if (++checks == 4 && directory.rename("private-keys-v1.d", "saved-private-keys")) {
            QFile obstruction(privatePath);
            faultInstalled = obstruction.open(QIODevice::WriteOnly);
        }
        return true;
    });
    QVERIFY(faultInstalled);
    QCOMPARE(result, PgpKeyringImportStatus::ImportFailed);
    QVERIFY(QFile::remove(privatePath));
    QVERIFY(directory.rename("saved-private-keys", "private-keys-v1.d"));
    GnupgFixture::killAgent(home);
    const auto active = snapshot(m_ring).activeFingerprint;
    const auto sent = signAndEncrypt("first survived", active, {active}, home);
    QCOMPARE(sent.status, PgpEncryptStatus::Encrypted);
    QCOMPARE(importPrivateKeyring(bytes, snapshot(m_ring), home), PgpKeyringImportStatus::Imported);
    QCOMPARE(importPrivateKeyring(bytes, snapshot(m_ring), home), PgpKeyringImportStatus::Unchanged);
    const auto historical = OpenPgpDecryptor().decrypt(m_fixture["ciphertext"].toString().toUtf8(), home);
    QCOMPARE(historical.plaintext, m_fixture["plaintext"].toString().toUtf8());
}

void OpenPgpKeyringTest::publicOnlyAndDummyPrimaryAreRejected()
{
    QTemporaryDir donor;
    const auto donorHome = GnupgFixture::emptyHome(donor);
    const auto cleanupDonor = qScopeGuard([&] { GnupgFixture::killAgent(donorHome); });
    const auto original = m_ring["keys"].toArray()[0].toObject();
    const auto fpr = original["fingerprint"].toString();
    QCOMPARE(importPrivateKey(SecureBytes(original["privateKey"].toString().toUtf8()), fpr, donorHome).status,
             PgpImportStatus::Imported);
    for (const auto* command : {"--export", "--export-secret-subkeys"}) {
        const auto armor = runGpg(donorHome, {"--passphrase", "", "--armor", command, fpr});
        QVERIFY(!armor.isEmpty());
        auto first = original; first["privateKey"] = QString::fromUtf8(armor);
        auto keys = m_ring["keys"].toArray(); keys[0] = first;
        auto ring = m_ring; ring["keys"] = keys;
        QTemporaryDir target;
        const auto home = GnupgFixture::emptyHome(target);
        const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });
        QCOMPARE(importPrivateKeyring(SecureBytes(encoded(ring)), snapshot(ring), home),
                 PgpKeyringImportStatus::Rejected);
        QVERIFY(GnupgFixture::fingerprintsIn(home).isEmpty());
    }
}

void OpenPgpKeyringTest::protectedSecretPacketsAreRejected()
{
    QTemporaryDir donor;
    const auto home = GnupgFixture::emptyHome(donor);
    const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });
    runGpg(home, {"--passphrase", "public-test-passphrase", "--quick-generate-key", "Protected <test@example.test>", "ed25519", "sign", "never"});
    const auto fpr = GnupgFixture::firstFingerprint(home, "test@example.test");
    QVERIFY(!fpr.isEmpty());
    const auto armor = runGpg(home, {"--passphrase", "public-test-passphrase", "--armor", "--export-secret-keys", fpr});
    QVERIFY(!armor.isEmpty());
    const QJsonObject ring{{"format", "kypost-pgp-keyring-v1"}, {"materialGeneration", 1},
        {"activeFingerprint", fpr}, {"keyFingerprints", QJsonArray{fpr}},
        {"keys", QJsonArray{QJsonObject{{"fingerprint", fpr}, {"privateKey", QString::fromUtf8(armor)}}}}};
    QTemporaryDir target;
    const auto targetHome = GnupgFixture::emptyHome(target);
    const auto cleanupTarget = qScopeGuard([&] { GnupgFixture::killAgent(targetHome); });
    QCOMPARE(importPrivateKeyring(SecureBytes(encoded(ring)), snapshot(ring), targetHome),
             PgpKeyringImportStatus::Rejected);
    QVERIFY(GnupgFixture::fingerprintsIn(targetHome).isEmpty());
}

void OpenPgpKeyringTest::compressedKeyPacketsAreRefusedBeforeGpgExpansion()
{
    QTemporaryDir donor;
    const auto donorHome = GnupgFixture::emptyHome(donor);
    const auto cleanupDonor = qScopeGuard([&] { GnupgFixture::killAgent(donorHome); });
    auto keys = m_ring["keys"].toArray();
    auto first = keys[0].toObject();
    const auto binary = runGpg(donorHome, {"--dearmor"}, first["privateKey"].toString().toUtf8());
    QVERIFY(!binary.isEmpty());
    const QByteArray compressed = QByteArray(1, char(2)) + qCompress(binary).mid(4); // OpenPGP ZLIB algorithm.
    QByteArray packet; packet.append(char(0xc8)); packet.append(char(255));
    for (int shift : {24, 16, 8, 0}) packet.append(char((compressed.size() >> shift) & 255));
    packet += compressed;
    const QByteArray armor = "-----BEGIN PGP PRIVATE KEY BLOCK-----\n\n" + packet.toBase64()
        + "\n-----END PGP PRIVATE KEY BLOCK-----\n";
    // GnuPG 2.4.4 read_block expands PKT_COMPRESSED during import. 2.4.9
    // already refuses it. Require refusal independent of the installed engine;
    // do not assert that the legacy path accepts it on every GnuPG version.
    first["privateKey"] = QString::fromUtf8(armor); keys[0] = first;
    auto ring = m_ring; ring["keys"] = keys;
    QTemporaryDir target;
    const auto home = GnupgFixture::emptyHome(target);
    const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });
    QCOMPARE(importPrivateKeyring(SecureBytes(encoded(ring)), snapshot(ring), home),
             PgpKeyringImportStatus::Rejected);
    QVERIFY(GnupgFixture::fingerprintsIn(home).isEmpty());
}

void OpenPgpKeyringTest::jsonEscapesCaseAndNumberRepresentationsWork()
{
    auto bytes = encoded(m_ring);
    for (const auto& fpr : snapshot(m_ring).keyFingerprints)
        bytes.replace(fpr.toLatin1(), fpr.toLatin1().toLower());
    bytes.replace("-----BEGIN", "\\u002d----BEGIN");
    bytes.replace("Generation\":2", "Generation\":2e0");
    QTemporaryDir target;
    const auto home = GnupgFixture::emptyHome(target);
    const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });
    QCOMPARE(importPrivateKeyring(SecureBytes(std::move(bytes)), snapshot(m_ring), home),
             PgpKeyringImportStatus::Imported);
}

void OpenPgpKeyringTest::onlyKeysGnupgDidNotHaveAreReportedAsAdded()
{
    const SecureBytes bytes(encoded(m_ring));
    const auto expected = snapshot(m_ring);
    const auto members = m_ring["keys"].toArray();
    const auto first = members[0].toObject()["fingerprint"].toString();
    const auto second = members[1].toObject()["fingerprint"].toString();
    QTemporaryDir target;
    const auto home = GnupgFixture::emptyHome(target);
    const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });

    QList<AddedPgpKey> added;
    QCOMPARE(importPrivateKeyring(bytes, expected, home, {}, &added), PgpKeyringImportStatus::Imported);
    QStringList both{first, second};
    both.sort();
    QCOMPARE(fingerprints(added), both);
    QCOMPARE(added[0].keygrips.size() + added[1].keygrips.size(), secretKeyFiles(home));

    QList<AddedPgpKey> again;
    QCOMPARE(importPrivateKeyring(bytes, expected, home, {}, &again), PgpKeyringImportStatus::Unchanged);
    QVERIFY(again.isEmpty());

    // A Flatpak's public keyring starts empty while the host's agent still
    // holds the user's keys: only the agent can tell.
    GnupgFixture::killAgent(home);
    QVERIFY(QFile::remove(home + "/pubring.kbx"));
    QVERIFY(GnupgFixture::fingerprintsIn(home).isEmpty());
    QCOMPARE(importPrivateKeyring(bytes, expected, home, {}, &again), PgpKeyringImportStatus::Imported);
    QVERIFY(again.isEmpty());

    // With the public half alone, only the private keys are new: the certificate stays.
    QTemporaryDir other;
    const auto otherHome = GnupgFixture::emptyHome(other);
    const auto cleanupOther = qScopeGuard([&] { GnupgFixture::killAgent(otherHome); });
    QCOMPARE(importPublicKey(runGpg(home, {"--armor", "--export", first}), first, otherHome).status, PgpImportStatus::Imported);
    QCOMPARE(importPrivateKeyring(bytes, expected, otherHome, {}, &again), PgpKeyringImportStatus::Imported);
    QCOMPARE(fingerprints(again), both);
    for (const auto& key : again)
        QCOMPARE(key.keepCertificate, key.fingerprint == first);
}

void OpenPgpKeyringTest::removalTakesExactlyTheAddedKeysWithoutPrompting()
{
    QTemporaryDir target;
    const auto home = GnupgFixture::emptyHome(target);
    const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });
    // A pinentry that leaves a mark: a real one would wait for the user.
    QFile pinentry(home + "/pinentry"), config(home + "/gpg-agent.conf");
    QVERIFY(pinentry.open(QIODevice::WriteOnly) && config.open(QIODevice::WriteOnly));
    pinentry.write("#!/bin/sh\ntouch '" + home.toUtf8() + "/asked'\nexit 1\n");
    pinentry.close();
    QVERIFY(pinentry.setPermissions(QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    config.write("pinentry-program " + home.toUtf8() + "/pinentry\n");
    config.close();
    runGpg(home, {"--passphrase", "", "--quick-generate-key", "Mine <mine@example.test>", "default", "default", "never"});
    const auto mine = GnupgFixture::firstFingerprint(home, "mine@example.test");
    const int mineFiles = secretKeyFiles(home);

    QList<AddedPgpKey> added;
    QCOMPARE(importPrivateKeyring(SecureBytes(encoded(m_ring)), snapshot(m_ring), home, {}, &added), PgpKeyringImportStatus::Imported);
    QCOMPARE(added.size(), 2);
    QVERIFY(secretKeyFiles(home) > mineFiles);
    GnupgFixture::killAgent(home); // removal starts its own
    QCOMPARE(removeAddedKeys(added, home), PgpKeyRemoval::Removed);
    QVERIFY(!QFile::exists(home + "/asked"));
    QCOMPARE(GnupgFixture::fingerprintsIn(home), QStringList{mine});
    QCOMPARE(secretKeyFiles(home), mineFiles);
    QCOMPARE(removeAddedKeys(added, home), PgpKeyRemoval::Removed); // already gone

    // Without the public keyring (Flatpak) the agent's copies still go.
    QCOMPARE(importPrivateKeyring(SecureBytes(encoded(m_ring)), snapshot(m_ring), home), PgpKeyringImportStatus::Imported);
    GnupgFixture::killAgent(home);
    QVERIFY(QFile::remove(home + "/pubring.kbx"));
    QCOMPARE(removeAddedKeys(added, home), PgpKeyRemoval::Removed);
    QCOMPARE(secretKeyFiles(home), mineFiles);
}

void OpenPgpKeyringTest::removalKeepsAKeyWithAnotherSecretSubkey()
{
    QTemporaryDir target;
    const auto home = GnupgFixture::emptyHome(target);
    const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });
    QList<AddedPgpKey> added;
    QCOMPARE(importPrivateKeyring(SecureBytes(encoded(m_ring)), snapshot(m_ring), home, {}, &added), PgpKeyringImportStatus::Imported);
    const int imported = secretKeyFiles(home);
    runGpg(home, {"--passphrase", "", "--quick-add-key", added[0].fingerprint, "ed25519", "sign", "never"});
    QCOMPARE(secretKeyFiles(home), imported + 1);
    QCOMPARE(removeAddedKeys(added, home), PgpKeyRemoval::Kept);
    QCOMPARE(GnupgFixture::fingerprintsIn(home), QStringList{added[0].fingerprint});
    QCOMPARE(secretKeyFiles(home), int(added[0].keygrips.size()) + 1);
}

// The user built another certificate on the same private key material.
void OpenPgpKeyringTest::removalKeepsAPrivateKeyAnotherCertificateUses()
{
    QTemporaryDir target;
    const auto home = GnupgFixture::emptyHome(target);
    const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });
    QList<AddedPgpKey> added;
    QCOMPARE(importPrivateKeyring(SecureBytes(encoded(m_ring)), snapshot(m_ring), home, {}, &added), PgpKeyringImportStatus::Imported);
    QCOMPARE(added.size(), 2);
    const int imported = secretKeyFiles(home);
    runGpg(home, {"--full-generate-key"}, "%no-protection\nKey-Type: EDDSA\nKey-Grip: " + added[0].keygrips[0].toLatin1()
               + "\nName-Email: reused@example.test\nExpire-Date: 0\n%commit\n");
    const auto reused = GnupgFixture::firstFingerprint(home, "reused@example.test");
    QVERIFY(!reused.isEmpty() && reused != added[0].fingerprint);
    QCOMPARE(secretKeyFiles(home), imported); // the same key, not a new one
    const auto signs = [&] { return !runGpg(home, {"--local-user", reused, "--armor", "--detach-sign"}, "text").isEmpty(); };
    QVERIFY(signs());

    QCOMPARE(removeAddedKeys(added, home), PgpKeyRemoval::Kept);
    QVERIFY(signs());
    // The one key stays complete; the other, which nothing shares, is gone.
    QCOMPARE(secretKeyFiles(home), int(added[0].keygrips.size()));
    QStringList left{added[0].fingerprint, reused};
    left.sort();
    auto held = GnupgFixture::fingerprintsIn(home);
    held.sort();
    QCOMPARE(held, left);

    // Both on the list. While one of them stays, so does what they share.
    const QString grip = added[0].keygrips[0];
    runGpg(home, {"--passphrase", "", "--quick-add-key", reused, "ed25519", "sign", "never"});
    QCOMPARE(removeAddedKeys({added[0], {reused, {grip}}}, home), PgpKeyRemoval::Kept);
    QVERIFY(signs());
    QCOMPARE(secretKeyFiles(home), int(added[0].keygrips.size()) + 1);
    // Nobody else uses it: both go.
    runGpg(home, {"--delete-secret-and-public-key", reused});
    QCOMPARE(secretKeyFiles(home), int(added[0].keygrips.size()) - 1);
    QCOMPARE(removeAddedKeys({added[0]}, home), PgpKeyRemoval::Removed);
    QCOMPARE(secretKeyFiles(home), 0);
    QVERIFY(GnupgFixture::fingerprintsIn(home).isEmpty());
}

// A Flatpak with the computer's agent: the user's own keyring is elsewhere, and one of its
// certificates uses the same private key. This keyring can't see it, so nothing may go.
void OpenPgpKeyringTest::theComputersAgentKeepsAKeyAnotherKeyringUses()
{
    QTemporaryDir target, other;
    const auto home = GnupgFixture::emptyHome(target);
    const auto cleanup = qScopeGuard([&] {
        useAgentAnswer(std::nullopt);
        GnupgFixture::killAgent(home);
    });
    QList<AddedPgpKey> added;
    QCOMPARE(importPrivateKeyring(SecureBytes(encoded(m_ring)), snapshot(m_ring), home, {}, &added), PgpKeyringImportStatus::Imported);
    const int imported = secretKeyFiles(home);
    // Its certificate is only in the other keyring; its private key is in the one agent.
    const QString keyring = other.filePath("pubring.kbx");
    const QStringList there{"--no-default-keyring", "--keyring", keyring};
    runGpg(home, there + QStringList{"--full-generate-key"}, "%no-protection\nKey-Type: EDDSA\nKey-Grip: "
               + added[0].keygrips[0].toLatin1() + "\nName-Email: reused@example.test\nExpire-Date: 0\n%commit\n");
    QString reused;
    for (const QByteArray& line : runGpg(home, there + QStringList{"--with-colons", "--list-keys", "reused@example.test"}).split('\n'))
        if (line.startsWith("fpr:") && reused.isEmpty())
            reused = QString::fromLatin1(line.split(':').value(9));
    QVERIFY(!reused.isEmpty() && reused != added[0].fingerprint);
    QVERIFY(!GnupgFixture::fingerprintsIn(home).contains(reused));
    QCOMPARE(secretKeyFiles(home), imported);
    const auto signs = [&] {
        return !runGpg(home, there + QStringList{"--local-user", reused, "--armor", "--detach-sign"}, "text").isEmpty();
    };
    QVERIFY(signs());

    useAgentAnswer(false);
    QCOMPARE(removeAddedKeys(added, home), PgpKeyRemoval::KeptInAgent);
    QVERIFY(signs());
    QCOMPARE(secretKeyFiles(home), imported);
    QVERIFY(GnupgFixture::fingerprintsIn(home).contains(added[0].fingerprint));

    // What an agent that is the app's own would do: this keyring sees no other user, so it goes.
    useAgentAnswer(true);
    QCOMPARE(removeAddedKeys(added, home), PgpKeyRemoval::Removed);
    QVERIFY(!signs());
}

// The first shares with the second, the second with a certificate that isn't on the list:
// the second stays, and so must the first.
void OpenPgpKeyringTest::aKeyThatStaysKeepsWhatItSharesWithAnEarlierOne()
{
    QTemporaryDir target;
    const auto home = GnupgFixture::emptyHome(target);
    const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });
    QList<AddedPgpKey> added;
    QCOMPARE(importPrivateKeyring(SecureBytes(encoded(m_ring)), snapshot(m_ring), home, {}, &added), PgpKeyringImportStatus::Imported);
    const auto certificateUsing = [&](const QString& grip, const QString& email) {
        runGpg(home, {"--full-generate-key"}, "%no-protection\nKey-Type: EDDSA\nKey-Grip: " + grip.toLatin1()
                   + "\nName-Email: " + email.toLatin1() + "\nExpire-Date: 0\n%commit\n");
        return GnupgFixture::firstFingerprint(home, email);
    };
    AddedPgpKey second{certificateUsing(added[0].keygrips[0], "second@example.test"), {}};
    QVERIFY(!second.fingerprint.isEmpty());
    runGpg(home, {"--passphrase", "", "--quick-add-key", second.fingerprint, "ed25519", "sign", "never"});
    for (const auto& line : QString::fromUtf8(runGpg(home, {"--with-colons", "--with-keygrip", "--list-secret-keys", second.fingerprint})).split('\n'))
        if (line.startsWith("grp:"))
            second.keygrips.append(line.section(':', 9, 9));
    QCOMPARE(second.keygrips.size(), 2);
    QCOMPARE(second.keygrips[0], added[0].keygrips[0]);
    QVERIFY(!certificateUsing(second.keygrips[1], "third@example.test").isEmpty());

    const int files = secretKeyFiles(home);
    const auto held = GnupgFixture::fingerprintsIn(home);
    QCOMPARE(removeAddedKeys({added[0], second}, home), PgpKeyRemoval::Kept);
    QCOMPARE(secretKeyFiles(home), files);
    QCOMPARE(GnupgFixture::fingerprintsIn(home), held);
}

void OpenPgpKeyringTest::aFailedImportThatWroteNothingRecordsNothing()
{
    if (::geteuid() == 0)
        QSKIP("running as root: directory permissions do not apply");
    QTemporaryDir target;
    const auto home = GnupgFixture::emptyHome(target);
    const auto blocker = home + "/pubring.kbx.tmp"; // GnuPG writes the keyring through it
    const auto cleanup = qScopeGuard([&] { QDir().rmdir(blocker); GnupgFixture::killAgent(home); });
    const SecureBytes bytes(encoded(m_ring));
    int checks = 0;
    QList<AddedPgpKey> added;
    // The third check comes just before the first key goes into the keyring.
    const auto result = importPrivateKeyring(bytes, snapshot(m_ring), home, [&] {
        if (++checks == 3)
            QDir().mkdir(blocker);
        return true;
    }, &added);
    QDir().rmdir(blocker);
    QCOMPARE(result, PgpKeyringImportStatus::ImportFailed);
    QVERIFY(GnupgFixture::fingerprintsIn(home).isEmpty());
    QCOMPARE(secretKeyFiles(home), 0);
    QVERIFY(added.isEmpty());

    // The user then imports the key: removing what was recorded leaves it.
    QCOMPARE(importPrivateKeyring(bytes, snapshot(m_ring), home), PgpKeyringImportStatus::Imported);
    const int held = secretKeyFiles(home);
    QVERIFY(held > 0);
    QCOMPARE(removeAddedKeys(added, home), PgpKeyRemoval::Removed);
    QCOMPARE(secretKeyFiles(home), held);

    // The certificate arrives, the private keys don't: what was written stays recorded.
    QTemporaryDir second;
    const auto other = GnupgFixture::emptyHome(second);
    const auto otherKeys = other + "/private-keys-v1.d";
    const auto readOnly = QFileDevice::ReadOwner | QFileDevice::ExeOwner;
    const auto writable = readOnly | QFileDevice::WriteOwner;
    const auto cleanupOther = qScopeGuard([&] {
        QFile::setPermissions(otherKeys, writable);
        GnupgFixture::killAgent(other);
    });
    // Started now: an agent starting during the import makes the folder writable again.
    QProcess::execute(QStringLiteral("gpgconf"), {"--homedir", other, "--launch", "gpg-agent"});
    checks = 0;
    const auto partial = importPrivateKeyring(bytes, snapshot(m_ring), other, [&] {
        if (++checks == 3)
            QFile::setPermissions(otherKeys, readOnly);
        return true;
    }, &added);
    QFile::setPermissions(otherKeys, writable);
    QCOMPARE(partial, PgpKeyringImportStatus::ImportFailed);
    QVERIFY(!GnupgFixture::fingerprintsIn(other).isEmpty());
    QCOMPARE(added.size(), 1);
}

void OpenPgpKeyringTest::aFailedRemovalCanBeRepeated()
{
    QTemporaryDir target;
    const auto home = GnupgFixture::emptyHome(target);
    const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });
    QList<AddedPgpKey> added;
    QCOMPARE(importPrivateKeyring(SecureBytes(encoded(m_ring)), snapshot(m_ring), home, {}, &added), PgpKeyringImportStatus::Imported);
    const auto keys = home + "/private-keys-v1.d";
    QVERIFY(QFile::setPermissions(keys, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    const auto result = removeAddedKeys(added, home);
    QVERIFY(QFile::setPermissions(keys, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    QCOMPARE(result, PgpKeyRemoval::Failed);
    QCOMPARE(GnupgFixture::fingerprintsIn(home).size(), 2); // the public halves wait for the secret ones
    QCOMPARE(removeAddedKeys(added, home), PgpKeyRemoval::Removed);
    QCOMPARE(secretKeyFiles(home), 0);
    QVERIFY(GnupgFixture::fingerprintsIn(home).isEmpty());
}

void OpenPgpKeyringTest::recordedTextNeverReachesTheAgentUnchecked()
{
    QTemporaryDir target;
    const auto home = GnupgFixture::emptyHome(target);
    const auto cleanup = qScopeGuard([&] { GnupgFixture::killAgent(home); });
    QList<AddedPgpKey> added;
    QCOMPARE(importPrivateKeyring(SecureBytes(encoded(m_ring)), snapshot(m_ring), home, {}, &added), PgpKeyringImportStatus::Imported);
    const int before = secretKeyFiles(home);
    // "--ttl <grip>" is a command the agent would answer.
    for (const QString& grip : {QString(), "--ttl " + added[0].keygrips[0], added[0].keygrips[0].left(39)})
        QCOMPARE(removeAddedKeys({{added[0].fingerprint, added[0].keygrips + QStringList{grip}}}, home), PgpKeyRemoval::Failed);
    QCOMPARE(removeAddedKeys({{added[0].fingerprint, {}}}, home), PgpKeyRemoval::Failed);
    QCOMPARE(removeAddedKeys({{QStringLiteral("test@example.test"), {QString(40, 'A')}}}, home), PgpKeyRemoval::Failed);
    QCOMPARE(secretKeyFiles(home), before);
}

// The Flatpak's own folder: whatever is imported, it is asked first, and again right
// before the write. Only an import into gpg's default home is the app's.
void OpenPgpKeyringTest::noKeyGoesIntoAnOpenAppFolder()
{
    QTemporaryDir target, dir;
    const auto home = GnupgFixture::emptyHome(target);
    const QByteArray previous = qgetenv("GNUPGHOME");
    qputenv("GNUPGHOME", home.toUtf8());
    const auto cleanup = qScopeGuard([&] {
        useAppKeyFolder({});
        GnupgFixture::killAgent(home);
        previous.isEmpty() ? qunsetenv("GNUPGHOME") : qputenv("GNUPGHOME", previous);
    });
    const SecureBytes bytes(encoded(m_ring));
    const auto expected = snapshot(m_ring);
    const auto member = m_ring["keys"].toArray()[0].toObject();
    const auto fingerprint = member["fingerprint"].toString();
    QTemporaryDir donor;
    const auto donorHome = GnupgFixture::emptyHome(donor);
    const auto cleanupDonor = qScopeGuard([&] { GnupgFixture::killAgent(donorHome); });
    QCOMPARE(importPrivateKeyring(bytes, expected, donorHome), PgpKeyringImportStatus::Imported);
    const auto publicKey = runGpg(donorHome, {"--armor", "--export", fingerprint});

    const QString folder = appKeyFolderIn(dir.path()), elsewhere = dir.filePath("elsewhere");
    QVERIFY(QDir().mkpath(elsewhere) && QDir().mkpath(QFileInfo(folder).path()) && QFile::link(elsewhere, folder));
    useAppKeyFolder(folder, folder);
    QCOMPARE(importPublicKey(publicKey, fingerprint).status, PgpImportStatus::KeyFolderOpen);
    QCOMPARE(importPrivateKey(SecureBytes(member["privateKey"].toString().toUtf8()), fingerprint).status, PgpImportStatus::KeyFolderOpen);
    QCOMPARE(importPrivateKeyring(bytes, expected), PgpKeyringImportStatus::KeyFolderOpen);
    QVERIFY(GnupgFixture::fingerprintsIn(home).isEmpty());

    // Closed when it began, opened while the keys were being checked.
    QVERIFY(QFile::remove(folder) && makeAppKeyFolder(dir.path()) == folder);
    const auto swap = [&] {
        QDir(folder).removeRecursively();
        return QFile::exists(folder) || QFile::link(elsewhere, folder);
    };
    QCOMPARE(importPrivateKeyring(bytes, expected, {}, swap), PgpKeyringImportStatus::ImportFailed);
    QVERIFY(GnupgFixture::fingerprintsIn(home).isEmpty());

    QVERIFY(QFile::remove(folder) && makeAppKeyFolder(dir.path()) == folder);
    QCOMPARE(importPrivateKeyring(bytes, expected), PgpKeyringImportStatus::Imported);
    QCOMPARE(GnupgFixture::fingerprintsIn(home).size(), 2);
}

// The same order as for the secret store: an import waits for an erase, and after it none
// is taken until this session may enroll again.
void OpenPgpKeyringTest::noKeyArrivesAfterAnErase()
{
    QTemporaryDir target;
    const auto home = GnupgFixture::emptyHome(target);
    const QByteArray previous = qgetenv("GNUPGHOME");
    qputenv("GNUPGHOME", home.toUtf8());
    const auto cleanup = qScopeGuard([&] {
        allowGoPgpKeys();
        GnupgFixture::killAgent(home);
        previous.isEmpty() ? qunsetenv("GNUPGHOME") : qputenv("GNUPGHOME", previous);
    });
    const SecureBytes bytes(encoded(m_ring));
    const auto expected = snapshot(m_ring);

    PgpKeyringImportStatus late{};
    std::thread import;
    {
        MailKeyGate erase;
        import = std::thread([&] { late = importPrivateKeyring(bytes, expected); });
        std::this_thread::sleep_for(std::chrono::seconds(2)); // far longer than an import takes
        QVERIFY(GnupgFixture::fingerprintsIn(home).isEmpty());
        erase.refuseKeys();
    }
    import.join();
    QCOMPARE(late, PgpKeyringImportStatus::ImportFailed);
    QVERIFY(GnupgFixture::fingerprintsIn(home).isEmpty());

    allowGoPgpKeys();
    QCOMPARE(importPrivateKeyring(bytes, expected), PgpKeyringImportStatus::Imported);
}

QTEST_GUILESS_MAIN(OpenPgpKeyringTest)
#include "OpenPgpKeyringTest.moc"
