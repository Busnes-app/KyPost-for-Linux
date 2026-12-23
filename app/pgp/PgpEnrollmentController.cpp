#include "pgp/PgpEnrollmentController.h"
#include "stores/SettingsStore.h"

#include "domain/PairingStore.h"
#include "net/HttpClient.h"
#include "net/NetworkExecutor.h"
#include "net/PgpBootstrapClient.h"
#include "net/PgpDeviceEnrollmentClient.h"
#include "pgp/GoPgpBackend.h"
#include "pgp/KeyFolderText.h"
#include "pgp/OpenPgpKeyImporter.h"

#include <KLocalizedString>

#include <QDateTime>

struct PgpEnrollmentController::StartResult
{
    enum Failure { None, Network, NotClientProtected, PublishFailed } failure = None;
    QString fingerprint;
};

namespace {
struct ImportResult
{
    PgpKeyringImportStatus imported = PgpKeyringImportStatus::EngineUnavailable;
    QList<AddedPgpKey> added;
    bool enrollmentStateReported = false;
};

bool importSucceeded(PgpKeyringImportStatus status)
{
    return status == PgpKeyringImportStatus::Imported || status == PgpKeyringImportStatus::Unchanged;
}

QString keyRemovalFailed()
{
    return i18n("The mail key could not be removed from this computer. The pairing itself is gone.");
}
}

PgpEnrollmentController::PgpEnrollmentController(PairingStore& pairingStore, SettingsStore& settingsStore,
                                                 NetworkExecutor& executor, QObject* parent)
    : QObject(parent), m_pairingStore(pairingStore), m_settingsStore(settingsStore), m_executor(executor)
{
    m_pollTimer.setInterval(3000);
    m_pollTimer.setSingleShot(true);
    connect(&m_pollTimer, &QTimer::timeout, this, &PgpEnrollmentController::poll);
    m_codeTimer.setInterval(1000);
    connect(&m_codeTimer, &QTimer::timeout, this, &PgpEnrollmentController::refreshCode);
    pairingMayHaveChanged();
    if (canRetryKeyRemoval())
        m_keyRemovalStatus = keyRemovalFailed();
}

void PgpEnrollmentController::setState(State state, const QString& status)
{
    m_state = state;
    m_status = status;
    emit changed();
}

void PgpEnrollmentController::start()
{
    if (busy())
        return;
    cancel();
    const std::optional<DevicePairing> pairing = m_pairingStore.load();
    if (!pairing.has_value() || pairing->deviceSecret.isEmpty()) {
        finishWithFailure(i18n("Pair and unlock %1 before enrolling this device.", QStringLiteral(KY_BRAND_NAME)));
        return;
    }
    if (!gnupgMayTakeKeys()) {
        finishWithFailure(keyFolderOpenText());
        return;
    }
    if (!m_crypto.generate()) {
        finishWithFailure(i18n("Could not create this device's enrollment key."));
        return;
    }
    m_serverBaseUrl = QUrl(pairing->serverBaseUrl);
    m_auth = RelayAuth{pairing->deviceId, pairing->deviceSecret};
    m_identity = identityOf(*pairing);
    m_subscriberId = pairing->subscriberId;
    m_serverBaseText = pairing->serverBaseUrl;
    const QByteArray publicKey = m_crypto.publicKeyBase64();
    setState(Starting, i18n("Publishing this device's enrollment key…"));
    m_executor.run(
        this,
        [url = m_serverBaseUrl, auth = m_auth, publicKey](HttpClient& http) {
            StartResult out;
            const PgpBootstrapResult bootstrap = PgpBootstrapClient(http).fetch(url, auth);
            if (!bootstrap.ok) { out.failure = StartResult::Network; return out; }
            if (bootstrap.protection != QStringLiteral("client") || bootstrap.fingerprint.isEmpty()) {
                out.failure = StartResult::NotClientProtected;
                return out;
            }
            out.fingerprint = bootstrap.fingerprint;
            const DeviceEnrollmentCallResult published =
                PgpDeviceEnrollmentClient(http).publishKey(url, auth, publicKey);
            if (published.status != DeviceEnrollmentCallStatus::Ok)
                out.failure = StartResult::PublishFailed;
            return out;
        },
        [this, attempt = m_attempt](const StartResult& result) {
            if (attempt != m_attempt)
                return;
            if (!m_pairingStore.stillCurrent(m_identity)) {
                cancel();
                return;
            }
            if (result.failure != StartResult::None) {
                const QString message = result.failure == StartResult::NotClientProtected
                    ? i18n("This account does not use a client-protected OpenPGP key.")
                    : i18n("The enrollment key could not be published.");
                finishWithFailure(message);
                return;
            }
            m_fingerprint = result.fingerprint;
            m_pollWindow.start();
            refreshCode();
            m_codeTimer.start();
            setState(Waiting, i18n("In webmail, open Security → Devices, choose this device, and enter the code shown here."));
            poll();
        });
}

void PgpEnrollmentController::refreshCode()
{
    if (!m_crypto.isReady())
        return;
    const QString code = formatEnrollmentCode(m_crypto.verificationCode(
        m_auth.deviceId, QDateTime::currentSecsSinceEpoch() / 120));
    if (code != m_code) {
        m_code = code;
        emit changed();
    }
}

void PgpEnrollmentController::poll()
{
    if (m_state != Waiting)
        return;
    if (m_pollWindow.elapsed() >= kPollWindowMs) {
        m_pollTimer.stop();
        m_codeTimer.stop();
        setState(TimedOut, i18n("No envelope arrived yet. Finish the webmail step, then check again."));
        return;
    }
    m_executor.run(
        this,
        [url = m_serverBaseUrl, auth = m_auth](HttpClient& http) {
            return PgpDeviceEnrollmentClient(http).fetchEnvelope(url, auth);
        },
        [this, attempt = m_attempt](const DeviceEnrollmentCallResult& result) {
            if (attempt != m_attempt)
                return;
            if (m_state != Waiting || !m_pairingStore.stillCurrent(m_identity)) {
                cancel();
                return;
            }
            if (result.status == DeviceEnrollmentCallStatus::NotFound
                || result.status == DeviceEnrollmentCallStatus::RateLimited
                || result.status == DeviceEnrollmentCallStatus::Failed) {
                m_pollTimer.start();
                return;
            }
            if (result.status != DeviceEnrollmentCallStatus::Ok) {
                finishWithFailure(i18n("This device is no longer authorised to fetch its envelope."));
                return;
            }
            // Open exactly the version the server recorded. A ring (5) is bound to
            // the delivered snapshot, which must name the identity bootstrap reported.
            const int version = result.version;
            if (version == 2 || version == 3) {
                finishWithFailure(i18n("The server sent a retired legacy enrollment format, which %1 no longer accepts. Update the mail server, then enroll this device again.", QStringLiteral(KY_BRAND_NAME)));
                return;
            }
            const bool ring = version == 5 || (version == 6 && result.keyring.has_value());
            PgpKeyringSnapshot expected;
            expected.activeFingerprint = m_fingerprint;
            if (ring)
                expected = result.keyring.value_or(PgpKeyringSnapshot{});
            SecureBytes privateKey;
            if (expected.activeFingerprint == m_fingerprint)
                privateKey = m_crypto.openDelivery(result.envelope, version, m_auth.deviceId, m_fingerprint);
            m_crypto.clear();
            m_pollTimer.stop();
            m_codeTimer.stop();
            m_code.clear();
            if (privateKey.isEmpty()) {
                finishWithFailure(i18n("The envelope was not sealed for this device or this OpenPGP identity."));
                return;
            }
            setState(Importing, i18n("Saving the OpenPGP keys securely…"));
            m_executor.run(
                this,
                [key = std::move(privateKey), version, ring, expected, cancelled = m_importCancelled,
                 url = m_serverBaseUrl, auth = m_auth,
                 account = goPgpAccount(m_subscriberId, m_serverBaseText)](HttpClient& http) mutable {
                    const GoPgpAccountScope scope(account);
                    ImportResult importResult;
                    importResult.imported = importDeviceDelivery(version, key, expected, {},
                                                                 [cancelled] { return !cancelled->load(); }, &importResult.added);
                    key.clear();
                    if (importSucceeded(importResult.imported)) {
                        const PgpDeviceEnrollmentClient client(http);
                        importResult.enrollmentStateReported =
                            (ring ? client.acknowledgeKeyring(url, auth, version, expected)
                                  : client.reportState(url, auth, true)).status
                            == DeviceEnrollmentCallStatus::Ok;
                    }
                    return importResult;
                },
                [this, attempt = m_attempt, ring, generation = expected.materialGeneration, identity = m_identity,
                 subscriberId = m_subscriberId, serverBase = m_serverBaseText](const ImportResult& importResult) {
                    // Also after a failed or cancelled import, which may have
                    // added some of the keys. Unrecorded keys stay.
                    if (!importResult.added.isEmpty() && m_pairingStore.stillCurrent(identity)
                        && !m_settingsStore.recordAddedPgpKeys(subscriberId, serverBase, importResult.added))
                        qWarning("PgpEnrollmentController: could not record which keys were added to GnuPG");
                    if (attempt != m_attempt)
                        return;
                    if (!m_pairingStore.stillCurrent(m_identity)) {
                        cancel();
                        return;
                    }
                    if (importSucceeded(importResult.imported)) {
                        // A converted account's relay refuses a client-encrypted
                        // send that does not assert this (requireCurrentGeneration).
                        if (ring && !m_settingsStore.setPgpMaterialGeneration(m_subscriberId, m_serverBaseText, generation))
                            qWarning("PgpEnrollmentController: could not record the enrolled key generation");
                        setState(Enrolled, importResult.enrollmentStateReported
                            ? i18n("This device can now read encrypted mail with your OpenPGP keys.")
                            : i18n("The key was imported, but %1 could not update the device status on the server.", QStringLiteral(KY_BRAND_NAME)));
                        emit enrolled();
                    } else {
                        switch (importResult.imported) {
                        case PgpKeyringImportStatus::EngineUnavailable:
                            finishWithFailure(i18n("GnuPG is not available on this computer."));
                            break;
                        case PgpKeyringImportStatus::KeyFolderOpen:
                            finishWithFailure(keyFolderOpenText());
                            break;
                        case PgpKeyringImportStatus::UnsupportedRevocationCertificate:
                            finishWithFailure(i18n("Your keyring includes an unpublished revocation certificate, which %1 cannot import. Nothing was imported.", QStringLiteral(KY_BRAND_NAME)));
                            break;
                        case PgpKeyringImportStatus::ImportFailed:
                        case PgpKeyringImportStatus::Cancelled:
                            finishWithFailure(i18n("The complete keyring could not be saved securely. Unlock the system keyring and enroll again."));
                            break;
                        default:
                            finishWithFailure(i18n("The OpenPGP keyring was rejected or could not be saved securely."));
                        }
                    }
                });
        });
}

void PgpEnrollmentController::checkAgain()
{
    if (m_state != TimedOut || !m_crypto.isReady())
        return;
    m_pollWindow.restart();
    refreshCode();
    m_codeTimer.start();
    setState(Waiting, i18n("Checking for the envelope sealed by webmail…"));
    poll();
}

void PgpEnrollmentController::finishWithFailure(const QString& status)
{
    m_pollTimer.stop();
    m_codeTimer.stop();
    m_crypto.clear();
    m_code.clear();
    setState(Failed, status);
}

void PgpEnrollmentController::cancel()
{
    ++m_attempt;
    m_importCancelled->store(true);
    m_importCancelled = std::make_shared<std::atomic_bool>(false);
    m_pollTimer.stop();
    m_codeTimer.stop();
    m_crypto.clear();
    m_code.clear();
    m_fingerprint.clear();
    m_identity = {};
    m_state = Idle;
    m_status.clear();
    emit changed();
}

void PgpEnrollmentController::pairingMayHaveChanged()
{
    if (m_state != Idle && !m_pairingStore.stillCurrent(m_identity))
        cancel();
    // Whatever is paired now may use the key a failed removal left behind.
    const std::optional<DevicePairing> pairing = m_pairingStore.load();
    if (!pairing.has_value())
        return;
    if (m_settingsStore.pgpKeyRemovalRequest()) {
        m_settingsStore.forgetAddedPgpKeys();
        setKeyRemovalStatus({});
    }
    if (m_removeOnceReplaced && *m_removeOnceReplaced != std::pair(pairing->subscriberId, pairing->serverBaseUrl)) {
        const auto [subscriberId, server] = *std::exchange(m_removeOnceReplaced, std::nullopt);
        const auto keys = m_settingsStore.addedPgpKeys(subscriberId, server);
        // Dropped first: whatever the new account enrolls is recorded in its place.
        m_settingsStore.forgetAddedPgpKeys();
        removeKeys({subscriberId, server, keys}, /*replaced=*/true);
    }
}

void PgpEnrollmentController::setKeyRemovalStatus(const QString& status)
{
    m_keyRemovalStatus = status;
    emit keyRemovalChanged();
}

bool PgpEnrollmentController::canRetryKeyRemoval() const
{
    return !m_removingKey && m_settingsStore.pgpKeyRemovalRequest().has_value();
}

bool PgpEnrollmentController::canRemoveAccountKey()
{
    m_askedAbout.reset();
    const std::optional<DevicePairing> pairing = m_pairingStore.load();
    if (!pairing.has_value())
        return false;
    const QString account = goPgpAccount(pairing->subscriberId, pairing->serverBaseUrl);
    if (m_settingsStore.addedPgpKeys(pairing->subscriberId, pairing->serverBaseUrl).isEmpty()
        && !goPgpAccountHasPrivateKey(account).value_or(false))
        return false;
    m_askedAbout = {pairing->subscriberId, pairing->serverBaseUrl};
    return true;
}

void PgpEnrollmentController::unpaired(bool removeKey)
{
    m_removeOnceReplaced.reset();
    const auto asked = std::exchange(m_askedAbout, std::nullopt);
    if (!removeKey || !asked) {
        m_settingsStore.forgetAddedPgpKeys();
        return;
    }
    m_settingsStore.requestPgpKeyRemoval(asked->first, asked->second);
    retryKeyRemoval();
}

void PgpEnrollmentController::replacing(bool removeKey)
{
    m_removeOnceReplaced = removeKey ? m_askedAbout : std::nullopt;
}

void PgpEnrollmentController::retryKeyRemoval()
{
    // The pairing check repeats pairingMayHaveChanged()'s: never delete a key in use.
    if (!canRetryKeyRemoval() || m_pairingStore.load().has_value())
        return;
    removeKeys(*m_settingsStore.pgpKeyRemovalRequest(), /*replaced=*/false);
}

void PgpEnrollmentController::removeKeys(const SettingsStore::PgpKeyRemovalRequest& request, bool replaced)
{
    m_removingKey = true;
    setKeyRemovalStatus(i18n("Removing the mail key from this computer…"));
    m_executor.run(
        this,
        [keys = request.keys, account = goPgpAccount(request.subscriberId, request.serverBaseUrl)](HttpClient&) {
            const PgpKeyRemoval fromGnupg = removeAddedKeys(keys);
            return removeGoPgpAccountKeys(account) ? fromGnupg : PgpKeyRemoval::Failed;
        },
        [this, replaced](PgpKeyRemoval removal) {
            m_removingKey = false;
            if (removal != PgpKeyRemoval::Failed && !replaced)
                m_settingsStore.forgetAddedPgpKeys();
            setKeyRemovalStatus(removal == PgpKeyRemoval::Failed
                ? (replaced ? i18n("The previous account's mail key could not be removed, so it stays on this computer.")
                            : keyRemovalFailed())
                : removal == PgpKeyRemoval::Kept
                ? i18n("The mail key was changed after %1 added it, so it stays in GnuPG as your own key.", QStringLiteral(KY_BRAND_NAME))
                : i18n("The mail key was removed from this computer."));
            pairingMayHaveChanged();
        });
}
