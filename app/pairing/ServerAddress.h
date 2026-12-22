#pragma once

#include <QString>
#include <QUrl>

// The self-hosted server address typed on the pairing page of the Krotri build
// ("Use a self-hosted server"). The typed text is parsed once, and only the
// result is ever shown or opened: "https://" plus the ASCII host and port. A
// name that reads like another one (Unicode, upper case, a trailing dot, a user
// name in front) is therefore judged, shown and opened as the host it really is.
namespace ServerAddress {

enum class Problem { None, Invalid, NotHttps, UserInfo, Hosted };

struct Result
{
    QString origin; // empty unless problem is None
    Problem problem = Problem::Invalid;
};

// krotri.app and every name below it: the hosted service, which signs in with
// its own account and never through a self-hosted form. `host` is ASCII, lower case.
inline bool isHosted(const QString& host)
{
    return host == QLatin1String("krotri.app") || host.endsWith(QLatin1String(".krotri.app"));
}

inline Result parse(const QString& typed)
{
    QString text = typed.trimmed();
    if (text.isEmpty())
        return {};
    if (!text.contains(QLatin1String("://")))
        text.prepend(QLatin1String("https://"));

    const QUrl url(text, QUrl::StrictMode);
    // QUrl has already lower-cased the host and applied IDN mapping, and refuses
    // percent-encoded ASCII and empty labels in it.
    QString host = url.isValid() ? url.host(QUrl::FullyEncoded) : QString();
    while (host.endsWith(QLatin1Char('.')))
        host.chop(1);
    if (host.isEmpty())
        return {};

    // First, so that no other message invites a second try at the hosted name.
    if (isHosted(host))
        return {{}, Problem::Hosted};
    // No loopback exception: plain http is refused in every build.
    if (url.scheme() != QLatin1String("https"))
        return {{}, Problem::NotHttps};
    if (!url.userInfo().isEmpty())
        return {{}, Problem::UserInfo};

    // Path, query and fragment are dropped: people paste the page they are on.
    QUrl origin;
    origin.setScheme(QStringLiteral("https"));
    origin.setHost(host);
    if (url.port() != 443)
        origin.setPort(url.port());
    return {origin.toString(QUrl::FullyEncoded), Problem::None};
}

} // namespace ServerAddress
