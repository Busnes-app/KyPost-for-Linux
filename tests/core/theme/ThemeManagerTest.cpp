#include "theme/ThemeManager.h"

#include "stores/SettingsStore.h"

#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

using AppTheme::Mode;
using AppTheme::Selection;

namespace {
#if KY_BRAND_KROTRI
const QString kBrand = QStringLiteral("heather"), kBrandName = QStringLiteral("Heather");
#else
const QString kBrand = QStringLiteral("busnes"), kBrandName = QStringLiteral("Busnes");
#endif
const QString kDefaultPair = kBrand + QStringLiteral("-pair");
const QString kDefaultLight = kBrand + QStringLiteral("-light");
const QString kDefaultDark = kBrand + QStringLiteral("-dark");

ThemePalette half(const QString& id)
{
    return AppTheme::findHalf(id)->palette;
}

// The raw stored value, bypassing SettingsStore's fallback.
QVariant storedThemeId(const QString& path)
{
    return QSettings(path, QSettings::IniFormat).value(QStringLiteral("appearance/themeId"));
}
} // namespace

class ThemeManagerTest : public QObject
{
    Q_OBJECT

private slots:
    void freshStoreIsBrandPairFollowingSystem();
    void setSystemDarkSwitchesSystemMode();
    void migratesSavedValueWithoutWriting_data();
    void migratesSavedValueWithoutWriting();
    void forcedHalfIgnoresSystemDark();
    void setPairKeepsModeAndPersists();
    void setModePersistsHalfId();
    void setPairIgnoresUnknownPair();
    void persistenceRoundTripsAcrossManagers();
};

void ThemeManagerTest::freshStoreIsBrandPairFollowingSystem()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("settings.ini"));
    SettingsStore store(path);

    ThemeManager dark(store, true);
    QCOMPARE(dark.selection(), (Selection{kDefaultPair, Mode::System}));
    QCOMPARE(dark.palette(), half(kDefaultDark));

    ThemeManager light(store, false);
    QCOMPARE(light.palette(), half(kDefaultLight));
    QCOMPARE(light.half().name, kBrandName + " Light");

    QVERIFY(!storedThemeId(path).isValid());
}

void ThemeManagerTest::setSystemDarkSwitchesSystemMode()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsStore store(dir.filePath(QStringLiteral("settings.ini")));
    store.setThemeId(QStringLiteral("forest-pair"));

    ThemeManager manager(store, false);
    QCOMPARE(manager.palette(), half("forest-light"));
    manager.setSystemDark(true);
    QCOMPARE(manager.palette(), half("forest"));
    manager.setSystemDark(false);
    QCOMPARE(manager.palette(), half("forest-light"));
}

// What an older build saved under appearance/themeId, what it paints now
// under a light and a dark desktop. The stored value is left as it was.
void ThemeManagerTest::migratesSavedValueWithoutWriting_data()
{
    QTest::addColumn<QString>("saved");
    QTest::addColumn<QString>("onLight");
    QTest::addColumn<QString>("onDark");

    QTest::newRow("brand light forced") << kBrandName + " Light" << kDefaultLight << kDefaultLight;
    QTest::newRow("brand dark forced") << kBrandName + " Dark" << kDefaultDark << kDefaultDark;
#if KY_BRAND_KROTRI
    QTest::newRow("Busnes Light forced") << "Busnes Light" << kDefaultLight << kDefaultLight;
    QTest::newRow("Busnes Dark forced") << "Busnes Dark" << kDefaultDark << kDefaultDark;
#endif
    QTest::newRow("Follow system") << "Follow system" << kDefaultLight << kDefaultDark;
    QTest::newRow("Dark Matter keeps its half") << "Dark Matter" << "dark-matter" << "dark-matter";
    QTest::newRow("Paper Clean keeps its half") << "Paper Clean" << "paper" << "paper";
    QTest::newRow("retired Ocean") << "Ocean" << kDefaultLight << kDefaultDark;
    QTest::newRow("retired Ky pair") << "ky-pair" << kDefaultLight << kDefaultDark;
    QTest::newRow("removed Sky") << "Sky" << kDefaultLight << kDefaultDark;
    QTest::newRow("garbage") << "Bogus" << kDefaultLight << kDefaultDark;
}

void ThemeManagerTest::migratesSavedValueWithoutWriting()
{
    QFETCH(QString, saved);
    QFETCH(QString, onLight);
    QFETCH(QString, onDark);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("settings.ini"));
    SettingsStore store(path);
    store.setThemeId(saved);

    ThemeManager manager(store, false);
    QCOMPARE(manager.palette(), AppTheme::findHalf(onLight)->palette);
    manager.setSystemDark(true);
    QCOMPARE(manager.palette(), AppTheme::findHalf(onDark)->palette);
    QCOMPARE(storedThemeId(path).toString(), saved);
}

void ThemeManagerTest::forcedHalfIgnoresSystemDark()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsStore store(dir.filePath(QStringLiteral("settings.ini")));
    store.setThemeId(QStringLiteral("paper"));

    ThemeManager manager(store, true);
    QCOMPARE(manager.selection(), (Selection{"nord-pair", Mode::Light}));
    QCOMPARE(manager.palette(), half("paper"));
    manager.setSystemDark(false);
    QCOMPARE(manager.palette(), half("paper"));
}

void ThemeManagerTest::setPairKeepsModeAndPersists()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("settings.ini"));
    SettingsStore store(path);
    store.setThemeId(kBrandName + " Dark");

    ThemeManager manager(store, false);
    manager.setPair(QStringLiteral("keystone-pair"));
    QCOMPARE(manager.selection(), (Selection{"keystone-pair", Mode::Dark}));
    QCOMPARE(manager.palette(), half("keystone-dark"));
    QCOMPARE(storedThemeId(path).toString(), QStringLiteral("keystone-dark"));
}

void ThemeManagerTest::setModePersistsHalfId()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("settings.ini"));
    SettingsStore store(path);

    ThemeManager manager(store, true);
    manager.setMode(Mode::Light);
    QCOMPARE(manager.palette(), half(kDefaultLight));
    QCOMPARE(storedThemeId(path).toString(), kDefaultLight);
    manager.setMode(Mode::System);
    QCOMPARE(manager.palette(), half(kDefaultDark));
    QCOMPARE(storedThemeId(path).toString(), kDefaultPair);
}

void ThemeManagerTest::setPairIgnoresUnknownPair()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("settings.ini"));
    SettingsStore store(path);
    store.setThemeId(QStringLiteral("damson-pair"));

    ThemeManager manager(store, false);
    for (const QString& bogus : {QStringLiteral("Sky"), QStringLiteral("ocean-pair"), QStringLiteral("nord"), QStringLiteral("Nord"), QString()})
        manager.setPair(bogus);
    QCOMPARE(manager.selection(), (Selection{"damson-pair", Mode::System}));
    QCOMPARE(storedThemeId(path).toString(), QStringLiteral("damson-pair"));
}

void ThemeManagerTest::persistenceRoundTripsAcrossManagers()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("settings.ini"));
    {
        SettingsStore store(path);
        ThemeManager manager(store, false);
        manager.setPair(QStringLiteral("matter-pair"));
        manager.setMode(Mode::Dark);
    }
    SettingsStore store(path);
    ThemeManager manager(store, false);
    QCOMPARE(manager.selection(), (Selection{"matter-pair", Mode::Dark}));
    QCOMPARE(manager.palette(), half("dark-matter"));
}

QTEST_APPLESS_MAIN(ThemeManagerTest)
#include "ThemeManagerTest.moc"
