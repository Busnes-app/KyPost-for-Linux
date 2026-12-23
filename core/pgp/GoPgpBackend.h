#pragma once

#include "pgp/OpenPgpDecryptor.h"
#include "security/SecureBytes.h"
#include <QJsonObject>
#include <QStringList>
#include <optional>

class SecureStore;
// Install once at the composition root, before the network worker starts.
// The store outlives all PGP operations. No fallback to a plaintext file store.
void setGoPgpSecretStore(SecureStore* store);
struct GoPgpReply
{
    int status = 1;
    SecureBytes data;
    QByteArray metadata;
};
// Borrowed inputs, owned output. Both Go and C copies are cleared before free.
// Operations: 1 inspect, 2 decrypt, 3 detached verify, 4 X-Wing generate,
// 5 derive public key, 6 open library framing, 7 seal library framing,
// 8 strictly decode and open a v6 JSON envelope.
GoPgpReply goPgpCall(int operation, const QByteArray& data = {}, const QByteArray& keys = {},
                     const QByteArray& extra = {}, qint64 limit = OpenPgpDecryptor::kMaxPlaintextBytes);
QJsonObject goKeyInfo(const QByteArray& key);
// Held by everything that writes or erases a mail key, in the secret store and in GnuPG,
// so that one waits for the other. The thread that holds it may take it again.
class MailKeyGate
{
  public:
    MailKeyGate();
    ~MailKeyGate();
    Q_DISABLE_COPY(MailKeyGate)
    // From here on no key is taken, until allowGoPgpKeys() or a restart.
    void refuseKeys();
    bool refusesKeys() const;
};
bool storeGoPgpKey(const QByteArray& key, const QString& expectedFingerprint, const QString& home = {});
// Keys are filed per account, because an unpaired account's keys may stay. With an
// empty `home` (the app) every function here works on the account that this
// thread's GoPgpAccountScope names. Without one, keys are neither found nor stored,
// and a read is refused rather than answered "no key".
QString goPgpAccount(const QString& subscriberId, const QString& serverBaseUrl); // an id, not reversible
class GoPgpAccountScope
{
  public:
    explicit GoPgpAccountScope(const QString& account);
    ~GoPgpAccountScope();
    GoPgpAccountScope(const GoPgpAccountScope&) = delete;
    GoPgpAccountScope& operator=(const GoPgpAccountScope&) = delete;

  private:
    QString m_previous;
};
// Once per start: keys stored before they were filed go to the account paired now.
// With none paired nobody can say whose they are, so they stay unused.
bool fileUnfiledGoPgpKeys(const QString& account);
// Whether `account` has a private key here; nothing when that can't be read.
std::optional<bool> goPgpAccountHasPrivateKey(const QString& account);
// Deletes what is filed for `account` and nothing else. False: call it again.
bool removeGoPgpAccountKeys(const QString& account);
// The full wipe: deletes every key storeGoPgpKey() ever wrote for the app, every
// account's, private ones included, and the lists that name them. False when anything may be left;
// the lists then stay, so calling it again finishes the job. From this call on
// storeGoPgpKey() and imports into GnuPG refuse, so an enrollment still running cannot
// put a key back. Never touches the user's GnuPG keyring.
// `finished` false: something else of the wipe is left, so the lists stay to say so.
bool clearGoPgpKeys(bool finished = true);
// Records in the secret store that a wipe began. False when that is not saved.
bool beginGoPgpErase();
// Whether a wipe began and never finished, as the secret store tells it.
bool goPgpEraseOwed();
// Ends that refusal, for a session that goes on after a finished wipe.
void allowGoPgpKeys();
SecureBytes loadGoPgpKeys(const QString& home = {});
PgpDecryptResult goPgpDecrypt(const QByteArray& ciphertext, const QString& home, qint64 limit);
PgpVerifyResult goPgpVerify(const QByteArray& data, const QByteArray& signature, const QString& home,
                            qint64 limit);
bool goPgpOwnKey(const QString& fingerprint, const QString& home = {});
bool goPgpHasKey(const QString& fingerprint, const QString& home = {});
