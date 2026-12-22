#include "theme/ThemeManager.h"

#include "stores/SettingsStore.h"

#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

using AppTheme::Mode;
using AppTheme::Selection;

namespace {
ThemePalette half(const char* id)
{
    return AppTheme::findHalf(QString::fromLatin1(id))->palette;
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
    void freshStoreIsHeatherFollowingSystem();
    void setSystemDarkSwitchesSystemMode();
    void migratesSavedValueWithoutWriting_data();
    void migratesSavedValueWithoutWriting();
    void forcedHalfIgnoresSystemDark();
    void setPairKeepsModeAndPersists();
    void setModePersistsHalfId();
    void setPairIgnoresUnknownPair();
    void persistenceRoundTripsAcrossManagers();
};

void ThemeManagerTest::freshStoreIsHeatherFollowingSystem()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("settings.ini"));
    SettingsStore store(path);

    ThemeManager dark(store, true);
    QCOMPARE(dark.selection(), (Selection{"heather-pair", Mode::System}));
    QCOMPARE(dark.palette(), half("heather-dark"));

    ThemeManager light(store, false);
    QCOMPARE(light.palette(), half("heather-light"));
    QCOMPARE(light.half().name, QStringLiteral("Heather Light"));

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

    QTest::newRow("Busnes Light forced") << "Busnes Light" << "heather-light" << "heather-light";
    QTest::newRow("Busnes Dark forced") << "Busnes Dark" << "heather-dark" << "heather-dark";
    QTest::newRow("Follow system") << "Follow system" << "heather-light" << "heather-dark";
    QTest::newRow("Forest keeps its half") << "Forest" << "forest" << "forest";
    QTest::newRow("removed Ocean") << "Ocean" << "heather-light" << "heather-dark";
    QTest::newRow("removed Polished Ky") << "Polished Ky" << "heather-light" << "heather-dark";
    QTest::newRow("removed Sky") << "Sky" << "heather-light" << "heather-dark";
    QTest::newRow("removed Cyber Punk") << "Cyber Punk" << "heather-light" << "heather-dark";
    QTest::newRow("garbage") << "Bogus" << "heather-light" << "heather-dark";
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
    store.setThemeId(QStringLiteral("Busnes Dark"));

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
    QCOMPARE(manager.palette(), half("heather-light"));
    QCOMPARE(storedThemeId(path).toString(), QStringLiteral("heather-light"));
    manager.setMode(Mode::System);
    QCOMPARE(manager.palette(), half("heather-dark"));
    QCOMPARE(storedThemeId(path).toString(), QStringLiteral("heather-pair"));
}

void ThemeManagerTest::setPairIgnoresUnknownPair()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("settings.ini"));
    SettingsStore store(path);
    store.setThemeId(QStringLiteral("damson-pair"));

    ThemeManager manager(store, false);
    for (const QString& bogus : {QStringLiteral("Sky"), QStringLiteral("keystone-dark"), QStringLiteral("Ocean"), QString()})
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
