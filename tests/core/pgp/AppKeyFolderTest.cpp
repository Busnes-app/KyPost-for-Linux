#include "pgp/AppKeyFolder.h"

#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>

namespace {

bool write(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write("x") == 1;
}

} // namespace

class AppKeyFolderTest : public QObject
{
    Q_OBJECT

private slots:
    void init() { qputenv("FLATPAK_ID", "com.kysecurity.mail"); }
    void cleanup() { qunsetenv("FLATPAK_ID"); }

    void onlyAFlatpaksOwnFolderIsTheApps();
    void everyFileGoesAndNothingOutside();
    void aFileThatStaysIsReported();
};

// Everything else is the user's keyring, which a wipe must never touch.
void AppKeyFolderTest::onlyAFlatpaksOwnFolderIsTheApps()
{
    QTemporaryDir dir;
    const QString home = dir.path();
    const QString info = dir.filePath(QStringLiteral("flatpak-info"));
    const QString kept = home + QStringLiteral("/.var/app/com.kysecurity.mail/.gnupg");
    const QString folder = home + QStringLiteral("/.gnupg");
    QVERIFY(QDir().mkpath(kept));
    QVERIFY(write(info));

    QVERIFY(QDir().mkpath(folder));
    QCOMPARE(appKeyFolder(home, info), QString()); // the user's own, opened to the Flatpak

    QVERIFY(QDir(folder).removeRecursively());
    QCOMPARE(appKeyFolder(home, info), QString()); // none at all

    // --persist mounts one directory under both names; a link does the same here.
    QVERIFY(QFile::link(kept, folder));
    QCOMPARE(appKeyFolder(home, info), folder);

    QCOMPARE(appKeyFolder(home, info + QStringLiteral("-missing")), QString());
    qunsetenv("FLATPAK_ID");
    QCOMPARE(appKeyFolder(home, info), QString());
}

void AppKeyFolderTest::everyFileGoesAndNothingOutside()
{
    QTemporaryDir dir;
    const QString folder = dir.filePath(QStringLiteral("keys"));
    const QString outside = dir.filePath(QStringLiteral("outside"));
    const QString secrets = folder + QStringLiteral("/private-keys-v1.d");
    QVERIFY(QDir().mkpath(secrets) && QDir().mkpath(outside));
    QVERIFY(write(outside + QStringLiteral("/kept")));
    const QStringList files{folder + QStringLiteral("/pubring.kbx"), folder + QStringLiteral("/.hidden"),
                            secrets + QStringLiteral("/A.key"), secrets + QStringLiteral("/B.key")};
    for (const QString& file : files)
        QVERIFY(write(file));
    QVERIFY(QFile::link(outside, folder + QStringLiteral("/link")));

    QVERIFY(clearAppKeyFolder(folder));
    for (const QString& file : files)
        QVERIFY2(!QFileInfo::exists(file), qPrintable(file));
    QVERIFY(!QFileInfo(folder + QStringLiteral("/link")).isSymLink());
    QVERIFY(QFileInfo::exists(outside + QStringLiteral("/kept")));
    QVERIFY(QFileInfo(secrets).isDir()); // a running agent needs it

    QVERIFY(clearAppKeyFolder(folder));                              // nothing left
    QVERIFY(clearAppKeyFolder(folder + QStringLiteral("-missing"))); // never made
    QVERIFY(clearAppKeyFolder({}));
}

void AppKeyFolderTest::aFileThatStaysIsReported()
{
    QTemporaryDir dir;
    const QString secrets = dir.filePath(QStringLiteral("private-keys-v1.d"));
    QVERIFY(QDir().mkpath(secrets));
    QVERIFY(write(secrets + QStringLiteral("/A.key")));
    const auto owner = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner;
    const auto reopen = qScopeGuard([&] { QFile::setPermissions(secrets, owner); });

    QFile::setPermissions(secrets, QFileDevice::ReadOwner | QFileDevice::ExeOwner);
    if (QFileInfo(secrets).isWritable())
        QSKIP("root can delete from a read-only directory");
    QVERIFY(!clearAppKeyFolder(dir.path())); // cannot delete
    QFile::setPermissions(secrets, QFileDevice::Permissions());
    QVERIFY(!clearAppKeyFolder(dir.path())); // cannot even look

    QFile::setPermissions(secrets, owner);
    QVERIFY(QFileInfo::exists(secrets + QStringLiteral("/A.key")));
    QVERIFY(clearAppKeyFolder(dir.path()));
    QVERIFY(!QFileInfo::exists(secrets + QStringLiteral("/A.key")));
}

QTEST_GUILESS_MAIN(AppKeyFolderTest)
#include "AppKeyFolderTest.moc"
