#include "pgp/AppKeyFolder.h"

#include "AppKeyFolderPath.h"
#include "pgp/GoPgpBackend.h"

#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <chrono>
#include <fcntl.h>
#include <functional>
#include <sched.h>
#include <sys/mount.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace {

constexpr auto kOwner = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner;
constexpr auto kUser = QFileDevice::ReadUser | QFileDevice::WriteUser | QFileDevice::ExeUser; // the same bits again

bool write(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write("x") == 1;
}

constexpr int kNoNamespace = 77;

struct Mount
{
    QString from; // empty: a new tmpfs
    QString to;   // made when missing
};

// What `look` returns in a child process that sees `mounts`, made in this order.
int withMounts(const QList<Mount>& mounts, const std::function<int()>& look)
{
    const QByteArray ids[] = { QByteArray::number(geteuid()) + ' ' + QByteArray::number(geteuid()) + " 1",
                               QByteArray::number(getegid()) + ' ' + QByteArray::number(getegid()) + " 1" };
    const pid_t child = fork();
    if (child == 0) {
        const auto put = [](const char* file, const QByteArray& text) {
            const int fd = ::open(file, O_WRONLY | O_CLOEXEC);
            const bool ok = fd >= 0 && ::write(fd, text.constData(), size_t(text.size())) == text.size();
            if (fd >= 0)
                close(fd);
            return ok;
        };
        const auto make = [](const Mount& wanted) {
            const QByteArray source = QFile::encodeName(wanted.from), target = QFile::encodeName(wanted.to);
            return QDir().mkpath(wanted.to)
                && (wanted.from.isEmpty() ? mount("tmpfs", target.constData(), "tmpfs", 0, nullptr)
                                          : mount(source.constData(), target.constData(), nullptr, MS_BIND, nullptr)) == 0;
        };
        const bool ready = unshare(CLONE_NEWUSER | CLONE_NEWNS) == 0 && put("/proc/self/setgroups", "deny")
            && put("/proc/self/uid_map", ids[0]) && put("/proc/self/gid_map", ids[1])
            && mount(nullptr, "/", nullptr, MS_REC | MS_PRIVATE, nullptr) == 0
            && std::all_of(mounts.begin(), mounts.end(), make);
        _exit(ready ? look() : kNoNamespace);
    }
    int status = 0;
    if (child < 0 || waitpid(child, &status, 0) != child || !WIFEXITED(status))
        return -1;
    return WEXITSTATUS(status);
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
    void anotherIdLeadsNowhere_data();
    void anotherIdLeadsNowhere();
    void nothingBehindALinkIsTouched_data();
    void nothingBehindALinkIsTouched();
    void nothingBehindAMountIsTouched_data();
    void nothingBehindAMountIsTouched();
    void aMountOnTheWayIsRefused_data();
    void aMountOnTheWayIsRefused();
    void theFlatpaksOwnMountsAreFine_data();
    void theFlatpaksOwnMountsAreFine();
    void onlyATmpfsMayHideTheOtherApps();
    void noKeyGoesWhereTheEraseCannotReach_data();
    void noKeyGoesWhereTheEraseCannotReach();
    void anotherFolderInThePlaceOfOursIsNoReasonToTakeKeys();
    void aLinkToTheHomeFolderItselfIsFine();
    void theEraseWaitsForAnImport();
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

// The id comes from outside. It must not name a folder that is not the app's.
void AppKeyFolderTest::anotherIdLeadsNowhere_data()
{
    QTest::addColumn<QString>("id");
    for (const char* id : { "..", "../..", ".", "com.kysecurity.mail/../..", "com.kysecurity.mail2", "com.kysecurity",
                            "other/.var/app/com.kysecurity.mail" })
        QTest::newRow(id) << QString::fromLatin1(id);
}

void AppKeyFolderTest::anotherIdLeadsNowhere()
{
    QFETCH(QString, id);
    QTemporaryDir home;
    const QString info = home.filePath(QStringLiteral("flatpak-info"));
    QVERIFY(write(info));
    // A keyring wherever the id could lead: the user's, another app's, ours.
    QStringList keys;
    for (const char* place : { "", "/.var", "/.var/app", "/.var/app/com.kysecurity.mail", "/.var/app/com.kysecurity.mail2",
                               "/.var/app/com.kysecurity", "/.var/app/other/.var/app/com.kysecurity.mail" }) {
        const QString folder = home.path() + QLatin1String(place) + QStringLiteral("/.gnupg");
        QVERIFY(QDir().mkpath(folder));
        keys += folder + QStringLiteral("/A.key");
        QVERIFY(write(keys.last()));
    }

    qputenv("FLATPAK_ID", id.toUtf8());
    const QString folder = appKeyFolder(home.path(), info);
    QVERIFY(!folder.isEmpty());
    QVERIFY(!appKeyFolderIsTheApps(folder));
    QVERIFY(!clearAppKeyFolder(folder));
    useAppKeyFolder(folder, folder);
    QVERIFY(!gnupgMayTakeKeys());
    for (const QString& key : keys)
        QVERIFY2(QFileInfo::exists(key), qPrintable(key));
}

void AppKeyFolderTest::nothingBehindALinkIsTouched_data()
{
    QTest::addColumn<QString>("link");   // below the home folder
    QTest::addColumn<QString>("target"); // where it leads
    QTest::addColumn<QString>("keyring"); // what the app's path then names
    const auto row = [](const char* name, const char* link, const char* target, const char* keyring) {
        QTest::newRow(name) << QString::fromLatin1(link) << QString::fromLatin1(target) << QString::fromLatin1(keyring);
    };
    row("the folder is a link", ".var/app/com.kysecurity.mail/.gnupg", ".gnupg", ".gnupg");
    row("the app's folder is the home folder", ".var/app/com.kysecurity.mail", "", ".gnupg");
    row("the folder of all apps", ".var/app", "disk", "disk/com.kysecurity.mail/.gnupg");
    row("~/.var on another disk", ".var", "disk", "disk/app/com.kysecurity.mail/.gnupg");
    row("the user's keyring leads to the folder", ".gnupg", ".var/app/com.kysecurity.mail/.gnupg",
        ".var/app/com.kysecurity.mail/.gnupg");
}

void AppKeyFolderTest::nothingBehindALinkIsTouched()
{
    QFETCH(QString, link);
    QFETCH(QString, target);
    QFETCH(QString, keyring);
    QTemporaryDir home;
    const QString real = home.filePath(keyring);
    QVERIFY(QDir().mkpath(real));
    const auto open = kOwner | QFileDevice::ReadOther | QFileDevice::ExeOther;
    QFile::setPermissions(real, open);
    const QString key = real + QStringLiteral("/A.key");
    QVERIFY(write(key));
    QVERIFY(QDir().mkpath(QFileInfo(home.filePath(link)).path()));
    QVERIFY(QFile::link(home.filePath(target), home.filePath(link)));
    const QString folder = appKeyFolderIn(home.path());
    QVERIFY(QFileInfo::exists(folder + QStringLiteral("/A.key"))); // the path does lead there

    QVERIFY(!appKeyFolderIsTheApps(folder));
    QVERIFY(!clearAppKeyFolder(folder));
    QVERIFY(QFileInfo::exists(key));
    useAppKeyFolder(folder, folder);
    QVERIFY(!gnupgMayTakeKeys());
    QCOMPARE(int(QFileInfo(real).permissions() & ~kUser), int(open));
}

void AppKeyFolderTest::nothingBehindAMountIsTouched_data()
{
    QTest::addColumn<QString>("place"); // in the app's folder; what is mounted there
    QTest::addColumn<bool>("theApps");
    QTest::addColumn<bool>("takesKeys");
    QTest::newRow("on the folder") << QString() << false << false;
    QTest::newRow("in the folder") << QStringLiteral("/private-keys-v1.d") << false << false;
    QTest::newRow("beside it") << QStringLiteral("/../cache") << true << true; // the namespace itself changes nothing
}

// A bind mount is no link, and on one file system it has the same device number.
void AppKeyFolderTest::nothingBehindAMountIsTouched()
{
    QFETCH(QString, place);
    QFETCH(bool, theApps);
    QFETCH(bool, takesKeys);
    QTemporaryDir home;
    const QString folder = makeAppKeyFolder(home.path());
    const QString theirs = home.filePath(QStringLiteral("my keyring"));
    QVERIFY(QDir().mkpath(folder + place) && QDir().mkpath(theirs));
    QFile::setPermissions(folder, kOwner);
    QFile::setPermissions(theirs, kOwner);
    const QString key = theirs + QStringLiteral("/A.key");
    QVERIFY(write(key) && write(folder + QStringLiteral("/own.key")));

    const int seen = withMounts({{ theirs, folder + place }}, [&] {
        useAppKeyFolder(folder, folder);
        const int before = (appKeyFolderIsTheApps(folder) ? 1 : 0) | (gnupgMayTakeKeys() ? 2 : 0);
        return before | (clearAppKeyFolder(folder) ? 4 : 0);
    });
    if (seen == kNoNamespace)
        QSKIP("user namespaces are not allowed here, so nothing can be mounted");
    QVERIFY(QFileInfo::exists(key));
    QCOMPARE(seen, (theApps ? 1 | 4 : 0) | (takesKeys ? 2 : 0));
    QCOMPARE(QFileInfo::exists(folder + QStringLiteral("/own.key")), place.isEmpty()); // hidden by the mount
}

void AppKeyFolderTest::aMountOnTheWayIsRefused_data()
{
    QTest::addColumn<QString>("step"); // below the home folder; what is mounted there
    QTest::addColumn<QString>("rest"); // from there to the key folder
    QTest::addColumn<bool>("tmpfs");
    QTest::newRow("~/.var") << QStringLiteral("/.var") << QStringLiteral("/app/com.kysecurity.mail/.gnupg") << false;
    QTest::newRow("the folder of all apps") << QStringLiteral("/.var/app") << QStringLiteral("/com.kysecurity.mail/.gnupg") << false;
    QTest::newRow("the app's folder") << QStringLiteral("/.var/app/com.kysecurity.mail") << QStringLiteral("/.gnupg") << false;
    // Flatpak's own one is empty but for the mount of the app's folder.
    QTest::newRow("a tmpfs for all apps") << QStringLiteral("/.var/app") << QStringLiteral("/com.kysecurity.mail/.gnupg") << true;
}

// The last step alone can't tell: behind a mount further up everything is on that mount.
void AppKeyFolderTest::aMountOnTheWayIsRefused()
{
    QFETCH(QString, step);
    QFETCH(QString, rest);
    QFETCH(bool, tmpfs);
    QTemporaryDir home;
    const QString folder = makeAppKeyFolder(home.path());
    const QString theirs = home.filePath(QStringLiteral("disk"));
    const QString key = theirs + rest + QStringLiteral("/A.key");
    QVERIFY(QDir().mkpath(theirs + rest) && write(key) && write(folder + QStringLiteral("/own.key")));
    QFile::setPermissions(theirs + rest, kOwner);

    const int seen = withMounts({{ tmpfs ? QString() : theirs, home.path() + step }}, [&] {
        const QString there = folder + QStringLiteral("/A.key");
        if (tmpfs && !(makeAppKeyFolder(home.path()) == folder && write(there)))
            return 64;
        useAppKeyFolder(folder, folder);
        const int before = (appKeyFolderIsTheApps(folder) ? 1 : 0) | (gnupgMayTakeKeys() ? 2 : 0);
        return before | (clearAppKeyFolder(folder) ? 4 : 0) | (QFileInfo::exists(there) ? 8 : 0);
    });
    if (seen == kNoNamespace)
        QSKIP("user namespaces are not allowed here, so nothing can be mounted");
    QCOMPARE(seen, 8);
    QVERIFY(QFileInfo::exists(key));
    QVERIFY(QFileInfo::exists(folder + QStringLiteral("/own.key")));
}

void AppKeyFolderTest::theFlatpaksOwnMountsAreFine_data()
{
    QTest::addColumn<bool>("homeIsOpen");
    QTest::newRow("as shipped") << false;
    QTest::newRow("--filesystem=home") << true; // a tmpfs hides the folders of other apps
}

// As seen in a sandbox of Flatpak 1.16: the app's folder is a mount of its own.
void AppKeyFolderTest::theFlatpaksOwnMountsAreFine()
{
    QFETCH(bool, homeIsOpen);
    QTemporaryDir host, box;
    const QString real = makeAppKeyFolder(host.path());
    const QString key = real + QStringLiteral("/A.key");
    QVERIFY(QDir().mkpath(real + QStringLiteral("/private-keys-v1.d")) && write(key));
    QFile::setPermissions(real, kOwner);
    const QString folder = appKeyFolderIn(box.path()), gnupg = box.filePath(QStringLiteral(".gnupg"));
    QList<Mount> mounts{{ QFileInfo(real).path(), QFileInfo(folder).path() }};
    if (homeIsOpen)
        mounts.prepend({ QString(), box.filePath(QStringLiteral(".var/app")) });
    else
        mounts.append({ real, gnupg }); // --persist

    const int seen = withMounts(mounts, [&] {
        useAppKeyFolder(folder, gnupg);
        const int before = (appKeyFolderIsTheApps(folder) ? 1 : 0) | (gnupgMayTakeKeys() ? 2 : 0);
        return before | (clearAppKeyFolder(folder) ? 4 : 0);
    });
    if (seen == kNoNamespace)
        QSKIP("user namespaces are not allowed here, so nothing can be mounted");
    QCOMPARE(seen, 1 | 2 | 4);
    QVERIFY(!QFileInfo::exists(key));
}

// The app's folder is a mount of its own here too, but not in the place Flatpak makes.
void AppKeyFolderTest::onlyATmpfsMayHideTheOtherApps()
{
    QTemporaryDir host, box;
    const QString real = makeAppKeyFolder(host.path()), key = real + QStringLiteral("/A.key");
    QVERIFY(write(key) && QDir().mkpath(box.filePath(QStringLiteral("disk"))));
    const QString folder = appKeyFolderIn(box.path());

    const int seen = withMounts({{ box.filePath(QStringLiteral("disk")), box.filePath(QStringLiteral(".var/app")) },
                                 { QFileInfo(real).path(), QFileInfo(folder).path() }}, [&] {
        useAppKeyFolder(folder, folder);
        const int before = (appKeyFolderIsTheApps(folder) ? 1 : 0) | (gnupgMayTakeKeys() ? 2 : 0);
        return before | (clearAppKeyFolder(folder) ? 4 : 0);
    });
    if (seen == kNoNamespace)
        QSKIP("user namespaces are not allowed here, so nothing can be mounted");
    QCOMPARE(seen, 0);
    QVERIFY(QFileInfo::exists(key));
}

void AppKeyFolderTest::noKeyGoesWhereTheEraseCannotReach_data()
{
    QTest::addColumn<bool>("onlyGnupgSeesIt");
    QTest::newRow("in the folder") << false;
    QTest::newRow("in the place gpg uses") << true; // --persist shows one folder in two places
}

// An import, then the erase: a key is never left behind by an erase that says it is done.
void AppKeyFolderTest::noKeyGoesWhereTheEraseCannotReach()
{
    QFETCH(bool, onlyGnupgSeesIt);
    QTemporaryDir home;
    const QString folder = makeAppKeyFolder(home.path()), gnupg = home.filePath(QStringLiteral(".gnupg"));
    const QString theirs = home.filePath(QStringLiteral("disk")), secrets = QStringLiteral("/private-keys-v1.d");
    QVERIFY(QDir().mkpath(folder + secrets) && QDir().mkpath(theirs));
    QFile::setPermissions(folder, kOwner);

    const int seen = withMounts({{ folder, gnupg }, { theirs, (onlyGnupgSeesIt ? gnupg : folder) + secrets }}, [&] {
        useAppKeyFolder(folder, gnupg);
        const bool takes = gnupgMayTakeKeys();
        // What gpg would write, had it been asked, or did before the mount was noticed.
        if (!write((onlyGnupgSeesIt ? gnupg : folder) + secrets + QStringLiteral("/A.key")))
            return 64;
        return (takes ? 2 : 0) | (clearAppKeyFolder(folder) ? 4 : 0) | (appKeyFolderIsTheApps(folder) ? 1 : 0);
    });
    if (seen == kNoNamespace)
        QSKIP("user namespaces are not allowed here, so nothing can be mounted");
    QCOMPARE(seen, 0);
    QVERIFY(QFileInfo::exists(theirs + QStringLiteral("/A.key")));
}

// ~/.gnupg is not the folder found, but that doesn't make it the user's own keyring.
void AppKeyFolderTest::anotherFolderInThePlaceOfOursIsNoReasonToTakeKeys()
{
    QTemporaryDir home;
    const QString folder = makeAppKeyFolder(home.path()), gnupg = home.filePath(QStringLiteral(".gnupg"));
    const QString theirs = makeAppKeyFolder(home.filePath(QStringLiteral("disk")));

    const int seen = withMounts({{ folder, gnupg }, { home.filePath(QStringLiteral("disk/.var")), home.filePath(QStringLiteral(".var")) }}, [&] {
        useAppKeyFolder(folder, gnupg);
        return (gnupgMayTakeKeys() ? 2 : 0) | (clearAppKeyFolder(folder) ? 4 : 0);
    });
    if (seen == kNoNamespace)
        QSKIP("user namespaces are not allowed here, so nothing can be mounted");
    QCOMPARE(seen, 0);
    QVERIFY(QFileInfo::exists(theirs));
}

void AppKeyFolderTest::aLinkToTheHomeFolderItselfIsFine()
{
    QTemporaryDir dir;
    const QString home = dir.filePath(QStringLiteral("home"));
    const QString key = makeAppKeyFolder(dir.filePath(QStringLiteral("var-home"))) + QStringLiteral("/A.key");
    QVERIFY(write(key) && QFile::link(dir.filePath(QStringLiteral("var-home")), home));
    QVERIFY(appKeyFolderIsTheApps(appKeyFolderIn(home)));
    QVERIFY(clearAppKeyFolder(appKeyFolderIn(home)));
    QVERIFY(!QFileInfo::exists(key));
}

void AppKeyFolderTest::theEraseWaitsForAnImport()
{
    QTemporaryDir dir;
    const QString folder = makeAppKeyFolder(dir.path());
    const QString key = folder + QStringLiteral("/A.key");
    bool erased = false;
    std::thread erase;
    {
        const MailKeyGate import;
        erase = std::thread([&] { erased = clearAppKeyFolder(folder); });
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        QVERIFY(write(key)); // gpg writes the key only now
    }
    erase.join();
    QVERIFY(erased);
    QVERIFY(!QFileInfo::exists(key));
}

void AppKeyFolderTest::keysOnlyGoIntoAFolderNobodyElseCanRead()
{
    QTemporaryDir dir;
    const QString folder = appKeyFolderIn(dir.path());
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

    // Without --persist's mount there is no gpg home, and a file is no folder.
    useAppKeyFolder(folder, dir.filePath(QStringLiteral("missing")));
    QVERIFY(gnupgMayTakeKeys());
    QVERIFY(QDir().rmdir(folder) && write(folder));
    QVERIFY(!gnupgMayTakeKeys());

    // A folder of ours whose mode cannot be changed.
    const int fixed = ::open("/proc/self", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    QVERIFY(fixed >= 0);
    QVERIFY(!closeToOthers(fixed));
    close(fixed);
}

void AppKeyFolderTest::everyFileGoesAndNothingOutside()
{
    QTemporaryDir dir;
    const QString folder = makeAppKeyFolder(dir.path());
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

    QVERIFY(clearAppKeyFolder(folder));                  // nothing left
    QVERIFY(clearAppKeyFolder(appKeyFolderIn(outside))); // never made
    QVERIFY(clearAppKeyFolder({}));
}

void AppKeyFolderTest::aFileThatStaysIsReported()
{
    QTemporaryDir dir;
    const QString folder = makeAppKeyFolder(dir.path());
    const QString secrets = folder + QStringLiteral("/private-keys-v1.d");
    QVERIFY(QDir().mkpath(secrets));
    QVERIFY(write(secrets + QStringLiteral("/A.key")));
    const auto owner = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner;
    const auto reopen = qScopeGuard([&] { QFile::setPermissions(secrets, owner); });

    QFile::setPermissions(secrets, QFileDevice::ReadOwner | QFileDevice::ExeOwner);
    if (QFileInfo(secrets).isWritable())
        QSKIP("root can delete from a read-only directory");
    QVERIFY(!clearAppKeyFolder(folder)); // cannot delete
    QFile::setPermissions(secrets, QFileDevice::Permissions());
    QVERIFY(!clearAppKeyFolder(folder)); // cannot even look

    QFile::setPermissions(secrets, owner);
    QVERIFY(QFileInfo::exists(secrets + QStringLiteral("/A.key")));
    QVERIFY(clearAppKeyFolder(folder));
    QVERIFY(!QFileInfo::exists(secrets + QStringLiteral("/A.key")));
}

QTEST_GUILESS_MAIN(AppKeyFolderTest)
#include "AppKeyFolderTest.moc"
