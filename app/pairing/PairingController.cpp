#include "pairing/PairingController.h"

#include "pgp/AppKeyFolder.h"

#include "domain/DeviceApproval.h"
#include "domain/DeviceRegistrationService.h"
#include "domain/DevicePairing.h"
#include "domain/PairingStore.h"
#include "net/DeregisterClient.h"
#include "net/NetworkExecutor.h"
#include "net/CertificatePinSink.h"
#include "net/HttpClient.h"
#include "stores/SettingsStore.h"
#include "stores/StoreGate.h"

#include <KLocalizedString>

#include <QHostAddress>
#include <algorithm>
#include <utility>
#include <QSysInfo>
#include <QUrl>
#include <QUrlQuery>

namespace {

// Deep-link wire format, confirmed against both this project's Android and
// Swift sibling clients' real parsers:
// kypost://native-pair?sub=<id>&srv=<serverBaseUrl>&pt=<pairingToken>&reg=<optional>
//     &pin=<optional>
//
// sub/srv/pt must be present in the query AND non-empty. There is no `hash`
// param at all -- the per-device pairing secret is no longer carried in the
// deep link/QR; it's issued only via the registration response (see
// DevicePairing::deviceSecret's doc comment). reg is optional;
// empty/absent means "derive from srv". pin is optional; empty/absent means
// trust on first use.
struct ParsedPairingLink
{
    QString subscriberId;
    QString serverBaseUrl;
    QString pairingToken;
    QString registrationUrl; // empty if reg was absent/empty in the link
    QByteArray spkiPin;      // empty if pin was absent/empty in the link
};

// The link's `pin`: base64 of SHA-256 over the server's SubjectPublicKeyInfo,
// with an optional "sha256/" prefix. That is the format the relay publishes
// (backend/internal/api/pairing_pin.go's spkiPin, byte-identical to what
// OkHttp's CertificatePinner.pin() emits) and the one Android's
// normalizeSpkiPin accepts.
//
// std::nullopt means malformed, and every caller must treat that as a
// refusal of the whole link rather than as "no pin". Dropping an unreadable
// pin would silently reopen the trust-on-first-use window on the one request
// that discloses the pairing token and the push credentials -- a downgrade an
// attacker could trigger by corrupting a single character in transit. The
// relay builds the parameter with URLSearchParams precisely so the base64
// alphabet's `+`, `/` and `=` survive the query string intact.
//
// Qt decodes the base64 rather than a hand-rolled character check:
// AbortOnBase64DecodingErrors rejects anything outside the alphabet -- notably
// the space a bare `+` decodes to -- and the 32-byte length test is what
// actually pins the value to a SHA-256.
std::optional<QByteArray> parseSpkiPin(const QString& raw)
{
    QString body = raw.trimmed();
    if (body.startsWith(QStringLiteral("sha256/")))
        body = body.mid(QStringLiteral("sha256/").size());

    const QByteArray::FromBase64Result decoded = QByteArray::fromBase64Encoding(
        body.toLatin1(), QByteArray::Base64Encoding | QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded || decoded.decoded.size() != 32)
        return std::nullopt;
    return decoded.decoded;
}

// Mirrors Android's NativeRegistrationEndpointResolver.resolve: strips any
// trailing slashes off srv, then appends the well-known native-register
// path.
QString deriveRegistrationUrl(const QString& serverBaseUrl)
{
    QString base = serverBaseUrl.trimmed();
    while (base.endsWith(QLatin1Char('/')))
        base.chop(1);
    return base + QStringLiteral("/api/notifications/native/register");
}

QString linuxDeviceName()
{
    const QString host = QSysInfo::machineHostName().trimmed();
    return host.isEmpty() ? QStringLiteral("Linux") : host + QStringLiteral(" - Linux");
}

// VibeSec finding: a kypost://native-pair link's `srv` accepted any scheme,
// including http://, with no warning -- and what the confirm dialog showed
// stripped the scheme entirely, so even an attentive user had no way to notice
// they were about to pair (and send the pairing token + real push deviceToken)
// in cleartext. https is required except for loopback, which every
// local/self-hosted-dev pairing flow (and this file's own test suite)
// legitimately targets over plain http.
//
// The disclosure half of that finding is now fixed too: pendingPairOrigin()
// below reports "scheme://host[:port]", and pendingPairInsecure() lets the
// dialog call out the remaining legitimate cleartext (loopback) case rather
// than letting it blend in with https.
bool isAcceptablePairingScheme(const QUrl& url)
{
    if (url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) == 0)
        return true;
    if (url.scheme().compare(QStringLiteral("http"), Qt::CaseInsensitive) != 0)
        return false;

    const QString host = url.host();
    if (host.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0)
        return true;
    QHostAddress addr;
    return addr.setAddress(host) && addr.isLoopback();
}

// The one place a State becomes a string. Every QML comparison and the
// pairingState property read through here, so the five literals that used to
// be scattered across this file (and one in main.cpp) now have a single
// definition the compiler checks the enum side of.
QString stateToString(PairingController::State state)
{
    switch (state) {
    case PairingController::State::Idle:
        return QStringLiteral("idle");
    case PairingController::State::Confirm:
        return QStringLiteral("confirm");
    case PairingController::State::Working:
        return QStringLiteral("working");
    case PairingController::State::AwaitingApproval:
        return QStringLiteral("approval");
    case PairingController::State::Paired:
        return QStringLiteral("paired");
    case PairingController::State::Failed:
        return QStringLiteral("failed");
    }
    return QStringLiteral("idle");
}

// The only path a `reg` parameter may name. The registration endpoint is
// well-known, so there is no reason for a link to nominate any other.
constexpr auto kNativeRegisterPath = "/api/notifications/native/register";

// The origin string shown in the confirm dialog -- the only thing standing
// between a hostile deep link and a pairing.
//
// QUrl::authority() carries userinfo, which a hostile link could stuff with
// an "@"-prefixed lookalike ("https://real.example@evil.example"), so the
// origin is rebuilt from the parts that actually determine where the request
// goes. host() alone is still not safe to display: it defaults to
// QUrl::FullyDecoded, which turns punycode back into Unicode, and Qt applies
// no mixed-script or whole-script-confusable policy (its IDN whitelist
// contains .com). "https://mail.xn--urll-76d.com" then renders as
// "mail.url<CYRILLIC KHA>l.com" -- glyph-identical in the monospace font this
// is shown in. Always display the ACE form, as Chrome and Firefox do.
// IPv6 literals are bracketed so the port cannot be misread as part of the
// address.
QString displayOrigin(const QUrl& url)
{
    const QString host = url.host(QUrl::FullyEncoded);
    QString origin = url.scheme() + QStringLiteral("://");
    origin += host.contains(QLatin1Char(':')) ? QStringLiteral("[%1]").arg(host) : host;
    if (url.port() != -1)
        origin += QStringLiteral(":") + QString::number(url.port());
    return origin;
}

std::optional<ParsedPairingLink> parseNativePairLink(const QUrl& url)
{
    if (url.scheme() != QStringLiteral("kypost") || url.host() != QStringLiteral("native-pair"))
        return std::nullopt;

    const QUrlQuery query(url);
    if (!query.hasQueryItem(QStringLiteral("sub")) || !query.hasQueryItem(QStringLiteral("srv"))
        || !query.hasQueryItem(QStringLiteral("pt")))
        return std::nullopt;

    ParsedPairingLink parsed;
    parsed.subscriberId = query.queryItemValue(QStringLiteral("sub"), QUrl::FullyDecoded);
    parsed.serverBaseUrl = query.queryItemValue(QStringLiteral("srv"), QUrl::FullyDecoded);
    parsed.pairingToken = query.queryItemValue(QStringLiteral("pt"), QUrl::FullyDecoded);
    parsed.registrationUrl = query.queryItemValue(QStringLiteral("reg"), QUrl::FullyDecoded);

    if (parsed.subscriberId.isEmpty() || parsed.serverBaseUrl.isEmpty() || parsed.pairingToken.isEmpty())
        return std::nullopt;

    const QUrl serverUrl(parsed.serverBaseUrl);
    if (!isAcceptablePairingScheme(serverUrl))
        return std::nullopt;

    // VibeSec finding: `reg` used to be able to point the actual
    // registration POST (carrying subscriberId/pairingToken/the real push
    // deviceToken) at a completely different host than `srv` -- the only
    // value pendingPairOrigin() (below) ever surfaces to the confirm dialog.
    // Requiring reg to share srv's origin means the host the user approves
    // is always the host that's actually contacted.
    //
    // Origin alone was not enough: sameOrigin compares scheme/host/port and
    // leaves the PATH free, so `reg` could name the user's own real mail
    // server -- which is all the confirm dialog shows -- while pointing the
    // POST at an unrelated same-origin endpoint. The relay's unauthenticated
    // /api/health answers POST with a JSON object, which the registration
    // client used to accept as a successful pairing, overwriting the working
    // device credential with empty strings. Pin the path too.
    if (!parsed.registrationUrl.isEmpty()) {
        const QUrl registrationUrl(parsed.registrationUrl);
        if (!isAcceptablePairingScheme(registrationUrl) || !sameUrlOrigin(registrationUrl, serverUrl)
            || registrationUrl.path(QUrl::FullyEncoded) != QLatin1String(kNativeRegisterPath)) {
            return std::nullopt;
        }
    }

    // Refused, not ignored -- see parseSpkiPin. An absent pin is TOFU; an
    // unreadable one is a link this client will not act on.
    const QString rawPin = query.queryItemValue(QStringLiteral("pin"), QUrl::FullyDecoded).trimmed();
    if (!rawPin.isEmpty()) {
        const std::optional<QByteArray> pin = parseSpkiPin(rawPin);
        if (!pin.has_value())
            return std::nullopt;
        parsed.spkiPin = *pin;
    }

    return parsed;
}

} // namespace

PairingController::PairingController(DeviceRegistrationService& service, PairingStore& pairingStore,
                                       SettingsStore& settingsStore, CertificatePinSink& pinSink,
                                       NetworkExecutor& executor, QObject* parent)
    : QObject(parent)
    , m_service(service)
    , m_pairingStore(pairingStore)
    , m_settingsStore(settingsStore)
    , m_pinSink(pinSink)
    , m_executor(executor)
{
    // Unlike MailController/ContactsController (which deliberately start
    // empty until QML calls a load slot), the pairing badge/menu entries
    // that read isPaired/pairedServerHost need a correct answer from the
    // very first frame -- there is no reasonable "unknown" state to show
    // meanwhile -- so this one refreshes eagerly on construction.
    refreshFromStore();

    m_approvalTimer.setSingleShot(true);
    connect(&m_approvalTimer, &QTimer::timeout, this, &PairingController::pollApproval);
}

bool PairingController::deviceErased() const
{
    return m_settingsStore.deviceErased();
}

bool PairingController::isPaired() const
{
    return m_isPaired;
}

QString PairingController::pairedServerHost() const
{
    return m_pairedServerHost;
}

QString PairingController::deviceId() const
{
    return m_deviceId;
}

PairingController::State PairingController::state() const
{
    return m_state;
}

QString PairingController::pairingState() const
{
    return stateToString(m_state);
}

QString PairingController::pairingError() const
{
    return m_pairingError;
}

QString PairingController::approvalCode() const
{
    return m_approval ? m_approval->pending.response.approvalCode : QString();
}

QString PairingController::approvalServer() const
{
    return m_approval ? displayOrigin(QUrl(m_approval->params.serverBaseUrl)) : QString();
}

QString PairingController::pendingPairOrigin() const
{
    if (!m_pendingPair.has_value())
        return QString();
    return displayOrigin(QUrl(m_pendingPair->serverBaseUrl));
}

// The pin this device holds for the pending link's account and server, or
// empty when the link is for another account (a different account is a new
// pairing, not a re-pin) or nothing is pinned.
QByteArray PairingController::storedPinForPendingAccount() const
{
    if (!m_pendingPair.has_value())
        return {};
    const std::optional<DevicePairing> paired = m_pairingStore.load();
    if (!paired.has_value() || paired->subscriberId != m_pendingPair->subscriberId
        || paired->serverBaseUrl != m_pendingPair->serverBaseUrl)
        return {};
    return QByteArray::fromBase64(paired->certificateSpkiSha256.toLatin1());
}

bool PairingController::pendingPairReplacesAccount() const
{
    const std::optional<DevicePairing> paired = m_pairingStore.load();
    return m_pendingPair.has_value() && paired.has_value()
        && (paired->subscriberId != m_pendingPair->subscriberId || paired->serverBaseUrl != m_pendingPair->serverBaseUrl);
}

bool PairingController::pendingPairRepins() const
{
    // The stored pin is the issuer's key and a link's pin is the leaf's
    // (HttpClient::pinnedSpkiFromChain), so comparing the two said "changed"
    // for nearly every link; a link may carry no pin at all. Only the server
    // itself can say, hence the check.
    return !storedPinForPendingAccount().isEmpty() && m_repinCheck != RepinCheck::Same;
}

void PairingController::checkPendingRepin()
{
    const quint64 generation = ++m_repinGeneration;
    m_repinCheck = RepinCheck::Checking;
    const QByteArray stored = storedPinForPendingAccount();
    const QUrl origin(m_pendingPair.has_value() ? m_pendingPair->serverBaseUrl : QString());
    // Plain http has no chain, which a pin check passes: nothing proven.
    if (stored.isEmpty() || origin.scheme() != QLatin1String("https"))
        return;
    m_executor.run(
        this,
        [stored, origin](HttpClient& http) {
            // Any HTTP answer, a 404 included, over a handshake that satisfied
            // the pin proves the key; nothing is sent but the GET itself. No
            // answer proves nothing: with no chain the pin check passes, so a
            // reset or an offline device read as "verified".
            const HttpClient::HttpResult result = http.getPinnedTo({ stored, origin }, origin, {});
            return result.certificatePinVerified && result.statusCode > 0;
        },
        [this, generation](bool verified) {
            if (generation != m_repinGeneration)
                return; // another link since
            m_repinCheck = verified ? RepinCheck::Same : RepinCheck::Changed;
            emit pairingStateChanged();
        });
}

bool PairingController::pendingPairInsecure() const
{
    if (!m_pendingPair.has_value())
        return false;
    return QUrl(m_pendingPair->serverBaseUrl).scheme().compare(QStringLiteral("http"), Qt::CaseInsensitive) == 0;
}

void PairingController::setAppLocked(bool locked)
{
    m_appLocked = locked;
    // The approval wait outlives the lock: approving means switching to the
    // web page, and with the app lock on that locks the app at once (R1, pass
    // 3). Polling pauses while locked and resumes on unlock; an approval that
    // came in meanwhile is applied then, never under the lock.
    if (!m_approval)
        return;
    if (locked) {
        m_approvalTimer.stop();
        return;
    }
    if (m_approval->heldApproval) {
        const PairingStatusResult held = *std::exchange(m_approval->heldApproval, std::nullopt);
        applyApprovalStatus(m_approvalGeneration, held);
        return;
    }
    // Asked once now even past the deadline: the server keeps an approval
    // readable for a while, and the user may have approved while locked.
    pollApproval();
}

void PairingController::setWipeRecovery(const TrackedWipe::RecoveryOutcome& recovery, const QString& dataDir,
                                        const QString& keyFolder)
{
    m_unfinishedWipe.clear();
    if (!recovery.wasInterrupted || recovery.nowErased)
        return;
    const LocalDataWipeResult& left = recovery.result;
    QStringList lines;
    if (!left.tablesWiped || !left.currentDatabaseRemoved || !left.legacyDatabasesRemoved
        || !left.photoCacheCleared || !left.syncCursorsCleared)
        lines += i18n("Folder %1: cached mail and contacts", dataDir);
    QStringList secrets;
    if (!left.pairingCleared)
        secrets += i18n("the pairing");
    // The lock goes last on purpose. Named only when it is the only thing left: whoever
    // removed it by hand before would open what it still protects.
    LocalDataWipeResult others = left;
    others.lockCleared = true;
    if (!left.lockCleared && others.complete())
        secrets += i18n("the PIN");
    if (!left.databaseKeyCleared)
        secrets += i18n("the database key");
    if (!left.mailKeysCleared)
        secrets += i18n("mail keys");
    if (!left.secretWritesEnded)
        secrets += i18n("an entry that was still being written");
    if (!secrets.isEmpty()) // the service name main() gives SecureStoreKeychain
        lines += i18n("Secret store, entries of com.kysecurity.mail: %1", secrets.join(QStringLiteral(", ")));
    if (!left.mailKeysCleared && !keyFolder.isEmpty())
        lines += appKeyFolderIsTheApps(keyFolder)
            ? i18n("Folder %1: mail keys", keyFolder)
            : i18n("Folder %1: it is reached through a link or a mount, is your own GnuPG folder, is not the one GnuPG "
                   "uses, or another folder is mounted in it, so what is behind that was not deleted. Do not delete it by hand; put a normal folder in "
                   "its place, with no link or mount in its path and nothing mounted in it. If you gave the app access to your whole home folder (--filesystem=home), "
                   "take that back.", keyFolder);
    if (!recovery.recordLeft.isEmpty())
        lines += i18n("File %1: the note that this device is to be erased. Everything else is gone.", recovery.recordLeft);
    m_unfinishedWipe = lines.join(QLatin1Char('\n'));
}

bool PairingController::refusedByUnfinishedWipe()
{
    if (m_unfinishedWipe.isEmpty())
        return false;
    m_pendingPair.reset();
    setPairingState(State::Failed,
                    i18n("%1 has not finished erasing this device, so it can't be paired yet. Check that the "
                         "system's secret store is running and unlocked, then close %1 and start it again to finish. "
                         "If this message comes back, remove by hand what is left, then start %1 again:\n%2",
                         QStringLiteral(KY_BRAND_NAME), m_unfinishedWipe),
                    /*forceNotify=*/true);
    return true;
}

QString PairingController::deliveryMode() const
{
    return m_settingsStore.deliveryMode();
}

QString PairingController::transport() const
{
    return m_settingsStore.transport();
}

void PairingController::setPairingState(State state, const QString& error, bool forceNotify)
{
    const bool unchanged = (m_state == state && m_pairingError == error);
    m_state = state;
    m_pairingError = error;
    if (!unchanged || forceNotify)
        emit pairingStateChanged();
}

void PairingController::refreshFromStore()
{
    const std::optional<DevicePairing> pairing = m_pairingStore.load();
    const bool nowPaired = pairing.has_value();
    const QString host = nowPaired ? QUrl(pairing->serverBaseUrl).host(QUrl::FullyEncoded) : QString();
    const QString deviceId = nowPaired ? pairing->deviceId : QString();
    const bool pushEncrypted = nowPaired && m_pairingStore.hasPushKeys();

    if (nowPaired == m_isPaired && host == m_pairedServerHost && deviceId == m_deviceId
        && pushEncrypted == m_pushEncrypted)
        return;

    m_isPaired = nowPaired;
    m_pushEncrypted = pushEncrypted;
    m_pairedServerHost = host;
    m_deviceId = deviceId;
    emit pairingChanged();
}

bool PairingController::pairFromDeepLink(const QUrl& url)
{
    // A link arriving while a device waits for approval must not knock the
    // code off the screen: any app can send this process a kypost:// link.
    // The user cancels the wait first.
    if (m_approval) {
        qWarning("PairingController: ignoring a pairing link while another device waits for approval");
        return false;
    }

    // A locked app must not raise a confirmable pairing prompt. The prompt is a
    // QQC2 Popup, drawn inside QQuickOverlay, which Qt stacks above ordinary
    // siblings -- including the app-lock overlay at z: 1000 -- so relying on
    // z-order here would be relying on an implementation detail. Refusing in the
    // controller settles it regardless of what paints on top.
    //
    // The request is dropped rather than queued, matching Android
    // (PushPairingActivity is a LockedActivity and finishes on start, discarding
    // the intent): the user re-opens the link after unlocking, and no
    // attacker-supplied payload survives across the lock waiting for a later
    // confirm.
    if (m_appLocked) {
        m_pendingPair.reset();
        setPairingState(State::Failed, i18n("Unlock %1 first, then open the pairing link again.", QStringLiteral(KY_BRAND_NAME)));
        return false;
    }

    if (refusedByUnfinishedWipe())
        return false;

    const std::optional<ParsedPairingLink> parsed = parseNativePairLink(url);
    if (!parsed.has_value()) {
        m_pendingPair.reset();
        setPairingState(State::Failed, i18n("This pairing link is invalid or incomplete."));
        return false;
    }

    // See this method's header doc comment: a recognized link no longer
    // pairs immediately -- it waits in "confirm" for confirmPendingPair().
    PairingParams params;
    params.subscriberId = parsed->subscriberId;
    params.serverBaseUrl = parsed->serverBaseUrl;
    params.registrationUrl = parsed->registrationUrl.isEmpty() ? deriveRegistrationUrl(parsed->serverBaseUrl)
                                                                 : parsed->registrationUrl;
    params.pairingToken = parsed->pairingToken;
    params.spkiPin = parsed->spkiPin;
    m_pendingPair = params;
    checkPendingRepin();
    // forceNotify=true: VibeSec fix -- m_pendingPair just changed even when
    // the state label ("confirm") didn't, e.g. a second link arriving while
    // the confirm dialog from a first link is still open. pendingPairOrigin
    // is NOTIFY-bound to pairingStateChanged, so without forcing the emit
    // here the dialog would keep showing the FIRST link's host while
    // confirmPendingPair() would actually act on the SECOND link's params.
    setPairingState(State::Confirm, QString(), /*forceNotify=*/true);
    return true;
}

bool PairingController::pairFromPastedLink(const QString& text)
{
    return pairFromDeepLink(QUrl(text));
}

bool PairingController::confirmPendingPair()
{
    // m_inNetworkCall is now an in-flight FLAG, not a re-entrancy guard.
    // With the blocking call moved off this thread there is no nested event
    // loop to be re-entered through; what is left to prevent is two
    // overlapping registrations, which would race to set pairingState and
    // could both mint (and burn) a server-side device secret.
    if (m_inNetworkCall || m_approval)
        return false;

    // Re-checked here, not just in pairFromDeepLink: this covers the lock
    // engaging while a confirm dialog is already open and visible, which is
    // exactly the case the Popup-over-lock-overlay stacking would expose.
    if (m_appLocked) {
        setPairingState(State::Failed, i18n("Unlock %1 first, then open the pairing link again.", QStringLiteral(KY_BRAND_NAME)));
        return false;
    }

    if (!m_pendingPair.has_value()) {
        setPairingState(State::Failed, i18n("There is no pending pairing request to confirm."));
        return false;
    }

    PairingParams pending = *m_pendingPair;
    // No warning was shown because the server presents the pinned key: keep
    // that key enforced on the registration, in place of any pin the link
    // names, so nothing that answers next can be pinned without the warning
    // (finishPair refuses an unverified pin).
    if (const QByteArray stored = storedPinForPendingAccount();
        !stored.isEmpty() && m_repinCheck == RepinCheck::Same)
        pending.spkiPin = stored;
    m_pendingPair.reset();
    ++m_repinGeneration;
    pairFromParsedParams(pending);
    // True means "started", not "paired". The answer arrives on
    // pairingState; no QML call site reads this return value (checked), and
    // it is kept only so the slot signature stays source-compatible.
    return true;
}

void PairingController::cancelPendingPair()
{
    m_pendingPair.reset();
    setPairingState(State::Idle);
}

void PairingController::reset()
{
    if (m_approval) {
        cancelApproval();
        return;
    }
    m_pendingPair.reset();
    setPairingState(State::Idle);
}

void PairingController::cancelApproval()
{
    if (m_approval)
        endApproval(State::Idle);
}

void PairingController::beginAwaitingApproval(const PairingParams& params,
                                              DeviceRegistrationService::PairAttempt attempt,
                                              const NativeRegistrationResult& pending, bool fromLink)
{
    // Every poll, and so the approval, must reach the server the registration
    // reached: the link's pin, else the key that served the registration. A
    // fresh connection is otherwise checked only against the system CAs, and
    // a locally trusted interceptor would collect the pending secret, which
    // becomes this device's credential once approved. Over https there is
    // always a key; none means it could not be read, and the wait is refused
    // rather than run unpinned (dropping the attempt drops the secret).
    const QByteArray pollPin = !params.spkiPin.isEmpty() ? params.spkiPin : pending.peerSpkiSha256;
    if (pollPin.isEmpty() && QUrl(params.serverBaseUrl).scheme() == QLatin1String("https")) {
        setPairingState(State::Failed, i18n("Could not verify the server's certificate. Scan a new code."),
                        /*forceNotify=*/true);
        return;
    }

    // The attempt is held, not finished: it carries the push keys this
    // registration sent and the sealing key snapshot. Only an approval reaches
    // finishPair(); every other ending drops it, which stores nothing. The
    // previous pin goes back now: the polls carry pollPin per request, so the
    // paired account stays pinned for the whole wait.
    attempt.restorePreviousPin();
    m_approval = std::make_unique<AwaitingApproval>(AwaitingApproval {
        params,
        std::move(attempt),
        pending,
        pollPin,
        DeviceApproval::statusEndpoint(pending.response.statusEndpoint, QUrl(params.serverBaseUrl)),
        DeviceApproval::deadline(pending.response.expiresAt, QDateTime::currentDateTimeUtc()),
        pending.response.pollIntervalSeconds,
        0,
        fromLink,
        std::nullopt,
    });
    setPairingState(State::AwaitingApproval, QString(), /*forceNotify=*/true);
    scheduleApprovalPoll(DeviceApproval::nextPollDelayMs(m_approval->pollIntervalSeconds, 0, 0));
}

void PairingController::scheduleApprovalPoll(int delayMs)
{
    // The last poll lands on the deadline itself, so an approval given in the
    // final seconds is still seen; a pending answer after it ends the wait.
    const qint64 left = QDateTime::currentDateTimeUtc().msecsTo(m_approval->deadline);
    if (left <= 0) {
        endApproval(State::Idle, i18n("Not approved: denied or timed out. Scan a new code."));
        return;
    }
    m_approvalTimer.start(static_cast<int>(std::min<qint64>(delayMs, left)));
}

void PairingController::pollApproval()
{
    if (!m_approval || m_approvalPollInFlight)
        return;
    const QUrl endpoint = m_approval->statusEndpoint;
    const RelayAuth auth { m_approval->pending.response.deviceId, m_approval->pending.response.deviceSecret };
    const QByteArray pin = m_approval->pollPin;
    const quint64 generation = m_approvalGeneration;
    m_approvalPollInFlight = true;
    m_executor.run(
        this,
        [endpoint, auth, pin](HttpClient& http) {
            return NativeRegistrationClient(http).pairingStatus(endpoint, auth, pin);
        },
        [this, generation](const PairingStatusResult& status) {
            // A stale answer must not clear the flag of a wait begun since.
            if (generation == m_approvalGeneration)
                m_approvalPollInFlight = false;
            applyApprovalStatus(generation, status);
        });
}

void PairingController::applyApprovalStatus(quint64 generation, const PairingStatusResult& status)
{
    // Cancelled, or another wait began, while this poll was out.
    if (!m_approval || generation != m_approvalGeneration)
        return;
    if (droppedByWipe())
        return;
    // Locked: no next poll until unlock (setAppLocked resumes), and an
    // approval waits for it too. A final refusal still ends the wait.
    if (m_appLocked && (status.status == PairingStatusResult::Status::Pending
                        || status.status == PairingStatusResult::Status::Retry))
        return;
    if (m_appLocked && status.status == PairingStatusResult::Status::Approved) {
        m_approval->heldApproval = status;
        return;
    }

    switch (status.status) {
    case PairingStatusResult::Status::Pending:
        m_approval->failures = 0;
        if (status.response.pollIntervalSeconds > 0)
            m_approval->pollIntervalSeconds = status.response.pollIntervalSeconds;
        scheduleApprovalPoll(DeviceApproval::nextPollDelayMs(m_approval->pollIntervalSeconds, 0, 0));
        return;
    case PairingStatusResult::Status::Retry:
        ++m_approval->failures;
        scheduleApprovalPoll(DeviceApproval::nextPollDelayMs(m_approval->pollIntervalSeconds, m_approval->failures,
                                                             status.retryAfterSeconds));
        return;
    case PairingStatusResult::Status::Rejected:
        endApproval(State::Idle, i18n("Not approved: denied or timed out. Scan a new code."));
        return;
    case PairingStatusResult::Status::Refused:
        endApproval(State::Failed, i18n("Pairing failed, please try again."));
        return;
    case PairingStatusResult::Status::CertificateMismatch:
        // A fresh connection is refused at the handshake, before the pending
        // credential is written.
        endApproval(State::Failed, i18n("The server's certificate changed while waiting for approval, so "
                                        "pairing was stopped. Scan a new code."));
        return;
    case PairingStatusResult::Status::Approved:
        break;
    }

    // Belt and braces for the pin: an https approval must have been checked
    // against pollPin, not merely have avoided a mismatch.
    if (!m_approval->pollPin.isEmpty() && m_approval->statusEndpoint.scheme() == QLatin1String("https")
        && !status.certificatePinVerified) {
        endApproval(State::Failed, i18n("Could not verify the server's certificate. Scan a new code."));
        return;
    }

    // Approved: from here on this is the 200 path a direct registration takes.
    const std::unique_ptr<AwaitingApproval> approval = std::move(m_approval);
    m_approvalTimer.stop();
    ++m_approvalGeneration;
    const NativeRegistrationResult result = DeviceApproval::approvedRegistration(approval->pending, status);
    if (!purgePreviousAccountIfReplaced(approval->params)) {
        NativeRegistrationResult refused = result;
        refused.outcome = RegistrationOutcome::Failure;
        refused.detail = i18n("Could not remove the previous account's data from this device, so this device "
                              "has been erased instead. Pair again to continue.");
        applyRegistrationResult(refused);
        return;
    }
    const NativeRegistrationResult applied = m_service.finishPair(std::move(approval->attempt), approval->params, result);
    applyRegistrationResult(applied);
    if (applied.outcome == RegistrationOutcome::Success && approval->fromLink)
        emit pairedFromLink();
}

// For the answer to a request that was out when a full wipe began. Nothing may come of it, not even
// the purge of another account's data, which would begin a second wipe inside the first. The app
// starts again after the wipe.
bool PairingController::droppedByWipe()
{
    if (!StoreGate::closed())
        return false;
    endApproval(State::Idle);
    return true;
}

void PairingController::endApproval(State state, const QString& error)
{
    m_approvalTimer.stop();
    ++m_approvalGeneration;
    m_approvalPollInFlight = false; // a poll still out belongs to the old generation
    // Dropping the wait is the wipe: the pending id and secret were never
    // stored, and the previous pin was restored when the wait began.
    m_approval.reset();
    setPairingState(state, error, /*forceNotify=*/true);
}

void PairingController::removePairing()
{
    // Same reasoning as pairFromDeepLink() and confirmPendingPair(): a QQC2
    // Popup or Kirigami.OverlaySheet renders inside QQuickOverlay, which Qt
    // stacks above ordinary siblings -- including the app-lock overlay at
    // z: 1000 -- so a Settings sheet left open when the app locked stays
    // visible AND clickable over the PIN screen. This method deregisters the
    // device server-side and destroys the credential, so it is the one that
    // must not be reachable that way. QML z-order is not a security boundary.
    if (m_appLocked)
        return;

    if (m_inNetworkCall || m_approval)
        return;

    // The deregister POST is best-effort and its result was already ignored,
    // so it is dispatched and forgotten rather than waited for. Local state
    // is cleared immediately and unconditionally below -- which is what the
    // user asked for, and what must happen even if the relay is unreachable.
    //
    // Everything the request needs is flattened out of PairingStore FIRST:
    // the store is cleared on the very next lines, and it is confined to
    // this thread besides.
    const std::optional<DevicePairing> pairing = m_pairingStore.load();
    if (pairing.has_value() && !pairing->deviceId.isEmpty() && !pairing->deviceSecret.isEmpty()) {
        const QUrl serverBaseUrl(pairing->serverBaseUrl);
        const QString deviceId = pairing->deviceId;
        const QString deviceSecret = pairing->deviceSecret;
        m_executor.runDetached([serverBaseUrl, deviceId, deviceSecret](HttpClient& http) {
            DeregisterClient client(http);
            client.deregister(serverBaseUrl, deviceId, deviceSecret);
        });
    }
    // The cache stays (unpair is not a wipe), so remember whose it is: the
    // next pairing compares against it. If it cannot be written, that
    // pairing treats the cache as another account's, which purges the mail
    // and asks about the contacts -- the safe direction.
    if (pairing.has_value() && !pairing->subscriberId.isEmpty()
        && !m_settingsStore.setUnpairedCacheOwner(pairing->subscriberId, pairing->serverBaseUrl))
        qWarning("PairingController: could not record whose cache survived the unpair");
    if (!m_pairingStore.clear()) {
        // Local state still clears below, but say so: "unpaired" with the
        // credential still sitting in the keychain is a different situation
        // from a clean unpair, and the user is the only one who can fix the
        // secret store.
        setPairingState(State::Failed,
                         i18n("Unpaired, but some credentials could not be removed from this "
                              "system's secret store. Check that your keyring is unlocked."));
    }
    // The stored pin went with PairingStore::clear(), but the copy HttpClient
    // is enforcing lives in memory for the process lifetime. Leaving it set is
    // what made the certificate-mismatch banner's own advice impossible to
    // follow: the re-pair POST met the relay's new certificate, the stale pin
    // aborted it, and the banner came straight back until the user restarted
    // -- which minimize-to-tray makes non-obvious and the UI never mentions.
    m_pinSink.clearPin();

    // A fresh pin is captured on the next pair, so the old mismatch is no
    // longer meaningful -- and leaving the banner up after the user has
    // acted on it would be its own bug.
    setCertificateMismatch(false);
    setReregistrationRejected(false);
    refreshFromStore();
}

void PairingController::setDeviceToken(const QString& token)
{
    const QString oldHost = pushServerHost();
    m_deviceToken = token;
    if (pushServerHost() != oldHost)
        emit pushStatusChanged();
}

void PairingController::setDistributorActive(bool active)
{
    if (m_distributorActive == active)
        return;
    m_distributorActive = active;
    emit pushStatusChanged();
}

void PairingController::setAccountReplacementHandlers(std::function<bool()> purge, std::function<void()> escalate)
{
    m_purgeCachedAccountData = std::move(purge);
    m_escalateToFullWipe = std::move(escalate);
}

// Runs after a registration has SUCCEEDED and before its result is persisted.
// Returns false when the caller must abandon the pairing entirely.
//
// Order is the whole point, and it is the opposite of the obvious one. Purging
// first would mean a replacement that failed -- offline, a rejected token, a
// locked keyring -- had already deleted the mail, contacts and pairing of the
// account that was working a moment earlier. Nothing is destroyed until the
// replacement is proven.
bool PairingController::purgePreviousAccountIfReplaced(const PairingParams& params)
{
    if (!m_registrationHadPreviousAccount)
        return true; // first pairing on this device: nothing to replace

    // Compared against what was current when this registration STARTED, not
    // against the store now: a second registration can land while this one is
    // in flight, and re-reading would judge this reply against an account it
    // never saw.
    const bool sameAccount = !m_registrationStartSubscriberId.isEmpty()
        && m_registrationStartSubscriberId == params.subscriberId
        && m_registrationStartServerBaseUrl == params.serverBaseUrl;
    if (sameAccount) {
        m_settingsStore.clearUnpairedCacheOwner(); // the store names the owner again
        return true;
    }

    if (!m_purgeCachedAccountData && m_registrationStartSubscriberId.isEmpty())
        return true; // nobody known to replace, and nothing wired to look
    if (!m_purgeCachedAccountData) {
        // Unwired. Refuse rather than proceed: shipping the mixed state is
        // the failure this exists to prevent, and a missing handler is a
        // composition-root bug, not a reason to relax the rule.
        qCritical("PairingController: account replacement with no purge handler installed -- refusing");
        return false;
    }

    if (m_purgeCachedAccountData())
        return true;

    // Something survived. There is no acceptable state in which two accounts'
    // data coexist on a device whose schema cannot tell them apart, so the
    // device is wiped rather than left mixed -- and the new pairing is
    // refused, because proceeding would be the mixing.
    qCritical("PairingController: could not erase the previous account's cached data -- "
              "erasing this device instead rather than leaving two accounts' mail readable together");
    if (m_escalateToFullWipe)
        m_escalateToFullWipe();
    return false;
}

// Whose cached data a registration starting now would replace: the paired
// account; else the one "Remove pairing" left the cache behind for; else
// nobody known (an unpair by an older build, or a fresh install), which is
// treated as another account's. Without the second and third,
// unpair-then-pair-someone-else skipped the purge and handed the new account
// the old one's mail and queued contact edits (F1). The purge handler keeps
// contacts for the user to decide about (owner decision Q3).
void PairingController::capturePreviousAccount(const std::optional<DevicePairing>& paired)
{
    m_registrationHadPreviousAccount = true;
    if (paired.has_value() && !paired->subscriberId.isEmpty()) {
        m_registrationStartSubscriberId = paired->subscriberId;
        m_registrationStartServerBaseUrl = paired->serverBaseUrl;
        return;
    }
    const std::optional<std::pair<QString, QString>> unpaired = m_settingsStore.unpairedCacheOwner();
    m_registrationStartSubscriberId = unpaired ? unpaired->first : QString();
    m_registrationStartServerBaseUrl = unpaired ? unpaired->second : QString();
}

bool PairingController::reregistrationRejected() const
{
    return m_reregistrationRejected;
}

void PairingController::setReregistrationRejected(bool rejected)
{
    if (m_reregistrationRejected == rejected)
        return;
    m_reregistrationRejected = rejected;
    emit reregistrationRejectedChanged();
}

bool PairingController::certificateMismatch() const
{
    return m_certificateMismatch;
}

void PairingController::setCertificateMismatch(bool mismatch, const QByteArray& observedSpki)
{
    // The fingerprint is part of this state, not separate from it: the
    // recovery dialog is unusable without it, and a stale one left over from
    // a previous mismatch would be worse than none. Compared as a pair so
    // re-reporting the same mismatch with a newly-read key still notifies.
    if (m_certificateMismatch == mismatch && m_observedSpki == observedSpki)
        return;
    m_certificateMismatch = mismatch;
    m_observedSpki = mismatch ? observedSpki : QByteArray();
    emit certificateMismatchChanged();
}

namespace {
// Colon-separated uppercase hex, the form every certificate tool prints, so
// what the UI shows can be compared byte-for-byte against
// `openssl pkey -pubin -outform der | sha256sum` on the server.
QString formatFingerprint(const QByteArray& sha256)
{
    if (sha256.isEmpty())
        return {};
    const QByteArray hex = sha256.toHex().toUpper();
    QString out;
    out.reserve(hex.size() + hex.size() / 2);
    for (int i = 0; i < hex.size(); i += 2) {
        if (i > 0)
            out += QLatin1Char(':');
        out += QLatin1String(hex.constData() + i, 2);
    }
    return out;
}
} // namespace

QString PairingController::expectedCertificateFingerprint() const
{
    // Read from the pin sink rather than PairingStore: the sink is what is
    // actually being ENFORCED, and the two can legitimately differ mid-flight
    // (DeviceRegistrationService suspends the pin while registering). Showing
    // the stored value while a different one is in force would be a lie at
    // exactly the moment the user is trying to make a trust decision.
    return formatFingerprint(m_pinSink.pinState().spkiSha256);
}

QString PairingController::observedCertificateFingerprint() const
{
    return formatFingerprint(m_observedSpki);
}

void PairingController::reconnectToServer()
{
    // Same guard as removePairing(): this rotates the device credential and
    // re-anchors the TLS trust anchor, so it must not be reachable from a
    // popup left open over the lock screen. QML z-order is not a security
    // boundary (AGENTS.md 6d).
    if (m_appLocked)
        return;
    if (m_inNetworkCall || m_approval || refusedByUnfinishedWipe())
        return;

    const std::optional<DevicePairing> pairing = m_pairingStore.load();
    if (!pairing.has_value() || pairing->deviceId.isEmpty()) {
        setPairingState(State::Failed, i18n("This device is not paired, so there is nothing to reconnect."));
        return;
    }

    PairingParams params;
    params.subscriberId = pairing->subscriberId;
    params.serverBaseUrl = pairing->serverBaseUrl;
    params.registrationUrl = pairing->registrationUrl.isEmpty() ? deriveRegistrationUrl(pairing->serverBaseUrl)
                                                                 : pairing->registrationUrl;
    params.pairingToken = pairing->pairingToken;
    params.deviceName = pairing->deviceName.isEmpty() ? linuxDeviceName() : pairing->deviceName;

    setPairingState(State::Working);

    // Snapshot which account is current BEFORE the request. Judging the reply
    // against the store afterwards is a TOCTOU: a second registration can land
    // while this one is in flight (AGENTS.md 6d records the same shape for the
    // sealing key), and it would decide "is this a replacement?" against an
    // account this attempt never saw.
    const PairingStore::LoadResult previous = m_pairingStore.loadChecked();
    // Refused, not assumed. "Could not read the store" is not "there is no
    // previous account": treating it as one skips the replacement purge
    // entirely, and the previous account's cached mail is then handed to
    // whoever this registration is pairing. Nothing is destroyed on this
    // path either -- refusing costs a retry, and a registration whose
    // credentials this store cannot be read for could not be saved to it
    // anyway.
    if (previous.status == PairingStore::LoadStatus::Unreadable) {
        NativeRegistrationResult out;
        out.outcome = RegistrationOutcome::Failure;
        out.detail = i18n("Could not read this system's secret store, so %1 cannot tell whether "
                           "pairing would replace an existing account. Check that a keyring service "
                           "(gnome-keyring or kwallet) is running and unlocked, then pair again.", QStringLiteral(KY_BRAND_NAME));
        applyRegistrationResult(out);
        return;
    }
    capturePreviousAccount(previous.pairing);

    // Phase 1 here: suspends the pin, which is what lets the request reach a
    // server presenting the NEW certificate at all. If this attempt is
    // abandoned or fails, PairAttempt's destructor puts the old pin back --
    // the reason a failed reconnect cannot silently disable pinning.
    DeviceRegistrationService::PairAttempt attempt = m_service.beginPair(params);
    if (const std::optional<RegistrationOutcome> refused = attempt.refusedOutcome()) {
        NativeRegistrationResult out;
        out.outcome = *refused;
        applyRegistrationResult(out);
        return;
    }

    // Copied out before `attempt` is moved: argument evaluation order is
    // unspecified, and a moved-from attempt has no keys to send.
    const WebPushSubscription pushKeys = attempt.pushSubscription();
    m_inNetworkCall = true;
    m_executor.run(
        this,
        [params, deviceToken = m_deviceToken, pushKeys](HttpClient& http) {
            return DeviceRegistrationService::sendRegistration(http, params, deviceToken, pushKeys);
        },
        [this, params, attempt = std::move(attempt)](const NativeRegistrationResult& result) mutable {
            m_inNetworkCall = false;
            if (droppedByWipe())
                return;
            if (result.outcome == RegistrationOutcome::PendingApproval) {
                beginAwaitingApproval(params, std::move(attempt), result, /*fromLink=*/false);
                return;
            }
            // Reconnect targets the account already paired, so this is a no-op
            // by construction. Run it anyway rather than depending on that
            // staying true if this method ever grows a second caller.
            if (result.outcome == RegistrationOutcome::Success && !purgePreviousAccountIfReplaced(params)) {
                NativeRegistrationResult refused = result;
                refused.outcome = RegistrationOutcome::Failure;
                applyRegistrationResult(refused);
                return;
            }
            const NativeRegistrationResult applied = m_service.finishPair(std::move(attempt), params, result);
            if (applied.outcome == RegistrationOutcome::Success) {
                // The new certificate is now the pinned one, so the condition
                // the banner describes is over.
                setCertificateMismatch(false);
                setReregistrationRejected(false);
            }
            applyRegistrationResult(applied);
        });
}

void PairingController::pairFromParsedParams(PairingParams params)
{
    setPairingState(State::Working);

    // Everything else already arrived validated on `params` -- including
    // spkiPin, which used to be dropped here when this took the four fields
    // apart and rebuilt them, silently turning every pinned link back into a
    // trust-on-first-use pairing.
    params.deviceName = linuxDeviceName();

    // m_deviceToken is set via setDeviceToken(), called from main.cpp
    // whenever UnifiedPushConnector reports its current endpoint (Task 43
    // fix -- the backend rejects a first-time pairing request with a 400
    // when deviceToken is empty, since the field is required). Still empty
    // if the distributor hasn't reported an endpoint yet by the time the
    // user completes pairing; the existing endpointChanged ->
    // reregisterIfPaired wiring in main.cpp corrects a stale/empty token
    // once one becomes available.
    // Snapshot which account is current BEFORE the request. Judging the reply
    // against the store afterwards is a TOCTOU: a second registration can land
    // while this one is in flight (AGENTS.md 6d records the same shape for the
    // sealing key), and it would decide "is this a replacement?" against an
    // account this attempt never saw.
    const PairingStore::LoadResult previous = m_pairingStore.loadChecked();
    // Refused, not assumed. "Could not read the store" is not "there is no
    // previous account": treating it as one skips the replacement purge
    // entirely, and the previous account's cached mail is then handed to
    // whoever this registration is pairing. Nothing is destroyed on this
    // path either -- refusing costs a retry, and a registration whose
    // credentials this store cannot be read for could not be saved to it
    // anyway.
    if (previous.status == PairingStore::LoadStatus::Unreadable) {
        NativeRegistrationResult out;
        out.outcome = RegistrationOutcome::Failure;
        out.detail = i18n("Could not read this system's secret store, so %1 cannot tell whether "
                           "pairing would replace an existing account. Check that a keyring service "
                           "(gnome-keyring or kwallet) is running and unlocked, then pair again.", QStringLiteral(KY_BRAND_NAME));
        applyRegistrationResult(out);
        return;
    }
    // Before the request: while this is set, a launch deletes this device's mail keys, and
    // after pairing those are the new account's.
    if (!m_settingsStore.setDeviceErased(false)) {
        NativeRegistrationResult out;
        out.outcome = RegistrationOutcome::Failure;
        out.detail = i18n("Nothing was paired: %1 could not save its settings, and without that the next start would "
                          "delete the new account's mail keys. Check that the disk is not full and that you may write "
                          "to %2, then pair again.",
                          QStringLiteral(KY_BRAND_NAME), m_settingsStore.filePath());
        applyRegistrationResult(out);
        return;
    }
    capturePreviousAccount(previous.pairing);

    // Phase 1 on this thread: the guards, the sealing-key snapshot and the
    // certificate-pin suspension all touch PairingStore or the pin fan-out,
    // neither of which may leave this thread. Only the request itself moves.
    DeviceRegistrationService::PairAttempt attempt = m_service.beginPair(params);
    if (const std::optional<RegistrationOutcome> refused = attempt.refusedOutcome()) {
        NativeRegistrationResult out;
        out.outcome = *refused;
        applyRegistrationResult(out);
        return;
    }

    m_inNetworkCall = true;

    // The attempt is moved into the completion handler so it survives the
    // gap. If it were dropped here instead, its destructor would restore the
    // pin while the registration was still in flight.
    // Copied out before `attempt` is moved: argument evaluation order is
    // unspecified, and a moved-from attempt has no keys to send.
    const WebPushSubscription pushKeys = attempt.pushSubscription();
    m_executor.run(
        this,
        [params, deviceToken = m_deviceToken, pushKeys](HttpClient& http) {
            return DeviceRegistrationService::sendRegistration(http, params, deviceToken, pushKeys);
        },
        [this, params, attempt = std::move(attempt)](const NativeRegistrationResult& result) mutable {
            m_inNetworkCall = false;
            if (droppedByWipe())
                return;
            if (result.outcome == RegistrationOutcome::PendingApproval) {
                beginAwaitingApproval(params, std::move(attempt), result, /*fromLink=*/true);
                return;
            }
            // The replacement is proven here and nothing has been persisted
            // yet -- the only moment at which erasing the previous account's
            // data is both safe and still possible before it becomes readable
            // under the new pairing.
            if (result.outcome == RegistrationOutcome::Success && !purgePreviousAccountIfReplaced(params)) {
                NativeRegistrationResult refused = result;
                refused.outcome = RegistrationOutcome::Failure;
                refused.detail = i18n(
                    "Could not remove the previous account's data from this device, so this device "
                    "has been erased instead. Pair again to continue.");
                // `attempt` is dropped without finishPair(), so its destructor
                // restores the previous pin and nothing from this registration
                // is written.
                applyRegistrationResult(refused);
                return;
            }
            // Phase 3, back here: persists, installs the new pin, writes the
            // delivery settings.
            const NativeRegistrationResult applied = m_service.finishPair(std::move(attempt), params, result);
            applyRegistrationResult(applied);
            if (applied.outcome == RegistrationOutcome::Success)
                emit pairedFromLink();
        });
}

void PairingController::applyRegistrationResult(const NativeRegistrationResult& result)
{
    switch (result.outcome) {
    case RegistrationOutcome::Success:
        refreshFromStore();
        setReregistrationRejected(false);
        // A successful handshake just re-pinned this server's SPKI, so any
        // earlier mismatch is resolved by construction.
        setCertificateMismatch(false);
        setPairingState(State::Paired);
        return;
    case RegistrationOutcome::Unauthorized:
        setPairingState(State::Failed,
                         i18n("This pairing link was rejected. Check the link and try again."));
        return;
    case RegistrationOutcome::BackendMisconfigured:
        setPairingState(State::Failed, i18n("The server is not configured for pairing yet."));
        return;
    case RegistrationOutcome::CredentialsLocked:
        setPairingState(State::Failed, i18n("Unlock %1 first, then try again.", QStringLiteral(KY_BRAND_NAME)));
        return;
    // The wording for both of these lives here rather than in core/, which
    // owns the error VALUE and never the sentence (AGENTS.md 6c).
    case RegistrationOutcome::CredentialsNotSaved:
        setPairingState(State::Failed,
                         i18n("Registered with the server, but the credentials could not be saved to "
                              "this system's secret store. Check that a keyring service "
                              "(gnome-keyring or kwallet) is running, then pair again."));
        return;
    case RegistrationOutcome::CredentialsNotSavedAndNotCleared:
        setPairingState(State::Failed,
                         i18n("Registered with the server, but the credentials could not be saved to "
                              "this system's secret store. Check that a keyring service "
                              "(gnome-keyring or kwallet) is running, then pair again. The "
                              "partially-written pairing record could also not be removed."));
        return;
    case RegistrationOutcome::PendingApproval: // routed to beginAwaitingApproval() before this
    case RegistrationOutcome::Failure:
        setPairingState(State::Failed,
                         result.detail.isEmpty() ? i18n("Pairing failed, please try again.") : result.detail);
        return;
    }
}
