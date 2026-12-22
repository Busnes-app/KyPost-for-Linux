#pragma once

#include "domain/DevicePairing.h"
#include "net/RelayAuth.h"
#include "pgp/DeviceEnrollmentCrypto.h"

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>
#include <QUrl>

#include <atomic>
#include <memory>

class SettingsStore;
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
    // True only when enrolling here added the paired account's key to GnuPG.
    Q_INVOKABLE bool canRemoveAccountKey() const;
    // Called once the pairing is gone. Keeping the key makes it the user's
    // own: it was in GnuPG before whatever is paired next.
    Q_INVOKABLE void unpaired(bool removeKey);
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
    static constexpr qint64 kPollWindowMs = 5 * 60 * 1000;
};
