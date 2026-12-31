#include "pgp/OpenPgpKeyImporter.h"
#include "pgp/PgpFingerprint.h"
#include "pgp/AppKeyFolder.h"
#include "pgp/GoPgpBackend.h"

#include "pgp/GpgmeInit.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QScopeGuard>
#include <QHash>
#include <QProcess>
#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>
#include <vector>
#include <QTemporaryDir>

#include <gpgme.h>

namespace {

// Same RAII shape as OpenPgpDecryptor's, and for the same reason: gpgme's API
// is C and every early return here has to release two handles.
struct ContextHandle
{
    gpgme_ctx_t handle = nullptr;
    ~ContextHandle()
    {
        if (handle != nullptr)
            gpgme_release(handle);
    }
};

struct DataHandle
{
    gpgme_data_t handle = nullptr;
    ~DataHandle()
    {
        if (handle != nullptr)
            gpgme_data_release(handle);
    }
};

// Imports into `home` and reports what gpg made of it.
//
// Refuses anything carrying more than ONE key, and returns that key's
// fingerprint plus whether anything actually changed.
//
// The refusal is the security-relevant part. gpgme_op_import() imports EVERY
// key in the blob, and gpgme_op_import_result()->imports is a LINKED LIST
// with one entry per key. Reading only the head of that list -- which this
// function used to do, under a comment claiming it stopped bundle smuggling
// -- accepted a bundle whose first key was the expected one and whose
// second, third and fourth were the attacker's: the scratch check passed on
// the head fingerprint, and the whole bundle then went into the user's real
// keyring. Measured, not assumed: a two-key export reports considered=2 with
// two distinct fingerprints in the list.
//
// Compared by fingerprint rather than by counting list entries, because a
// secret-key import legitimately reports the SAME fingerprint twice (once
// public, once secret).
bool importInto(const QString& home, const QByteArray& armored, bool requireSecret,
                QString* fingerprint, bool* changed, QString* detail, bool allowPinentry = true)
{
    ensureGpgmeInitialised();

    ContextHandle context;
    if (gpgme_err_code(gpgme_new(&context.handle)) != GPG_ERR_NO_ERROR || context.handle == nullptr) {
        *detail = QStringLiteral("could not create a gpgme context");
        return false;
    }

    const QByteArray homeUtf8 = home.toUtf8();
    if (!homeUtf8.isEmpty()
        && gpgme_err_code(gpgme_ctx_set_engine_info(context.handle, GPGME_PROTOCOL_OpenPGP, nullptr,
                                                      homeUtf8.constData()))
            != GPG_ERR_NO_ERROR) {
        *detail = QStringLiteral("could not point gpgme at the keyring");
        return false;
    }

    if (!allowPinentry && gpgme_set_pinentry_mode(context.handle, GPGME_PINENTRY_MODE_ERROR) != GPG_ERR_NO_ERROR) {
        *detail = QStringLiteral("could not disable scratch keyring prompts");
        return false;
    }
    DataHandle keyData;
    if (gpgme_err_code(gpgme_data_new_from_mem(&keyData.handle, armored.constData(),
                                                 static_cast<size_t>(armored.size()), /*copy=*/0))
        != GPG_ERR_NO_ERROR) {
        *detail = QStringLiteral("could not read the key bytes");
        return false;
    }

    // Here, not only where the import began: this is what writes the key.
    const MailKeyGate gate;
    if (home.isEmpty() && gate.refusesKeys()) {
        *detail = QStringLiteral("this device was erased");
        return false;
    }
    if (home.isEmpty() && !gnupgMayTakeKeys()) {
        *detail = QStringLiteral("the key folder is open to other users");
        return false;
    }
    if (gpgme_err_code(gpgme_op_import(context.handle, keyData.handle)) != GPG_ERR_NO_ERROR) {
        *detail = QStringLiteral("gpg refused the key");
        return false;
    }

    const gpgme_import_result_t result = gpgme_op_import_result(context.handle);
    if (result == nullptr || result->considered == 0 || result->imports == nullptr) {
        *detail = QStringLiteral("the bytes carried no OpenPGP key");
        return false;
    }

    // Every status entry, not just the head. `considered` counts what gpg was
    // asked to import even when a key was rejected or already held, so it
    // catches a bundle whose extra keys did not make it in as well.
    QString only;
    for (gpgme_import_status_t status = result->imports; status != nullptr; status = status->next) {
        if (status->result != GPG_ERR_NO_ERROR || status->fpr == nullptr) {
            *detail = QStringLiteral("gpg reported an unsuccessful key import");
            return false;
        }
        const QString fpr = QString::fromLatin1(status->fpr);
        if (!only.isEmpty() && fpr.compare(only, Qt::CaseInsensitive) != 0) {
            *detail = QStringLiteral("the bytes carried more than one OpenPGP key");
            return false;
        }
        only = fpr;
    }
    if (only.isEmpty()) {
        *detail = QStringLiteral("the bytes carried no OpenPGP key");
        return false;
    }
    if (result->considered != 1) {
        *detail = QStringLiteral("the bytes carried more than one OpenPGP key");
        return false;
    }

    *fingerprint = only;
    if (requireSecret) {
        gpgme_key_t key = nullptr;
        const gpgme_error_t lookup = gpgme_get_key(context.handle, result->imports->fpr, &key, 1);
        const bool hasSecret = gpgme_err_code(lookup) == GPG_ERR_NO_ERROR && key != nullptr && key->secret;
        if (key != nullptr)
            gpgme_key_unref(key);
        if (!hasSecret) {
            *detail = QStringLiteral("the bytes carried no private OpenPGP key");
            return false;
        }
    }
    // `unchanged` counts keys gpg already had in full. Anything else means the
    // keyring gained material -- a new key, or new signatures or user IDs on
    // one it already held.
    *changed = result->unchanged == 0 || result->secret_imported > 0;
    return true;
}

// This schema contains ASCII names, fingerprints and ASCII armor only. Decode
// strings directly into owned, zeroised bytes: QJsonValue::toString() would put
// private keys in implicitly shared QString storage. No recursive JSON walker.
struct RingMember {
    QString fingerprint;
    SecureBytes privateKey;
};

struct RingPayload {
    PgpKeyringSnapshot snapshot;
    std::vector<RingMember> members;
    bool hasCertificate = false;
    int version = 1;
};


class RingReader {
public:
    explicit RingReader(const QByteArray& bytes) : m_bytes(bytes) {}

    bool read(RingPayload& out)
    {
        if (m_bytes.size() > 512 * 1024)
            return false;
        QSet<QByteArray> fields;
        if (!take('{'))
            return false;
        do {
            QByteArray name;
            if (!field(name, fields))
                return false;
            if (name == "format") {
                SecureBytes value;
                if (!string(value, 32)) return false;
                if (value.bytes() == "kypost-pgp-keyring-v2") out.version = 2;
                else if (value.bytes() != "kypost-pgp-keyring-v1") return false;
            } else if (name == "activeFingerprint") {
                if (!fingerprint(out.snapshot.activeFingerprint))
                    return false;
            } else if (name == "active") {
                QSet<QByteArray> activeFields;
                if (!take('{')) return false;
                do {
                    QByteArray kind;
                    QString fpr;
                    if (!field(kind, activeFields) || !fingerprint(fpr)) return false;
                    if (kind == "v4" && fpr.size() == 40) out.snapshot.activeV4 = fpr;
                    else if (kind == "v6" && fpr.size() == 64) out.snapshot.activeV6 = fpr;
                    else return false;
                } while (take(','));
                if (!take('}')) return false;
            } else if (name == "materialGeneration") {
                if (!generation(out.snapshot.materialGeneration))
                    return false;
            } else if (name == "keyFingerprints") {
                if (!take('['))
                    return false;
                do {
                    QString fpr;
                    if (out.snapshot.keyFingerprints.size() >= 256 || !fingerprint(fpr)
                        || out.snapshot.keyFingerprints.contains(fpr))
                        return false;
                    out.snapshot.keyFingerprints.append(fpr);
                } while (take(','));
                if (!take(']'))
                    return false;
            } else if (name == "keys") {
                if (!take('['))
                    return false;
                do {
                    if (out.members.size() >= 16)
                        return false;
                    RingMember member;
                    if (!key(member, out.hasCertificate))
                        return false;
                    for (const auto& prior : out.members) {
                        if (prior.fingerprint == member.fingerprint)
                            return false;
                    }
                    out.members.push_back(std::move(member));
                } while (take(','));
                if (!take(']'))
                    return false;
            } else {
                return false; // Unknown schema fields need an explicit compatibility decision.
            }
        } while (take(','));
        if (!take('}') || fields.size() != 5)
            return false;
        space();
        if (m_pos != m_bytes.size())
            return false;
        if (out.version == 2) {
            if (!fields.contains("active") || fields.contains("activeFingerprint")) return false;
            out.snapshot.activeFingerprint = out.snapshot.activeV6.isEmpty() ? out.snapshot.activeV4 : out.snapshot.activeV6;
            for (const auto& active : {out.snapshot.activeV4, out.snapshot.activeV6}) {
                if (!active.isEmpty() && std::none_of(out.members.begin(), out.members.end(), [&](const auto& member) { return member.fingerprint == active; })) return false;
            }
        } else if (!fields.contains("activeFingerprint") || fields.contains("active")) return false;
        return std::count_if(out.members.begin(), out.members.end(), [&](const auto& member) {
            return member.fingerprint == out.snapshot.activeFingerprint;
        }) == 1;
    }

private:
    void space()
    {
        while (m_pos < m_bytes.size() && (m_bytes.at(m_pos) == ' ' || m_bytes.at(m_pos) == '\t'
               || m_bytes.at(m_pos) == '\r' || m_bytes.at(m_pos) == '\n'))
            ++m_pos;
    }
    bool take(char c)
    {
        space();
        if (m_pos == m_bytes.size() || m_bytes.at(m_pos) != c)
            return false;
        ++m_pos;
        return true;
    }
    bool string(SecureBytes& out, qsizetype limit = 512 * 1024)
    {
        if (!take('"'))
            return false;
        // Allocate once, so growth cannot leave an uncleansed private-key copy.
        out = SecureBytes(QByteArray(std::min<qsizetype>(limit, m_bytes.size() - m_pos), '\0'));
        qsizetype used = 0;
        while (m_pos < m_bytes.size()) {
            unsigned char c = static_cast<unsigned char>(m_bytes.at(m_pos++));
            if (c == '"') {
                out.bytes().resize(used);
                return true;
            }
            if (c < 0x20 || c > 0x7f)
                return false;
            if (c == '\\') {
                if (m_pos == m_bytes.size())
                    return false;
                c = static_cast<unsigned char>(m_bytes.at(m_pos++));
                switch (c) {
                case '"': case '\\': case '/': break;
                case 'b': c = '\b'; break;
                case 'f': c = '\f'; break;
                case 'n': c = '\n'; break;
                case 'r': c = '\r'; break;
                case 't': c = '\t'; break;
                case 'u': {
                    unsigned value = 0;
                    for (int i = 0; i < 4; ++i) {
                        if (m_pos == m_bytes.size())
                            return false;
                        const char h = m_bytes.at(m_pos++);
                        const int digit = h >= '0' && h <= '9' ? h - '0'
                            : h >= 'a' && h <= 'f' ? h - 'a' + 10
                            : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1;
                        if (digit < 0)
                            return false;
                        value = value * 16 + static_cast<unsigned>(digit);
                    }
                    if (value > 0x7f)
                        return false;
                    c = static_cast<unsigned char>(value);
                    break;
                }
                default: return false;
                }
            }
            if (used == out.bytes().size())
                return false;
            out.bytes().data()[used++] = static_cast<char>(c);
        }
        return false;
    }
    bool fingerprint(QString& out)
    {
        SecureBytes text;
        if (!string(text, 64))
            return false;
        out = normalizedFingerprint(text.bytes());
        return !out.isEmpty();
    }
    bool field(QByteArray& out, QSet<QByteArray>& seen)
    {
        SecureBytes text;
        if (!string(text, 32) || !take(':') || seen.contains(text.bytes()))
            return false;
        out = QByteArray(text.bytes().constData(), text.bytes().size());
        seen.insert(out);
        return true;
    }
    bool generation(qint64& out)
    {
        space();
        const auto start = m_pos;
        while (m_pos < m_bytes.size() && std::string_view("0123456789.eE+-").find(m_bytes.at(m_pos)) != std::string_view::npos)
            ++m_pos;
        // Only the public numeric token enters Qt's JSON parser. Accept JSON
        // integer-valued exponents/decimals too, matching Number.isSafeInteger.
        const auto doc = QJsonDocument::fromJson("[" + m_bytes.mid(start, m_pos - start) + "]");
        if (!doc.isArray() || doc.array().size() != 1 || !doc.array()[0].isDouble())
            return false;
        const double n = doc.array()[0].toDouble();
        if (n < 1 || n > 9007199254740991.0 || std::floor(n) != n)
            return false;
        out = static_cast<qint64>(n);
        return true;
    }
    bool key(RingMember& member, bool& hasCertificate)
    {
        if (!take('{'))
            return false;
        QSet<QByteArray> fields;
        do {
            QByteArray name;
            if (!field(name, fields))
                return false;
            if (name == "fingerprint") {
                if (!fingerprint(member.fingerprint))
                    return false;
            } else if (name == "privateKey") {
                if (!string(member.privateKey) || member.privateKey.isEmpty())
                    return false;
            } else if (name == "revocationCertificate") {
                SecureBytes certificate;
                if (!string(certificate))
                    return false;
                hasCertificate |= !certificate.isEmpty();
            } else {
                return false;
            }
        } while (take(','));
        return take('}') && fields.contains("fingerprint") && fields.contains("privateKey");
    }
    const QByteArray& m_bytes;
    qsizetype m_pos = 0;
};

// Key material has no reason to contain compressed/literal/encrypted packets.
// Inspect only framing before GnuPG parsing; reject compression/partial lengths
// so a 128 KiB JSON input cannot expand without bound inside the import engine.
// GnuPG still validates packet bodies, fingerprints, signatures and armor CRC.
// This stricter JSON-ring admission does not change legacy single-key imports.
// A view, not QByteArray::mid/trimmed: those would leave unwiped heap copies
// of the private-key armor outside SecureBytes.
std::string_view trimmed(std::string_view v)
{
    constexpr std::string_view space(" \t\n\v\f\r");
    const auto begin = v.find_first_not_of(space);
    return begin == std::string_view::npos ? std::string_view() : v.substr(begin, v.find_last_not_of(space) - begin + 1);
}

bool boundedKeyPackets(const SecureBytes& armor)
{
    std::string_view remaining = trimmed(std::string_view(armor.bytes().constData(), armor.bytes().size()));
    auto line = [&]() {
        const auto end = remaining.find('\n');
        const auto out = trimmed(remaining.substr(0, end));
        remaining = end == std::string_view::npos ? std::string_view() : remaining.substr(end + 1);
        return out;
    };
    if (line() != "-----BEGIN PGP PRIVATE KEY BLOCK-----")
        return false;
    bool separator = false;
    while (!remaining.empty()) {
        const auto header = line();
        if (header.empty()) { separator = true; break; }
        if (header.find(':') == std::string_view::npos)
            return false;
    }
    if (!separator)
        return false;
    SecureBytes base64(QByteArray(armor.bytes().size(), '\0'));
    qsizetype used = 0;
    bool ended = false, crc = false;
    while (!remaining.empty()) {
        const auto part = line();
        if (part == "-----END PGP PRIVATE KEY BLOCK-----") { ended = true; break; }
        if (part.starts_with('=')) {
            if (crc || part.size() != 5)
                return false;
            crc = true;
            continue;
        }
        if (crc)
            return false;
        for (char c : part) {
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
                  || c == '+' || c == '/' || c == '='))
                return false;
            base64.bytes().data()[used++] = c;
        }
    }
    if (!ended || !trimmed(remaining).empty())
        return false;
    base64.bytes().resize(used);
    auto decoded = QByteArray::fromBase64Encoding(base64.bytes(), QByteArray::AbortOnBase64DecodingErrors);
    SecureBytes packets(std::move(decoded.decoded));
    if (decoded.decodingStatus != QByteArray::Base64DecodingStatus::Ok || packets.isEmpty())
        return false;
    const auto& bytes = packets.bytes();
    qsizetype pos = 0;
    int primaries = 0;
    auto octet = [&]() { return static_cast<unsigned char>(bytes.at(pos++)); };
    while (pos < bytes.size()) {
        const unsigned header = octet();
        if (!(header & 0x80))
            return false;
        const unsigned tag = header & 0x40 ? header & 0x3f : (header >> 2) & 0x0f;
        if (tag != 5 && tag != 7 && tag != 2 && tag != 13 && tag != 17)
            return false;
        if (tag == 5 && ++primaries != 1)
            return false;
        quint64 length = 0;
        if (header & 0x40) {
            if (pos == bytes.size()) return false;
            const unsigned first = octet();
            if (first < 192) length = first;
            else if (first < 224) {
                if (pos == bytes.size()) return false;
                length = (first - 192) * 256 + octet() + 192;
            } else if (first == 255) {
                if (bytes.size() - pos < 4) return false;
                for (int i = 0; i < 4; ++i) length = (length << 8) | octet();
            } else return false; // Partial lengths belong to streaming data, not keys.
        } else {
            const unsigned kind = header & 3;
            if (kind == 3) return false;
            const int count = 1 << kind;
            if (bytes.size() - pos < count) return false;
            for (int i = 0; i < count; ++i) length = (length << 8) | octet();
        }
        if (length == 0 || length > static_cast<quint64>(bytes.size() - pos))
            return false;
        pos += static_cast<qsizetype>(length);
    }
    return primaries == 1;
}

// KEYINFO is agent metadata, never secret material. A fresh scratch agent has
// no cached passphrase: D/C means an on-disk, unprotected private key. Tokens,
// missing packets and protected keys are not a complete unprotected JSON ring.
// See GnuPG agent/command.c's KEYINFO protocol and GPGME's Assuan protocol API.
struct KeyInfo {
    QByteArray grip;
    bool clear = false;
    bool onDisk = false;
    int replies = 0;
};
gpgme_error_t keyInfoStatus(void* opaque, const char* status, const char* args)
{
    auto& info = *static_cast<KeyInfo*>(opaque);
    if (qstrcmp(status, "KEYINFO") == 0) {
        ++info.replies;
        const auto fields = QByteArray(args).split(' ');
        info.onDisk = fields.size() >= 6 && fields[0] == info.grip && fields[1] == "D";
        info.clear = info.onDisk && fields[5] == "C";
    }
    return GPG_ERR_NO_ERROR;
}

// Assuan's home_dir does NOT select an agent. Resolve the socket for the
// disposable home explicitly, or KEYINFO would query the user's agent.
// An empty home means the user's agent. Empty when gpgconf can't say.
QByteArray agentSocket(const QString& home)
{
    QProcess locate;
    QStringList arguments{QStringLiteral("--list-dirs"), QStringLiteral("agent-socket")};
    if (!home.isEmpty())
        arguments = QStringList{QStringLiteral("--homedir"), home} + arguments;
    locate.start(QStringLiteral("gpgconf"), arguments);
    if (!locate.waitForStarted(5000) || !locate.waitForFinished(5000)
        || locate.exitStatus() != QProcess::NormalExit || locate.exitCode() != 0)
        return {};
    const QByteArray socket = QByteArray::fromPercentEncoding(locate.readAllStandardOutput().trimmed());
    return socket.contains('\0') ? QByteArray() : socket;
}

bool agentContext(ContextHandle& context, const QString& home)
{
    const QByteArray socket = agentSocket(home);
    if (socket.isEmpty())
        return false;
    return gpgme_new(&context.handle) == GPG_ERR_NO_ERROR
        && gpgme_set_protocol(context.handle, GPGME_PROTOCOL_ASSUAN) == GPG_ERR_NO_ERROR
        && gpgme_ctx_set_engine_info(context.handle, GPGME_PROTOCOL_ASSUAN, socket.constData(),
                                     "") == GPG_ERR_NO_ERROR;
}

struct ScratchKeyring {
    QTemporaryDir directory;
    ~ScratchKeyring()
    {
        if (!directory.isValid())
            return;
        // Close GPGME contexts before asking gpgconf to stop this agent. Sending
        // KILLAGENT through a live Assuan context makes its destructor write BYE
        // to a closed socket (SIGPIPE under QtTest's crash handler).
        QProcess stop;
        stop.start(QStringLiteral("gpgconf"), {QStringLiteral("--homedir"), directory.path(),
            QStringLiteral("--kill"), QStringLiteral("gpg-agent")});
        if (!stop.waitForStarted(5000) || !stop.waitForFinished(5000)
            || stop.exitStatus() != QProcess::NormalExit || stop.exitCode() != 0) {
            stop.kill();
            // Directory removal still proceeds; the agent also watches its home.
        }
    }
};

bool secretInventory(const QString& home, const QString& fingerprint,
                     bool requireUnprotected, QSet<QString>& inventory)
{
    ContextHandle context;
    const auto path = home.toUtf8();
    if (gpgme_new(&context.handle) != GPG_ERR_NO_ERROR
        || gpgme_ctx_set_engine_info(context.handle, GPGME_PROTOCOL_OpenPGP, nullptr,
            path.isEmpty() ? nullptr : path.constData()) != GPG_ERR_NO_ERROR
        || gpgme_set_keylist_mode(context.handle, GPGME_KEYLIST_MODE_LOCAL
            | GPGME_KEYLIST_MODE_WITH_SECRET | GPGME_KEYLIST_MODE_WITH_KEYGRIP) != GPG_ERR_NO_ERROR)
        return false;
    gpgme_key_t key = nullptr;
    const auto fpr = fingerprint.toLatin1();
    const auto lookup = gpgme_get_key(context.handle, fpr.constData(), &key, 0);
    const auto release = qScopeGuard([&] { if (key) gpgme_key_unref(key); });
    if (lookup != GPG_ERR_NO_ERROR || !key)
        return false;
    if (!key->subkeys || !key->subkeys->fpr || fingerprint != QString::fromLatin1(key->subkeys->fpr))
        return false;
    ContextHandle agent;
    if (requireUnprotected && !agentContext(agent, home))
        return false;
    for (auto sub = key->subkeys; sub; sub = sub->next) {
        if (!sub->secret) {
            if (requireUnprotected)
                return false;
            continue; // Existing destination public-only subkeys are not incoming material.
        }
        if (!sub->fpr || inventory.size() >= 256)
            return false;
        const auto actual = normalizedFingerprint(QByteArray(sub->fpr));
        if (actual.isEmpty() || inventory.contains(actual))
            return false;
        if (requireUnprotected) {
            if (!sub->keygrip || sub->is_cardkey)
                return false;
            KeyInfo info{QByteArray(sub->keygrip)};
            // A keygrip is a public 20-byte identifier, not arbitrary Assuan.
            if (info.grip.size() != 40 || normalizedFingerprint(info.grip).isEmpty())
                return false;
            const QByteArray command = "KEYINFO " + info.grip;
            gpgme_error_t operation = GPG_ERR_GENERAL;
            const auto transport = gpgme_op_assuan_transact_ext(agent.handle, command.constData(),
                nullptr, nullptr, nullptr, nullptr, keyInfoStatus, &info, &operation);
            if (transport != GPG_ERR_NO_ERROR || operation != GPG_ERR_NO_ERROR
                || info.replies != 1 || !info.clear)
                return false;
        }
        inventory.insert(actual);
    }
    return true;
}

enum class GripState { Absent, OnDisk, Elsewhere, Unknown };

GripState gripState(const ContextHandle& agent, const QString& grip)
{
    // These also come from the settings file, so nothing but a keygrip may
    // reach the Assuan command line.
    if (grip.size() != 40 || normalizedFingerprint(grip.toLatin1()) != grip)
        return GripState::Unknown;
    KeyInfo info{grip.toLatin1()};
    gpgme_error_t operation = GPG_ERR_GENERAL;
    if (gpgme_op_assuan_transact_ext(agent.handle, ("KEYINFO " + info.grip).constData(), nullptr, nullptr,
                                     nullptr, nullptr, keyInfoStatus, &info, &operation) != GPG_ERR_NO_ERROR)
        return GripState::Unknown;
    if (gpgme_err_code(operation) == GPG_ERR_NOT_FOUND)
        return GripState::Absent;
    if (operation != GPG_ERR_NO_ERROR || info.replies != 1)
        return GripState::Unknown;
    return info.onDisk ? GripState::OnDisk : GripState::Elsewhere;
}

// The agent of `home`, started if need be: gpg would start it on first use.
bool runningAgent(ContextHandle& agent, const QString& home)
{
    QStringList arguments{QStringLiteral("--launch"), QStringLiteral("gpg-agent")};
    if (!home.isEmpty())
        arguments = QStringList{QStringLiteral("--homedir"), home} + arguments;
    QProcess launch;
    launch.start(QStringLiteral("gpgconf"), arguments);
    return launch.waitForStarted(5000) && launch.waitForFinished(5000)
        && launch.exitStatus() == QProcess::NormalExit && launch.exitCode() == 0 && agentContext(agent, home);
}

struct LookedUpKey
{
    bool known = false; // GnuPG answered; a null key then means it has none.
    gpgme_key_t key = nullptr;
    LookedUpKey() = default;
    LookedUpKey(const LookedUpKey&) = delete;
    LookedUpKey& operator=(const LookedUpKey&) = delete;
    ~LookedUpKey() { if (key) gpgme_key_unref(key); }
};

void lookUp(LookedUpKey& out, ContextHandle& context, const QString& home, const QString& fingerprint)
{
    const auto path = home.toUtf8();
    if (gpgme_new(&context.handle) != GPG_ERR_NO_ERROR
        || gpgme_ctx_set_engine_info(context.handle, GPGME_PROTOCOL_OpenPGP, nullptr,
                                     path.isEmpty() ? nullptr : path.constData()) != GPG_ERR_NO_ERROR
        || gpgme_set_keylist_mode(context.handle, GPGME_KEYLIST_MODE_LOCAL | GPGME_KEYLIST_MODE_WITH_SECRET
                                      | GPGME_KEYLIST_MODE_WITH_KEYGRIP) != GPG_ERR_NO_ERROR)
        return;
    const auto error = gpgme_get_key(context.handle, fingerprint.toLatin1().constData(), &out.key, 0);
    out.known = error == GPG_ERR_NO_ERROR || (gpgme_err_code(error) == GPG_ERR_EOF && !out.key);
}

QStringList secretKeygrips(gpgme_key_t key)
{
    QStringList out;
    for (auto sub = key->subkeys; sub; sub = sub->next)
        if (sub->secret && sub->keygrip)
            out.append(QString::fromLatin1(sub->keygrip));
    return out;
}

// What importing `fingerprint` from the scratch home would add to `home`: nothing
// when a private part is there already. When GnuPG can't say, `unsure` is set and
// the key must not be imported, or a key of ours could not be offered for removal.
// A public certificate that was there stays when the private keys go.
struct NewKey
{
    bool unsure = false;
    std::optional<AddedPgpKey> key;
};

NewKey newTo(const QString& home, const QString& scratchHome, const QString& fingerprint)
{
    ContextHandle scratchContext, homeContext, agent;
    LookedUpKey incoming, existing;
    lookUp(incoming, scratchContext, scratchHome, fingerprint);
    lookUp(existing, homeContext, home, fingerprint);
    if (!incoming.key || !existing.known)
        return {true, std::nullopt};
    if (existing.key && !secretKeygrips(existing.key).isEmpty())
        return {};
    const AddedPgpKey out{fingerprint, secretKeygrips(incoming.key), existing.key != nullptr};
    if (out.keygrips.isEmpty())
        return {};
    if (!runningAgent(agent, home))
        return {true, std::nullopt};
    for (const auto& grip : out.keygrips) {
        const auto state = gripState(agent, grip);
        if (state == GripState::Unknown)
            return {true, std::nullopt};
        if (state != GripState::Absent) // the agent may know a key the keyring doesn't
            return {};
    }
    return {false, out};
}

// After a failed write: forgets the key just recorded when GnuPG shows none of it
// arrived, private keys or certificate. Kept when anything did, or GnuPG can't say.
void forgetIfNothingWritten(QList<AddedPgpKey>* added, const NewKey& addition, const QString& home,
                            const QString& scratchHome)
{
    if (!addition.key)
        return;
    const auto after = newTo(home, scratchHome, addition.key->fingerprint);
    if (after.unsure || !after.key || after.key->keygrips != addition.key->keygrips
        || after.key->keepCertificate != addition.key->keepCertificate)
        return;
    added->removeLast(); // appended just before the write
}

// Which certificates use each keygrip, by primary fingerprint. Public-only ones too:
// the agent may hold the private key of any of them. Nothing when GnuPG can't say.
// Only this keyring: that is why removeAddedKeys() deletes nothing from an agent that
// isn't the app's own (gnupgAgentIsTheApps()).
std::optional<QHash<QString, QSet<QString>>> keygripUsers(const QString& home)
{
    ContextHandle context;
    const auto path = home.toUtf8();
    if (gpgme_new(&context.handle) != GPG_ERR_NO_ERROR
        || gpgme_ctx_set_engine_info(context.handle, GPGME_PROTOCOL_OpenPGP, nullptr,
                                     path.isEmpty() ? nullptr : path.constData()) != GPG_ERR_NO_ERROR
        || gpgme_set_keylist_mode(context.handle, GPGME_KEYLIST_MODE_LOCAL | GPGME_KEYLIST_MODE_WITH_KEYGRIP) != GPG_ERR_NO_ERROR
        || gpgme_op_keylist_start(context.handle, nullptr, 0) != GPG_ERR_NO_ERROR)
        return std::nullopt;
    QHash<QString, QSet<QString>> out;
    for (;;) {
        gpgme_key_t key = nullptr;
        const auto error = gpgme_op_keylist_next(context.handle, &key);
        if (gpgme_err_code(error) == GPG_ERR_EOF)
            break;
        if (error != GPG_ERR_NO_ERROR || !key)
            return std::nullopt;
        const auto release = qScopeGuard([&] { gpgme_key_unref(key); });
        if (!key->subkeys || !key->subkeys->fpr)
            return std::nullopt;
        for (auto sub = key->subkeys; sub; sub = sub->next)
            if (sub->keygrip)
                out[QString::fromLatin1(sub->keygrip)].insert(QString::fromLatin1(key->subkeys->fpr));
    }
    const auto result = gpgme_op_keylist_result(context.handle);
    return result && !result->truncated ? std::optional(out) : std::nullopt;
}

// Whether `added` is still as it was imported; removes nothing.
PgpKeyRemoval removable(const ContextHandle& agent, const AddedPgpKey& added, const QString& home)
{
    if (normalizedFingerprint(added.fingerprint.toLatin1()) != added.fingerprint || added.fingerprint.isEmpty())
        return PgpKeyRemoval::Failed; // never a name or address: GnuPG would match any key with it
    ContextHandle context;
    LookedUpKey held;
    lookUp(held, context, home, added.fingerprint);
    if (!held.known || added.keygrips.isEmpty())
        return PgpKeyRemoval::Failed;
    if (held.key)
        for (const auto& grip : secretKeygrips(held.key))
            if (!added.keygrips.contains(grip))
                return PgpKeyRemoval::Kept;
    for (const auto& grip : added.keygrips) {
        const auto state = gripState(agent, grip);
        if (state == GripState::Unknown)
            return PgpKeyRemoval::Failed;
        if (state == GripState::Elsewhere)
            return PgpKeyRemoval::Kept;
    }
    return PgpKeyRemoval::Removed;
}

PgpKeyRemoval removeAddedKey(const ContextHandle& agent, const AddedPgpKey& added, const QString& home)
{
    for (const auto& grip : added.keygrips) {
        if (gripState(agent, grip) == GripState::Absent)
            continue;
        // Without --force the agent asks through pinentry.
        gpgme_error_t operation = GPG_ERR_GENERAL;
        gpgme_op_assuan_transact_ext(agent.handle, ("DELETE_KEY --force " + grip.toLatin1()).constData(), nullptr,
                                     nullptr, nullptr, nullptr, nullptr, nullptr, &operation);
        if (gripState(agent, grip) != GripState::Absent)
            return PgpKeyRemoval::Failed;
    }
    ContextHandle context;
    LookedUpKey held;
    lookUp(held, context, home, added.fingerprint);
    if (!held.known
        || (held.key && !added.keepCertificate
            && gpgme_op_delete_ext(context.handle, held.key, GPGME_DELETE_FORCE) != GPG_ERR_NO_ERROR))
        return PgpKeyRemoval::Failed;
    return PgpKeyRemoval::Removed;
}

std::optional<bool> agentAnswer; // tests only

gpgme_error_t appendData(void* opaque, const void* data, size_t length)
{
    auto& out = *static_cast<QByteArray*>(opaque);
    if (out.size() + static_cast<qsizetype>(length) > 32)
        return gpg_error(GPG_ERR_TOO_LARGE);
    out.append(static_cast<const char*>(data), static_cast<qsizetype>(length));
    return GPG_ERR_NO_ERROR;
}

} // namespace

void useAgentAnswer(std::optional<bool> answer)
{
    agentAnswer = answer;
}

bool gnupgAgentIsTheApps(const QString& homeDirectory)
{
    if (agentAnswer)
        return *agentAnswer;
    if (appKeyFolderInUse().isEmpty())
        return true;
    ensureGpgmeInitialised();
    ContextHandle agent;
    if (!runningAgent(agent, homeDirectory))
        return false;
    QByteArray pid;
    gpgme_error_t operation = GPG_ERR_GENERAL;
    if (gpgme_op_assuan_transact_ext(agent.handle, "GETINFO pid", appendData, &pid, nullptr, nullptr, nullptr,
                                     nullptr, &operation) != GPG_ERR_NO_ERROR
        || operation != GPG_ERR_NO_ERROR)
        return false;
    bool number = false;
    const qint64 process = pid.trimmed().toLongLong(&number);
    return number && process > 0 && agentIsTheApps(agentSocket(homeDirectory), process);
}

PgpKeyRemoval removeAddedKeys(const QList<AddedPgpKey>& keys, const QString& homeDirectory)
{
    if (keys.isEmpty())
        return PgpKeyRemoval::Removed;
    ensureGpgmeInitialised();
    // The computer's agent also holds the keys of the user's own keyring, which this app
    // can't see: one of them may use the same private key. So nothing leaves it.
    if (!gnupgAgentIsTheApps(homeDirectory))
        return PgpKeyRemoval::KeptInAgent;
    ContextHandle agent;
    if (!runningAgent(agent, homeDirectory))
        return PgpKeyRemoval::Failed;
    const auto users = keygripUsers(homeDirectory);
    if (!users)
        return PgpKeyRemoval::Failed;
    auto worst = PgpKeyRemoval::Removed;
    QList<AddedPgpKey> going;
    QSet<QString> goingFingerprints;
    for (const auto& key : keys) {
        const auto state = removable(agent, key, homeDirectory);
        worst = std::max(worst, state);
        if (state == PgpKeyRemoval::Removed) {
            going.append(key);
            goingFingerprints.insert(key.fingerprint);
        }
    }
    // A key that stays keeps what it shares with the others, so look again after each one.
    const auto shared = [&](const AddedPgpKey& key) {
        return std::any_of(key.keygrips.begin(), key.keygrips.end(), [&](const QString& grip) {
            // QSet::contains(const QSet&): true only when every certificate that uses grip goes too.
            return !goingFingerprints.contains(users->value(grip));
        });
    };
    for (auto it = going.begin(); it != going.end();) {
        if (!shared(*it)) {
            ++it;
            continue;
        }
        worst = std::max(worst, PgpKeyRemoval::Kept);
        goingFingerprints.remove(it->fingerprint);
        going.erase(it);
        it = going.begin();
    }
    for (const auto& key : going)
        worst = std::max(worst, removeAddedKey(agent, key, homeDirectory));
    return worst;
}

PgpImportResult importPublicKey(const QByteArray& armoredPublicKey, const QString& expectedFingerprint,
                                 const QString& homeDirectory)
{
    const auto info = goKeyInfo(armoredPublicKey);
    const bool modern = info.value(QStringLiteral("modern")).toBool();
    if (modern) {
        const auto fpr = info.value(QStringLiteral("fingerprint")).toString();
        if (info.value(QStringLiteral("private")).toBool()
            || (!expectedFingerprint.isEmpty() && fpr != normalizedFingerprint(expectedFingerprint.toLatin1())))
            return {PgpImportStatus::Rejected, {}, {}};
        if (info.value(QStringLiteral("version")).toInt() != 4)
            return {storeGoPgpKey(armoredPublicKey, fpr, homeDirectory) ? PgpImportStatus::Imported : PgpImportStatus::Rejected, fpr, {}};
        // Keep the classical recipient material usable by GnuPG too.
    }

    if (homeDirectory.isEmpty() && !gnupgMayTakeKeys())
        return {PgpImportStatus::KeyFolderOpen, {}, {}};

    PgpImportResult out;

    if (armoredPublicKey.trimmed().isEmpty()) {
        out.status = PgpImportStatus::Rejected;
        out.detail = QStringLiteral("no key bytes");
        return out;
    }

    ensureGpgmeInitialised();
    if (gpgme_err_code(gpgme_engine_check_version(GPGME_PROTOCOL_OpenPGP)) != GPG_ERR_NO_ERROR) {
        out.status = PgpImportStatus::EngineUnavailable;
        return out;
    }

    // Step one, in a keyring nobody owns: find out what this actually IS
    // before the user's own keyring is touched. A mismatch discovered after
    // importing would leave this code deleting from a keyring it did not
    // create, and an interrupted run would leave the bad key behind.
    QTemporaryDir scratch;
    if (!scratch.isValid()) {
        out.status = PgpImportStatus::Rejected;
        out.detail = QStringLiteral("could not create a scratch keyring");
        return out;
    }
    // gpg refuses a home directory others can read.
    if (!QFile::setPermissions(scratch.path(),
            QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner)) {
        out.status = PgpImportStatus::Rejected;
        out.detail = QStringLiteral("could not protect the scratch keyring");
        return out;
    }

    QString observed;
    bool changedInScratch = false;
    QString detail;
    if (!importInto(scratch.path(), armoredPublicKey, false, &observed, &changedInScratch, &detail)) {
        out.status = PgpImportStatus::Rejected;
        out.detail = detail;
        return out;
    }
    out.fingerprint = observed;

    if (!expectedFingerprint.isEmpty()
        && observed.compare(expectedFingerprint, Qt::CaseInsensitive) != 0) {
        // The relay's key and the relay's claim about that key disagree. That
        // is not a reason to pick one of them.
        out.status = PgpImportStatus::Rejected;
        out.detail = QStringLiteral("fingerprint mismatch");
        return out;
    }

    // Step two: the real keyring, only now.
    QString importedFingerprint;
    bool changed = false;
    if (!importInto(homeDirectory, armoredPublicKey, false, &importedFingerprint, &changed, &detail)) {
        out.status = PgpImportStatus::Rejected;
        out.detail = detail;
        return out;
    }

    if ((modern || goPgpHasKey(observed, homeDirectory)) && !storeGoPgpKey(armoredPublicKey, observed, homeDirectory)) {
        out.status = PgpImportStatus::Rejected;
        out.detail = QStringLiteral("could not retain the complete OpenPGP certificate");
        return out;
    }
    out.fingerprint = importedFingerprint;
    out.status = changed ? PgpImportStatus::Imported : PgpImportStatus::Unchanged;
    return out;
}

QString publicKeyFingerprint(const QByteArray& armoredPublicKey)
{
    const auto info = goKeyInfo(armoredPublicKey);
    if (info.value(QStringLiteral("modern")).toBool())
        return info.value(QStringLiteral("private")).toBool() ? QString() : info.value(QStringLiteral("fingerprint")).toString();
    QTemporaryDir home;
    if (!home.isValid())
        return {};
    const PgpImportResult result = importPublicKey(armoredPublicKey, QString(), home.path());
    return result.status == PgpImportStatus::Imported ? result.fingerprint : QString();
}

ContactKeyProblem contactKeyProblem(const QByteArray& armored, const QStringList& emails)
{
    const auto info = goKeyInfo(armored);
    if (info.value(QStringLiteral("modern")).toBool()) {
        if (info.value(QStringLiteral("private")).toBool()) return ContactKeyProblem::Private;
        if (info.value(QStringLiteral("expired")).toBool() || info.value(QStringLiteral("revoked")).toBool()) return ContactKeyProblem::RevokedOrExpired;
        if (emails.isEmpty()) return ContactKeyProblem::NoAddress;
        for (const auto& value : info.value(QStringLiteral("emails")).toArray())
            for (const auto& email : emails)
                if (!email.trimmed().isEmpty() && email.trimmed().compare(value.toString(), Qt::CaseInsensitive) == 0) return ContactKeyProblem::None;
        return ContactKeyProblem::AddressNotOnKey;
    }
    const QByteArray text = armored.trimmed();
    if (text.startsWith("-----BEGIN PGP PRIVATE KEY BLOCK-----"))
        return ContactKeyProblem::Private;
    if (!text.startsWith("-----BEGIN PGP PUBLIC KEY BLOCK-----"))
        return ContactKeyProblem::Unreadable; // the relay reads armor only

    ensureGpgmeInitialised();
    if (gpgme_err_code(gpgme_engine_check_version(GPGME_PROTOCOL_OpenPGP)) != GPG_ERR_NO_ERROR)
        return ContactKeyProblem::EngineUnavailable;
    QTemporaryDir scratch;
    if (!scratch.isValid()
        || !QFile::setPermissions(scratch.path(),
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner))
        return ContactKeyProblem::EngineUnavailable;

    QString fingerprint;
    bool changed = false;
    QString detail;
    if (!importInto(scratch.path(), text, false, &fingerprint, &changed, &detail, /*allowPinentry=*/false))
        return ContactKeyProblem::Unreadable;

    ContextHandle context;
    const QByteArray home = scratch.path().toUtf8();
    if (gpgme_err_code(gpgme_new(&context.handle)) != GPG_ERR_NO_ERROR || context.handle == nullptr
        || gpgme_err_code(gpgme_ctx_set_engine_info(context.handle, GPGME_PROTOCOL_OpenPGP, nullptr,
                                                      home.constData()))
            != GPG_ERR_NO_ERROR)
        return ContactKeyProblem::EngineUnavailable;
    const QByteArray fpr = fingerprint.toLatin1();
    gpgme_key_t key = nullptr;
    if (gpgme_err_code(gpgme_get_key(context.handle, fpr.constData(), &key, 1)) == GPG_ERR_NO_ERROR
        && key != nullptr) {
        gpgme_key_unref(key);
        return ContactKeyProblem::Private;
    }
    key = nullptr;
    if (gpgme_err_code(gpgme_get_key(context.handle, fpr.constData(), &key, 0)) != GPG_ERR_NO_ERROR
        || key == nullptr)
        return ContactKeyProblem::Unreadable;

    ContactKeyProblem problem = ContactKeyProblem::AddressNotOnKey;
    QStringList wanted;
    for (const QString& email : emails)
        if (!email.trimmed().isEmpty())
            wanted << email.trimmed().toLower();
    if (key->revoked || key->expired) {
        problem = ContactKeyProblem::RevokedOrExpired;
    } else if (wanted.isEmpty()) {
        problem = ContactKeyProblem::NoAddress;
    } else {
        for (gpgme_user_id_t uid = key->uids; uid != nullptr; uid = uid->next) {
            if (uid->email != nullptr
                && wanted.contains(QString::fromUtf8(uid->email).trimmed().toLower())) {
                problem = ContactKeyProblem::None;
                break;
            }
        }
    }
    gpgme_key_unref(key);
    return problem;
}

PgpImportResult importPrivateKey(const SecureBytes& armoredPrivateKey, const QString& expectedFingerprint,
                                  const QString& homeDirectory, QList<AddedPgpKey>* added)
{
    const auto info = goKeyInfo(armoredPrivateKey.bytes());
    const bool modern = info.value(QStringLiteral("modern")).toBool();
    if (modern) {
        const auto fpr = info.value(QStringLiteral("fingerprint")).toString();
        const bool valid = info.value(QStringLiteral("private")).toBool() && info.value(QStringLiteral("unlocked")).toBool()
            && fpr == normalizedFingerprint(expectedFingerprint.toLatin1());
        if (!valid)
            return {PgpImportStatus::Rejected, fpr, {}};
        if (info.value(QStringLiteral("version")).toInt() != 4)
            return {storeGoPgpKey(armoredPrivateKey.bytes(), fpr, homeDirectory) ? PgpImportStatus::Imported : PgpImportStatus::Rejected, fpr, {}};
        // GnuPG can retain the classical signing material of a mixed v4 key.
    }

    if (homeDirectory.isEmpty() && !gnupgMayTakeKeys())
        return {PgpImportStatus::KeyFolderOpen, {}, {}};

    PgpImportResult out;
    if (armoredPrivateKey.isEmpty()) {
        out.status = PgpImportStatus::Rejected;
        out.detail = QStringLiteral("no key bytes");
        return out;
    }
    ensureGpgmeInitialised();
    if (gpgme_err_code(gpgme_engine_check_version(GPGME_PROTOCOL_OpenPGP)) != GPG_ERR_NO_ERROR) {
        out.status = PgpImportStatus::EngineUnavailable;
        return out;
    }
    QTemporaryDir scratch;
    if (!scratch.isValid()) {
        out.status = PgpImportStatus::Rejected;
        out.detail = QStringLiteral("could not create a scratch keyring");
        return out;
    }
    if (!QFile::setPermissions(scratch.path(),
            QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner)) {
        out.status = PgpImportStatus::Rejected;
        out.detail = QStringLiteral("could not protect the scratch keyring");
        return out;
    }
    QString observed;
    bool scratchChanged = false;
    QString detail;
    if (!importInto(scratch.path(), armoredPrivateKey.bytes(), true, &observed, &scratchChanged, &detail)) {
        out.status = PgpImportStatus::Rejected;
        out.detail = detail;
        return out;
    }
    out.fingerprint = observed;
    if (expectedFingerprint.isEmpty()
        || observed.compare(expectedFingerprint, Qt::CaseInsensitive) != 0) {
        out.status = PgpImportStatus::Rejected;
        out.detail = QStringLiteral("fingerprint mismatch");
        return out;
    }
    const auto addition = added ? newTo(homeDirectory, scratch.path(), observed) : NewKey{};
    if (addition.unsure) {
        out.status = PgpImportStatus::Rejected;
        out.detail = QStringLiteral("GnuPG could not tell which keys it already holds");
        return out;
    }
    if (addition.key) // before GnuPG is written: the import can write and still fail
        added->append(*addition.key);
    QString imported;
    bool changed = false;
    if (!importInto(homeDirectory, armoredPrivateKey.bytes(), true, &imported, &changed, &detail)) {
        forgetIfNothingWritten(added, addition, homeDirectory, scratch.path());
        out.status = PgpImportStatus::Rejected;
        out.detail = detail;
        return out;
    }
    if ((modern || goPgpHasKey(observed, homeDirectory)) && !storeGoPgpKey(armoredPrivateKey.bytes(), observed, homeDirectory)) {
        out.status = PgpImportStatus::Rejected;
        out.detail = QStringLiteral("could not retain the complete OpenPGP certificate");
        return out;
    }
    out.fingerprint = imported;
    out.status = changed ? PgpImportStatus::Imported : PgpImportStatus::Unchanged;
    return out;
}

PgpKeyringImportStatus importPrivateKeyring(const SecureBytes& keyringJson,
    const PgpKeyringSnapshot& expected, const QString& homeDirectory,
    const std::function<bool()>& stillCurrent, QList<AddedPgpKey>* added)
{
    if (homeDirectory.isEmpty() && !gnupgMayTakeKeys())
        return PgpKeyringImportStatus::KeyFolderOpen;
    RingPayload ring;
    if (!RingReader(keyringJson.bytes()).read(ring))
        return PgpKeyringImportStatus::Rejected;
    if (ring.hasCertificate)
        return PgpKeyringImportStatus::UnsupportedRevocationCertificate;
    if (expected.keyFingerprints.size() > 256)
        return PgpKeyringImportStatus::Rejected;
    QSet<QString> expectedInventory;
    for (const auto& fpr : expected.keyFingerprints) {
        const auto normalized = normalizedFingerprint(fpr.toLatin1());
        if (normalized.isEmpty() || expectedInventory.contains(normalized))
            return PgpKeyringImportStatus::Rejected;
        expectedInventory.insert(normalized);
    }
    const QSet<QString> claimed(ring.snapshot.keyFingerprints.begin(), ring.snapshot.keyFingerprints.end());
    if (normalizedFingerprint(expected.activeFingerprint.toLatin1()).isEmpty()
        || (ring.snapshot.activeFingerprint != normalizedFingerprint(expected.activeFingerprint.toLatin1())
         && ring.snapshot.activeV4 != normalizedFingerprint(expected.activeFingerprint.toLatin1()))
        || (!expected.activeV4.isEmpty() && ring.snapshot.activeV4 != expected.activeV4)
        || (!expected.activeV6.isEmpty() && ring.snapshot.activeV6 != expected.activeV6)
        || ring.snapshot.materialGeneration != expected.materialGeneration || claimed != expectedInventory)
        return PgpKeyringImportStatus::Rejected;
    bool modern = ring.version == 2;
    for (const auto& member : ring.members)
        modern |= goKeyInfo(member.privateKey.bytes()).value(QStringLiteral("modern")).toBool();
    if (modern) {
        QSet<QString> goInventory;
        for (const auto& member : ring.members) {
            const auto info = goKeyInfo(member.privateKey.bytes());
            if (info.value(QStringLiteral("fingerprint")).toString() != member.fingerprint
                || !info.value(QStringLiteral("private")).toBool() || !info.value(QStringLiteral("unlocked")).toBool()) return PgpKeyringImportStatus::Rejected;
            for (const auto& fpr : info.value(QStringLiteral("fingerprints")).toArray()) {
                if (goInventory.contains(fpr.toString())) return PgpKeyringImportStatus::Rejected;
                goInventory.insert(fpr.toString());
            }
        }
        if (goInventory != claimed) return PgpKeyringImportStatus::Rejected;
        for (const auto& member : ring.members) {
            if (stillCurrent && !stillCurrent()) return PgpKeyringImportStatus::Cancelled;
            if (!storeGoPgpKey(member.privateKey.bytes(), member.fingerprint, homeDirectory)) return PgpKeyringImportStatus::ImportFailed;
            // Preserve classical v4 sending through the existing agent.
            if (goKeyInfo(member.privateKey.bytes()).value(QStringLiteral("version")).toInt() == 4) {
                const auto legacy = importPrivateKey(member.privateKey, member.fingerprint, homeDirectory, added).status;
                if (legacy != PgpImportStatus::Imported && legacy != PgpImportStatus::Unchanged) return PgpKeyringImportStatus::ImportFailed;
            }
        }
        return stillCurrent && !stillCurrent() ? PgpKeyringImportStatus::Cancelled : PgpKeyringImportStatus::Imported;
    }
    ensureGpgmeInitialised();
    if (gpgme_engine_check_version(GPGME_PROTOCOL_OpenPGP) != GPG_ERR_NO_ERROR)
        return PgpKeyringImportStatus::EngineUnavailable;
    ScratchKeyring scratch;
    if (!scratch.directory.isValid() || !QFile::setPermissions(scratch.directory.path(),
            QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner))
        return PgpKeyringImportStatus::Rejected;
    QSet<QString> actual;
    for (const auto& member : ring.members) {
        if (stillCurrent && !stillCurrent())
            return PgpKeyringImportStatus::Cancelled;
        QString observed, detail;
        bool changed = false;
        if (!boundedKeyPackets(member.privateKey)
            || !importInto(scratch.directory.path(), member.privateKey.bytes(), true, &observed, &changed, &detail, false)
            || observed != member.fingerprint
            || !secretInventory(scratch.directory.path(), member.fingerprint, true, actual))
            return PgpKeyringImportStatus::Rejected;
    }
    if (actual != claimed)
        return PgpKeyringImportStatus::Rejected;
    bool anyChanged = false;
    for (const auto& member : ring.members) {
        if (stillCurrent && !stillCurrent())
            return PgpKeyringImportStatus::Cancelled;
        const auto addition = added ? newTo(homeDirectory, scratch.directory.path(), member.fingerprint) : NewKey{};
        if (addition.unsure)
            return PgpKeyringImportStatus::ImportFailed;
        if (addition.key) // before GnuPG is written: the import can write and still fail
            added->append(*addition.key);
        QString observed, detail;
        bool changed = false;
        if (!importInto(homeDirectory, member.privateKey.bytes(), true, &observed, &changed, &detail)
            || observed != member.fingerprint) {
            forgetIfNothingWritten(added, addition, homeDirectory, scratch.directory.path());
            return PgpKeyringImportStatus::ImportFailed;
        }
        QSet<QString> persisted;
        if (!secretInventory(homeDirectory, member.fingerprint, false, persisted))
            return PgpKeyringImportStatus::ImportFailed;
        // Existing keys may have additional subkeys; merging must not remove them.
        // All incoming subkeys for this member must still be durably available.
        QSet<QString> incoming;
        if (!secretInventory(scratch.directory.path(), member.fingerprint, false, incoming)
            || !persisted.contains(incoming))
            return PgpKeyringImportStatus::ImportFailed;
        anyChanged |= changed;
    }
    if (stillCurrent && !stillCurrent())
        return PgpKeyringImportStatus::Cancelled;
    return anyChanged ? PgpKeyringImportStatus::Imported : PgpKeyringImportStatus::Unchanged;
}

PgpKeyringImportStatus importDeviceDelivery(int version, const SecureBytes& plaintext,
    const PgpKeyringSnapshot& expected, const QString& homeDirectory, const std::function<bool()>& stillCurrent,
    QList<AddedPgpKey>* added)
{
    // The authenticated generation selects complete-ring import, never the
    // plaintext's apparent shape. Converted accounts cannot acknowledge one key.
    if (version == 5 || (version == 6 && expected.materialGeneration > 0))
        return importPrivateKeyring(plaintext, expected, homeDirectory, stillCurrent, added);
    if (version == 6 && (expected.materialGeneration != 0 || !expected.keyFingerprints.isEmpty()
        || !expected.activeV4.isEmpty() || !expected.activeV6.isEmpty()))
        return PgpKeyringImportStatus::Rejected;
    if (version != 4 && version != 6)
        return PgpKeyringImportStatus::Rejected;
    switch (importPrivateKey(plaintext, expected.activeFingerprint, homeDirectory, added).status) {
    case PgpImportStatus::Imported: return PgpKeyringImportStatus::Imported;
    case PgpImportStatus::Unchanged: return PgpKeyringImportStatus::Unchanged;
    case PgpImportStatus::EngineUnavailable: return PgpKeyringImportStatus::EngineUnavailable;
    case PgpImportStatus::KeyFolderOpen: return PgpKeyringImportStatus::KeyFolderOpen;
    case PgpImportStatus::Rejected: break;
    }
    return PgpKeyringImportStatus::Rejected;
}
