#include "pgp/GoPgpBackend.h"
#include "kypostpgp.h"
#include "pgp/PgpFingerprint.h"
#include "stores/SecureStore.h"
#include "stores/StoreGate.h"
#include <QCryptographicHash>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QScopeGuard>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

namespace
{
SecureStore* secretStore = nullptr;
struct IndexCommitGate
{
    std::mutex mu;
    std::condition_variable cv;
    std::thread::id ownerThread{};
    int recursionDepth = 0;
    quint64 epoch = 0;
    QHash<QString, QStringList> activeBlobs;
    QHash<QString, QStringList> writtenBlobs; // see recordBlob()
    bool wiped = false;
};
IndexCommitGate& indexCommitGate()
{
    static IndexCommitGate gate;
    return gate;
}
QString prefix(const QString& home)
{
    return QStringLiteral("pgp.go.") +
           QString::fromLatin1(QCryptographicHash::hash(home.toUtf8(), QCryptographicHash::Sha256).toHex()) +
           QLatin1Char('.');
}
QString blobHash(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()).toUpper();
}
bool validBlob(const SecureStore::BytesResult& held, const QString& expectedId)
{
    return held.status == SecureStore::ReadStatus::Found && !held.value.bytes().isEmpty() &&
           held.value.bytes().size() <= 512 * 1024 && blobHash(held.value.bytes()) == expectedId;
}
std::optional<QStringList> keyIndex(const QString& home)
{
    if (!secretStore)
        return {};
    const auto index = secretStore->read(prefix(home) + QStringLiteral("index"));
    if (index.failed())
        return std::nullopt;
    QStringList out;
    if (index.status == SecureStore::ReadStatus::Absent)
        return out;
    const auto document = QJsonDocument::fromJson(index.value.toUtf8());
    if (!document.isArray() || document.array().size() > 256)
        return std::nullopt;
    for (const auto value : document.array())
    {
        const QString fpr = normalizedFingerprint(value.toString().toLatin1());
        if (fpr.isEmpty() || out.contains(fpr))
            return std::nullopt;
        out.append(fpr);
    }
    return out;
}
// Blob ids in an index or written-list value, also one keyIndex() rejects: a wipe
// must still find the keys that a damaged list names.
QStringList blobIdsIn(const QString& text)
{
    static const QRegularExpression id(QStringLiteral("[0-9A-F]{64}"));
    QStringList out;
    for (auto match = id.globalMatch(text); match.hasNext();)
        out.append(match.next().captured());
    return out;
}
// Lists a blob before it is written. The index names a key only once it is usable,
// and the secret store cannot be listed, so without this a key whose import died
// half-way could never be found again to delete it.
// ponytail: ids are never dropped from this list except by a wipe; 65 bytes each,
// and only a new key adds one.
bool recordBlob(const QString& home, const QString& blobId)
{
    auto& gate = indexCommitGate();
    {
        std::lock_guard<std::mutex> lock(gate.mu);
        auto& written = gate.writtenBlobs[home];
        if (!written.contains(blobId))
            written.append(blobId);
    }
    const QString name = prefix(home) + QStringLiteral("written");
    const auto held = secretStore->read(name);
    if (held.failed())
        return false;
    QStringList ids = blobIdsIn(held.value);
    if (ids.contains(blobId))
        return true;
    {
        // Merged from memory after the read, so a nested import's id is kept.
        std::lock_guard<std::mutex> lock(gate.mu);
        for (const auto& id : gate.writtenBlobs.value(home))
            if (!ids.contains(id))
                ids.append(id);
    }
    return secretStore->set(name, ids.join(QLatin1Char(' ')));
}
PgpSignature signatureOf(const QByteArray& metadata)
{
    const auto object = QJsonDocument::fromJson(metadata).object();
    PgpSignature out;
    out.present = object.value(QStringLiteral("present")).toBool();
    out.mathematicallyValid = object.value(QStringLiteral("valid")).toBool();
    out.keyUnavailable = object.value(QStringLiteral("unavailable")).toBool();
    out.belowStrengthFloor = object.value(QStringLiteral("weak")).toBool();
    out.fingerprint = object.value(QStringLiteral("fingerprint")).toString();
    out.primaryFingerprint = object.value(QStringLiteral("primary")).toString();
    return out;
}
// Starts the "written" list once an erase began, so that the list itself says that one
// is owed when neither the marker nor the settings could be written.
const QString kEraseBegan = QStringLiteral("erase-began");
} // namespace
// One thread at a time; that thread may nest (SecretStore pumps an event loop).
MailKeyGate::MailKeyGate()
{
    auto& gate = indexCommitGate();
    std::unique_lock<std::mutex> lock(gate.mu);
    gate.cv.wait(lock, [&] {
        return gate.recursionDepth == 0 || gate.ownerThread == std::this_thread::get_id();
    });
    gate.ownerThread = std::this_thread::get_id();
    ++gate.recursionDepth;
}
MailKeyGate::~MailKeyGate()
{
    auto& gate = indexCommitGate();
    std::lock_guard<std::mutex> lock(gate.mu);
    if (--gate.recursionDepth == 0)
    {
        gate.ownerThread = {};
        gate.activeBlobs.clear();
        gate.cv.notify_all();
    }
}
void MailKeyGate::refuseKeys()
{
    auto& gate = indexCommitGate();
    std::lock_guard<std::mutex> lock(gate.mu);
    gate.wiped = true;
}
bool MailKeyGate::refusesKeys() const
{
    auto& gate = indexCommitGate();
    std::lock_guard<std::mutex> lock(gate.mu);
    return gate.wiped || StoreGate::closed();
}
void setGoPgpSecretStore(SecureStore* store)
{
    secretStore = store;
    auto& gate = indexCommitGate();
    std::lock_guard<std::mutex> lock(gate.mu);
    gate.writtenBlobs.clear();
    gate.wiped = false;
    StoreGate::open();
}
bool beginGoPgpErase(const QString& home)
{
    const MailKeyGate hold;
    if (!secretStore)
        return false;
    const QString written = prefix(home) + QStringLiteral("written");
    const auto held = secretStore->read(written);
    return !held.failed()
           && secretStore->setWipeMark(written, (QStringList{kEraseBegan} + blobIdsIn(held.value)).join(QLatin1Char(' ')));
}
bool clearGoPgpKeys(const QString& home, bool finished)
{
    MailKeyGate hold;
    hold.refuseKeys();
    // No store was installed, so this process neither wrote nor can reach a key.
    if (!secretStore)
        return true;
    auto& gate = indexCommitGate();
    QStringList ids;
    {
        std::lock_guard<std::mutex> lock(gate.mu);
        ids = gate.writtenBlobs.value(home);
    }
    const QString written = prefix(home) + QStringLiteral("written");
    const QStringList lists{prefix(home) + QStringLiteral("index"), written};
    for (const auto& list : lists)
    {
        const auto held = secretStore->read(list);
        if (held.failed())
            return false;
        ids += blobIdsIn(held.value);
    }
    ids.removeDuplicates();
    if (!ids.isEmpty())
        (void)secretStore->setWipeMark(written, kEraseBegan + QLatin1Char(' ') + ids.join(QLatin1Char(' ')));
    // A write that its caller gave up on can still arrive, and would bring back what is
    // deleted here. While one may, the lists stay and the erase is owed.
    bool ok = secretStore->waitForWrites();
    for (const auto& id : ids)
        ok = secretStore->remove(prefix(home) + id) && ok;
    // The lists last: they are how the next attempt finds what is left.
    for (const auto& list : lists)
        ok = ok && (!finished || secretStore->remove(list));
    if (ok)
    {
        std::lock_guard<std::mutex> lock(gate.mu);
        gate.writtenBlobs.remove(home);
    }
    return ok;
}
bool goPgpEraseOwed(const QString& home)
{
    return secretStore
           && secretStore->read(prefix(home) + QStringLiteral("written")).value.startsWith(kEraseBegan);
}
void allowGoPgpKeys()
{
    auto& gate = indexCommitGate();
    std::lock_guard<std::mutex> lock(gate.mu);
    gate.wiped = false;
}

GoPgpReply goPgpCall(int operation, const QByteArray& data, const QByteArray& keys, const QByteArray& extra,
                     qint64 limit)
{
    const auto result = KyPgpCall(operation, const_cast<char*>(data.constData()), size_t(data.size()),
                                  const_cast<char*>(keys.constData()), size_t(keys.size()),
                                  const_cast<char*>(extra.constData()), size_t(extra.size()), limit);
    const auto release = qScopeGuard([&] {
        KyPgpFree(result.data, result.size);
        KyPgpFree(result.metadata, result.metadata_size);
    });
    GoPgpReply out;
    out.status = result.status;
    if (!result.status)
    {
        out.data = SecureBytes(QByteArray(static_cast<const char*>(result.data), int(result.size)));
        out.metadata = QByteArray(static_cast<const char*>(result.metadata), int(result.metadata_size));
    }
    return out;
}
QJsonObject goKeyInfo(const QByteArray& key)
{
    const auto inspected = goPgpCall(1, key);
    return inspected.status == 0 ? QJsonDocument::fromJson(inspected.metadata).object() : QJsonObject{};
}
bool storeGoPgpKey(const QByteArray& key, const QString& expectedFingerprint, const QString& home)
{
    if (!secretStore)
        return false;
    auto inspected = goPgpCall(1, key);
    const auto info = QJsonDocument::fromJson(inspected.metadata).object();
    const QString fingerprint = info.value(QStringLiteral("fingerprint")).toString();
    if (inspected.status || fingerprint.isEmpty() ||
        fingerprint != normalizedFingerprint(expectedFingerprint.toLatin1()) ||
        (info.value(QStringLiteral("private")).toBool() && !info.value(QStringLiteral("unlocked")).toBool()) ||
        inspected.data.bytes().isEmpty() || inspected.data.bytes().size() > 512 * 1024)
        return false;
    const QString blobId = blobHash(inspected.data.bytes());
    const QString name = prefix(home) + blobId;
    const QString indexKey = prefix(home) + QStringLiteral("index");

    auto& gate = indexCommitGate();
    const MailKeyGate hold;
    if (hold.refusesKeys())
        return false;

    auto initialPrior = keyIndex(home);
    if (!initialPrior)
        return false;
    if (initialPrior->contains(blobId))
    {
        const auto held = secretStore->readBytes(name);
        return validBlob(held, blobId) && held.value.bytes() == inspected.data.bytes();
    }
    if (initialPrior->size() >= 256)
        return false;

    // Immutable, content-addressed entries retain historical subkeys and secrets.
    if (!recordBlob(home, blobId))
        return false;
    // Again: the event loop of the line above may have run the erase.
    if (hold.refusesKeys() || !secretStore->setBytes(name, inspected.data.bytes()))
        return false;
    const auto persisted = secretStore->readBytes(name);
    if (!validBlob(persisted, blobId) || persisted.value.bytes() != inspected.data.bytes())
        return false;

    bool addedActive = false;
    {
        std::lock_guard<std::mutex> lock(gate.mu);
        auto& active = gate.activeBlobs[home];
        if (!active.contains(blobId))
        {
            active.append(blobId);
            addedActive = true;
        }
    }
    bool committed = false;
    const auto rollbackActive = qScopeGuard([&] {
        if (!committed && addedActive)
        {
            std::lock_guard<std::mutex> lock(gate.mu);
            gate.activeBlobs[home].removeAll(blobId);
        }
    });

    // Serialize index updates across cross-thread calls and nested event loops
    // pumped inside SecretStore operations: if a reentrant import commits while
    // we are suspended, re-read and merge all active blobs before returning.
    for (int attempt = 0; attempt < 64; ++attempt)
    {
        quint64 startEpoch = 0;
        {
            std::lock_guard<std::mutex> lock(gate.mu);
            startEpoch = ++gate.epoch;
        }

        const auto prior = keyIndex(home);
        if (!prior)
            return false;

        QStringList index = *prior;
        {
            std::lock_guard<std::mutex> lock(gate.mu);
            for (const auto& id : gate.activeBlobs.value(home))
            {
                if (!index.contains(id))
                    index.prepend(id);
            }
        }
        if (index.size() > 256)
            return false;

        qint64 total = 0;
        for (const auto& id : index)
        {
            const auto held = secretStore->readBytes(prefix(home) + id);
            if (!validBlob(held, id))
                return false;
            total += held.value.bytes().size();
            if (total > 16 * 512 * 1024)
                return false;
        }

        {
            std::lock_guard<std::mutex> lock(gate.mu);
            if (gate.epoch != startEpoch)
                continue;
            if (index == *prior)
            {
                committed = true;
                return true;
            }
        }

        QJsonArray array;
        for (const auto& fpr : index)
            array.append(fpr);
        const QString value = QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
        if (!secretStore->set(indexKey, value))
            return false;
        const auto check = secretStore->read(indexKey);

        std::lock_guard<std::mutex> lock(gate.mu);
        if (gate.epoch == startEpoch)
        {
            committed = check.found() && check.value == value;
            return committed;
        }
    }
    return false;
}
namespace
{
std::optional<SecureBytes> tryLoadGoPgpKeys(const QString& home)
{
    SecureBytes out;
    if (!secretStore)
        return out;
    const auto index = keyIndex(home);
    if (!index)
        return std::nullopt;
    if (index->isEmpty())
        return out;
    // Reserve the bounded aggregate once, so growth leaves no private copies.
    out.bytes().reserve(16 * 512 * 1024);
    for (const auto& fpr : *index)
    {
        auto key = secretStore->readBytes(prefix(home) + fpr);
        if (!validBlob(key, fpr) || out.bytes().size() + key.value.bytes().size() > 16 * 512 * 1024)
            return std::nullopt;
        out.bytes().append(key.value.bytes());
    }
    return out;
}
} // namespace

SecureBytes loadGoPgpKeys(const QString& home)
{
    auto loaded = tryLoadGoPgpKeys(home);
    return loaded ? std::move(*loaded) : SecureBytes{};
}
PgpDecryptResult goPgpDecrypt(const QByteArray& ciphertext, const QString& home, qint64 limit)
{
    auto keys = tryLoadGoPgpKeys(home);
    if (!keys)
        return {PgpDecryptStatus::EngineUnavailable, {}, {}};
    if (keys->isEmpty())
        return {PgpDecryptStatus::NoSecretKey, {}, {}};
    auto result = goPgpCall(2, ciphertext, keys->bytes(), {}, limit);
    PgpDecryptResult out;
    out.status = result.status == 0   ? PgpDecryptStatus::Decrypted
                 : result.status == 2 ? PgpDecryptStatus::NoSecretKey
                 : result.status == 3 ? PgpDecryptStatus::TooLarge
                 : result.status == 4 ? PgpDecryptStatus::EngineUnavailable
                                      : PgpDecryptStatus::Malformed;
    if (!result.status)
    {
        out.plaintext = QByteArray(result.data.bytes().constData(), result.data.bytes().size());
        out.signature = signatureOf(result.metadata);
    }
    return out;
}
PgpVerifyResult goPgpVerify(const QByteArray& data, const QByteArray& signature, const QString& home,
                            qint64 limit)
{
    auto keys = tryLoadGoPgpKeys(home);
    if (!keys)
        return {PgpVerifyStatus::EngineUnavailable, {}};
    auto result = goPgpCall(3, data, keys->bytes(), signature, limit);
    PgpVerifyResult out;
    out.status = result.status == 0   ? PgpVerifyStatus::Checked
                 : result.status == 3 ? PgpVerifyStatus::TooLarge
                                      : PgpVerifyStatus::Malformed;
    if (!result.status)
        out.signature = signatureOf(result.metadata);
    return out;
}
bool goPgpOwnKey(const QString& fingerprint, const QString& home)
{
    if (!secretStore)
        return false;
    const QString target = normalizedFingerprint(fingerprint.toLatin1());
    if (target.isEmpty())
        return false;
    const auto index = keyIndex(home);
    if (!index)
        return false;
    for (const auto& id : *index)
    {
        auto held = secretStore->readBytes(prefix(home) + id);
        if (!validBlob(held, id))
            return false;
        const auto info = goKeyInfo(held.value.bytes());
        if (info.value(QStringLiteral("fingerprint")).toString() == target &&
            info.value(QStringLiteral("private")).toBool() && info.value(QStringLiteral("unlocked")).toBool())
            return true;
    }
    return false;
}
bool goPgpHasKey(const QString& fingerprint, const QString& home)
{
    if (!secretStore)
        return false;
    const QString target = normalizedFingerprint(fingerprint.toLatin1());
    if (target.isEmpty())
        return false;
    const auto index = keyIndex(home);
    if (!index)
        return true; // Fail closed so a corrupted index cannot silently skip revocation updates.
    for (const auto& id : *index)
    {
        auto held = secretStore->readBytes(prefix(home) + id);
        if (!validBlob(held, id))
            return true;
        const auto info = goKeyInfo(held.value.bytes());
        const QString heldFpr = info.value(QStringLiteral("fingerprint")).toString();
        if (heldFpr.isEmpty() || heldFpr == target)
            return true;
    }
    return false;
}
