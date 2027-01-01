#include "pgp/PgpQrController.h"

#include "contacts/ContactFieldMapping.h"
#include "domain/PgpQrRepository.h"
#include "pgp/GoPgpBackend.h"
#include "net/NetworkError.h"
#include "net/HttpClient.h"
#include "net/NetworkExecutor.h"
#include "net/PgpQrClient.h"
#include "pgp/OpenPgpKeyImporter.h"
#include "pgp/PgpQrTargetValidator.h"

#include <KLocalizedString>

// Plain ZXing:: C++ API (not ZXingQt.h's Q_GADGET/Q_OBJECT wrapper types --
// those need moc processing, which AUTOMOC won't reach into for a vendored
// system header; see app/CMakeLists.txt's PgpQrController comment).
#include <ZXing/CreateBarcode.h>
#include <ZXing/WriteBarcode.h>

#include <QBuffer>
#include <QImage>
#include <QUrl>
#include <QVariantList>

PgpQrController::PgpQrController(PgpQrRepository& repository, NetworkExecutor& executor, QObject* parent)
    : QObject(parent)
    , m_repository(repository)
    , m_executor(executor)
{
}

bool PgpQrController::isBusy() const
{
    return m_isBusy;
}

QString PgpQrController::lastError() const
{
    return m_lastError;
}

// Whether the QR held here still belongs to the account this device is paired
// to. See the member's comment for why this is a read-time check.
bool PgpQrController::myQrStillOurs() const
{
    return !m_myQrUrl.isEmpty() && m_repository.stillCurrent(m_myQrIdentity);
}

QString PgpQrController::myQrUrl() const
{
    return myQrStillOurs() ? m_myQrUrl : QString();
}

QString PgpQrController::myQrExpiresAt() const
{
    return myQrStillOurs() ? m_myQrExpiresAt : QString();
}

QString PgpQrController::myFingerprint() const
{
    return myQrStillOurs() ? m_myFingerprint : QString();
}

bool PgpQrController::myFingerprintIsLocal() const
{
    return myQrStillOurs() && m_myFingerprintIsLocal;
}

QString PgpQrController::scannedName() const
{
    return m_scannedName;
}

QString PgpQrController::scannedFingerprint() const
{
    return m_scannedFingerprint;
}

QString PgpQrController::scannedPublicKey() const
{
    return m_scannedPublicKey;
}

bool PgpQrController::scannedVerified() const
{
    return m_scannedVerified;
}

void PgpQrController::setBusy(bool busy)
{
    if (m_isBusy == busy)
        return;
    m_isBusy = busy;
    emit isBusyChanged();
}

void PgpQrController::setLastError(const QString& error)
{
    if (m_lastError == error)
        return;
    m_lastError = error;
    emit lastErrorChanged();
}

void PgpQrController::refreshMyQrCode()
{
    // Coalescing, not a re-entrancy guard: with the blocking call off this
    // thread there is no nested event loop to be re-entered through. What is
    // left to prevent is PgpMyQrCode.qml's auto-refresh timer firing on top
    // of a fetch that is already out, which would race to set myQrUrl.
    if (m_inNetworkCall)
        return;

    // Resolved HERE. PairingStore caches and is mutated by the credential
    // gate, so it stays confined to this thread; only the plain values below
    // cross to the executor.
    const std::optional<std::pair<QUrl, RelayAuth>> pairing = m_repository.resolvePairing();
    if (!pairing.has_value()) {
        setLastError(i18n("Not paired"));
        return;
    }

    m_inNetworkCall = true;
    setBusy(true);

    const QUrl serverBaseUrl = pairing->first;
    const RelayAuth auth = pairing->second;
    // The account the request is FOR, read now: the reply can land after a
    // different account has paired, and stamping it with that one made the
    // read-time ownership check pass for the previous account's code.
    const PairingIdentity requestedFor = m_repository.currentIdentity();
    m_executor.run(
        this,
        [serverBaseUrl, auth, account = m_repository.keyAccount()](HttpClient& http) {
            const GoPgpAccountScope scope(account);
            return PgpQrRepository::fetchTokenWith(http, serverBaseUrl, auth);
        },
        [this, requestedFor](const PgpQrTokenOutcome& outcome) {
            m_inNetworkCall = false;
            setBusy(false);
            applyTokenOutcome(outcome, requestedFor);
        });
}

void PgpQrController::applyTokenOutcome(const PgpQrTokenOutcome& outcome, const PairingIdentity& requestedFor)
{
    switch (outcome.status) {
    case PgpQrTokenStatus::Success:
        setLastError(QString());
        // Stamped with the account it was issued for, so a later read can
        // tell whether that account is still this device's.
        m_myQrIdentity = requestedFor;
        m_myQrUrl = outcome.url;
        m_myQrExpiresAt = outcome.expiresAt;
        m_myFingerprint = outcome.fingerprint;
        m_myFingerprintIsLocal = outcome.fingerprintIsLocal;
        emit myQrDataChanged();
        break;
    case PgpQrTokenStatus::NotPaired:
        setLastError(i18n("Not paired"));
        break;
    case PgpQrTokenStatus::NoPgpIdentity:
        setLastError(i18n("You haven't set up PGP encryption yet"));
        break;
    case PgpQrTokenStatus::Unauthorized:
        setLastError(i18n("Session expired -- please re-pair this device"));
        break;
    case PgpQrTokenStatus::ServiceUnavailable:
        setLastError(i18n("PGP QR exchange is unavailable right now"));
        break;
    case PgpQrTokenStatus::Retry:
        setLastError(outcome.detail.isEmpty() ? i18n("Failed to load QR code, try again") : outcome.detail);
        break;
    }
}

QString PgpQrController::myQrImageDataUrl() const
{
    // Through the guarded accessor: rendering the raw member would draw a
    // scannable code for an account this device no longer has.
    const QString url = myQrUrl();
    if (url.isEmpty())
        return QString();

    const ZXing::CreatorOptions creatorOptions(ZXing::BarcodeFormat::QRCode);
    const ZXing::Barcode barcode = ZXing::CreateBarcodeFromText(url.toStdString(), creatorOptions);
    if (!barcode.isValid())
        return QString();

    // WriteBarcodeToImage renders single-byte-per-pixel (Lum/grayscale)
    // data with no padding between rows -- width itself is the correct
    // bytesPerLine, same as zxing-cpp's own ZXingQt::Barcode::toImage()
    // reference implementation. .copy() takes ownership of the pixel data
    // before ZXing::Image (and the buffer QImage was only a view over) goes
    // out of scope.
    const ZXing::Image zxImage = ZXing::WriteBarcodeToImage(barcode);
    const QImage image =
        QImage(zxImage.data(), zxImage.width(), zxImage.height(), zxImage.width(), QImage::Format_Grayscale8).copy();

    QByteArray pngBytes;
    QBuffer buffer(&pngBytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");

    return QStringLiteral("data:image/png;base64,") + QString::fromLatin1(pngBytes.toBase64());
}

namespace {

// Both the initial QR target and every redirect hop must satisfy this.
//
// The path is normalized first: Qt resolves dot segments when it puts the
// request on the wire but keeps them in QUrl::path(), so
// "/api/pgp/qr/key/../../../../internal/admin" satisfied a naive
// contains() check while actually requesting "/internal/admin".
bool isPermittedQrEndpoint(const QUrl& url)
{
    if (!isSafeQrTarget(url))
        return false;
    // endsWith, not contains: the wire contract is
    // GET {base}/api/pgp/qr/key?t=<token> -- the capability token is the
    // QUERY parameter, so the path ENDS at this route and nothing legitimate
    // follows it. contains() also accepted "/api/pgp/qr/key-backup",
    // "/api/pgp/qr/keyanything" and "/api/pgp/qr/key/admin"; applied to every
    // redirect hop, that let a permitted host aim the token at any path it
    // liked. The prefix is left open because a relay may be deployed under a
    // base path.
    return url.adjusted(QUrl::NormalizePathSegments).path().endsWith(QStringLiteral("/api/pgp/qr/key"));
}

} // namespace

void PgpQrController::scanQrPayload(const QString& decodedText)
{
    // Coalescing: a camera can decode the same code many times a second, so
    // without this every frame would start another fetch.
    if (m_inNetworkCall)
        return;

    // No RelayAuth -- the token in the URL is the sole credential, and the
    // scan target may be a different server than this device's own paired
    // one, so this deliberately doesn't route through m_repository at all.
    const PgpQrCode code = parsePgpQrCode(decodedText);
    if (!code.keyUrl.isValid() || !isPermittedQrEndpoint(code.keyUrl)) {
        setLastError(i18n("That QR code isn't a PGP key-exchange code"));
        return;
    }
    if (code.hasFingerprint && code.fingerprint.isEmpty()) {
        refuseScan(mismatchError());
        return;
    }

    m_inNetworkCall = true;
    setBusy(true);
    // VibeSec finding: a URL that legitimately passes isSafeQrTarget above
    // could still 302 the actual fetch to a link-local/metadata address --
    // HttpClient follows redirects by default, and that redirect target was
    // never re-validated. Passing isSafeQrTarget through as fetchKey's
    // redirect validator closes that gap: every hop, not just the
    // QR-encoded URL itself, has to pass the same check.
    // The redirect validator must apply the SAME predicate as the initial
    // check, path included. Passing only isSafeQrTarget let a permitted host
    // 302 the fetch to any path on a loopback service -- which
    // isSafeQrTarget deliberately allows over plain http, so the certificate
    // pin never engaged either.
    //
    // No pairing is involved at all, so unlike refreshMyQrCode() the whole
    // request moves -- there is no store to keep on this thread.
    m_executor.run(
        this,
        [qrUrl = code.keyUrl](HttpClient& http) {
            PgpQrClient client(http);
            PgpQrKeyResult result = client.fetchKey(qrUrl, isPermittedQrEndpoint);
            // Computed from the key itself; the relay's claim is never used.
            if (!result.error.has_value())
                result.fingerprint = publicKeyFingerprint(result.publicKey.toUtf8());
            return result;
        },
        [this, code](const PgpQrKeyResult& result) {
            m_inNetworkCall = false;
            setBusy(false);
            applyKeyResult(result, code);
        });
}

void PgpQrController::applyKeyResult(const PgpQrKeyResult& result, const PgpQrCode& code)
{
    if (!result.error.has_value()) {
        if (result.fingerprint.isEmpty()) {
            refuseScan(i18n("This key couldn't be read on this device"));
            return;
        }
        if (code.hasFingerprint && result.fingerprint != code.fingerprint) {
            refuseScan(mismatchError());
            return;
        }
        setLastError(QString());
        m_scannedName = result.name;
        m_scannedFingerprint = result.fingerprint;
        m_scannedPublicKey = result.publicKey;
        m_scannedContactCard = result.contactCard.value_or(Contact());
        m_scannedVerified = code.hasFingerprint;
        emit scanResultChanged();
        return;
    }

    if (result.statusCode == 404) {
        setLastError(i18n("This person hasn't set up PGP encryption yet"));
    } else if (*result.error == NetworkError::Unauthorized) {
        // 403 here means "invalid or expired token" (handlePGPQRKey), not
        // this device's own auth -- distinct wording from the token-fetch
        // side's 401 handling above.
        setLastError(i18n("That code has expired -- ask them to refresh and scan again"));
    } else if (*result.error == NetworkError::ServiceUnavailable) {
        setLastError(i18n("PGP QR exchange is unavailable right now"));
    } else {
        setLastError(result.detail.isEmpty() ? i18n("Failed to fetch key, try again") : result.detail);
    }
}

void PgpQrController::clearScanResult()
{
    setLastError(QString());
    m_scannedName.clear();
    m_scannedFingerprint.clear();
    m_scannedPublicKey.clear();
    m_scannedContactCard = Contact();
    m_scannedVerified = false;
    emit scanResultChanged();
}

// Nothing from a refused scan is left for the Save button to pick up.
void PgpQrController::refuseScan(const QString& error)
{
    clearScanResult();
    setLastError(error);
}

QString PgpQrController::mismatchError()
{
    return i18n("This key doesn't match the code they showed you. Nothing was saved.");
}

QVariantMap PgpQrController::scannedContactCardFields() const
{
    QVariantMap fields;
    fields[QStringLiteral("org")] = m_scannedContactCard.org.value_or(QString());
    fields[QStringLiteral("notes")] = m_scannedContactCard.notes.value_or(QString());
    fields[QStringLiteral("emails")] = entriesToVariantList(m_scannedContactCard.emails, emailEntryToMap);
    fields[QStringLiteral("phones")] = entriesToVariantList(m_scannedContactCard.phones, phoneEntryToMap);
    fields[QStringLiteral("addresses")] = entriesToVariantList(m_scannedContactCard.addresses, addressEntryToMap);
    fields[QStringLiteral("department")] = m_scannedContactCard.department.value_or(QString());
    fields[QStringLiteral("pronouns")] = m_scannedContactCard.pronouns.value_or(QString());
    fields[QStringLiteral("phoneticGivenName")] = m_scannedContactCard.phoneticGivenName.value_or(QString());
    fields[QStringLiteral("phoneticFamilyName")] = m_scannedContactCard.phoneticFamilyName.value_or(QString());
    fields[QStringLiteral("ims")] = entriesToVariantList(m_scannedContactCard.ims, imEntryToMap);
    fields[QStringLiteral("websites")] = entriesToVariantList(m_scannedContactCard.websites, urlEntryToMap);
    fields[QStringLiteral("relations")] = entriesToVariantList(m_scannedContactCard.relations, relationEntryToMap);
    fields[QStringLiteral("events")] = entriesToVariantList(m_scannedContactCard.events, eventEntryToMap);
    fields[QStringLiteral("customFields")] =
        entriesToVariantList(m_scannedContactCard.customFields, customFieldEntryToMap);
    return fields;
}
