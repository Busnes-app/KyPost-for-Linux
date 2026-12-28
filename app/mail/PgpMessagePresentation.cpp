#include "mail/PgpMessagePresentation.h"

#include <KLocalizedString>

#include <QUrlQuery>

#include <optional>

QString pgpRowMarker(PgpMessageState state)
{
    switch (state) {
    case PgpMessageState::ClientProtected:
        return QStringLiteral("\U0001F512"); // lock
    case PgpMessageState::DecryptFailed:
        return QStringLiteral("⚠"); // warning sign
    case PgpMessageState::SignedOnly:
    case PgpMessageState::None:
    case PgpMessageState::DecryptedByServer:
        break;
    }
    return {};
}

QString pgpRowMarkerAccessibleName(PgpMessageState state)
{
    switch (state) {
    case PgpMessageState::ClientProtected:
        return i18n("Encrypted; decrypt with your key");
    case PgpMessageState::DecryptFailed:
        return i18n("Encrypted, could not be decrypted");
    case PgpMessageState::SignedOnly:
    case PgpMessageState::None:
    case PgpMessageState::DecryptedByServer:
        break;
    }
    return {};
}

QString pgpSignatureLabel(PgpSignatureVerdict verdict, const QString& signedBy)
{
    switch (verdict) {
    case PgpSignatureVerdict::None:
        return i18n("Encrypted, but not signed.");
    case PgpSignatureVerdict::ValidFromSender:
        return signedBy.isEmpty() ? i18n("Signed, and the signature checks out.")
                                   : i18n("Signed by %1.", signedBy);
    case PgpSignatureVerdict::ValidFromUnknownKey:
        // Deliberately not "signed by someone else": this client cannot say
        // who, only that the key is not one associated with the address the
        // message claims to come from.
        return signedBy.isEmpty()
            ? i18n("This message is signed, but not by a key known for its sender.")
            : i18n("This message is signed, but not by any key known for %1.", signedBy);
    case PgpSignatureVerdict::Invalid:
        return i18n("The signature on this message is not valid. It may have been altered.");
    case PgpSignatureVerdict::CannotCheck:
        // Never phrased as a fault. Nothing failed; the question could not be
        // asked.
        return i18n("This message is signed, but there is no key available to check the signature "
                     "against.");
    case PgpSignatureVerdict::TooWeak:
        return i18n("This message is signed with a key or hash too weak to trust, so the signature "
                    "proves nothing about who sent it.");
    }
    return {};
}

bool pgpSignatureIsWarning(PgpSignatureVerdict verdict)
{
    return verdict == PgpSignatureVerdict::CannotCheck
        || verdict == PgpSignatureVerdict::ValidFromUnknownKey
        || verdict == PgpSignatureVerdict::Invalid
        || verdict == PgpSignatureVerdict::TooWeak;
}

QString pgpReadFailureMessage(PgpReadStatus status)
{
    switch (status) {
    case PgpReadStatus::SignedOnly:
    case PgpReadStatus::Decrypted:
        return {};
    case PgpReadStatus::NoCiphertext:
        return i18n("This message carries no readable OpenPGP payload.");
    case PgpReadStatus::ServerCustody:
        return i18n("This account's key is still held by the server. Finish moving it to this "
                     "device in webmail, and encrypted mail will open here.");
    case PgpReadStatus::TooLarge:
        return i18n("This message is too large to open here. Read it in webmail.");
    case PgpReadStatus::FetchFailed:
        return i18n("Could not reach the server to fetch this message. Try again.");
    case PgpReadStatus::NoSecretKey:
        return i18n("This message was encrypted to a key this computer does not have. Open it "
                     "where you keep that key.");
    case PgpReadStatus::CancelledOrWrongPassphrase:
        return i18n("Unlocking your key was cancelled, or the passphrase was wrong.");
    case PgpReadStatus::KeyRefused:
        return i18n("GnuPG on this computer refused to use your key. This is not a fault in the "
                     "message. Install your system's updates, or read it in webmail.");
    case PgpReadStatus::Malformed:
        return i18n("This message is not readable OpenPGP data.");
    case PgpReadStatus::EngineUnavailable:
        return i18n("GnuPG is not available on this computer, so encrypted mail cannot be opened "
                     "here.");
    }
    return {};
}

bool pgpReadIsRetryable(PgpReadStatus status)
{
    return status == PgpReadStatus::FetchFailed;
}

QString pgpBannerTitle(PgpMessageState state)
{
    switch (state) {
    case PgpMessageState::ClientProtected:
        return i18n("This message is end-to-end encrypted");
    case PgpMessageState::DecryptFailed:
        return i18n("This message could not be decrypted");
    case PgpMessageState::DecryptedByServer:
        return i18n("Decrypted by the server");
    case PgpMessageState::SignedOnly:
        return i18n("This message has an OpenPGP signature");
    case PgpMessageState::None:
        break;
    }
    return {};
}

QString pgpBannerBody(PgpMessageState state, const QString& decryptError)
{
    switch (state) {
    case PgpMessageState::ClientProtected:
        // Deliberately names *why* rather than apologising: the account is
        // configured so the server cannot read it either, which is the
        // feature working, not a failure.
        return i18n("Decrypt with your GnuPG key to read this message, or open it in webmail where you keep your key.");
    case PgpMessageState::DecryptFailed:
        return decryptError.trimmed().isEmpty()
            ? i18n("The server tried to decrypt this message and failed.")
            : i18n("The server tried to decrypt this message and failed: %1", decryptError.trimmed());
    case PgpMessageState::DecryptedByServer:
        return i18n("This message arrived encrypted. The server decrypted it to show it here, "
                    "which means the server could read its contents.");
    case PgpMessageState::SignedOnly:
        return i18n("Verify the signature to check the signed content and its sender. This message is not encrypted.");
    case PgpMessageState::None:
        break;
    }
    return {};
}

namespace {

// The one place the webmail base URL is vetted, shared by every webmail*Url()
// below. https-only and host-bearing: these URLs are handed
// to an external browser, so a pairing holding a file://, javascript: or
// otherwise degraded base must never reach one, and requiring https (not
// merely "not file") stops a downgraded pairing from putting a mailbox name
// or message id on the wire in the clear.
//
// Returns a URL with `path` as the path and any inherited query/fragment
// cleared, ready for the caller to set its own query.
std::optional<QUrl> webmailBase(const QUrl& serverBaseUrl, const QString& path = QStringLiteral("/read"))
{
    if (!serverBaseUrl.isValid() || serverBaseUrl.isRelative())
        return std::nullopt;
    if (serverBaseUrl.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) != 0)
        return std::nullopt;
    if (serverBaseUrl.host().isEmpty())
        return std::nullopt;

    QUrl url = serverBaseUrl;
    url.setPath(path);
    // Cleared explicitly: a base URL carrying its own query or fragment would
    // otherwise leak into the link, and setQuery() below only replaces the query.
    url.setFragment(QString());
    url.setQuery(QUrlQuery());
    return url;
}

} // namespace

QUrl webmailReadUrl(const QUrl& serverBaseUrl, const QString& mailbox, const QString& messageId)
{
    const std::optional<QUrl> base = webmailBase(serverBaseUrl);
    if (!base.has_value())
        return {};
    if (messageId.isEmpty())
        return {};

    QUrl url = *base;
    QUrlQuery query;
    if (!mailbox.isEmpty())
        query.addQueryItem(QStringLiteral("mailbox"), mailbox);
    query.addQueryItem(QStringLiteral("message"), messageId);
    url.setQuery(query);
    return url;
}

// Targets a mailbox rather than one message: POST /api/mail/draft answers with
// a bare {ok:true} and no UID, so a saved draft has nothing to link to.
QUrl webmailMailboxUrl(const QUrl& serverBaseUrl, const QString& mailbox)
{
    const std::optional<QUrl> base = webmailBase(serverBaseUrl);
    if (!base.has_value())
        return {};
    if (mailbox.isEmpty())
        return {};

    QUrl url = *base;
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("mailbox"), mailbox);
    url.setQuery(query);
    return url;
}

QUrl webmailEncryptionSetupUrl(const QUrl& serverBaseUrl)
{
    return webmailBase(serverBaseUrl, QStringLiteral("/setup/encryption")).value_or(QUrl());
}

QUrl webmailKeySetupUrl(const QUrl& serverBaseUrl)
{
    QUrl url = webmailBase(serverBaseUrl, QStringLiteral("/settings/account")).value_or(QUrl());
    if (!url.isEmpty())
        url.setQuery(QStringLiteral("tab=mail"));
    return url;
}
