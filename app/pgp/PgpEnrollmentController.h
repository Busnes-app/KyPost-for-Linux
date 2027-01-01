#pragma once

#include "domain/DevicePairing.h"
#include "net/RelayAuth.h"
#include "pgp/DeviceEnrollmentCrypto.h"
#include "stores/SettingsStore.h"

#include <QElapsedTimer>
#include <QMutex>
#include <QObject>
#include <optional>
#include <utility>
#include <QTimer>
#include <QUrl>

#include <atomic>
#include <memory>

class NetworkExecutor;
class PairingStore;

class PgpEnrollmentController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int state READ state NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString verificationCode READ verificationCode NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    // Unpair's "Also remove this account's mail key": its outcome, and whether
    // it can be tried again.
    Q_PROPERTY(QString keyRemovalStatus READ keyRemovalStatus NOTIFY keyRemovalChanged)
    Q_PROPERTY(bool canRetryKeyRemoval READ canRetryKeyRemoval NOTIFY keyRemovalChanged)

public:
    enum State { Idle, Starting, Waiting, TimedOut, Importing, Enrolled, Failed };
    Q_ENUM(State)

    PgpEnrollmentController(PairingStore& pairingStore, SettingsStore& settingsStore, NetworkExecutor& executor,
                            QObject* parent = nullptr);
    int state() const { return m_state; }
    QString status() const { return m_status; }
    QString verificationCode() const { return m_code; }
    bool busy() const { return m_state == Starting || m_state == Waiting || m_state == Importing; }

    Q_INVOKABLE void start();
    Q_INVOKABLE void checkAgain();
    Q_INVOKABLE void cancel();
    void pairingMayHaveChanged();

    QString keyRemovalStatus() const { return m_keyRemovalStatus; }
    bool canRetryKeyRemoval() const;
    // Asked before the question is shown: true when enrolling here added the
    // paired account's key to GnuPG, or one is in this app's secret store. The
    // answer below is about the account that was paired at that moment.
    Q_INVOKABLE bool canRemoveAccountKey();
    // As of the last canRemoveAccountKey(): the account's keys in GnuPG stay there whatever is
    // ticked, because GnuPG's agent is not the app's own (gnupgAgentIsTheApps()).
    Q_INVOKABLE bool accountKeyStaysInGnupg() const { return m_keysStayInGnupg; }
    // Called once the pairing is gone. A key kept in GnuPG becomes the user's
    // own: it was there before whatever is paired next. One kept in the secret
    // store stays filed under its account and works if that is paired again.
    // A removal that fails stays requested until it works, also while another
    // account is paired.
    // Before the pairing is removed. False: nothing may be removed, the pairing stays.
    Q_INVOKABLE bool unpairing(bool removeKey);
    Q_INVOKABLE void unpaired(bool removeKey);
    // The same answer, given while confirming a link for another account. It
    // counts only once that account is paired.
    Q_INVOKABLE bool replacing(bool removeKey);
    Q_INVOKABLE void retryKeyRemoval();

signals:
    void changed();
    void enrolled();
    void keyRemovalChanged();

private:
    struct StartResult;
    void setState(State state, const QString& status);
    void refreshCode();
    void poll();
    void finishWithFailure(const QString& status);
    void setKeyRemovalStatus(const QString& status);
    void requestKeyRemoval(const std::pair<QString, QString>& account);
    void removeKeysImportedLater(const std::optional<std::pair<QString, QString>>& account);
    void removeLateKeys(const QString& subscriberId, const QString& serverBase, const QList<AddedPgpKey>& added);
    // Takes what the paired account uses off the pending removals: everything of
    // its own, and `fingerprints` it is about to enroll. False: not saved.
    bool keepKeysInUse(const QStringList& fingerprints = {});
    void showPendingRemoval();

    PairingStore& m_pairingStore;
    SettingsStore& m_settingsStore;
    NetworkExecutor& m_executor;
    DeviceEnrollmentCrypto m_crypto;
    QTimer m_pollTimer;
    QTimer m_codeTimer;
    QElapsedTimer m_pollWindow;
    State m_state = Idle;
    QString m_status;
    QString m_code;
    QString m_keyRemovalStatus;
    bool m_removingKey = false;
    bool m_removeAgain = false; // asked for while another removal ran
    bool m_removeUnsaved = false; // late keys whose removal request could not be saved
    // Held by a running removal. Pairing an account again takes it, so a removal
    // either has not begun and is called off, or has ended and its keys are gone.
    struct RemovalGate
    {
        QMutex lock;
        bool calledOff = false;
        bool ran = false;
    };
    std::shared_ptr<RemovalGate> m_removal;
    std::optional<std::pair<QString, QString>> m_askedAbout; // subscriber, server
    bool m_keysStayInGnupg = false;
    std::optional<std::pair<QString, QString>> m_removeOnceReplaced;
    QString m_fingerprint;
    QUrl m_serverBaseUrl;
    RelayAuth m_auth;
    PairingIdentity m_identity;
    QString m_subscriberId;   // the pairing's own strings, for the generation record
    QString m_serverBaseText;
    // Bumped by cancel() (so by every start()): a callback from an earlier
    // attempt is dropped, never treated as the current one's.
    quint64 m_attempt = 0;
    // Read by the import worker between keys; cancel() sets it and starts a fresh one.
    std::shared_ptr<std::atomic_bool> m_importCancelled = std::make_shared<std::atomic_bool>(false);
    // Set when the import's account is unpaired or replaced with its key to go.
    std::shared_ptr<bool> m_lateKeysGo = std::make_shared<bool>(false);
    static constexpr qint64 kPollWindowMs = 5 * 60 * 1000;
};
