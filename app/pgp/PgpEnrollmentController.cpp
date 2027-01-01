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

#include <algorithm>

#include <QDateTime>

struct PgpEnrollmentController::StartResult
{
    enum Failure { None, Network, NotClientProtected, PublishFailed } failure = None;
    QString fingerprint;
};

namespace {
// Whether a finished run had all of request's keys.
bool handled(const QList<SettingsStore::PgpKeyRemovalRequest>& done, const SettingsStore::PgpKeyRemovalRequest& request)
{
    for (const auto& run : done) {
        if (run.subscriberId != request.subscriberId || run.serverBaseUrl != request.serverBaseUrl)
            continue;
        return std::all_of(request.keys.begin(), request.keys.end(), [&run](const AddedPgpKey& key) {
            return std::any_of(run.keys.begin(), run.keys.end(), [&key](const AddedPgpKey& gone) {
                return gone.fingerprint.compare(key.fingerprint, Qt::CaseInsensitive) == 0;
            });
        });
    }
    return false;
}

QString importFailureText(PgpKeyringImportStatus imported)
{
    switch (imported) {
    case PgpKeyringImportStatus::EngineUnavailable:
        return i18n("GnuPG is not available on this computer.");
    case PgpKeyringImportStatus::KeyFolderOpen:
        return keyFolderOpenText();
    case PgpKeyringImportStatus::UnsupportedRevocationCertificate:
        return i18n("Your keyring includes an unpublished revocation certificate, which %1 cannot import. Nothing was imported.", QStringLiteral(KY_BRAND_NAME));
    case PgpKeyringImportStatus::ImportFailed:
    case PgpKeyringImportStatus::Cancelled:
        return i18n("The complete keyring could not be saved securely. Unlock the system keyring and enroll again.");
    default:
        return i18n("The OpenPGP keyring was rejected or could not be saved securely.");
    }
}
struct ImportResult
{
    PgpKeyringImportStatus imported = PgpKeyringImportStatus::EngineUnavailable;
    QList<AddedPgpKey> added;
};

bool importSucceeded(PgpKeyringImportStatus status)
{
    return status == PgpKeyringImportStatus::Imported || status == PgpKeyringImportStatus::Unchanged;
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
    showPendingRemoval();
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
            // An earlier account's removal must not take a key this one is about to use.
            if (!keepKeysInUse(expected.keyFingerprints + QStringList{expected.activeFingerprint, expected.activeV4, expected.activeV6})) {
                finishWithFailure(i18n("%1's settings could not be saved, so nothing was imported. Free some disk space and enroll again.", QStringLiteral(KY_BRAND_NAME)));
                return;
            }
            setState(Importing, i18n("Saving the OpenPGP keys securely…"));
            m_executor.run(
                this,
                [key = std::move(privateKey), version, expected, cancelled = m_importCancelled,
                 account = goPgpAccount(m_subscriberId, m_serverBaseText)](HttpClient&) mutable {
                    const GoPgpAccountScope scope(account);
                    ImportResult importResult;
                    importResult.imported = importDeviceDelivery(version, key, expected, {},
                                                                 [cancelled] { return !cancelled->load(); }, &importResult.added);
                    key.clear();
                    return importResult; // recorded before the server is told (below): the app can stop
                },
                [this, attempt = m_attempt, ring, version, expected, url = m_serverBaseUrl, auth = m_auth,
                 generation = expected.materialGeneration, identity = m_identity,
                 subscriberId = m_subscriberId, serverBase = m_serverBaseText,
                 lateKeysGo = m_lateKeysGo](const ImportResult& importResult) {
                    // Also after a failed or cancelled import, which may have
                    // added some of the keys. Keys added for a replaced account stay.
                    const bool unrecorded = !importResult.added.isEmpty() && m_pairingStore.stillCurrent(identity)
                        && !m_settingsStore.recordAddedPgpKeys(subscriberId, serverBase, importResult.added);
                    // Nothing could offer to remove them later, so they go now. The
                    // enrollment ends only once that ran, and says what happened.
                    if (unrecorded)
                        m_executor.run(this, [added = importResult.added](HttpClient&) { return removeAddedKeys(added); },
                                       [this, attempt, imported = importResult.imported](PgpKeyRemoval removal) {
                                           if (removal != PgpKeyRemoval::Removed)
                                               qWarning("PgpEnrollmentController: unrecorded keys could not be removed from GnuPG");
                                           if (attempt != m_attempt)
                                               return;
                                           if (!importSucceeded(imported))
                                               finishWithFailure(importFailureText(imported));
                                           else
                                               finishWithFailure(removal == PgpKeyRemoval::Removed
                                               ? i18n("%1's settings could not be saved, so the imported keys were taken out again. Free some disk space and enroll again.", QStringLiteral(KY_BRAND_NAME))
                                               : i18n("%1's settings could not be saved, and the imported keys could not be taken out of GnuPG. They stay there as your own keys. Free some disk space and enroll again.", QStringLiteral(KY_BRAND_NAME)));
                                       });
                    // Unpaired or replaced meanwhile, with the account's key to go: these go too.
                    if (!importResult.added.isEmpty() && *lateKeysGo && !m_pairingStore.stillCurrent(identity))
                        removeLateKeys(subscriberId, serverBase, importResult.added);
                    if (attempt != m_attempt)
                        return;
                    if (!m_pairingStore.stillCurrent(m_identity)) {
                        cancel();
                        return;
                    }
                    if (unrecorded) {
                        return; // still Importing: the removal above ends it
                    } else if (importSucceeded(importResult.imported)) {
                        // A converted account's relay refuses a client-encrypted
                        // send that does not assert this (requireCurrentGeneration).
                        if (ring && !m_settingsStore.setPgpMaterialGeneration(m_subscriberId, m_serverBaseText, generation))
                            qWarning("PgpEnrollmentController: could not record the enrolled key generation");
                        m_executor.run(
                            this,
                            [ring, version, expected, url, auth](HttpClient& http) {
                                const PgpDeviceEnrollmentClient client(http);
                                return (ring ? client.acknowledgeKeyring(url, auth, version, expected)
                                             : client.reportState(url, auth, true)).status
                                    == DeviceEnrollmentCallStatus::Ok;
                            },
                            [this, attempt](bool reported) {
                                if (attempt != m_attempt)
                                    return;
                                if (!m_pairingStore.stillCurrent(m_identity)) {
                                    cancel();
                                    return;
                                }
                                setState(Enrolled, reported
                                    ? i18n("This device can now read encrypted mail with your OpenPGP keys.")
                                    : i18n("The key was imported, but %1 could not update the device status on the server.", QStringLiteral(KY_BRAND_NAME)));
                                emit enrolled();
                            });
                    } else {
                        finishWithFailure(importFailureText(importResult.imported));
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
    m_lateKeysGo = std::make_shared<bool>(false);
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
    const std::optional<DevicePairing> pairing = m_pairingStore.load();
    if (!pairing.has_value())
        return;
    // Not saved, it is dropped again at the next start, before anything could be removed.
    (void)keepKeysInUse();
    if (m_removeOnceReplaced && *m_removeOnceReplaced != std::pair(pairing->subscriberId, pairing->serverBaseUrl))
        requestKeyRemoval(*std::exchange(m_removeOnceReplaced, std::nullopt));
    else
        showPendingRemoval(); // it is now the previous account's
}

bool PgpEnrollmentController::keepKeysInUse(const QStringList& fingerprints)
{
    const PairingStore::LoadResult loaded = m_pairingStore.loadChecked();
    if (loaded.status == PairingStore::LoadStatus::Unreadable)
        return false; // a pairing that cannot be read may be the one a request names
    const std::optional<DevicePairing>& pairing = loaded.pairing;
    if (!pairing.has_value())
        return true;
    bool changed = false, gone = false, unrecorded = false;
    QList<SettingsStore::PgpKeyRemovalRequest> kept;
    for (SettingsStore::PgpKeyRemovalRequest request : m_settingsStore.pgpKeyRemovalRequests()) {
        if (request.subscriberId == pairing->subscriberId && request.serverBaseUrl == pairing->serverBaseUrl) {
            bool removed = false;
            if (m_removingKey && m_removal) {
                QMutexLocker hold(&m_removal->lock);
                removed = m_removal->ran;
                if (!removed) {
                    m_removal->calledOff = true;
                    m_removeAgain = true; // the other accounts' keys still go
                }
            }
            // The pairing stayed after unpairing() saved this: the keys are the account's again.
            // Unrecorded, the request stays: it is the only thing that still names the keys.
            if (!removed && !request.keys.isEmpty()
                && !m_settingsStore.recordAddedPgpKeys(request.subscriberId, request.serverBaseUrl, request.keys)) {
                unrecorded = true;
                kept.append(request);
                continue;
            }
            gone |= removed;
            changed = true;
            continue;
        }
        QList<AddedPgpKey> keys;
        for (const AddedPgpKey& key : request.keys)
            if (!fingerprints.contains(key.fingerprint, Qt::CaseInsensitive))
                keys.append(key);
        if (keys.size() != request.keys.size()) {
            changed = true;
            request.keys = keys;
            if (keys.isEmpty()
                && !goPgpAccountHasPrivateKey(goPgpAccount(request.subscriberId, request.serverBaseUrl)).value_or(true))
                continue; // nothing of that account is left to remove
        }
        kept.append(request);
    }
    if (!changed)
        return !unrecorded;
    const bool saved = m_settingsStore.setPgpKeyRemovalRequests(kept) && !unrecorded;
    if (gone)
        setKeyRemovalStatus(i18n("The mail key was removed from this computer before the account was paired again. Enroll this device again to read encrypted mail."));
    else if (kept.isEmpty())
        setKeyRemovalStatus({});
    return saved;
}

void PgpEnrollmentController::setKeyRemovalStatus(const QString& status)
{
    m_keyRemovalStatus = status;
    emit keyRemovalChanged();
}

bool PgpEnrollmentController::canRetryKeyRemoval() const
{
    return !m_removingKey && !m_settingsStore.pgpKeyRemovalRequests().isEmpty();
}

bool PgpEnrollmentController::canRemoveAccountKey()
{
    m_askedAbout.reset();
    m_keysStayInGnupg = false;
    (void)keepKeysInUse(); // a replacement that did not happen gives the keys back
    const std::optional<DevicePairing> pairing = m_pairingStore.load();
    if (!pairing.has_value())
        return false;
    const QString account = goPgpAccount(pairing->subscriberId, pairing->serverBaseUrl);
    const bool inGnupg = !m_settingsStore.addedPgpKeys(pairing->subscriberId, pairing->serverBaseUrl).isEmpty();
    m_keysStayInGnupg = inGnupg && !gnupgAgentIsTheApps();
    if ((!inGnupg || m_keysStayInGnupg) && !goPgpAccountHasPrivateKey(account).value_or(false))
        return false;
    m_askedAbout = {pairing->subscriberId, pairing->serverBaseUrl};
    return true;
}

void PgpEnrollmentController::removeKeysImportedLater(const std::optional<std::pair<QString, QString>>& account)
{
    // The latest answer counts: a refused ticked replacement, then an unticked unpair, keeps them.
    *m_lateKeysGo = m_state == Importing && account == std::pair(m_subscriberId, m_serverBaseText);
}

void PgpEnrollmentController::removeLateKeys(const QString& subscriberId, const QString& serverBase,
                                             const QList<AddedPgpKey>& added)
{
    auto requests = m_settingsStore.pgpKeyRemovalRequests();
    const auto request = std::find_if(requests.begin(), requests.end(), [&](const auto& pending) {
        return pending.subscriberId == subscriberId && pending.serverBaseUrl == serverBase;
    });
    if (request != requests.end())
        request->keys += added;
    else
        requests.append({subscriberId, serverBase, added});
    // Not saved, they go at once: a restart would forget them. The copy in memory still offers Try again.
    m_removeUnsaved = !m_settingsStore.setPgpKeyRemovalRequests(requests);
    m_removeAgain = m_removingKey;
    retryKeyRemoval();
}

bool PgpEnrollmentController::unpairing(bool removeKey)
{
    // On the disk before the pairing goes: the app can stop in between.
    if (!removeKey || !m_askedAbout
        || m_settingsStore.requestPgpKeyRemoval(m_askedAbout->first, m_askedAbout->second)) {
        removeKeysImportedLater(removeKey ? m_askedAbout : std::nullopt);
        return true;
    }
    setKeyRemovalStatus(i18n("The pairing was not removed: %1's settings could not be saved. Free some disk space and try again.", QStringLiteral(KY_BRAND_NAME)));
    return false;
}

void PgpEnrollmentController::unpaired(bool removeKey)
{
    m_removeOnceReplaced.reset();
    const auto asked = std::exchange(m_askedAbout, std::nullopt);
    if (!removeKey || !asked) {
        m_settingsStore.forgetAddedPgpKeys();
        return;
    }
    requestKeyRemoval(*asked);
}

bool PgpEnrollmentController::replacing(bool removeKey)
{
    m_removeOnceReplaced = removeKey ? m_askedAbout : std::nullopt;
    // On the disk before the pairing changes: the app can stop in between.
    if (!m_removeOnceReplaced
        || m_settingsStore.requestPgpKeyRemoval(m_removeOnceReplaced->first, m_removeOnceReplaced->second)) {
        removeKeysImportedLater(m_removeOnceReplaced);
        return true;
    }
    m_removeOnceReplaced = std::nullopt;
    setKeyRemovalStatus(i18n("The account was not replaced: %1's settings could not be saved. Free some disk space and try again.", QStringLiteral(KY_BRAND_NAME)));
    return false;
}

void PgpEnrollmentController::requestKeyRemoval(const std::pair<QString, QString>& account)
{
    // Not saved, retryKeyRemoval() tries that again and says so.
    (void)m_settingsStore.requestPgpKeyRemoval(account.first, account.second);
    m_removeAgain = m_removingKey;
    retryKeyRemoval();
}

void PgpEnrollmentController::showPendingRemoval()
{
    if (!canRetryKeyRemoval())
        return;
    switch (m_pairingStore.loadChecked().status) {
    case PairingStore::LoadStatus::Loaded:
        setKeyRemovalStatus(i18n("The previous account's mail key could not be removed. It is still on this computer."));
        break;
    case PairingStore::LoadStatus::Absent:
        setKeyRemovalStatus(i18n("The mail key could not be removed from this computer. The pairing itself is gone."));
        break;
    case PairingStore::LoadStatus::Unreadable:
        setKeyRemovalStatus(i18n("The mail key is still on this computer. Unlock the secret store and try again."));
        break;
    }
}

void PgpEnrollmentController::retryKeyRemoval()
{
    // Repeats pairingMayHaveChanged()'s check: never delete a key in use.
    if (m_pairingStore.loadChecked().status == PairingStore::LoadStatus::Unreadable) {
        setKeyRemovalStatus(i18n("The mail key was not removed: the pairing could not be read from the secret store. Unlock it and try again."));
        return;
    }
    (void)keepKeysInUse();
    // Only when keepKeysInUse() could not record them again: the paired account's keys never go.
    const std::optional<DevicePairing> pairing = m_pairingStore.load();
    const auto requested = m_settingsStore.pgpKeyRemovalRequests();
    if (pairing && std::ranges::any_of(requested, [&](const SettingsStore::PgpKeyRemovalRequest& request) {
            return request.subscriberId == pairing->subscriberId && request.serverBaseUrl == pairing->serverBaseUrl;
        })) {
        setKeyRemovalStatus(i18n("The mail key was not removed: %1's settings could not be saved. Free some disk space and try again.", QStringLiteral(KY_BRAND_NAME)));
        return;
    }
    if (!canRetryKeyRemoval())
        return;
    const auto requests = m_settingsStore.pgpKeyRemovalRequests();
    // On the disk before anything is deleted: the app can stop at any moment. Late keys that
    // could not be saved are the exception (removeLateKeys()).
    const bool saved = m_settingsStore.setPgpKeyRemovalRequests(requests);
    if (!std::exchange(m_removeUnsaved, false) && !saved) {
        setKeyRemovalStatus(i18n("The mail key was not removed: %1's settings could not be saved. Free some disk space and try again.", QStringLiteral(KY_BRAND_NAME)));
        return;
    }
    QList<AddedPgpKey> keys;
    QStringList accounts;
    for (const auto& request : requests) {
        keys += request.keys;
        accounts += goPgpAccount(request.subscriberId, request.serverBaseUrl);
    }
    m_removingKey = true;
    const auto gate = std::make_shared<RemovalGate>();
    m_removal = gate;
    setKeyRemovalStatus(i18n("Removing the mail key from this computer…"));
    m_executor.run(
        this,
        [keys, accounts, gate](HttpClient&) {
            QMutexLocker hold(&gate->lock);
            if (gate->calledOff)
                return PgpKeyRemoval::Failed; // m_removeAgain is set: it runs again with what is left
            gate->ran = true;
            PgpKeyRemoval removal = removeAddedKeys(keys);
            for (const QString& account : accounts)
                if (!removeGoPgpAccountKeys(account))
                    removal = PgpKeyRemoval::Failed;
            return removal;
        },
        [this, requests](PgpKeyRemoval removal) {
            m_removingKey = false;
            if (std::exchange(m_removeAgain, false)) {
                retryKeyRemoval(); // all of them: removing what is gone already is harmless
                return;
            }
            if (removal == PgpKeyRemoval::Failed) {
                setKeyRemovalStatus({}); // stays so if it was called off meanwhile
                showPendingRemoval();
                return;
            }
            // Only what this run had: a request saved meanwhile still waits.
            QList<SettingsStore::PgpKeyRemovalRequest> left;
            for (const auto& request : m_settingsStore.pgpKeyRemovalRequests())
                if (!handled(requests, request))
                    left.append(request);
            // Not saved, Try again is offered once more at the next start.
            (void)m_settingsStore.setPgpKeyRemovalRequests(left);
            if (!left.isEmpty()) {
                retryKeyRemoval();
                return;
            }
            setKeyRemovalStatus(removal == PgpKeyRemoval::KeptInAgent
                ? i18n("The mail key stays in GnuPG on this computer: %1 uses the computer's GnuPG agent, so it can't tell whether your own keys need the same private key. To remove it, delete it in GnuPG yourself, for example with Kleopatra or gpg --delete-secret-keys.", QStringLiteral(KY_BRAND_NAME))
                : removal == PgpKeyRemoval::Kept
                ? i18n("The mail key was changed or used in another key after %1 added it, so it stays in GnuPG as your own key.", QStringLiteral(KY_BRAND_NAME))
                : i18n("The mail key was removed from this computer."));
        });
}
