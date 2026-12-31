#pragma once

#include <optional>

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>
#include <functional>

#include "pgp/AddedPgpKey.h"
#include "security/SecureBytes.h"

// Puts a recipient's public key where gpg can encrypt to it: the user's own
// GnuPG keyring.
//
// CUSTODY DECISION, 2026-08-23. Encrypting to a key requires gpg to hold it,
// and the three ways to arrange that are not equivalent:
//
//   * an ephemeral keyring per send -- contained, but gpg then has no record
//     across sends, so a recipient's key changing under them is invisible;
//   * a pinning store of our own -- detects that, but is a second and weaker
//     copy of key-change rules gpg already models;
//   * the user's own keyring -- what every other mail client does. gpg owns
//     the record, key changes surface in the user's own tooling rather than
//     only inside this app, and nothing here has to reimplement trust.
//
// The third was chosen. The cost is that sending mail modifies the user's
// GnuPG keyring, which is why the rules below are what they are.
//
// NON-DESTRUCTIVE, and verified rather than asserted: gpg MERGES an imported
// key into whatever it already holds -- it never replaces or deletes. A newer
// copy of a key the user already has gains its new user IDs and signatures and
// keeps the old ones. OpenPgpKeyImporterTest proves both by importing a
// second key and a merged copy and re-reading the keyring afterwards.
//
// ONE KEY, ALWAYS. An armored blob can carry any number of keys and
// gpgme_op_import() imports every one of them, so anything carrying more
// than a single primary key is refused before the user's keyring is touched.
// Checking only the first entry of gpgme's import result -- which this code
// did until 2026-08-24 -- let a relay return the expected key followed by
// keys of its own choosing and put the lot in the user's keyring, under a
// comment claiming that was exactly what it prevented.
//
// WHAT THIS DOES NOT DO. It cannot tell you the relay handed you the right
// person's key. The fingerprint check below catches a relay whose key and
// whose claim about that key disagree; it cannot catch one that lies
// consistently. Persisting into the keyring is what gives the user a chance to
// notice, and it is a chance, not a guarantee.
enum class PgpImportStatus
{
    // The keyring gained something: a new key, or new material on one it had.
    Imported,

    // gpg already had exactly this. Importing is idempotent, so a resend does
    // not churn the keyring, and this is a success.
    Unchanged,

    // Not imported, and the user's keyring was NOT touched. The bytes are
    // not a usable public key, or they carry more than one key, or the
    // fingerprint gpg computed is not the one the relay claimed.
    Rejected,

    EngineUnavailable,

    // Not imported: other users could read the app's key folder
    // (gnupgMayTakeKeys()).
    KeyFolderOpen,
};

struct PgpImportResult
{
    PgpImportStatus status = PgpImportStatus::EngineUnavailable;
    // The fingerprint gpg itself computed, never the one that was claimed.
    QString fingerprint;
    // Why it was rejected, for a log line. Never user-facing wording: core/
    // owns error values, not prose (AGENTS.md section 6c).
    QString detail;
};

// Imports one ASCII-armored public key. More than one in the same blob is
// rejected outright -- see ONE KEY, ALWAYS above.
//
// expectedFingerprint is checked BEFORE the user's keyring is touched at all.
// The check happens in a throwaway GnuPG home, so a key whose fingerprint does
// not match what the relay claimed never enters the real keyring even
// momentarily -- the alternative, importing and then deleting, would mean
// this code deletes from a keyring it does not own, and a half-finished run
// would leave the bad key behind. Passing an empty expectedFingerprint skips
// the comparison but still reports what gpg computed.
//
// homeDirectory is for tests, as everywhere else in core/pgp; production
// passes nothing and gets the user's own keyring.
PgpImportResult importPublicKey(const QByteArray& armoredPublicKey, const QString& expectedFingerprint,
                                 const QString& homeDirectory = QString());

// The primary fingerprint gpg computes for one armored public key, in a
// throwaway keyring. Empty unless it is exactly one key gpg can read.
QString publicKeyFingerprint(const QByteArray& armoredPublicKey);

// Why KyPost-Server would refuse `armored` as the PGP key of a contact with
// `emails` (its validateContactKey), checked in a throwaway keyring: one
// armored public key, neither revoked nor expired, carrying one of the
// addresses as a user ID. The relay refuses a whole sync batch over one such
// key, so this runs before the change is queued (owner decision Q2).
enum class ContactKeyProblem
{
    None,
    Unreadable,        // not exactly one armored OpenPGP public key
    Private,           // a private key
    RevokedOrExpired,
    NoAddress,         // the contact has no address to bind the key to
    AddressNotOnKey,   // no user ID carries one of the contact's addresses
    EngineUnavailable, // no gpg to ask; the relay still checks
};
ContactKeyProblem contactKeyProblem(const QByteArray& armored, const QStringList& emails);

// `added`, if supplied, gains the key only when GnuPG provably had neither its
// public key nor any of its secret keys before. The agent is asked as well as
// the keyring: a Flatpak's keyring starts empty while the host's agent does not.
PgpImportResult importPrivateKey(const SecureBytes& armoredPrivateKey, const QString& expectedFingerprint,
                                  const QString& homeDirectory = QString(), QList<AddedPgpKey>* added = nullptr);

enum class PgpKeyRemoval
{
    Removed, // Also when a key was already gone.
    Kept,    // The user's own now: changed since the import (another secret subkey, or moved to
             // a card), or another certificate uses one of its private keys.
    KeptInAgent, // Nothing removed: GnuPG's agent is not the app's own (gnupgAgentIsTheApps()).
    Failed,  // Something is still there; the same call can be repeated.
};

// Deletes exactly these keys from GnuPG, secret keys first. A certificate that isn't
// on the list keeps every private key it uses. Never prompts:
// gpg-agent would otherwise ask through pinentry and block the worker.
PgpKeyRemoval removeAddedKeys(const QList<AddedPgpKey>& keys, const QString& homeDirectory = {});

// Whether removeAddedKeys() may delete from GnuPG's agent. Outside a Flatpak always. In one
// only when the agent is the one gpg started in this sandbox for the app's folder: with
// --socket=gpg-agent it is the computer's, which also holds the keys of the user's own
// keyring, and this app can't see which of those use the same private key. Unsure: false.
// Runs gpgconf, so not on the GUI thread for long: up to a few seconds when the agent hangs.
[[nodiscard]] bool gnupgAgentIsTheApps(const QString& homeDirectory = {});
// Tests only: what gnupgAgentIsTheApps() answers; nullopt asks GnuPG again.
void useAgentAnswer(std::optional<bool> answer);

struct PgpKeyringSnapshot
{
    QString activeFingerprint;
    qint64 materialGeneration = 0;
    QStringList keyFingerprints;
    QString activeV4{};
    QString activeV6{};
};

enum class PgpKeyringImportStatus
{
    Imported,
    Unchanged,
    Rejected, // Validation failed before touching the destination.
    UnsupportedRevocationCertificate, // Never discard or apply an unpublished certificate.
    ImportFailed, // Destination may contain a subset; retain it and retry, never delete.
    Cancelled, // May also follow partial import; cannot acknowledge enrollment.
    EngineUnavailable,
    KeyFolderOpen, // Nothing imported; see PgpImportStatus.
};

// Never acknowledge a ring with the legacy boolean. expected comes from the
// authenticated current server snapshot, not from parsing this payload. No archive is written.
// All members are validated in isolation before the first destination import.
// Only Imported/Unchanged permit the caller to advance active selection/ack.
// Run on a worker. stillCurrent, if supplied, must be thread-safe; it is checked
// between imports and after the last one. GnuPG imports cannot be rolled back.
PgpKeyringImportStatus importPrivateKeyring(
    const SecureBytes& keyringJson, const PgpKeyringSnapshot& expected,
    const QString& homeDirectory = {}, const std::function<bool()>& stillCurrent = {},
    QList<AddedPgpKey>* added = nullptr);

// Imports what DeviceEnrollmentCrypto::openDelivery returned for `version`:
// one armored key bound to expected.activeFingerprint (4), or the complete
// ring bound to all of expected (5); v6 carries either, using the same checks.
// Anything else, including retired 2/3, is Rejected.
PgpKeyringImportStatus importDeviceDelivery(int version, const SecureBytes& plaintext,
    const PgpKeyringSnapshot& expected, const QString& homeDirectory = {},
    const std::function<bool()>& stillCurrent = {}, QList<AddedPgpKey>* added = nullptr);
