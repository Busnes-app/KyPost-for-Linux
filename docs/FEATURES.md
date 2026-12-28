# KyPost features

[Product overview](../README.md)

Commands and unlinked file paths below are relative to the repository root.

## Features

- **Inbox, message detail, and an HTML composer** — reply, reply-all, forward, and send, with
  attachments and drafts. A sandboxed `WebEngineView` renders each email body with JavaScript
  and remote images disabled.
- **Server-side folders** — the standard mailboxes and any subfolder. The client can create,
  rename, and delete these folders.
- **Contacts** — synced list and detail views. The client creates and edits contacts offline
  and queues the changes. It also handles group membership and duplicate entries.
- **PGP support** — the client exchanges public keys through QR codes. Scan or show a key with
  the camera. The code carries the fingerprint of the key this device holds, and a scan saves a
  key as verified only if it matches; a device holding no private key shows a code that cannot be
  verified in person. Webmail can seal the account key to a
  temporary X-Wing device key as a v6 HPKE envelope (ML-KEM-768 + X25519); KyPost refuses the
  retired v2/v3 formats, and retains explicit P-256 v4/v5 compatibility. KyPost
  validates the complete v1/v2 ring, saves modern keys as binary OS Secret Service entries (classical keys retain GnuPG), and clears the
  transient key bytes. Classical v4 mail is decrypted and signed through the user's
  `gpg-agent` (GPGME), retaining pinentry and hardware-token behavior. Modern mail
  is decrypted and verified through gopenpgp; v6 sending is not enabled by this change. Sending signs and
  encrypts locally, gives each blind recipient their own ciphertext, keeps the real subject
  inside the ciphertext, and refuses to send at all if any recipient has no usable key — there
  is no silent downgrade to plaintext. Mail this device holds no key for is still explained and
  routed to webmail. Older/search-only mail is checked on open through the
  existing relay payload endpoint, without invoking GnuPG or importing keys;
  Decrypt/Verify remains an explicit action. This downloads the bounded payload
  once to classify and again for the requested read; only its status is retained.
  An unavailable endpoint keeps readable fallback text and webmail available.
  New signing/encryption requires RSA primary keys and usable RSA subkeys for
  that operation to contain at least 2048 bits. If an older key blocks a new
  message or encrypted draft, arrange a replacement key through your existing
  account/key-management process and verify its fingerprint with the other
  party. Keep the old GnuPG keys: historical mail remains decryptable. Do not
  delete your keyring, reset the profile or send the protected content in
  plaintext to work around the refusal. Incoming signature verification and
  TLS have separate policies; this RSA guard makes no project-wide claim about them.
- **Compose autocomplete** — type a name or an address in Compose, then select a synced
  contact. A complete address is added as typed.
- **Push notifications over [UnifiedPush](https://unifiedpush.org/)** — two tiers with
  fallback: the system distributor, then 90-second polling. Mail still arrives when no
  UnifiedPush distributor is installed. Only the push server of your own distributor sees a
  notification.
- **Security** — an optional PIN lock with a lockout, a configurable background-lock grace
  period, and a configurable erase-after-N-failures threshold (including "never", which
  declines only the erase — the rate limit always stays). You can encrypt the pairing
  credential behind that PIN. The local database is **encrypted at rest** with SQLCipher; an
  existing plaintext profile is converted on the next launch. The client pins the relay's TLS
  chain on first use, anchored to the issuer rather than the leaf so a routine certificate
  renewal is not reported as an impersonation. Hostile Location Protection writes nothing to
  disk, and refuses to turn on at all if it cannot first erase what is already there.
- **Six light/dark theme pairs** — Heather (Krotri build) or Busnes (Ky build), and Matter,
  Keystone, Forest, Damson and Nord, from the suite's shared ky-ui palettes. Mode follows your
  desktop (System, the default) or stays Light or Dark; Heather or Busnes is the default pair.
  Danger, warning and success have their own colours in every theme; text follows your system
  font size.
- **Device pairing** — paste a link, or use a `kypost://` deep link. The Krotri build opens
  Krotri Mail in your browser to make the link, or your own server's page if you choose "Use a
  self-hosted server" and enter its https address. Settings and the folder drawer show which
  server you are on.
- **Desktop and phone in one package** — Plasma and GNOME on Wayland and X11, Plasma Mobile and
  Phosh, from 360 pixels wide.
- **Localized** — the code wraps every user-facing string for translation (`po/`).

OpenPGP v6/RFC 9980 reading uses the source-built gopenpgp backend. The shared
fixtures cover v6 PKESK/SEIPDv2, v4 ID 35 encryption and ML-DSA-65+Ed25519
verification. New v6 generation and sending remain a later phase. QR checks
carry all 40 or 64 fingerprint digits, and SAS v2 covers all 1216 X-Wing key bytes.
