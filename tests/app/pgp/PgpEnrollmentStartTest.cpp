// An enrollment must not even begin when its keys could not be stored safely.
#include "pgp/PgpEnrollmentController.h"

#include "../../core/net/FakeRelayServer.h"
#include "domain/PairingStore.h"
#include "net/NetworkExecutor.h"
#include "pgp/AppKeyFolder.h"
#include "stores/SecureStoreFile.h"
#include "stores/SettingsStore.h"

#include "../../core/pgp/AppKeyFolderPath.h"

#include <QDir>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>

class PgpEnrollmentStartTest : public QObject
{
    Q_OBJECT

private slots:
    void anOpenKeyFolderStopsItBeforeAnyRequest();
};

void PgpEnrollmentStartTest::anOpenKeyFolderStopsItBeforeAnyRequest()
{
    QTemporaryDir dir;
    FakeRelayServer relay(httpResponse(404, "Not Found", "{}"));
    SecureStoreFile secureStore(dir.path());
    PairingStore pairingStore(secureStore);
    SettingsStore settings(dir.filePath(QStringLiteral("settings.ini")));
    DevicePairing pairing;
    pairing.subscriberId = QStringLiteral("sub-1");
    pairing.serverBaseUrl = QStringLiteral("http://127.0.0.1:%1").arg(relay.port());
    pairing.deviceId = QStringLiteral("dev-1");
    pairing.deviceSecret = QStringLiteral("secret-1");
    QVERIFY(pairingStore.save(pairing));
    NetworkExecutor executor(3000);
    PgpEnrollmentController controller(pairingStore, settings, executor);

    const QString folder = appKeyFolderIn(dir.path()), elsewhere = dir.filePath(QStringLiteral("elsewhere"));
    QVERIFY(QDir().mkpath(elsewhere) && QDir().mkpath(QFileInfo(folder).path()) && QFile::link(elsewhere, folder));
    useAppKeyFolder(folder, folder);
    const auto uninstall = qScopeGuard([] { useAppKeyFolder({}); });
    controller.start();
    QVERIFY(!controller.busy());
    QVERIFY2(controller.status().contains(folder), qPrintable(controller.status()));
    QTest::qWait(100);
    QCOMPARE(relay.connectionCount(), 0);

    QVERIFY(QFile::remove(folder) && makeAppKeyFolder(dir.path()) == folder);
    controller.start();
    QTRY_VERIFY(relay.connectionCount() > 0);
    QTRY_VERIFY(!controller.busy());
}

QTEST_GUILESS_MAIN(PgpEnrollmentStartTest)
#include "PgpEnrollmentStartTest.moc"
