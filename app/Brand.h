#pragma once

#include <QQmlContext>
#include <QQmlEngine>
#include <QRegularExpression>
#include <QString>

// The brand (packaging/brand/brand.cmake, KY_BRAND=krotri|ky) for QML. main.cpp
// and every QML test harness call exposeBrand(), so the tests render what ships.
namespace Brand {

// Where the hosted Krotri Mail lives. `domain` is the staging override
// (KY_HOSTED_DOMAIN=staging.krotri.app): only krotri.app and names below it
// count, anything else is production. The Ky build has no hosted service.
inline QString hostedMailOrigin(const QString& domain)
{
#if KY_BRAND_KROTRI
    static const QRegularExpression ours(QStringLiteral("\\A(?:[a-z0-9-]+\\.)*krotri\\.app\\z"));
    return QStringLiteral("https://mail.")
        + (ours.match(domain).hasMatch() ? domain : QStringLiteral("krotri.app"));
#else
    Q_UNUSED(domain);
    return {};
#endif
}

} // namespace Brand

// brandName: the product's display name.
// brandAccountName: the suite account ("Krotri Account").
// brandOperatorLine, brandEulaUrl, brandPrivacyUrl: the legal footer; the
//   links are empty in the Ky build.
// brandPairingPage: the hosted page that pairs a device, the Krotri build's
//   first choice. Empty in the Ky build.
inline void exposeBrand(QQmlEngine* engine)
{
    QQmlContext* context = engine->rootContext();
    const QString origin = Brand::hostedMailOrigin(qEnvironmentVariable("KY_HOSTED_DOMAIN"));
    context->setContextProperty(QStringLiteral("brandName"), QStringLiteral(KY_BRAND_NAME));
    context->setContextProperty(QStringLiteral("brandAccountName"), QStringLiteral(KY_BRAND_ACCOUNT_NAME));
    context->setContextProperty(QStringLiteral("brandOperatorLine"), QStringLiteral(KY_BRAND_OPERATOR_LINE));
    context->setContextProperty(QStringLiteral("brandEulaUrl"), QStringLiteral(KY_BRAND_EULA_URL));
    context->setContextProperty(QStringLiteral("brandPrivacyUrl"), QStringLiteral(KY_BRAND_PRIVACY_URL));
    context->setContextProperty(QStringLiteral("brandPairingPage"),
                                origin.isEmpty() ? QString() : origin + QStringLiteral("/settings/account"));
}
