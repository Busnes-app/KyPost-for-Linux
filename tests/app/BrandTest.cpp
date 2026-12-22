#include "Brand.h"

#include "theme/AppIcon.h"
#include "theme/AppTheme.h"

#include <QGuiApplication>
#include <QTest>

// What KY_BRAND selects, spelled out rather than read back from the same macros.
class BrandTest : public QObject
{
    Q_OBJECT

private slots:
    void namesAndLinks()
    {
#if KY_BRAND_KROTRI
        QCOMPARE(QStringLiteral(KY_BRAND_NAME), QStringLiteral("Krotri Mail"));
        QCOMPARE(QStringLiteral(KY_BRAND_CALENDAR_NAME), QStringLiteral("Krotri Calendar"));
        QCOMPARE(QStringLiteral(KY_BRAND_OPERATOR_LINE), QStringLiteral(u"Krotri, built on Ky\u00a0Technologies."));
        QCOMPARE(QStringLiteral(KY_BRAND_EULA_URL), QStringLiteral("https://krotri.com/eula.html"));
        QCOMPARE(QStringLiteral(KY_BRAND_PRIVACY_URL), QStringLiteral("https://krotri.com/privacy.html"));
        QCOMPARE(AppTheme::defaultPairId(), QStringLiteral("heather-pair"));
#else
        QCOMPARE(QStringLiteral(KY_BRAND_NAME), QStringLiteral("KyPost"));
        QCOMPARE(QStringLiteral(KY_BRAND_CALENDAR_NAME), QStringLiteral("KyCalendar"));
        QCOMPARE(QStringLiteral(KY_BRAND_OPERATOR_LINE), QStringLiteral("Built on Ky Technologies."));
        QCOMPARE(QStringLiteral(KY_BRAND_EULA_URL), QString());
        QCOMPARE(QStringLiteral(KY_BRAND_PRIVACY_URL), QString());
        QCOMPARE(AppTheme::defaultPairId(), QStringLiteral("busnes-pair"));
#endif
    }

    void hostedOrigin_data()
    {
        QTest::addColumn<QString>("domain");
        QTest::addColumn<QString>("origin");
        const QString live = QStringLiteral("https://mail.krotri.app");
        QTest::newRow("unset") << QString() << live;
        QTest::newRow("staging") << "staging.krotri.app" << "https://mail.staging.krotri.app";
        QTest::newRow("production") << "krotri.app" << live;
        // Anything that is not krotri.app or below it is production.
        for (const char* bad : {"evil.example", "krotri.app.evil.example", "evilkrotri.app", "krotri.app/x", "a@krotri.app",
                                "krotri.app\n", "krotri.app:8443", ".krotri.app", "https://krotri.app"})
            QTest::newRow(bad) << QString::fromLatin1(bad) << live;
    }

    void hostedOrigin()
    {
        QFETCH(QString, domain);
#if KY_BRAND_KROTRI
        QTEST(Brand::hostedMailOrigin(domain), "origin");
#else
        QCOMPARE(Brand::hostedMailOrigin(domain), QString()); // self-hosted: no built-in host
#endif
    }

    void exposedToQml()
    {
        qputenv("KY_HOSTED_DOMAIN", "staging.krotri.app");
        QQmlEngine engine;
        exposeBrand(&engine);
        qunsetenv("KY_HOSTED_DOMAIN");
        const QString page = engine.rootContext()->contextProperty(QStringLiteral("brandPairingPage")).toString();
#if KY_BRAND_KROTRI
        QCOMPARE(page, QStringLiteral("https://mail.staging.krotri.app/settings/account"));
#else
        QCOMPARE(page, QString());
#endif
    }

    // Heather purple or the self-hosted near-black, at the tile's top edge.
    void iconIsTheBrands()
    {
        const QColor tile = bundledAppIcon().pixmap(QSize(256, 256)).toImage().pixelColor(128, 12);
#if KY_BRAND_KROTRI
        QCOMPARE(tile, QColor(QStringLiteral("#5b4482")));
#else
        QVERIFY2(tile.lightness() < 60 && tile.blue() < 60, qPrintable(tile.name()));
#endif
    }
};

QTEST_MAIN(BrandTest)
#include "BrandTest.moc"
