#include "stores/SettingsStore.h"

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>

#include <sys/stat.h>
#include <unistd.h>

class SettingsStoreTest : public QObject
{
    Q_OBJECT

private slots:
    void defaultsAreUnset();
    void themeIdRoundTrips();
    void preferredModeRoundTrips();
    void pushDeliveryFieldsRoundTrip();
    void keywordVisibleDefaultsTrueUntilExplicitlyToggled();
    void keywordOrderRoundTrips();
    void addedPgpKeysBelongToOneAccount();
    void aHostileLocationFlagThatCannotReachTheDiskIsReportedAsFailed();
    void theErasedFlagStaysUntilItsRemovalIsSaved();

private:
    QString tempFilePath(QTemporaryDir& dir, const QString& name) const;
};

QString SettingsStoreTest::tempFilePath(QTemporaryDir& dir, const QString& name) const
{
    return dir.filePath(name);
}

void SettingsStoreTest::defaultsAreUnset()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsStore store(tempFilePath(dir, QStringLiteral("settings.ini")));

    QCOMPARE(store.themeId(), QStringLiteral("Follow system"));
}

void SettingsStoreTest::themeIdRoundTrips()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsStore store(tempFilePath(dir, QStringLiteral("settings.ini")));

    store.setThemeId(QStringLiteral("Solar Flare"));
    QCOMPARE(store.themeId(), QStringLiteral("Solar Flare"));
}

void SettingsStoreTest::preferredModeRoundTrips()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsStore store(tempFilePath(dir, QStringLiteral("settings.ini")));

    QVERIFY(store.setPreferredMode(QStringLiteral("mobile")));
    QCOMPARE(store.preferredMode(), QStringLiteral("mobile"));
}

void SettingsStoreTest::pushDeliveryFieldsRoundTrip()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsStore store(tempFilePath(dir, QStringLiteral("settings.ini")));

    QVERIFY(store.deliveryMode().isEmpty());
    QVERIFY(store.pullEndpoint().isEmpty());
    QVERIFY(store.transport().isEmpty());

    store.setDeliveryMode(QStringLiteral("pull"));
    store.setPullEndpoint(QStringLiteral("http://relay.example/api/notifications/native/pull"));
    store.setTransport(QStringLiteral("unifiedpush"));

    QCOMPARE(store.deliveryMode(), QStringLiteral("pull"));
    QCOMPARE(store.pullEndpoint(), QStringLiteral("http://relay.example/api/notifications/native/pull"));
    QCOMPARE(store.transport(), QStringLiteral("unifiedpush"));
}

void SettingsStoreTest::keywordVisibleDefaultsTrueUntilExplicitlyToggled()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsStore store(tempFilePath(dir, QStringLiteral("settings.ini")));

    QCOMPARE(store.keywordVisible(QStringLiteral("Work")), true);

    store.setKeywordVisible(QStringLiteral("Work"), false);
    QCOMPARE(store.keywordVisible(QStringLiteral("Work")), false);
    // An unrelated keyword that was never toggled stays visible.
    QCOMPARE(store.keywordVisible(QStringLiteral("Personal")), true);

    store.setKeywordVisible(QStringLiteral("Work"), true);
    QCOMPARE(store.keywordVisible(QStringLiteral("Work")), true);
}

void SettingsStoreTest::keywordOrderRoundTrips()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = tempFilePath(dir, QStringLiteral("settings.ini"));

    SettingsStore store(path);
    QVERIFY(store.keywordOrder().isEmpty());
    store.setKeywordOrder({ QStringLiteral("Urgent"), QStringLiteral("Work") });

    SettingsStore reloaded(path);
    QCOMPARE(reloaded.keywordOrder(), QStringList({ QStringLiteral("Urgent"), QStringLiteral("Work") }));
}

// The flag decides, on the NEXT launch, whether the database opens ":memory:"
// or the real file on disk -- and AppLockManager erases the profile and
// relaunches on the strength of it. A write that never reached the disk has to
// say so, or the replacement process comes up unprotected over mail the erase
// already destroyed. Same rule, same mechanism as CursorStore::flush().
void SettingsStoreTest::aHostileLocationFlagThatCannotReachTheDiskIsReportedAsFailed()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // A directory where the .ini is meant to be: QSettings can neither read
    // nor write it, and reports AccessError from sync().
    const QString blocked = tempFilePath(dir, QStringLiteral("settings.ini"));
    QVERIFY(QDir().mkpath(blocked));

    SettingsStore store(blocked);
    QVERIFY(!store.setHostileLocationProtectionEnabled(true));

    // And nothing reached the disk, which is what the false was about.
    // Checked against the filesystem rather than a second SettingsStore over
    // the same path: QSettings shares one in-memory QConfFile per file name
    // within a process, so a second store would answer from the same unwritten
    // copy and prove nothing about the next launch.
    QVERIFY2(QDir(blocked).isEmpty(), "something was written where the settings file could not go");
}

void SettingsStoreTest::addedPgpKeysBelongToOneAccount()
{
    QTemporaryDir dir;
    const QString path = tempFilePath(dir, QStringLiteral("settings.ini"));
    SettingsStore store(path);
    const QString one = QStringLiteral("one"), two = QStringLiteral("two"), server = QStringLiteral("https://a.example");
    QVERIFY(store.recordAddedPgpKeys(one, server, {{QStringLiteral("AA"), {QStringLiteral("11"), QStringLiteral("22")}}}));
    QVERIFY(store.recordAddedPgpKeys(one, server, {{QStringLiteral("BB"), {QStringLiteral("33")}}}));

    SettingsStore reloaded(path);
    const auto keys = reloaded.addedPgpKeys(one, server);
    QCOMPARE(keys.size(), 2);
    QCOMPARE(keys[0].fingerprint, QStringLiteral("AA"));
    QCOMPARE(keys[0].keygrips, QStringList({QStringLiteral("11"), QStringLiteral("22")}));
    QCOMPARE(keys[1].fingerprint, QStringLiteral("BB"));
    QVERIFY(reloaded.addedPgpKeys(two, server).isEmpty());
    QVERIFY(reloaded.addedPgpKeys(one, QStringLiteral("https://b.example")).isEmpty());
    QVERIFY(reloaded.pgpKeyRemovalRequests().isEmpty()); // only once unpair asks
    QVERIFY(reloaded.requestPgpKeyRemoval(one, server));
    QVERIFY(reloaded.addedPgpKeys(one, server).isEmpty());
    // For an account with nothing recorded, the other one's keys are not named,
    // and the other one's request stays.
    QVERIFY(reloaded.requestPgpKeyRemoval(two, server));
    // What is on the disk, not the copy in memory a second store would share.
    const QString copy = tempFilePath(dir, QStringLiteral("copy.ini"));
    QVERIFY(QFile::copy(path, copy));
    const auto requests = SettingsStore(copy).pgpKeyRemovalRequests();
    QCOMPARE(requests.size(), 2);
    QCOMPARE(requests[0].subscriberId, one);
    QCOMPARE(requests[0].serverBaseUrl, server);
    QCOMPARE(requests[0].keys.size(), 2);
    QCOMPARE(requests[0].keys[0].keygrips, QStringList({QStringLiteral("11"), QStringLiteral("22")}));
    QCOMPARE(requests[1].subscriberId, two);
    QVERIFY(requests[1].keys.isEmpty());
    reloaded.forgetAddedPgpKeys();
    QCOMPARE(reloaded.pgpKeyRemovalRequests().size(), 2);
    QVERIFY(reloaded.setPgpKeyRemovalRequests({}));
    QVERIFY(reloaded.pgpKeyRemovalRequests().isEmpty());
    QVERIFY(reloaded.recordAddedPgpKeys(one, server, {{QStringLiteral("AA"), {QStringLiteral("11")}}}));

    QVERIFY(reloaded.recordAddedPgpKeys(two, server, {{QStringLiteral("CC"), {QStringLiteral("44")}}}));
    QVERIFY(reloaded.addedPgpKeys(one, server).isEmpty());
    QCOMPARE(reloaded.addedPgpKeys(two, server).size(), 1);
    QVERIFY(!reloaded.addedPgpKeys(two, server)[0].keepCertificate);

    // A certificate that was there before is named as such.
    QVERIFY(reloaded.recordAddedPgpKeys(two, server, {{QStringLiteral("DD"), {QStringLiteral("55")}, true}}));
    const QString kept = tempFilePath(dir, QStringLiteral("kept.ini"));
    QVERIFY(QFile::copy(path, kept));
    const auto keys2 = SettingsStore(kept).addedPgpKeys(two, server);
    QCOMPARE(keys2.size(), 2);
    QVERIFY(keys2[1].keepCertificate);
    QCOMPARE(keys2[1].keygrips, QStringList{QStringLiteral("55")});
}

// Pairing goes on only once this flag is off, and a retry after a failure must be able to
// work: the flag is still on in memory then, and the failure is not remembered.
void SettingsStoreTest::theErasedFlagStaysUntilItsRemovalIsSaved()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString folder = tempFilePath(dir, QStringLiteral("config"));
    SettingsStore store(folder + QStringLiteral("/settings.ini"));
    QVERIFY(store.setDeviceErased(true));
    QVERIFY(!store.eraseFinished());
    QVERIFY(store.setEraseFinished());

    // The file is there to read, and its folder takes no new one.
    if (::geteuid() == 0)
        QSKIP("running as root: directory permissions do not apply");
    QVERIFY(::chmod(QFile::encodeName(folder).constData(), 0500) == 0);
    const auto writable = qScopeGuard([&] { ::chmod(QFile::encodeName(folder).constData(), 0700); });
    QVERIFY(!store.setDeviceErased(false));
    QVERIFY(store.deviceErased());
    QVERIFY(store.eraseFinished());
    QVERIFY(!store.setDeviceErased(false));

    QVERIFY(::chmod(QFile::encodeName(folder).constData(), 0700) == 0);
    QVERIFY(store.setDeviceErased(false));
    QVERIFY(!store.deviceErased());
    QVERIFY(!store.eraseFinished());
    QFile saved(folder + QStringLiteral("/settings.ini"));
    QVERIFY(!saved.open(QIODevice::ReadOnly) || !saved.readAll().contains("deviceErased"));
}

QTEST_GUILESS_MAIN(SettingsStoreTest)
#include "SettingsStoreTest.moc"
