#include "general/GeneralController.h"

#include "stores/SettingsStore.h"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

class GeneralControllerTest : public QObject
{
    Q_OBJECT

private slots:
    void changingModeRequestsRelaunch();
    void startsInMobileMode_data();
    void startsInMobileMode();
};

void GeneralControllerTest::startsInMobileMode_data()
{
    QTest::addColumn<QString>("preferred");
    QTest::addColumn<QString>("controlsMobile");
    QTest::addColumn<QString>("desktop");
    QTest::addColumn<bool>("mobile");

    QTest::newRow("Plasma desktop") << "auto" << "" << "KDE" << false;
    QTest::newRow("GNOME") << "auto" << "" << "GNOME" << false;
    QTest::newRow("controls off") << "auto" << "0" << "KDE" << false;
    QTest::newRow("controls false") << "auto" << "false" << "KDE" << false;
    QTest::newRow("Plasma Mobile") << "auto" << "true" << "KDE" << true;
    QTest::newRow("controls 1") << "auto" << "1" << "" << true;
    QTest::newRow("Phosh") << "auto" << "" << "Phosh:GNOME" << true;
    QTest::newRow("saved desktop wins") << "desktop" << "true" << "Phosh:GNOME" << false;
    QTest::newRow("saved mobile wins") << "mobile" << "" << "KDE" << true;
}

void GeneralControllerTest::startsInMobileMode()
{
    QFETCH(QString, preferred);
    QFETCH(QString, controlsMobile);
    QFETCH(QString, desktop);
    QFETCH(bool, mobile);
    QCOMPARE(GeneralController::startsInMobileMode(preferred, controlsMobile, desktop), mobile);
}

void GeneralControllerTest::changingModeRequestsRelaunch()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsStore store(dir.filePath(QStringLiteral("settings.ini")));
    GeneralController controller(store, true);
    QSignalSpy relaunchSpy(&controller, &GeneralController::relaunchRequired);

    controller.setPreferredMode(QStringLiteral("mobile"));
    QCOMPARE(relaunchSpy.count(), 1);

    controller.setPreferredMode(QStringLiteral("mobile"));
    QCOMPARE(relaunchSpy.count(), 1);
}

QTEST_GUILESS_MAIN(GeneralControllerTest)
#include "GeneralControllerTest.moc"
