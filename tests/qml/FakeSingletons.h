#pragma once

#include "pairing/ServerAddress.h"

#include <QColor>
#include <QDateTime>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QObject>
#include <QQmlEngine>
#include <QString>

// Minimal stand-ins for the "com.kysecurity.mail" QML singletons, so components
// under test can be instantiated without main.cpp's whole composition root.
//
// Only the members the components actually bind to are here. Anything a test
// needs to drive (AppLock.locked, Pairing.reregistrationRejected) is
// writable from QML; the rest are constants.

class FakeAppLock : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool locked MEMBER m_locked NOTIFY lockedChanged)
    Q_PROPERTY(bool lockEnabled MEMBER m_lockEnabled NOTIFY lockedChanged)
    Q_PROPERTY(bool credentialsUnavailable MEMBER m_credentialsUnavailable NOTIFY lockedChanged)
    Q_PROPERTY(int remainingLockoutSeconds MEMBER m_remainingLockoutSeconds NOTIFY lockedChanged)
    Q_PROPERTY(int failedAttempts MEMBER m_failedAttempts NOTIFY lockedChanged)
    Q_PROPERTY(int minimumPinLength MEMBER m_minimumPinLength CONSTANT)
    Q_PROPERTY(bool storeUnavailable MEMBER m_storeUnavailable NOTIFY lockedChanged)
    Q_PROPERTY(bool wipeIncomplete MEMBER m_wipeIncomplete NOTIFY lockedChanged)
    Q_PROPERTY(bool databaseUnencrypted MEMBER m_databaseUnencrypted NOTIFY lockedChanged)
    Q_PROPERTY(bool databaseMemoryOnly MEMBER m_databaseMemoryOnly NOTIFY lockedChanged)
    Q_PROPERTY(bool dataDirectoryUnprotected MEMBER m_dataDirectoryUnprotected NOTIFY lockedChanged)

public:
    using QObject::QObject;

    Q_INVOKABLE bool tryUnlock(const QString& pin)
    {
        if (pin != QStringLiteral("419273"))
            return false;
        m_locked = false;
        emit lockedChanged();
        return true;
    }
    Q_INVOKABLE QString pinRejectionReason(const QString& pin) const
    {
        return pin.size() >= m_minimumPinLength ? QString() : QStringLiteral("too short");
    }

signals:
    void lockedChanged();

private:
    bool m_locked = false;
    bool m_lockEnabled = false;
    bool m_credentialsUnavailable = false;
    int m_remainingLockoutSeconds = 0;
    int m_failedAttempts = 0;
    int m_minimumPinLength = 6;
    bool m_storeUnavailable = false;
    bool m_wipeIncomplete = false;
    bool m_databaseUnencrypted = false;
    bool m_databaseMemoryOnly = false;
    bool m_dataDirectoryUnprotected = false;
};

class FakePairing : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool reregistrationRejected MEMBER m_reregistrationRejected NOTIFY changed)
    Q_PROPERTY(bool isPaired MEMBER m_isPaired NOTIFY changed)
    Q_PROPERTY(bool certificateMismatch MEMBER m_certificateMismatch NOTIFY changed)
    Q_PROPERTY(QString expectedCertificateFingerprint MEMBER m_expectedFingerprint NOTIFY changed)
    Q_PROPERTY(QString observedCertificateFingerprint MEMBER m_observedFingerprint NOTIFY changed)
    // The pairing page's state machine, for tst_PairingApproval.
    Q_PROPERTY(QString pairingState MEMBER m_pairingState NOTIFY changed)
    Q_PROPERTY(QString pairingError MEMBER m_pairingError NOTIFY changed)
    Q_PROPERTY(QString approvalCode MEMBER m_approvalCode NOTIFY changed)
    Q_PROPERTY(QString approvalServer MEMBER m_approvalServer NOTIFY changed)
    Q_PROPERTY(int cancelApprovalCount MEMBER m_cancelApprovalCount NOTIFY changed)
    Q_PROPERTY(QString pendingPairOrigin MEMBER m_pendingPairOrigin NOTIFY changed)
    Q_PROPERTY(bool pendingPairInsecure MEMBER m_pendingPairInsecure NOTIFY changed)
    Q_PROPERTY(bool pendingPairRepins MEMBER m_pendingPairRepins NOTIFY changed)
    Q_PROPERTY(QString pairedServerHost MEMBER m_pairedServerHost NOTIFY changed)
    Q_PROPERTY(QString deviceId MEMBER m_deviceId NOTIFY changed)

public:
    using QObject::QObject;

    Q_INVOKABLE void cancelApproval()
    {
        ++m_cancelApprovalCount;
        m_pairingState = QStringLiteral("idle");
        emit changed();
    }
    Q_INVOKABLE void cancelPendingPair() { }
    Q_INVOKABLE void confirmPendingPair() { }
    Q_INVOKABLE void pairFromPastedLink(const QString&) { }
    // The real address rules; `page` stays empty so a test opens no browser.
    Q_INVOKABLE QVariantMap selfHostedServer(const QString& typed)
    {
        const ServerAddress::Result server = ServerAddress::parse(typed);
        return {{QStringLiteral("origin"), server.origin},
                {QStringLiteral("page"), QString()},
                {QStringLiteral("error"), server.origin.isEmpty() ? QStringLiteral("refused") : QString()}};
    }
    Q_INVOKABLE void reset() { }

    // Present so a root that binds it still loads under test. The dialog's
    // own test spies on its reconnectRequested signal instead: connecting
    // that signal to this call is the ROOT's job, not the dialog's, and a
    // test should not assert across a seam it isn't exercising.
    Q_INVOKABLE void reconnectToServer() { }

signals:
    void changed();
    // Emitted by tests as Pairing.pairingChanged(), the way an account
    // replacement reaches QML from the real PairingController.
    void pairingChanged();

private:
    bool m_reregistrationRejected = false;
    bool m_isPaired = true;
    bool m_certificateMismatch = false;
    QString m_expectedFingerprint = QStringLiteral("AA:BB");
    QString m_observedFingerprint = QStringLiteral("CC:DD");
    QString m_pairingState = QStringLiteral("idle");
    QString m_pairingError;
    QString m_approvalCode;
    QString m_approvalServer;
    int m_cancelApprovalCount = 0;
    QString m_pendingPairOrigin;
    bool m_pendingPairInsecure = false;
    bool m_pendingPairRepins = false;
    QString m_pairedServerHost;
    QString m_deviceId;
};

// Just enough of the theme for components that bind colours/fonts.
class FakeTheme : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QColor bg MEMBER m_colour CONSTANT)
    Q_PROPERTY(QColor panel MEMBER m_colour CONSTANT)
    Q_PROPERTY(QColor line MEMBER m_colour CONSTANT)
    Q_PROPERTY(QColor ink MEMBER m_colour CONSTANT)
    Q_PROPERTY(QColor inkStrong MEMBER m_colour CONSTANT)
    Q_PROPERTY(QColor accent MEMBER m_colour CONSTANT)
    Q_PROPERTY(QColor readableOnAccent MEMBER m_colour CONSTANT)
    Q_PROPERTY(QColor accentSoft MEMBER m_colour CONSTANT)
    Q_PROPERTY(QColor selection MEMBER m_colour CONSTANT)
    // Status colours. DangerButton binds dangerSoft and dangerBorder; without
    // them every run logged "Unable to assign [undefined] to QColor" and the
    // button under test rendered with no fill or border at all.
    Q_PROPERTY(QColor danger MEMBER m_colour CONSTANT)
    Q_PROPERTY(QColor dangerSoft MEMBER m_colour CONSTANT)
    Q_PROPERTY(QColor dangerBorder MEMBER m_colour CONSTANT)
    Q_PROPERTY(QColor warning MEMBER m_colour CONSTANT)
    Q_PROPERTY(QColor warningSoft MEMBER m_colour CONSTANT)
    Q_PROPERTY(QColor warningBorder MEMBER m_colour CONSTANT)
    Q_PROPERTY(QColor success MEMBER m_colour CONSTANT)
    Q_PROPERTY(QColor successSoft MEMBER m_colour CONSTANT)
    Q_PROPERTY(QColor successBorder MEMBER m_colour CONSTANT)
    // Distinct, so a test can tell which stop is which.
    Q_PROPERTY(QColor avatarStart MEMBER m_avatarStart CONSTANT)
    Q_PROPERTY(QColor avatarEnd MEMBER m_avatarEnd CONSTANT)
    Q_PROPERTY(QColor avatarBorder MEMBER m_avatarBorder CONSTANT)
    Q_PROPERTY(QString pairId MEMBER m_pairId CONSTANT)
    Q_PROPERTY(QString mode MEMBER m_mode CONSTANT)
    Q_PROPERTY(QString halfName MEMBER m_halfName CONSTANT)
    Q_PROPERTY(QVariantList pairs MEMBER m_pairs CONSTANT)
    Q_PROPERTY(QString fontUi MEMBER m_font CONSTANT)
    Q_PROPERTY(QString fontMono MEMBER m_font CONSTANT)
    Q_PROPERTY(int shapeField MEMBER m_shape CONSTANT)
    Q_PROPERTY(int shapeSheet MEMBER m_shape CONSTANT)
    Q_PROPERTY(int shapeButton MEMBER m_shape CONSTANT)
    Q_PROPERTY(int shapePanel MEMBER m_shape CONSTANT)
    Q_PROPERTY(int shapeEmptyState MEMBER m_shape CONSTANT)
    Q_PROPERTY(int fieldStroke MEMBER m_fieldStroke CONSTANT)
    // The real type scale at a stock 10 pt system font.
    Q_PROPERTY(double fontScale MEMBER m_fontScale CONSTANT)
    Q_PROPERTY(int fontWordmark MEMBER m_fontWordmark CONSTANT)
    Q_PROPERTY(int fontSubject MEMBER m_fontSubject CONSTANT)
    Q_PROPERTY(int fontBody MEMBER m_fontBody CONSTANT)
    Q_PROPERTY(int fontSender MEMBER m_fontSender CONSTANT)
    Q_PROPERTY(int fontPreview MEMBER m_fontPreview CONSTANT)
    Q_PROPERTY(int fontDate MEMBER m_fontDate CONSTANT)
    Q_PROPERTY(int fontEyebrow MEMBER m_fontEyebrow CONSTANT)
    Q_PROPERTY(double eyebrowLetterSpacing MEMBER m_eyebrowLetterSpacing CONSTANT)

public:
    using QObject::QObject;
    Q_INVOKABLE void setPair(const QString&) { }
    Q_INVOKABLE void setMode(const QString&) { }
    Q_INVOKABLE QColor readableOn(const QColor&) const { return Qt::black; }

private:
    QColor m_colour = QColor(QStringLiteral("#202020"));
    QColor m_avatarStart = QColor(QStringLiteral("#5b4482"));
    QColor m_avatarEnd = QColor(QStringLiteral("#7d62a8"));
    QColor m_avatarBorder = QColor(QStringLiteral("#123456"));
    QString m_pairId = QStringLiteral("heather-pair");
    QString m_mode = QStringLiteral("system");
    QString m_halfName = QStringLiteral("Heather Light");
    QVariantList m_pairs;
    QString m_font = QStringLiteral("sans-serif");
    int m_shape = 4;
    int m_fieldStroke = 2;
    double m_fontScale = 1.0;
    int m_fontWordmark = 32;
    int m_fontSubject = 18;
    int m_fontBody = 16;
    int m_fontSender = 14;
    int m_fontPreview = 13;
    int m_fontDate = 12;
    int m_fontEyebrow = 11;
    double m_eyebrowLetterSpacing = 0.88;
};

class FakeGeneral : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool isDesktopMode MEMBER m_isDesktopMode CONSTANT)

public:
    using QObject::QObject;

private:
    bool m_isDesktopMode = true;
};

class FakePgpEnrollment : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int state MEMBER m_state NOTIFY changed)
    Q_PROPERTY(QString status MEMBER m_status NOTIFY changed)
    Q_PROPERTY(QString verificationCode MEMBER m_code NOTIFY changed)
    Q_PROPERTY(bool busy MEMBER m_busy NOTIFY changed)

public:
    using QObject::QObject;
    Q_INVOKABLE void start() { m_state = 2; m_busy = true; m_code = QStringLiteral("5R9K6FWA18A8YP"); emit changed(); }
    Q_INVOKABLE void checkAgain() { m_state = 2; m_busy = true; emit changed(); }
    Q_INVOKABLE void cancel() { m_state = 0; m_busy = false; m_code.clear(); emit changed(); }

signals:
    void changed();

private:
    int m_state = 0;
    QString m_status;
    QString m_code;
    bool m_busy = false;
};

class FakeUpdateCheck : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString installedVersion MEMBER m_installedVersion CONSTANT)
    Q_PROPERTY(QString latestVersion MEMBER m_latestVersion NOTIFY changed)
    Q_PROPERTY(bool updateAvailable MEMBER m_updateAvailable NOTIFY changed)
    Q_PROPERTY(QString checkedAt MEMBER m_checkedAt NOTIFY changed)
    Q_PROPERTY(QString releaseUrl MEMBER m_releaseUrl CONSTANT)

public:
    using QObject::QObject;

signals:
    void changed();
    void updateBecameAvailable();

private:
    QString m_installedVersion = QStringLiteral("0.2.0");
    QString m_latestVersion;
    bool m_updateAvailable = false;
    QString m_checkedAt;
    QString m_releaseUrl =
        QStringLiteral("https://github.com/Busnes-app/KyPost-for-Linux/releases");
};

// Records what the approval page asked for; the C++ behind it has its own tests.
class FakeMfa : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool open MEMBER m_open NOTIFY changed)
    Q_PROPERTY(bool hasChallenge MEMBER m_hasChallenge NOTIFY changed)
    Q_PROPERTY(QString challengeId MEMBER m_challengeId NOTIFY changed)
    Q_PROPERTY(QDateTime issuedAt MEMBER m_issuedAt NOTIFY changed)
    Q_PROPERTY(QString ipAddress MEMBER m_ipAddress NOTIFY changed)
    Q_PROPERTY(QString userAgent MEMBER m_userAgent NOTIFY changed)
    Q_PROPERTY(QStringList choices MEMBER m_choices NOTIFY changed)
    Q_PROPERTY(int secondsRemaining MEMBER m_secondsRemaining NOTIFY changed)
    Q_PROPERTY(int pendingCount MEMBER m_pendingCount NOTIFY changed)
    Q_PROPERTY(bool inFlight MEMBER m_inFlight NOTIFY changed)
    Q_PROPERTY(QString resultMessage MEMBER m_resultMessage NOTIFY changed)
    Q_PROPERTY(bool resultIsError MEMBER m_resultIsError NOTIFY changed)
    Q_PROPERTY(QString lastApproved MEMBER m_lastApproved NOTIFY changed)
    Q_PROPERTY(int denyCount MEMBER m_denyCount NOTIFY changed)
    Q_PROPERTY(QString lastAnsweredId MEMBER m_lastAnsweredId NOTIFY changed)

public:
    using QObject::QObject;

    Q_INVOKABLE void show() { m_open = true; emit changed(); emit showRequested(); }
    Q_INVOKABLE void close() { m_open = false; emit changed(); }
    Q_INVOKABLE void approve(const QString& challengeId, const QString& digits)
    {
        m_lastAnsweredId = challengeId;
        m_lastApproved = digits;
        emit changed();
    }
    Q_INVOKABLE void deny(const QString& challengeId)
    {
        m_lastAnsweredId = challengeId;
        ++m_denyCount;
        emit changed();
    }

signals:
    void changed();
    void showRequested();

private:
    bool m_open = false;
    bool m_hasChallenge = false;
    QString m_challengeId;
    QDateTime m_issuedAt;
    QString m_ipAddress;
    QString m_userAgent;
    QStringList m_choices;
    int m_secondsRemaining = 0;
    int m_pendingCount = 0;
    bool m_inFlight = false;
    QString m_resultMessage;
    bool m_resultIsError = false;
    QString m_lastApproved;
    int m_denyCount = 0;
    QString m_lastAnsweredId;
};

// Only MailSearchField's surface. Counts what reaches it, so a test can say a
// locked field sent nothing; the real controller's own refusal is tested in C++.
class FakeMailApp : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString searchQuery MEMBER m_searchQuery NOTIFY searchChanged)
    Q_PROPERTY(int searchEdits MEMBER m_searchEdits NOTIFY searchChanged)
    Q_PROPERTY(int searchClears MEMBER m_searchClears NOTIFY searchChanged)

public:
    // The relay's display names, as MailController::mailFolders() builds them.
    Q_INVOKABLE QVariantList mailFolders() const
    {
        return {QVariantMap{{QStringLiteral("wireName"), QStringLiteral("INBOX")},
                            {QStringLiteral("displayName"), QStringLiteral("Inbox")}}};
    }
    Q_INVOKABLE void setSearchQuery(const QString& query)
    {
        ++m_searchEdits;
        m_searchQuery = query;
        emit searchChanged();
    }
    Q_INVOKABLE void clearSearch()
    {
        ++m_searchClears;
        m_searchQuery.clear();
        emit searchChanged();
    }
    Q_INVOKABLE void resetSearchCounts()
    {
        m_searchQuery.clear();
        m_searchEdits = 0;
        m_searchClears = 0;
        emit searchChanged();
    }

signals:
    void searchChanged();

private:
    QString m_searchQuery;
    int m_searchEdits = 0;
    int m_searchClears = 0;
};

// Fixed presets and a customTime that accepts only "2030-01-02 10:00"; the
// real rules are tested in C++.
class FakeScheduled : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList items MEMBER m_items NOTIFY changed)
    Q_PROPERTY(bool busy MEMBER m_busy NOTIFY changed)
    Q_PROPERTY(QString message MEMBER m_message NOTIFY changed)
    Q_PROPERTY(QString lastCancelled MEMBER m_lastCancelled NOTIFY changed)

public:
    static constexpr qint64 kCustomMs = 1893578400000; // 2030-01-02 10:00 UTC

    Q_INVOKABLE QVariantList presets() const
    {
        return { QVariantMap{ { QStringLiteral("label"), QStringLiteral("Tomorrow, 08:00") },
                              { QStringLiteral("atMs"), qint64(1893484800000) } } };
    }
    Q_INVOKABLE qint64 customTime(const QString& date, const QString& time) const
    {
        return date == QStringLiteral("2030-01-02") && time == QStringLiteral("10:00") ? kCustomMs : 0;
    }
    Q_INVOKABLE void refresh() {}
    Q_INVOKABLE void cancel(const QString& id)
    {
        m_lastCancelled = id;
        emit changed();
    }

signals:
    void changed();

private:
    QVariantList m_items;
    bool m_busy = false;
    QString m_message;
    QString m_lastCancelled;
};

// Records what the card and the dialog ask for; the real rules are tested in
// C++ (InviteControllerTest). Tests set `states` and `confirmation` directly.
class FakeInvites : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap states MEMBER m_states NOTIFY changed)
    Q_PROPERTY(QVariantMap confirmation MEMBER m_confirmation NOTIFY changed)
    Q_PROPERTY(QVariantList calls MEMBER m_calls NOTIFY changed)

public:
    Q_INVOKABLE int load(const QString& mailbox, const QString& messageId, const QVariantList&, const QString&,
                         bool phishing)
    {
        record(QStringLiteral("load"), { mailbox, messageId, phishing });
        return ++m_lastRequest;
    }
    Q_INVOKABLE void forget(int token) { record(QStringLiteral("forget"), { token }); }
    Q_INVOKABLE void requestRsvp(int token, const QString& partstat)
    {
        record(QStringLiteral("requestRsvp"), { token, partstat });
    }
    Q_INVOKABLE void confirmRsvp(int token) { record(QStringLiteral("confirmRsvp"), { token }); }
    Q_INVOKABLE void cancelRsvp(int token) { record(QStringLiteral("cancelRsvp"), { token }); }
    // What the real controller emits once an invite is read.
    Q_INVOKABLE void emitLoaded(int request, const QVariantMap& card) { emit inviteLoaded(request, card); }
    Q_INVOKABLE void reset()
    {
        m_states.clear();
        m_confirmation.clear();
        m_calls.clear();
        emit changed();
    }

signals:
    void changed();
    void inviteLoaded(int request, const QVariantMap& card);

private:
    void record(const QString& name, const QVariantList& args)
    {
        m_calls.append(QVariantMap{ { QStringLiteral("name"), name }, { QStringLiteral("args"), args } });
        emit changed();
    }

    QVariantMap m_states;
    QVariantMap m_confirmation;
    QVariantList m_calls;
    int m_lastRequest = 0;
};

inline void registerFakeSingletons(QQmlEngine*)
{
    qmlRegisterSingletonType<FakeInvites>(
        "com.kysecurity.mail", 1, 0, "Invites",
        [](QQmlEngine*, QJSEngine*) -> QObject* { return new FakeInvites; });
    qmlRegisterSingletonType<FakeScheduled>(
        "com.kysecurity.mail", 1, 0, "Scheduled",
        [](QQmlEngine*, QJSEngine*) -> QObject* { return new FakeScheduled; });
    qmlRegisterSingletonType<FakeMailApp>(
        "com.kysecurity.mail", 1, 0, "MailApp",
        [](QQmlEngine*, QJSEngine*) -> QObject* { return new FakeMailApp; });
    qmlRegisterSingletonType<FakeMfa>(
        "com.kysecurity.mail", 1, 0, "Mfa",
        [](QQmlEngine*, QJSEngine*) -> QObject* { return new FakeMfa; });
    qmlRegisterSingletonType<FakeAppLock>(
        "com.kysecurity.mail", 1, 0, "AppLock",
        [](QQmlEngine*, QJSEngine*) -> QObject* { return new FakeAppLock; });
    qmlRegisterSingletonType<FakePairing>(
        "com.kysecurity.mail", 1, 0, "Pairing",
        [](QQmlEngine*, QJSEngine*) -> QObject* { return new FakePairing; });
    qmlRegisterSingletonType<FakeTheme>(
        "com.kysecurity.mail", 1, 0, "Theme",
        [](QQmlEngine*, QJSEngine*) -> QObject* { return new FakeTheme; });
    qmlRegisterSingletonType<FakeGeneral>(
        "com.kysecurity.mail", 1, 0, "General",
        [](QQmlEngine*, QJSEngine*) -> QObject* { return new FakeGeneral; });
    qmlRegisterSingletonType<FakePgpEnrollment>(
        "com.kysecurity.mail", 1, 0, "PgpEnrollment",
        [](QQmlEngine*, QJSEngine*) -> QObject* { return new FakePgpEnrollment; });
    qmlRegisterSingletonType<FakeUpdateCheck>(
        "com.kysecurity.mail", 1, 0, "UpdateCheck",
        [](QQmlEngine*, QJSEngine*) -> QObject* { return new FakeUpdateCheck; });
}
