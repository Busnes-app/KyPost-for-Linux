#include "Brand.h"
#include "pairing/ServerAddress.h"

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
        QCOMPARE(QStringLiteral(KY_BRAND_ACCOUNT_NAME), QStringLiteral("Krotri Account"));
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

    // "Use a self-hosted server": what is typed, and the only thing that is
    // ever shown or opened. Hosted names are refused however they are written.
    void selfHostedAddress_data()
    {
        using ServerAddress::Problem;
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QString>("origin");
        QTest::addColumn<int>("problem");
        const auto good = [](const char* typed, const char* origin) {
            QTest::newRow(typed) << QString::fromUtf8(typed) << QString::fromLatin1(origin) << int(Problem::None);
        };
        const auto bad = [](const char* typed, Problem problem) {
            QTest::newRow(qPrintable(QStringLiteral("refused: ") + QString::fromUtf8(typed)))
                << QString::fromUtf8(typed) << QString() << int(problem);
        };
        good("mail.example.com", "https://mail.example.com");
        good("  https://Mail.Example.COM/  ", "https://mail.example.com");
        good("mail.example.com.", "https://mail.example.com");
        good("mail.example.com:8443", "https://mail.example.com:8443");
        good("https://mail.example.com:443/settings/account?x=1#y", "https://mail.example.com");
        good("HTTPS://mail.example.com", "https://mail.example.com");
        good("[2001:db8::1]:8443", "https://[2001:db8::1]:8443");
        good("192.0.2.7", "https://192.0.2.7");
        good("bücher.example", "https://xn--bcher-kva.example");

        // The hosted service, in every spelling that resolves to it.
        for (const char* hosted :
             {"krotri.app", "mail.krotri.app", "mail.staging.krotri.app", "https://mail.krotri.app/settings/account",
              "KROTRI.APP", "Mail.Krotri.App", "krotri.app.", "krotri.app:443", "krotri.app:8443",
              "user@krotri.app", "https://user:pw@mail.krotri.app", "https://mail.example.com@krotri.app",
              "http://krotri.app", "krotri\u3002app", "ｋｒｏｔｒｉ.app", "krotri\u00AD.app"})
            bad(hosted, Problem::Hosted);

        // Not the hosted service, only written to look like it: another
        // server, shown under its real name.
        good("krotri.app.example.com", "https://krotri.app.example.com");
        good("notkrotri.app", "https://notkrotri.app");
        good("krotri.application", "https://krotri.application");
        good("krotri-app.example", "https://krotri-app.example");
        good("mail.example.com/krotri.app", "https://mail.example.com");
        good("mail.example.com#@krotri.app", "https://mail.example.com");
        good("kr\u043Etri.app", "https://xn--krtri-kye.app"); // Cyrillic o

        // https only, loopback included.
        for (const char* clear : {"http://mail.example.com", "http://127.0.0.1:8080", "http://localhost", "http://[::1]",
                                  "ftp://mail.example.com", "javascript://mail.example.com/%0Aalert(1)"})
            bad(clear, Problem::NotHttps);
        bad("me@example.com", Problem::UserInfo);
        bad("https://krotri.app@mail.example.com", Problem::UserInfo);
        // QUrl refuses percent-encoded ASCII and empty labels in a host outright.
        for (const char* junk : {"krotri%2Eapp", "%6Brotri.app", "mail.krotri.app..", "", "   ", "https://", ".", "mail example.com", "mail.example.com:port",
                                 "mail.example.com:99999", "krotri.app\\@mail.example.com",
                                 "https:krotri.app", "file:///etc/passwd", "kypost://native-pair?sub=1"})
            if (QByteArray(junk).startsWith("kypost"))
                bad(junk, Problem::NotHttps);
            else
                bad(junk, Problem::Invalid);
    }

    void selfHostedAddress()
    {
        QFETCH(QString, typed);
        const ServerAddress::Result got = ServerAddress::parse(typed);
        QTEST(got.origin, "origin");
        QTEST(int(got.problem), "problem");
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
