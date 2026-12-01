#pragma once

#include <QQmlContext>
#include <QQmlEngine>

// The product's display name for QML, as `brandName`. KY_BRAND_NAME comes
// from the vendored brand config (packaging/brand/brand.cmake). main.cpp and
// every QML test harness call this, so the tests render the shipped name.
inline void exposeBrand(QQmlEngine* engine)
{
    engine->rootContext()->setContextProperty(QStringLiteral("brandName"), QStringLiteral(KY_BRAND_NAME));
}
