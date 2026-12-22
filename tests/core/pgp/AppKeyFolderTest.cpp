#include "pgp/AppKeyFolder.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>

namespace {

constexpr auto kOwner = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner;
constexpr auto kUser = QFileDevice::ReadUser | QFileDevice::WriteUser | QFileDevice::ExeUser; // the same bits again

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
    void cleanup()
    {
        qunsetenv("FLATPAK_ID");
        useAppKeyFolder({});
    }

    void onlyAFlatpakHasAFolder();
    void keysOnlyGoIntoAFolderNobodyElseCanRead();
    void everyFileGoesAndNothingOutside();
    void aFileThatStaysIsReported();
};

// The folder is named by the path only the app has. `~/.gnupg` may be the user's own,
// so no code here may ever get that name.
void AppKeyFolderTest::onlyAFlatpakHasAFolder()
{
    QTemporaryDir dir;
    const QString info = dir.filePath(QStringLiteral("flatpak-info"));
    QVERIFY(write(info));
    QCOMPARE(appKeyFolder(QStringLiteral("/home/me"), info), QStringLiteral("/home/me/.var/app/com.kysecurity.mail/.gnupg"));
    QCOMPARE(appKeyFolder(QStringLiteral("/home/me"), info + QStringLiteral("-missing")), QString());
    qunsetenv("FLATPAK_ID");
    QCOMPARE(appKeyFolder(QStringLiteral("/home/me"), info), QString());
}

void AppKeyFolderTest::keysOnlyGoIntoAFolderNobodyElseCanRead()
{
    QTemporaryDir dir;
    const QString folder = dir.filePath(QStringLiteral("keys"));
    const auto modeOf = [&](const QString& path) { return int(QFileInfo(path).permissions() & ~kUser); };

    QVERIFY(gnupgMayTakeKeys()); // no Flatpak: the user's keyring

    useAppKeyFolder(folder, folder);
    QVERIFY(gnupgMayTakeKeys()); // Flatpak made none: the whole home is open to the app

    QVERIFY(QDir().mkpath(folder));
    QFile::setPermissions(folder, kOwner | QFileDevice::ReadOther | QFileDevice::ExeOther);
    QVERIFY(gnupgMayTakeKeys());
    QCOMPARE(modeOf(folder), int(kOwner)); // closed first

    // The user's own keyring, opened to the Flatpak, is neither changed nor refused.
    const QString theirs = dir.filePath(QStringLiteral("theirs"));
    QVERIFY(QDir().mkpath(theirs));
    const auto open = kOwner | QFileDevice::ReadOther | QFileDevice::ExeOther;
    QFile::setPermissions(theirs, open);
    QFile::setPermissions(folder, open);
    useAppKeyFolder(folder, theirs);
    QVERIFY(gnupgMayTakeKeys());
    QCOMPARE(modeOf(theirs), int(open));
    QCOMPARE(modeOf(folder), int(open));

    // A link, even to a closed folder. Without --persist's mount there is no gpg home.
    const QString link = dir.filePath(QStringLiteral("link"));
    QFile::setPermissions(folder, kOwner);
    QVERIFY(QFile::link(folder, link));
    useAppKeyFolder(link, link);
    QVERIFY(!gnupgMayTakeKeys());
    useAppKeyFolder(link, dir.filePath(QStringLiteral("missing")));
    QVERIFY(!gnupgMayTakeKeys());

    // A file, and a folder of ours whose mode cannot be changed.
    const QString file = dir.filePath(QStringLiteral("file"));
    QVERIFY(write(file));
    useAppKeyFolder(file, file);
    QVERIFY(!gnupgMayTakeKeys());
    const QString fixed = QStringLiteral("/proc/%1").arg(QCoreApplication::applicationPid());
    useAppKeyFolder(fixed, fixed);
    QVERIFY(!gnupgMayTakeKeys());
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

    // A link may lead to the user's keyring: nothing there is touched, and it is said.
    const QString link = dir.filePath(QStringLiteral("link-to-outside"));
    QVERIFY(QFile::link(outside, link));
    QVERIFY(!clearAppKeyFolder(link));
    QVERIFY(QFileInfo::exists(outside + QStringLiteral("/kept")));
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
