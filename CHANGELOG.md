# Release notes

[Overview](README.md) · [Distribution and verification](docs/DISTRIBUTION.md)

## Reading these notes

Tagged Flatpak downloads and the rolling signed update channel are separate
publication paths. Current GitHub Releases are v0.4.2 and v0.4.3, both with
x86_64/aarch64 assets. Older repository tags and the 0.4.0 AppStream milestone
are described below without inventing missing GitHub assets.

The channel also published builds between those versions. The source-build
archive records all **51 distinct source revisions** for which public Flatpak
workflow steps showed a successful channel push or release attachment in the
377 runs inspected on 2026-10-26. Repeated builds of the same source are grouped;
each archive entry links one checked successful run. Dates there are that run's
UTC date, possibly a later rebuild, not necessarily first publication or the
tag's date. Summaries compare successive published source revisions; the initial
one includes preceding source-only development. No old asset/signature
availability or fresh installation result is inferred from a past successful job.

Historical summaries were reconstructed from pinned source intervals. For an
upgrade, read the named-version summaries and any intervening source builds.
Keep the profile, OS secret store and GnuPG keyring. [Distribution guidance](docs/DISTRIBUTION.md)
explains the signed remote and the standalone-bundle update-origin limitation.

## Current source

### Changes
- **Remove pairing** can now also remove the account's mail key from this computer: tick **Also remove this account's mail key from this computer**. It is off by default. A key in GnuPG is offered only when enrolling this device added it; one that was there before, or that the app can't tell it added, stays. A key in GnuPG also stays when you changed it or another key there uses the same private key. In the Flatpak with the computer's GnuPG agent, a key in GnuPG always stays, because the app can't see your own keyring and so can't tell whether you need the same private key: the box isn't offered for it, and the app says how to delete it with GnuPG, for example in Kleopatra. If the removal fails, the unpairing still completes and Settings offers **Try again**, also after a restart and while another account is paired. Pairing this device with another account asks the same question.
- OpenPGP v6 and post-quantum keys in the system's secret store now belong to the account they were enrolled for. A key that stays after unpairing isn't used for another account and works again when the same account is paired.
- Erasing this device after too many wrong PINs now also deletes the mail keys the app keeps itself: OpenPGP v6 and post-quantum keys in the system's secret store and, in the Flatpak, every key in the app's own GnuPG folder. A key that could not be deleted is deleted at the next start, also when the disk was full. Until an erase is complete, no account can be paired; the app says why and what is left. The app lock is removed last, so an erase that was cut short leaves the PIN in place. While the app erases, and until it has started again, it saves nothing new: an answer from the server that arrives meanwhile, for example to a pairing, is dropped. The settings keep only how the app looks and behaves, not the old server, account or keywords. Keys in your GnuPG keyring stay. The unlock screen warns with the number of attempts you chose, and the pairing page says after an erase what is gone.
- **Flatpak:** an enrolled GnuPG key stays after the app is closed. The Flatpak kept GnuPG's list of keys in memory only, so encrypted mail could not be read or signed after a restart. The list is now kept in `~/.var/app/com.kysecurity.mail/.gnupg`. The app closes this folder to other users of the computer, and adds no key and says why if it can't, or if the folder is reached through a link or a mount, another folder is mounted in it, or GnuPG uses another one. That is so if you gave the app access to your whole home folder (`--filesystem=home`): it then adds no keys to your own keyring, and with a keyring there, erasing the device can't be completed until you take that access back. On a computer without a running GnuPG agent the key itself is stored there too, with the same protection as in `~/.gnupg` with the other packages: a key without a passphrase is not encrypted.
- **Flatpak:** people who have `GNUPGHOME` set on the computer could not enroll a GnuPG key at all. Now they can. The app doesn't use the folder it names, and that folder stays as it is.
- **Flatpak:** **Keep nothing on this device** also erases the keys in the app's own GnuPG folder, when you turn it on and each time the app starts or closes in this mode. Unpairing keeps mail keys unless you tick the box named above.

### Upgrade impact
- Keys that an earlier version added to GnuPG were not recorded, so they count as your own and are not offered for removal. Nothing is removed unless you tick the box.
- Keys already in the secret store go to the account paired when this version first starts. If no account is paired then, they stay unused; enroll the device again after pairing.
- Erase after wrong PINs: nothing to do until one happens. After one, pair and enroll the device again to read encrypted mail.
- Flatpak: if a GnuPG key was enrolled before, enroll this device once more from webmail. Other packages: nothing to do. No data, account or configuration migration is required.

## Source notes at 4cc08d6851da637c5761bfed0fc9db0d406c9f2b

### Changes
- In **To**, **Cc** and **Bcc**, Tab, Enter and comma add the address that was typed, and so does leaving the field. For a complete address, longer addresses that contain it are still suggested; an arrow key or a click takes one. The suggestion list closes when you leave its field, and a clicked suggestion replaces the typed text.
- **Send** names an entry that isn't an email address and waits until you complete or remove it.

### Upgrade impact
- No data, account, key or configuration migration is required.

## Source notes at d1c04763a57816df2e915e9be942237058501b6a

### Changes
- When GnuPG on this computer refuses to use your key ("Bad secret key"), the app now says so. Opening a message no longer calls it unreadable, and sending or saving an encrypted draft names the cause. libgcrypt 1.12.0, which Ubuntu 26.04 ships, does this to good keys now and then; installing system updates fixes it once your distribution ships 1.12.1 or a patched version. As before, nothing is sent or saved unencrypted when this happens. The manual's troubleshooting page explains it, including the case of a key with a passphrase, which looks like a wrong passphrase.

### Upgrade impact
- No data, account, key or configuration migration is required.

## Source notes at c323f7b1b647a55753d6f97b5e43236946f9045d

### Changes
- **Save draft** with **Encrypt** on no longer stores a readable draft when the account has no OpenPGP key of its own to encrypt it to. Nothing is uploaded, the message stays in the composer, and Compose says why and offers **Set up a key** (opens webmail) and **Turn off Encrypt**. **Encrypt** also stays as it is while a save or send is running, so a draft can't be stored readable while the box shows it on.

### Upgrade impact
- To save such a draft, set up a key in webmail or turn off **Encrypt**. Accounts with a key of their own, and drafts without **Encrypt**, save as before. No data, account, key or configuration migration is required.

## Source notes at 3628f7b451057dba95e708ffc64578171a0c32b1

### Changes
- Documentation only: split the detailed agent guidance into indexed `docs/agents/` topics and add a root `CLAUDE.md` import.

- The Krotri brand data now carries the operator line "Krotri, built on Ky Technologies." (ky-ui 0.19.1; Krotri is a registered d/b/a). The app does not display this line, so nothing on screen changes.
- The app is now called **Krotri Mail**: window title, header, startup window, tray, desktop entry, AppStream listing (developer: busnes.app LLC), notification titles and settings, the UnifiedPush name, the Flatpak channel page and every message that named the app. Invitation answers name Krotri Calendar. Names come from the ky-ui brand config vendored in `packaging/brand/`. New encrypted mail carries the outer subject "[Encrypted] Email sent by Krotri Mail"; the old "[Encrypted] Email Sent by KyPost" is still recognised.
- Wait for both Flatpak builds and every native test suite before a pull request can merge.
- Contributing policy: a security-sensitive *Generated* or *Agentic* change may now also be accepted under the owner-delegated merge policy, when required CI and the merge-queue run pass, the security review is cleared, the Reviewer Guide reports no major issues, and the PR states its trust boundary (`CONTRIBUTING.md`). No code or behaviour change.
- Flatpak release signing keys now default to a bounded 2-year expiry (`KEY_EXPIRE=2y` in `packaging/flatpak/gen-signing-key.sh`), the publish workflow checks signing-key expiration and supports zero-downtime OSTree dual-key rollover (`FLATPAK_GPG_*_NEXT` + `--gpg-import`), and `docs/DISTRIBUTION.md` documents the rollover runbook.
- Read OpenPGP v6 and RFC 9980 post-quantum mail and composite signatures through a source-built gopenpgp bridge. Enrollment uses X-Wing HPKE and SAS v2, reads v1/v2 rings, and stores modern keys in the OS Secret Service. QR checks accept complete v4 and v6 fingerprints.
- Keep classical v4 signing and recipient encryption available after enrolling a certificate with PQC subkeys; retain the full certificate for PQC reads. Converted enrollment requires the complete authenticated ring before acknowledgement. Flatpak builds keep the Go module cache writable for cleanup.
- Enrollment state reports now repeat the device's OpenPGP read capabilities, so acknowledging a delivery no longer resets the device to v4-only on the server. ML-DSA-87+Ed448 signatures no longer count as strong, matching Spec A's category-3 allowlist.
- Documentation cleanup: added top-level heading and refreshed links in `README.md`, updated the manual and architecture guides, and removed stale internal planning and rename notes.
- When the KyPost server holds an account's mail until email encryption setup is finished on the web (KyPost-Server #666), the mail section shows "Finish encryption setup" with "Open KyPost on the web" and "Check again" instead of a refresh error. Mail sync pauses rather than retrying, and resumes after a successful check or when the app returns to the foreground. The pairing, keys, cached mail and drafts are kept.

### Upgrade impact
- None. This changes agent documentation only; product behavior is unchanged.

- Only names changed. The app ID `com.kysecurity.mail`, the `kypost` command, D-Bus name, `kypost://` links, Flatpak remote, notification settings file, data and settings paths and keyring entries are unchanged, so settings, pairing and stored mail carry over. Window titles of pop-out windows now end in the app name.
- A device enrolled with the previous build is recorded as v4-only on the server until it enrolls again; the server keeps a user on v4 while any device is v4-only.
- Source builds now require Go 1.27+ and CGO. Preserve both the GnuPG keyring and the OS Secret Service entries; modern keys are not stored in the mail database. No account keys are converted automatically. V6 generation/sending remains a later phase.
- Rebuild or install the updated Flatpak. No data, account, key or configuration migration is required. Older servers never send this answer, so nothing changes against them.

## Source notes at 9f7e439a31c074a188098bc73644892808f6b117

### Changes

- Prepare application version `0.6.1` (from `0.6.0`) for the compatible dependency refresh. Rebuild or install the updated application; this version bump requires no additional data, account, key or configuration migration.

- Update bundled SQLCipher 4.14.0 to 4.20.0, QtKeychain 0.17.0 to 0.18.0 ZXing-C++ 3.1.0 to 3.1.1 and KUnifiedPush 26.04.3 to 26.08.3. Both SQLCipher build paths retain matching flags and verified archive hashes; ZXing retains its immutable source commit.

### Upgrade impact

- Rebuild or install the updated Flatpak. Existing SQLCipher 4 databases, account profiles and OS-keyring credentials remain compatible; no data or configuration migration is required.

## Source 9ef145e9227dd2885181d81b719c41c6559b3e9c

### Changes

- Update bundled SQLCipher 4.14.0 to 4.20.0, QtKeychain 0.17.0 to 0.18.0 ZXing-C++ 3.1.0 to 3.1.1 and KUnifiedPush 26.04.3 to 26.08.3. Both SQLCipher build paths retain matching flags and verified archive hashes; ZXing retains its immutable source commit.

### Upgrade impact

- Rebuild or install the updated Flatpak. Existing SQLCipher 4 databases, account profiles and OS-keyring credentials remain compatible; no data or configuration migration is required.

## Source notes at 31569bf7051b188ac22e2865e33f1b8dd202ffe9

### Changes

- Add the mdBook manual for installation, everyday mail/contact tasks, troubleshooting, security references and contribution guidance.
- Link the online manual from the README and build/check the book in the documentation workflow.

### Upgrade impact

- No application, database, keyring or configuration migration. Read the manual online or build it locally with `mdbook build docs`.

## Source notes at 79428046

### Changes

- CI skips draft pull requests until they are marked ready for review, and every
  job has a time limit.

- Reply, Reply all and Forward are refused on an encrypted message, as on
  Android, so its decrypted subject can no longer end up in a "Re:" or
  "Fwd:" that may be sent unencrypted. A notice under the buttons says why
  and points to webmail. The buttons stay focusable, look faded, and their
  tooltip names the action. A message that hasn't loaded yet is refused
  with its own explanation. Replies and forwards of other mail always take
  the subject as stored, never a decrypted one.
- CI fails when a compiled executable or package is tracked in the repository
  (`scripts/check-no-binaries.sh`), and the OSTree export folders a local
  Flatpak build leaves behind are ignored by git. No binary was found.

### Upgrade impact

- No application upgrade or data migration is needed for these CI workflow changes.

- No database, keyring or configuration migration.

## Source notes at e20bf378

### Changes

- Accept, Maybe and Decline on a calendar invite now answer through
  KyCalendar first, when your server has it on: your own calendar copy is
  updated and no email is sent. When KyCalendar is not in use, or has no
  event for that invite, the app says so and, after you confirm, emails the
  answer to the organizer as before. Any other refusal is shown and nothing
  is emailed.
- The invite card shows "Cancelled" for a cancellation, says what changed
  when an invite you already answered is updated and asks again, and offers
  "Join meeting" for an `https:` meeting link, naming its host and opening it
  in your browser. Before/after screenshots are in `docs/screenshots/`
  (`kypost-linux-131-*`).

### Upgrade impact

- No database, keyring or configuration migration. Answers given are
  remembered only while the app runs, so an update arriving after a restart
  shows the plain "This invite was updated" notice.

## Source notes at d7885a44

### Changes

- Test-only: the sanitizer build's shell tests allow 1600 MB of resident
  memory instead of 800 MB. AddressSanitizer's own overhead put the same
  suite at 785-860 MB, so the check failed at random. Normal builds keep the
  800 MB limit; the app is unchanged.

### Upgrade impact

- No database, keyring or configuration migration. Nothing changes for
  installed apps.

## Source notes at 39486b78

### Changes

- Fixed a decrypted message whose top-level part is an attached multipart
  being reported as malformed while its attachment was still returned. The
  message now reads as complete, with its attachment. Found by the new MIME
  fuzzer.
- Tagged releases also carry `kypost-<tag>.intoto.jsonl`, keyless build
  provenance for both Flatpak bundles. Check a download with
  `gh attestation verify kypost-x86_64.flatpak --repo Busnes-app/KyPost-for-Linux --bundle kypost-<tag>.intoto.jsonl`.

### Upgrade impact

- No database, keyring or configuration migration. Nothing changes for
  installed apps; the provenance file is an extra download next to the
  bundles.

## Source notes at 24065861

### Changes

- Older mail and uncached search hits can now be decrypted or have their
  signatures checked locally. Opening them checks the existing relay payload
  endpoint without prompting for a key or importing signer keys; use Decrypt
  or Verify signature to run the existing local reader.
- Readable fallback text remains available when the check fails. A missing
  payload or older relay never counts as proof of plain mail. Late checks after
  navigation, lock, query or pairing changes are discarded; protected content
  and signature results remain transient. Clearing/replacing a search revokes
  its uncached protected reader content, while a deliberate draft handoff keeps
  its own lifetime. Pop-out readers can restart a canceled classification.

### Upgrade impact

- No database, keyring or configuration migration. Local reading needs working
  GnuPG and the existing relay PGP-payload endpoint. Older relays keep the
  readable fallback/webmail route. Classification and explicit reading each
  download the bounded payload; nothing new is stored on disk.

## Source notes at 3df35b61

### Changes

- Hostile review fixes (council pass 3):
  - Leaving a message you are writing now asks "Discard this message?" with
    Save draft, Discard and Keep writing: clicking another message, a folder,
    Contacts or Settings, starting a new message, Reply or Forward from a
    popped-out message, a notification, and closing the compose pane or its
    own window. An empty message closes without asking. Save draft leaves
    only once the draft is saved and nothing changed meanwhile, an address
    still being typed included. Before, the message was thrown away silently.
  - A contact's PGP key is checked when you save the contact, with the
    server's rules: one public key, not revoked or expired, for one of the
    contact's addresses. A key that fails, or that cannot be checked because
    GnuPG is missing, is refused with the reason and the contact's name. A
    contact too large to sync is refused too. Before, either stopped every
    later contact sync. If the server still refuses a key, the error names
    the contact. Contact changes are sent in batches the server accepts.
  - Pairing a different account, including after "Remove pairing", always
    removes the previous account's cached mail, also when it happened during
    a session kept in memory (the next normal launch removes it). If
    contacts are on this device, KyPost asks "Bring your N contacts into
    <server>?" and syncs none of them until you answer. Bring them adds them
    to the new account as new contacts (without the old server's photos);
    Remove them deletes them from this device. "Remove pairing" now asks
    first and offers "Also remove this device's contacts", off by default,
    with a warning when changes have not synced.
  - A plain send first checks how the account protects mail. If that cannot
    be checked, or the account encrypts its mail on the client (with or
    without GnuPG on this computer), nothing is sent and you are told why.
    Before, a failed check sent the message unencrypted.
  - An encrypted send whose Bcc delivery may have failed says so; a Sent
    copy that could not be filed is not reported as a Bcc problem.
  - An encrypted reply is now linked to the message it answers, like a plain
    one. If the server cannot link it, nothing is sent and the next Send
    goes out as a new conversation.
  - Pressing Send (or Save draft) twice quickly no longer sends the message
    twice.
  - An attachment over the 25 MB limit is refused before it is read, rather
    than read whole into memory first.
  - When the server's certificate authority changes, the dialog sends you to
    pair again with a new link from your KyPost web page. A pairing link for
    the account already paired says "This server's certificate changed since
    you paired" unless KyPost has checked that the server still presents the
    key it pinned; when it has, the pairing stays pinned to that key.
  - When your push service gives KyPost a new address, KyPost now updates
    the server with this device's own credentials. Before, it re-sent the
    one-time pairing token, which the server always refused, and
    notifications stopped. A server without the update still shows the
    "pair again" banner.
  - Waiting for a new pairing's approval survives the app lock. Before,
    switching to the browser to approve locked the app and cancelled the
    wait, so pairing with the app lock on could not finish.
  - The first refresh of a folder after launch replaces messages below the
    newest 50 even if the device was unpaired at launch.
  - Attachment names in the reader lose the same invisible characters as
    saved files. A download that finishes after the app locks now says it
    was not saved.

### Upgrade impact

- Contacts created on this device by 0.6.0 or earlier, and not yet synced,
  are still sent without their own identifier on their first sync.
- A server without `POST /api/notifications/native/refresh` keeps the
  previous behaviour: after a push address change, pair again with a new link.

## Source notes at abd275cd

These are the prior source summary, preserved from
[`abd275cd`](https://github.com/Busnes-app/KyPost-for-Linux/commit/abd275cd).
Their presence does not establish that this source was distributed.

### Changes

- Hostile review fixes (council pass 2):
  - A new contact is sent with its own identifier, so a sync retried after a
    lost reply, or an edit made before the first sync finished, no longer
    creates a second copy on the server.
  - Encrypted sending from this device works for accounts whose keys were
    converted to the account keyring: KyPost sends the key generation the
    device was enrolled at, as the server requires. If the keys changed, the
    error says to enroll this device again.
  - Your encrypted Sent copy now records the Bcc recipients.
  - Links that open in a new window (`target="_blank"`, middle-click) now go
    through the same link check as other links. Before, they did nothing.
  - When the server refuses this device's stored pairing token on a push
    re-registration, the "pair again" banner now shows for that refusal too.
  - At each launch, a folder holding more than its newest 50 messages starts
    again from the newest 50; page back for older ones. Before, messages
    below the newest 50 kept the state they had when loaded, even after they
    were read, moved or deleted elsewhere.
  - Archiving or deleting several messages where only some fail now removes
    the ones that worked.
  - A message opened from a notification opens in its own folder, so its
    Archive, Move and Delete work.
  - "Open in new window" is off while the message is sending or saving.
  - An attachment that finishes downloading after the app locks is neither
    saved nor opened.
  - After a session kept in memory, the next normal launch starts again from
    the newest mail instead of skipping what that session fetched.
  - Attachment names lose invisible direction-control characters that could
    disguise the file type.
  - If the database key is gone but the encrypted database is still there,
    KyPost moves the database aside and starts a new one. Before, it stored
    a new key and then failed to start, on every launch.
  - Cancelling device enrollment and starting again no longer lets the
    cancelled attempt discard the new one.

### Upgrade impact

- Contacts created on this device before this version, and not yet synced,
  are still sent without their own identifier on their first sync.
- A device that already fails to start this way (an earlier version stored
  a new key over the lost one) still does. Remove the profile's `kypost.db`
  to start again; the mail is on the server.
- A device enrolled for encrypted sending before this version has no key
  generation recorded. On an account whose keys were converted, it is asked
  to enroll again before its first encrypted send.

## Source notes at 7a186ae1

These are the prior source summary, preserved from
[`7a186ae1`](https://github.com/Busnes-app/KyPost-for-Linux/commit/7a186ae1).
Their presence does not establish that this source was distributed.

### Changes

- Hostile review fixes (council pass 1):
  - "Open in new window" on a message you are writing now keeps Cc, Bcc,
    attachments and the Encrypt and Sign choices. Before, they were dropped,
    so a message you had set to Encrypt could go out unencrypted from the new
    window.
  - A message popped out into its own window no longer offers Archive, Junk or
    Delete after the main window has switched to another folder. Those actions
    hit a message with the same number in that other folder.
  - Encrypted mail sent from this device (keys held on this device) is now
    marked as HTML, so recipients see formatted text rather than raw markup.
  - Contacts edited or cleared on another device or on the web now update
    here, including a removed PGP key. Before, a field cleared elsewhere was
    never cleared on Linux.
  - When the server says the contact sync point is too old, KyPost fetches the
    whole address book again at once, rather than leaving the list empty until
    the next manual sync.
  - A download cut off part-way is now reported as failed, instead of being
    saved as if it were complete.
  - The certificate pin now checks that the pinned issuer actually signed the
    server's certificate. Before, a proxy trusted by this machine could satisfy
    the pin by sending the real issuer's certificate next to its own.
  - With Hostile Location Protection on, or with no key storage, each launch
    now shows the whole mailbox again, not only mail that arrived since the
    last launch.
  - A key-exchange QR code fetched for one account is no longer shown after
    another account is paired.
  - "Send anyway" in a message's no-key dialog sends nothing once another
    account has been paired, and cancelling one composer's dialog no longer
    cancels another composer's pending send.
  - The stored pull endpoint is used only when it is on the paired server.

### Upgrade impact

- A contact field removed elsewhere before this version stays on this device
  until that contact changes again.

## Source notes at 6994f6b0

These are the prior source summary, preserved from
[`6994f6b0`](https://github.com/Busnes-app/KyPost-for-Linux/commit/6994f6b0).
Their presence does not establish that this source was distributed.

### Changes

- New [assurance case](docs/ASSURANCE-CASE.md) and
  [release verification](docs/VERIFYING-RELEASES.md) pages. The security policy's
  pairing section now says the client enforces a pairing link's `pin=`, and
  that automatic re-registration is trust-on-first-use again. Documentation
  only; the app is unchanged.
- The release-notes unit tests no longer fail on a tag build: they cleared
  nothing from the CI environment, so `release-notes.py` in their fixture
  repositories took the real tag (`v0.6.0`) as its `--tag` and failed. The
  v0.6.0 tag build stopped there, before building anything.
- The Flatpak no longer crashes with "Illegal instruction" on older x86-64
  CPUs when it seals or opens stored credentials. The bundled Argon2 library
  was compiled for the build machine's CPU (`-march=native`), so a CPU
  without the same instructions (AVX2 or AVX-512) stopped at the first
  password-derived key. It is now built for baseline x86-64, and CI fails if
  AVX code appears in it again.
- Version 0.6.0 in CMake and AppStream, for the v0.6.0 tag. See `## v0.6.0`.
- New devices need approval (KyPost-Server #516). When the server answers a
  pairing link with "waiting for approval", the pairing page shows a
  six-digit code, large, and the server it is waiting on: approve the device
  on the KyPost web page that showed the code, and check the code matches.
  KyPost asks the server every 3 seconds (backing off on errors) while that
  page is open, and finishes pairing as before once you approve. Denied or
  timed out after 5 minutes, it goes back to the start with "Not approved:
  denied or timed out. Scan a new code." Cancel, or closing or locking the
  page, stops it. The waiting device's credential is kept in memory only, and
  an account already paired stays untouched until the new device is approved.
  Every check while it waits must reach the same server certificate the
  pairing started with; if the certificate changes, pairing stops with a
  message to scan a new code.
  Sign-on links the server marks as direct still pair at once.

### Upgrade impact

- Pairing with KyPost-Server 0.6.0 or later now waits for approval on the
  web, as described above. Otherwise none beyond the v0.6.0 notes below.

## Source notes at f1dbf581

These are the prior source summary, preserved from
[`f1dbf581`](https://github.com/Busnes-app/KyPost-for-Linux/commit/f1dbf581).
Their presence does not establish that this source was distributed.

### Changes

- Every icon is now an outline glyph (council round 2): the header actions,
  the reader toolbar, Settings and the rest match the rail's outline icons
  instead of mixing in filled ones.
- The Settings section list is one grouped panel with a hairline between
  rows, in a narrower column that sits right against the open section, with
  no empty band before the divider.
- The shell follows the Ky suite's look (council round 1). The header is
  the logo and an ink "KyPost" wordmark with nothing under it, and the page
  name ("Inbox", "Settings") is its own title below. The rail and tab bar sit
  on the page surface with outline icons and an accent-soft pill behind the
  current item.
- The mail list is flat, like Gmail's: full-width rows with a hairline
  between them, about 72 px tall on the desktop and 64 px on a phone, with
  the preview on one line. The open message's row, the current folder,
  Settings section and theme are accent-soft with an accent bar instead of a
  solid tint.
- Keyword and Mode chips lose their dots; the chosen chip is accent-soft
  with ink text. Cards are flat with a 1 px line and no shadow, switch rows
  no longer fill with the accent, and group labels are sentence case
  instead of spaced capitals.
- Emoji in subjects and bodies no longer show as a missing-glyph box on a
  system without an emoji font: KyPost bundles Noto Emoji (OFL) as a
  fallback.
- Documentation only: council round 1 before/after screenshots in
  [docs/screenshots/](docs/screenshots/README.md).
- Themes are now the Ky suite's six light/dark pairs (ky-ui 0.11.0): Busnes,
  Matter, Ocean, Forest, Ky and Nord. Settings → Appearance has a Mode choice
  (System, the default; Light; Dark) and the six pairs, each previewing both
  halves. Busnes following the system is the default. Tropics, Tropic Night,
  Coffee, Cyber Punk, Neon Purple, Space, Sky and Sun are gone. Matter, Ocean
  and Ky take ky-ui's revised colours, Forest gains a light half and Nord is
  new.
- Danger, warning and success are per theme and separate from the accent:
  danger is a cool crimson, never the rust accent, and Forest's success is
  teal. Errors, warnings and "Paired" badges use them, and the warning banner
  and the Connection pane's last error now show a dot beside their words.
  Every half passes ky-ui's status colour gate (180 checks), now a unit test.
- Documentation only: before/after screenshots in
  [docs/screenshots/](docs/screenshots/README.md).

### Upgrade impact

- Pairing with a KyPost server from 0.6.0 on needs the approval step above;
  older KyPost for Linux builds report it as "The server did not return a
  usable device credential." An existing pairing is not affected. The
  registration now also sends the OS name (`osVersion`), shown on the
  approval prompt.
- A saved theme carries over. Busnes Light or Busnes Dark becomes Busnes with
  that half kept; Follow system becomes Busnes following the system; an old
  Matter, Ocean, White Cliffs, Forest or Ky palette becomes its pair with that
  half kept. A removed palette resets to Busnes following the system. The
  setting is not rewritten until you pick a theme, and picking one stores the
  ky-ui ID (such as `busnes-pair` or `ocean`) under the same key, which an
  older KyPost reads as Follow system.

## Source notes at 2fe0ab01

These are the prior source summary, preserved from
[`2fe0ab01`](https://github.com/Busnes-app/KyPost-for-Linux/commit/2fe0ab01).
Their presence does not establish that this source was distributed.

### Changes

- Documentation only: the README's Features, Building and Architecture sections
  moved verbatim to [docs/FEATURES.md](docs/FEATURES.md),
  [docs/BUILDING.md](docs/BUILDING.md) and
  [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md). Links to the old README sections
  land on its Documentation list, which links the new pages.
- Repository hygiene: a stray compiled `scripts/__pycache__` file is no longer
  tracked, and `__pycache__/` is ignored.
- CI-only: the Scorecard workflow's `github/codeql-action/upload-sarif` moves
  from 4.39.0 to 4.39.1.
- CI-only: the release-notes check no longer demands new notes for a change
  confined to `.github/`, such as a Dependabot Actions bump.

### Upgrade impact

- None. Nothing shipped changes.

## Source notes at 3d94fdfa

These are the prior source summary, preserved from
[`3d94fdfa`](https://github.com/Busnes-app/KyPost-for-Linux/commit/3d94fdfa).
Their presence does not establish that this source was distributed.

### Changes

- Version 0.5.0 in CMake and AppStream, for the v0.5.0 tag. See `## v0.5.0`.

### Upgrade impact

- None beyond the v0.5.0 notes below; this commit changes only version numbers.

## Source notes at aa26b6c9

These are the prior source summary, preserved from
[`aa26b6c9`](https://github.com/Busnes-app/KyPost-for-Linux/commit/aa26b6c9).
Their presence does not establish that this source was distributed.

### Changes

- CI-only: pushes to `main`, tags and scheduled runs each get their own
  concurrency group, so a run queued behind another is no longer dropped.
  Superseded pull-request runs are still cancelled.

### Upgrade impact

- None. Nothing shipped changes.

## Source notes at 6adcc526

These are the prior source summary, preserved from
[`6adcc526`](https://github.com/Busnes-app/KyPost-for-Linux/commit/6adcc526).
Their presence does not establish that this source was distributed.

### Changes

- CI-only: the sanitizer build and tests run as their own parallel job,
  `build-and-test (sanitizers)`, with the same commands. Native CI and the
  Flatpak build reuse compiler output through ccache, and the SQLCipher and
  zxing-cpp builds are cached. Superseded pull-request runs are cancelled.

### Upgrade impact

- None. Nothing shipped changes.

## Source notes at b4b043fc

These are the prior source summary, preserved from
[`b4b043fc`](https://github.com/Busnes-app/KyPost-for-Linux/commit/b4b043fc).
Their presence does not establish that this source was distributed.

### Changes

- The README shows an [OctoCounts](https://octocounts.com) badge with the
  repository's line counts, at the end of its License section, followed by a
  Documentation section listing the project documents.

### Upgrade impact

- None. Documentation only; the app is unchanged.

## Source notes at 8cfdcb25

These are the prior source summary, preserved from
[`8cfdcb25`](https://github.com/Busnes-app/KyPost-for-Linux/commit/8cfdcb25).
Their presence does not establish that this source was distributed.

### Changes

- Test-only: the shell notification tests, one of which opens a message and
  starts WebEngine, run in the separate `ShellReaderTests` process. In the
  sanitizer build they had pushed `ShellTestsScaled` past its 800 MB memory
  limit, and CI on main was red. The app itself is unchanged.

### Upgrade impact

- None. Nothing shipped changes.

## Source notes at 64d0cee2

These are the prior source summary, preserved from
[`64d0cee2`](https://github.com/Busnes-app/KyPost-for-Linux/commit/64d0cee2).
Their presence does not establish that this source was distributed.

### Changes

- Every relay and QR HTTPS request uses one strong TLS profile: TLS 1.2+,
  peer verification, OpenSSL `SECLEVEL=2`, and an actual-size floor of
  RSA/DSA 2048 and EC 224 bits on every presented certificate and every
  trusted root, checked before any request byte. HTTPS refuses to run without
  Qt's OpenSSL 3 backend. See [docs/STRONG-CRYPTO.md](docs/STRONG-CRYPTO.md).
- The OpenPGP floor now covers DSA and ElGamal (2048 bits) and ECC (224),
  refuses unknown key algorithms, and discards a new signature gpg made with a
  digest weaker than SHA-224.
- Incoming signatures from a weak key or with SHA-1 are shown as too weak to
  trust and never credited to the sender.

### Upgrade impact

- Relays whose certificate chain or root uses RSA under 2048 bits are refused.
  Requests use HTTP/1.1 without TLS session resumption. The OS trust store is
  read once at startup; restart after adding a CA.
- DSA-1024/ElGamal-1024 keys can no longer sign or receive new mail, and a
  `digest-algo SHA1` gpg.conf makes sending fail. Existing keys, profiles and
  historical mail are unchanged and still decrypt.

## Source notes at cff1a5f8

These are the prior source summary, preserved from
[`cff1a5f8`](https://github.com/Busnes-app/KyPost-for-Linux/commit/cff1a5f8).
Their presence does not establish that this source was distributed.

### Changes

- Device enrollment accepts only RFC 9180 HPKE envelopes: base mode,
  DHKEM(P-256, HKDF-SHA256) 0x0010, HKDF-SHA256 0x0001, AES-256-GCM 0x0002;
  `info` binds the version, device ID and OpenPGP fingerprint. KyPost advertises `envelopeVersions: [4,5]` and refuses a delivered v2/v3
  envelope with an update-the-server message. The legacy ECDH/HKDF/GCM opener
  is deleted; Linux never stored or sealed v2/v3 data.

### Upgrade impact

- Enrollment needs a KyPost server that seals v4/v5 when advertised; current
  KyPost-Server main does. An older server sending v2/v3 now fails enrollment
  without importing anything; update it, then enroll again. Already-imported
  GnuPG keys, profiles and historical mail are unchanged.

## Source notes at e6cb4e5d

These are the prior source summary, preserved from
[`e6cb4e5d`](https://github.com/Busnes-app/KyPost-for-Linux/commit/e6cb4e5d).
Their presence does not establish that this source was distributed.

### Changes

- Refuse new OpenPGP signing/encryption with RSA primary keys or usable
  operation-specific RSA subkeys below 2048 actual bits, including 2047-bit keys.
- Exercise the real GnuPG path with weak primary/signing/encryption subkeys,
  strong controls, all-recipient refusal and retained historical mail/secret keys.
- Record the PIN-focus mutation's overlapping protection honestly: retain both
  application focus handlers without claiming each is independently proved.

### Upgrade impact

- A weak sender/recipient key can now block a new protected message or draft.
  Arrange replacement through existing account/key management and verify the
  fingerprint; never bypass refusal with plaintext or delete the old keyring.
- Existing keys, profile formats and historical ciphertext are unchanged;
  old mail remains decryptable. Incoming signature verification, non-RSA
  algorithms and TLS are outside this guard's scope.

## Source notes at 01c1fdd1

These are the prior source summary, preserved from
[`01c1fdd1`](https://github.com/Busnes-app/KyPost-for-Linux/commit/01c1fdd1).
Their presence does not establish that this source was distributed.

### Changes

- Add human summaries and upgrade guidance for named releases and all observed
  published source builds, including the rolling channel between tags.
- Require fresh source notes before publication. Future tag releases attach
  their exact named notes; the channel serves current and per-source notes.

### Upgrade impact

- This notes/workflow change introduces no application, profile or key-format
  migration. Read the full history's post-v0.4.3 source entries when upgrading the channel:
  they include calendar RSVP and HPKE enrollment changes absent from that tag.
- Release verification needs Python 3 and a Git checkout with its comparison
  parent. The desktop application gains no runtime Python dependency.

## Maintaining notes

Every proposed main update needs a new Current source change summary and upgrade
impact, including documentation, dependency and workflow-only publications.
Archive the previous shipped source summary under its known commit; keep history.
For a new version, also add an exact `## v<version>` section with Changes and
Upgrade impact, and keep CMake/AppStream/tag versions in agreement. Include
major changes, compatibility/migration steps and known advisory identifiers;
state when no migration is needed.

Run `python3 -B -m unittest discover -s scripts -p test_release_notes.py` and
`python3 scripts/release-notes.py --base origin/main` after fetching the target.
CI uses `HEAD^` with a two-commit checkout: the tested merge's first parent on
a PR, and the preceding commit on a main push. Missing/invalid bases fail;
a base without this file permits initial adoption. The checker refuses empty,
comment/link-only or unchanged Current source notes. Review accuracy and
completeness separately; a text check cannot establish either.

On tags, the publication step selects the exact version section and binds
output to the tag's actual source commit before importing signing material.
On rolling builds it selects Current source. The signed-channel site retains
`releases/<source-sha>.md` and serves `release-notes.md` for its current build;
tagged GitHub Releases use the generated file as their body. These text notes
are editorial metadata, not a replacement for package signature verification.
Existing GitHub release bodies, tags and assets are not rewritten by adding
this archive.

## v0.6.0

Prepared 2026-11-02. This section summarizes changes since v0.5.0, including
the channel builds published between them.

### Changes

- The Flatpak no longer crashes with "Illegal instruction" on older x86-64
  CPUs when it seals or opens stored credentials. The bundled Argon2 library
  was compiled for the build machine's CPU (`-march=native`), so a CPU
  without the same instructions (AVX2 or AVX-512) stopped at the first
  password-derived key. It is now built for baseline x86-64, and CI fails if
  AVX code appears in it again.
- New devices need approval (KyPost-Server #516). When the server answers a
  pairing link with "waiting for approval", the pairing page shows a
  six-digit code, large, and the server it is waiting on: approve the device
  on the KyPost web page that showed the code, and check the code matches.
  KyPost asks the server every 3 seconds (backing off on errors) while that
  page is open, and finishes pairing as before once you approve. Denied or
  timed out after 5 minutes, it goes back to the start with "Not approved:
  denied or timed out. Scan a new code." Cancel, or closing or locking the
  page, stops it. The waiting device's credential is kept in memory only, and
  an account already paired stays untouched until the new device is approved.
  Every check while it waits must reach the same server certificate the
  pairing started with; if the certificate changes, pairing stops with a
  message to scan a new code.
  Sign-on links the server marks as direct still pair at once.
- Themes are now the Ky suite's six light/dark pairs (ky-ui 0.11.0): Busnes,
  Matter, Ocean, Forest, Ky and Nord, with a Mode choice (System, the
  default; Light; Dark) in Settings → Appearance. Tropics, Tropic Night,
  Coffee, Cyber Punk, Neon Purple, Space, Sky and Sun are gone.
- Danger, warning and success colours are per theme and separate from the
  accent; the warning banner and the Connection pane's last error show a dot
  beside their words.
- The shell follows the Ky suite's look: logo and ink "KyPost" wordmark with
  the page name as its own title, outline icons throughout, and an
  accent-soft pill behind the current rail or tab item.
- The mail list is flat, with full-width hairline-separated rows and a
  one-line preview. Settings is one grouped panel. Chips, cards and switch
  rows are flat, and group labels are sentence case.
- Emoji no longer show as a missing-glyph box on a system without an emoji
  font: KyPost bundles Noto Emoji (OFL) as a fallback.
- Documentation, CI and repository changes: README sections moved to
  docs/FEATURES.md, docs/BUILDING.md and docs/ARCHITECTURE.md, before/after
  screenshots, and the release-notes check exempts `.github/`-only changes.

### Upgrade impact

- A saved theme carries over to its pair, keeping the half it had; a removed
  palette resets to Busnes following the system. The setting is not
  rewritten until you pick a theme, and picking one stores the ky-ui ID
  (such as `busnes-pair` or `ocean`) under the same key, which an older
  KyPost reads as Follow system.
- No relay, schema, keyring or profile migration. Keep the GnuPG keyring.

## v0.5.0

Prepared 2026-10-28. This section summarizes changes since v0.4.3, including
the channel builds published between them.

### Changes

- Calendar invites show as a card with Accept, Maybe and Decline, confirmed
  before the reply is sent to the organizer.
- Device enrollment accepts only RFC 9180 HPKE envelopes (v4/v5); the legacy
  ECDH envelope opener is removed.
- One strong TLS profile for every relay and QR request: TLS 1.2+, OpenSSL
  `SECLEVEL=2`, RSA/DSA 2048 and EC 224-bit floors on every certificate and
  trusted root. OpenPGP refuses new mail with RSA, DSA or ElGamal keys under
  2048 bits, ECC under 224, unknown algorithms or digests weaker than SHA-224,
  and shows SHA-1 or weak-key signatures as too weak to trust.
- CI, test and documentation changes: parallel sanitizer job, per-run
  concurrency groups, OpenSSF and OctoCounts badges, tagged release notes.

### Upgrade impact

- RSVP replies are plain, unsigned, unencrypted email to the event organizer
  and need a relay calendar-reply endpoint.
- Enrollment needs a KyPost server that seals v4/v5 envelopes; an older server
  fails enrollment without importing anything. Update it and enroll again.
- Relays whose chain or root uses RSA under 2048 bits are refused, and a weak
  sender or recipient key blocks a new protected message. A `digest-algo SHA1`
  gpg.conf makes sending fail. Existing keys, profiles and historical mail are
  unchanged and still decrypt; keep the GnuPG keyring.

## v0.4.3

GitHub Release published 2026-10-24; tag source `55fbf50a`.
AppStream records version date 2026-10-23. This section summarizes changes
since v0.4.2; later channel changes appear separately below.

### Changes

- Add link-host confirmation, threaded replies and Reply All exclusions for the
  account's reported sending addresses. Resolve standard folders by special-use
  role, including localized/custom Drafts and Sent folders.
- Add snooze, scheduled-send/list/cancel, unread counts and older-inbox paging.
  Scheduling probes relay support before sending; encrypted scheduled messages
  need a self-encrypted draft copy.
- Replace separate layout roots with one width-adaptive Android-aligned shell,
  readable theme/type tokens, system-following Busnes palettes, keyboard access
  and bundled icons.
- Add inbox previews and safe real-body quoting/attachment forwarding without
  replacing a live draft or silently quoting locally decrypted content into
  cleartext mail.
- Add validated vCard contact import, blank-subject confirmation and an optional
  one-time lock offer. Tighten CI token permissions and pin Actions.
- Port the shared core to Qt 5.15 while keeping the desktop/mobile app Qt6/KF6.

### Upgrade impact

- Keep the encrypted profile for automatic cache migrations 010/011; do not
  delete it or replace its database key. Newer rows can fetch older message
  bodies on demand, and unread counts describe the held local cache.
- Use a relay supporting the requested snooze/scheduling/paging APIs. An
  unsupported scheduling endpoint refuses the request rather than sending now.
  Review Reply All recipients when the relay lacks complete account-address data.
- Layout follows window width; existing named themes remain available. Shared
  Qt 5 core support is not a shipped Ubuntu Touch application.
- Calendar RSVP and HPKE v4/v5 enrollment are **later channel changes**, not
  features attributed to this tag. Preserve GnuPG's historical keys.

## v0.4.2

GitHub Release published 2026-10-16; tag source `1a1e849f`.

### Changes

- Improve native OpenPGP reading, exact-byte signature verification, protected
  subjects/attachments and encrypted draft save/reopen with GnuPG custody.
- Add a paired-relay version notice, explicit read/unread actions, folder moves
  and mobile folder management, server search and resumable drafts.
- Encrypt UnifiedPush with RFC 8291 and add matching-number MFA approval,
  pairing-ownership checks and a long-push-silence refresh backstop.
- Improve QR fingerprint checks, snooze-wake ordering, product icons, connection
  status and mobile/pull-to-refresh behavior.
- Carry earlier profile/PIN/wipe fixes described in the 0.4.0 and source-build
  entries in the full history, including Argon2id verifier upgrades and bounded HTML/MIME input.

### Upgrade impact

- Preserve the encrypted cache for migrations 007–009 and keep the OS keyring
  available. A correct legacy PIN unlock upgrades its verifier; older builds
  cannot read the new record, so avoid downgrading afterward.
- Local encrypted mail/drafts require the account's GnuPG keys. Historical keys
  remain for decryption; failed key operations do not authorize plaintext sends.
- Relay-side search, encrypted push and MFA need compatible server endpoints
  and registered device keys. Polling remains available without a distributor.
- Follow the current Busnes-app distribution coordinates and preserve signing
  trust. Standalone bundles from this workflow do not configure an updating
  remote; prefer the documented signed-channel install.

## v0.4.0

AppStream/source milestone dated 2026-08-30, source `ebcd85d7`.
No matching current Git tag or GitHub Release is asserted.

### Changes

- Correct startup theme/taskbar icons and reorganize settings with immediate
  interface-mode changes and persistent keyword ordering.
- Use the verified transport result when pairing rather than persisted endpoint
  announcements.
- Include preceding encryption/wipe, PIN-verifier, pin enforcement, composer
  sanitization and MIME-bound fixes in the full source-build history.

### Upgrade impact

- Preserve the profile, secret store and GnuPG keyring. Unlock a legacy PIN once
  to permit its Argon2id verifier upgrade; avoid downgrading that upgraded record.
- Review a certificate-change banner against the actual relay rather than
  bypassing it. This source milestone does not require a manual cache reset.

## v0.2.0

Repository tag source `0e070948`; AppStream date 2026-08-24 and first observed
successful signed-channel publication. Current GitHub assets for this version
are not asserted.

### Changes

- Distribute the relay-only Qt mail/contacts client through the signed Flatpak
  channel for x86_64 and aarch64.
- Add SQLCipher profile encryption and migration of older plaintext/application-ID
  data, per-device pairing and asynchronous relay operations.
- Support local OpenPGP decrypt/verify/sign/encrypt through GPGME/gpg-agent, with
  transient enrollment material and recipient-key checks.
- Provide HTML composition, attachments/drafts, server folders, system tray and
  pop-out windows with lock/security boundaries.

### Upgrade impact

- Keep the old profile and keyring until automatic migration has succeeded.
  Losing the database encryption key makes the encrypted local cache unreadable;
  an unreadable keyring is not permission to generate a replacement.
- Local PGP needs a functioning GnuPG agent and the account/recipient keys;
  private-key import is a separate authenticated enrollment flow.
- Use the signed remote for updates; do not infer remote configuration or signer
  verification merely from downloading a standalone bundle.

## v0.1-alpha

Historical repository source tag `968aa644`. AppStream separately records an
initial 0.1.0 milestone; no successful signed-channel artifact is inferred here.

### Changes

- Provide the initial relay-only inbox, reader/composer, contacts and pairing
  client with Qt desktop/mobile surfaces.

### Upgrade impact

- This superseded alpha predates the later encryption, custody and migration
  work. Preserve its data before moving to a maintained build and follow the
  subsequent profile/application-ID migration notes; do not downgrade a current
  encrypted profile to this alpha.

## Published source builds

### 8c737580 — checked publication 2026-10-26

Source: [8c7375800d27e2d5df88f253db9ea74106389312](https://github.com/Busnes-app/KyPost-for-Linux/commit/8c7375800d27e2d5df88f253db9ea74106389312) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/40263129294)

- **Changes:** Link the README to this repository's live OpenSSF Best Practices and Scorecard results.
- **Upgrade impact:** This is a README-only change. The badges report their current program results; no application, profile or key migration is introduced.

### 8fec1b44 — checked publication 2026-10-25

Source: [8fec1b448420c344fb03ea62cf96442b24b13e3e](https://github.com/Busnes-app/KyPost-for-Linux/commit/8fec1b448420c344fb03ea62cf96442b24b13e3e) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/40182170791)

- **Changes:** Open RFC 9180 HPKE enrollment envelopes v4/v5 through OpenSSL, advertise the supported delivery versions and acknowledge complete-ring deliveries against server metadata. Update native CI for the required OpenSSL API.
- **Upgrade impact:** Source builds require OpenSSL 3.2 or newer. Use a compatible relay for converted accounts and retain GnuPG historical keys. Legacy v2/v3 delivery support remains advertised; this change does not claim downgrade prevention or removal of the older protocol.

### 2b61ad6a — checked publication 2026-10-25

Source: [2b61ad6aa4b44efede3c2b9824150e516d4360e6](https://github.com/Busnes-app/KyPost-for-Linux/commit/2b61ad6aa4b44efede3c2b9824150e516d4360e6) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/40153717042)

- **Changes:** Derive RFC 8291 push keys through OpenSSL's HKDF implementation instead of the local derivation code.
- **Upgrade impact:** The RFC 8291 wire/key derivation remains compatible; the change does not require re-pairing or replacement of stored device push keys.

### ef21df94 — checked publication 2026-10-24

Source: [ef21df94f74ce10c4f40f96737445219620351ca](https://github.com/Busnes-app/KyPost-for-Linux/commit/ef21df94f74ce10c4f40f96737445219620351ca) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/40121331662)

- **Changes:** Refresh the pinned Actions used for native, Flatpak and Scorecard workflows.
- **Upgrade impact:** This workflow dependency refresh introduces no application or profile migration.

### 213ac6c6 — checked publication 2026-10-24

Source: [213ac6c6a77eb807897034ac81ebac417e652ada](https://github.com/Busnes-app/KyPost-for-Linux/commit/213ac6c6a77eb807897034ac81ebac417e652ada) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/40082325994)

- **Changes:** Display calendar invite cards and add Accept/Maybe/Decline replies tied to the loaded card/account and confirmed before sending.
- **Upgrade impact:** RSVP replies are plain, unsigned, unencrypted email to the event ORGANIZER. Review the recipient/details before confirming. A compatible relay calendar-reply endpoint is required; this is not KyCalendar provisioning.

### 55fbf50a — checked publication 2026-10-24

Source: [55fbf50a817fbb940f831c3999c28d406fd622da](https://github.com/Busnes-app/KyPost-for-Linux/commit/55fbf50a817fbb940f831c3999c28d406fd622da) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/40047625330)

- **Changes:** Add validated vCard contact import, confirmation before sending with a blank subject, and a one-time app-lock offer after pairing. Confirmation overlays refuse actions while locked.
- **Upgrade impact:** Review imported contacts before synchronizing; imported files cannot supply trusted key/identity/photo/group state. The lock offer is optional. Blank-subject messages remain sendable after confirmation. This is the source selected by v0.4.3.

### 8123b4eb — checked publication 2026-10-24

Source: [8123b4eb9c8c3d31f4211131990bbe810bcc9ae1](https://github.com/Busnes-app/KyPost-for-Linux/commit/8123b4eb9c8c3d31f4211131990bbe810bcc9ae1) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/40042852786)

- **Changes:** Exclude the account's reported sending addresses from Reply All rather than only its primary address.
- **Upgrade impact:** Review recipients when using a relay that does not report all account addresses. This change needs no local profile/key migration.

### 524d836f — checked publication 2026-10-23

Source: [524d836f19b3d7f874105648500ff395c4fb1cb2](https://github.com/Busnes-app/KyPost-for-Linux/commit/524d836f19b3d7f874105648500ff395c4fb1cb2) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/40036752725)

- **Changes:** Prepare version 0.4.3 in source and AppStream metadata.
- **Upgrade impact:** The final v0.4.3 tag also includes the subsequent account-address and small-item changes in this archive; use its named-version summary. This metadata interval adds no runtime migration.

### 085b5ec3 — checked publication 2026-10-23

Source: [085b5ec34b08ec5b6d5073879e00144e8b5a2b2c](https://github.com/Busnes-app/KyPost-for-Linux/commit/085b5ec34b08ec5b6d5073879e00144e8b5a2b2c) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/40029871917)

- **Changes:** Use a neutral example relay host in the client plans.
- **Upgrade impact:** This is documentation only; it does not change the relay configured on any installed client.

### 19258283 — checked publication 2026-10-23

Source: [19258283701c853f4539d0ef2c3d668c31d21162](https://github.com/Busnes-app/KyPost-for-Linux/commit/19258283701c853f4539d0ef2c3d668c31d21162) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/39975391025)

- **Changes:** Pin CI Actions by commit and make repository tokens read-only by default, granting write only to publication.
- **Upgrade impact:** This supply-chain workflow change adds no application, profile or account migration.

### 8c31c855 — checked publication 2026-10-23

Source: [8c31c85531f062187c80cfc2953f0450ca3cacf7](https://github.com/Busnes-app/KyPost-for-Linux/commit/8c31c85531f062187c80cfc2953f0450ca3cacf7) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/39936333201)

- **Changes:** Show relay-provided inbox previews and quote the real body for Reply/Forward. Carry forwarding attachments without overwriting a live draft; locally decrypted protected content is not silently quoted into a cleartext send.
- **Upgrade impact:** Some protected replies intentionally contain no quote/forwarded attachments; the UI explains why. Keep a draft rather than expecting Forward to replace it. No manual key migration is needed.

### fbe0019c — checked publication 2026-10-21

Source: [fbe0019c7d1a0f5a5311aa5b51b4e0e518a67663](https://github.com/Busnes-app/KyPost-for-Linux/commit/fbe0019c7d1a0f5a5311aa5b51b4e0e518a67663) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/39620914466)

- **Changes:** Introduce one width-adaptive shell with Android-aligned navigation/cards, Busnes light/dark system-following themes, shared text/color tokens, keyboard access and bundled icons. Fix HiDPI icon feedback, popup lock closers and notification navigation.
- **Upgrade impact:** Layout now adapts to window width rather than choosing separate roots at launch. Existing named theme choices remain available; review display preferences after updating. No profile/key migration is introduced.

### 168c9373 — checked publication 2026-10-21

Source: [168c93739b657605ce7f6fc750d2b7a39d7d6a5f](https://github.com/Busnes-app/KyPost-for-Linux/commit/168c93739b657605ce7f6fc750d2b7a39d7d6a5f) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/39582291807)

- **Changes:** Build/test the shared core on Qt 5.15 as well as Qt 6, and fix the ambiguous-notification chooser on Plasma Mobile.
- **Upgrade impact:** Desktop and Plasma Mobile still use the Qt6/KF6 app. The shared-core work is not a shipped Ubuntu Touch app; source builders should select the intended Qt version and configure SQLCipher.

### cd662203 — checked publication 2026-10-20

Source: [cd662203257b9cc16c8ba26aa5911b2862f7c374](https://github.com/Busnes-app/KyPost-for-Linux/commit/cd662203257b9cc16c8ba26aa5911b2862f7c374) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/39480380439)

- **Changes:** Replace a personal relay hostname in examples/comments with neutral documentation.
- **Upgrade impact:** The relay remains the one selected by the user's pairing. No actual deployment endpoint, account or stored setting is changed by this documentation interval.

### a9dcc86c — checked publication 2026-10-20

Source: [a9dcc86c31b4e1e423f342efc694c0f16a0f8ce0](https://github.com/Busnes-app/KyPost-for-Linux/commit/a9dcc86c31b4e1e423f342efc694c0f16a0f8ce0) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/39466564345)

- **Changes:** Correct organization links in historical handoffs and plans.
- **Upgrade impact:** This documentation correction requires no application or profile migration.

### faf2a51e — checked publication 2026-10-20

Source: [faf2a51e26a0839dc8876f31e27ca0c43f634863](https://github.com/Busnes-app/KyPost-for-Linux/commit/faf2a51e26a0839dc8876f31e27ca0c43f634863) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/39405306432)

- **Changes:** Clarify standalone setup, actual capabilities, distribution policy and the difference between availability checks and verified installs.
- **Upgrade impact:** Follow the current setup/verification instructions. This interval does not install a server, alter the profile or change the chosen self-hosted Flatpak channel.

### 7fa922ec — checked publication 2026-10-19

Source: [7fa922eca432421718fe2267f80d9fd461b68ee6](https://github.com/Busnes-app/KyPost-for-Linux/commit/7fa922eca432421718fe2267f80d9fd461b68ee6) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/39239779359)

- **Changes:** Load older inbox pages in 50-message windows, preserve reachable older rows across resync and fetch metadata-only bodies on demand. Cache migration 011 records metadata-only rows.
- **Upgrade impact:** Keep the encrypted profile for migration and allow on-demand relay fetches for older bodies. No mailbox or key replacement is needed; paging depends on the relay's compatible cursor/UID behavior.

### f2702fac — checked publication 2026-10-17

Source: [f2702facfdb62158129e7d7ed10deca47e33a888](https://github.com/Busnes-app/KyPost-for-Linux/commit/f2702facfdb62158129e7d7ed10deca47e33a888) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/39075030909)

- **Changes:** Display unread counts on folders and keyword tabs, recalculated from cached mail after state changes.
- **Upgrade impact:** Counts describe the held cache, not a separately queried server-wide total. No manual profile or key migration is required.

### aa121f93 — checked publication 2026-10-17

Source: [aa121f93ffd42373a1b9f0bfaddc3449850308a8](https://github.com/Busnes-app/KyPost-for-Linux/commit/aa121f93ffd42373a1b9f0bfaddc3449850308a8) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/39068251195)

- **Changes:** Add scheduled sends, a scheduled-message list/cancel flow and lock protection. Probe relay support before sending, and include an encrypted draft copy for client-encrypted scheduled mail.
- **Upgrade impact:** An unsupported relay refuses scheduling instead of accidentally sending immediately. Keep the account key available for encrypted sends; no plaintext fallback is introduced.

### 72bb583f — checked publication 2026-10-17

Source: [72bb583f1e564ecee820a4c1b9eaf84b5342d1b6](https://github.com/Busnes-app/KyPost-for-Linux/commit/72bb583f1e564ecee820a4c1b9eaf84b5342d1b6) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/39058523860)

- **Changes:** Add message snoozing with bounded local-time presets/custom times and an unsnooze move from Snoozed to Inbox.
- **Upgrade impact:** Use a relay supporting snooze actions. Check the selected time/zone before sending; no local key replacement or manual cache migration is needed.

### 86d3641e — checked publication 2026-10-17

Source: [86d3641e7436755447601ce40073c416d83b6fef](https://github.com/Busnes-app/KyPost-for-Linux/commit/86d3641e7436755447601ce40073c416d83b6fef) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/39053687636)

- **Changes:** Resolve standard folders by the relay's special-use role, with conventional names as fallback; cache migration 010 stores the role.
- **Upgrade impact:** Keep the existing profile for automatic migration. Localized/custom Drafts or Sent folders may now resolve correctly without renaming any server mailbox.

### 75b23012 — checked publication 2026-10-17

Source: [75b230127d73d04c917518f9cc1570b7a0b38554](https://github.com/Busnes-app/KyPost-for-Linux/commit/75b230127d73d04c917518f9cc1570b7a0b38554) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/39049243066)

- **Changes:** Thread replies with the original message identifiers and exclude the primary self address from Reply All.
- **Upgrade impact:** The relay must accept the threading fields. Review recipients as usual; exclusion of all reported sending aliases is added in the later account-address update in this archive.

### 16f4ce27 — checked publication 2026-10-17

Source: [16f4ce272565c20c3813735c3c3c5d8703c1caae](https://github.com/Busnes-app/KyPost-for-Linux/commit/16f4ce272565c20c3813735c3c3c5d8703c1caae) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/39045917458)

- **Changes:** Show a link's real host and require confirmation before opening it externally.
- **Upgrade impact:** Review the destination host before accepting. No database, pairing or key migration is introduced by this reader change.

### 1a1e849f — checked publication 2026-10-17

Source: [1a1e849ffce413daf3d106a707550bec4662c512](https://github.com/Busnes-app/KyPost-for-Linux/commit/1a1e849ffce413daf3d106a707550bec4662c512) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/39020774342)

- **Changes:** Identify the accumulated client changes as version 0.4.2 in CMake/AppStream and issue intake metadata.
- **Upgrade impact:** Use the named-version summary above for the changes since earlier milestones. This version-number interval itself adds no new database migration or key format.

### b50c19de — checked publication 2026-10-16

Source: [b50c19dec397728138aafff09d332c9d4388c921](https://github.com/Busnes-app/KyPost-for-Linux/commit/b50c19dec397728138aafff09d332c9d4388c921) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/38883038194)

- **Changes:** Refresh the Android-parity inventory to distinguish shipped features from remaining work.
- **Upgrade impact:** This is documentation only; it introduces no application, profile or deployment migration.

### 316e59ad — checked publication 2026-10-14

Source: [316e59ad06580da4c9af0a8ce7f7df53b668116d](https://github.com/Busnes-app/KyPost-for-Linux/commit/316e59ad06580da4c9af0a8ce7f7df53b668116d) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/38562243250)

- **Changes:** Bind an in-person PGP QR check to the full primary fingerprint actually held by the showing device, and compute the scanned key's fingerprint locally.
- **Upgrade impact:** A device without the matching secret key presents an unverified code. Compare the fingerprint in person; a relay's claimed fingerprint alone does not establish trust. Existing GnuPG keys are retained.

### 5fae4ec7 — checked publication 2026-10-14

Source: [5fae4ec71ab8fc25eb6eaccfeba88f87175f488b](https://github.com/Busnes-app/KyPost-for-Linux/commit/5fae4ec71ab8fc25eb6eaccfeba88f87175f488b) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/38547942434)

- **Changes:** Keep mail woken from snooze at the top using the relay's wake timestamp, persisted by cache migration 009.
- **Upgrade impact:** Keep the encrypted cache for its automatic migration. Wake ordering depends on relay metadata; no manual key or mailbox migration is needed.

### 62f957ef — checked publication 2026-10-13

Source: [62f957ef95e52decf69d0a24c18aaa7dc7b9689c](https://github.com/Busnes-app/KyPost-for-Linux/commit/62f957ef95e52decf69d0a24c18aaa7dc7b9689c) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/38335338279)

- **Changes:** Move active project, release-check and channel coordinates to the current Busnes-app organization.
- **Upgrade impact:** Check repository and Flatpak remote URLs against current distribution guidance. Preserve signing trust and the existing profile; do not replace credentials or trust an unrelated old-owner endpoint as a migration shortcut.

### c97e95b5 — checked publication 2026-10-12

Source: [c97e95b5883a8bd4e9b0da99c747f1155b6d874e](https://github.com/Busnes-app/KyPost-for-Linux/commit/c97e95b5883a8bd4e9b0da99c747f1155b6d874e) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/38253764496)

- **Changes:** Add relay-side search with in-memory results and resumable plain/encrypted drafts. Replacing a reopened draft is tied to the first successful save/send.
- **Upgrade impact:** Search requires a compatible relay endpoint. Preserve the local GnuPG account key for encrypted drafts; failed key/encryption operations do not authorize plaintext fallback or deletion of the original draft.

### b1263ffe — checked publication 2026-10-12

Source: [b1263ffe69f439ddae231a17460c6bd7118a0ac0](https://github.com/Busnes-app/KyPost-for-Linux/commit/b1263ffe69f439ddae231a17460c6bd7118a0ac0) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/38224099100)

- **Changes:** Fix mobile root loading, add pull-to-refresh and connection status, and recover from long distributor-push silence with a bounded pull/refresh backstop.
- **Upgrade impact:** No manual profile migration is introduced. Polling/backstop refresh may recover missed updates; keep using the selected system distributor rather than an embedded third-party subscriber.

### 2f0be933 — checked publication 2026-10-12

Source: [2f0be9338935d3fcac05496bd31dcf0620f11fbe](https://github.com/Busnes-app/KyPost-for-Linux/commit/2f0be9338935d3fcac05496bd31dcf0620f11fbe) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/38220712629)

- **Changes:** Add sign-in MFA approval using matching digits from encrypted push or authenticated pull, with expiry, deduplication and app-lock checks.
- **Upgrade impact:** Use a relay supporting this MFA flow and unlock the app before answering. Matching the displayed number is the confirmation; this is not biometric approval and cleartext distributor challenges remain refused.

### 92dcf525 — checked publication 2026-10-12

Source: [92dcf5255bdda1f60d4ffc89e08c6c6f1eae69e5](https://github.com/Busnes-app/KyPost-for-Linux/commit/92dcf5255bdda1f60d4ffc89e08c6c6f1eae69e5) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/38215892147)

- **Changes:** Add move-to-folder and mobile folder-management flows with account/folder ownership checks.
- **Upgrade impact:** The relay must support the requested folder operation. Keep existing mailboxes; the upgrade does not rename folders or regenerate pairing credentials.

### d419fe70 — checked publication 2026-10-12

Source: [d419fe7092e32627d257800c909320edaa3f6a76](https://github.com/Busnes-app/KyPost-for-Linux/commit/d419fe7092e32627d257800c909320edaa3f6a76) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/38209776561)

- **Changes:** Recheck which pairing owns an arriving push before delivering it, including after key lookup spans an account replacement.
- **Upgrade impact:** Stale pushes are discarded rather than attributed to the new account. No re-pairing or data migration is needed for the upgrade itself.

### 45d8094c — checked publication 2026-10-12

Source: [45d8094ce82e2ba9ac58f745757c33842b95812a](https://github.com/Busnes-app/KyPost-for-Linux/commit/45d8094ce82e2ba9ac58f745757c33842b95812a) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/38206704845)

- **Changes:** Record Ubuntu Touch feasibility and the proposed shared-core route.
- **Upgrade impact:** This is research documentation; it does not ship an Ubuntu Touch application or change the desktop/mobile package.

### ba4445b7 — checked publication 2026-10-12

Source: [ba4445b74c0c8621cebf85343b8f77d2f7ce08fd](https://github.com/Busnes-app/KyPost-for-Linux/commit/ba4445b74c0c8621cebf85343b8f77d2f7ce08fd) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/38200725114)

- **Changes:** Add explicit read/unread actions with local optimistic state and rollback when the relay refuses a change.
- **Upgrade impact:** No manual data/key migration is needed. A refused relay action may restore the previous read state instead of leaving a false local success.

### 45663ac6 — checked publication 2026-10-12

Source: [45663ac608792caae37cf55ddb7148e05769ffb4](https://github.com/Busnes-app/KyPost-for-Linux/commit/45663ac608792caae37cf55ddb7148e05769ffb4) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/38195756171)

- **Changes:** Encrypt UnifiedPush payloads with RFC 8291 aes128gcm and keep the device's push key material in the secret store.
- **Upgrade impact:** Encrypted distributor delivery needs compatible relay support and registered device keys. Keep the OS keyring available; polling remains the fallback. This does not authorize accepting a cleartext MFA challenge.

### 8f62026f — checked publication 2026-10-11

Source: [8f62026fdf9ce1cedcb6252bd98f45ca306681e1](https://github.com/Busnes-app/KyPost-for-Linux/commit/8f62026fdf9ce1cedcb6252bd98f45ca306681e1) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/38135415032)

- **Changes:** Add automated OpenSSF Scorecard analysis/result publication.
- **Upgrade impact:** This repository-analysis change introduces no application or profile migration; a Scorecard result is not an independent product audit.

### 544648b1 — checked publication 2026-10-10

Source: [544648b1d7d32469ff0763bc28f641959eb52a6b](https://github.com/Busnes-app/KyPost-for-Linux/commit/544648b1d7d32469ff0763bc28f641959eb52a6b) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/38047491437)

- **Changes:** Adopt the shared Busnes product icons across launcher and packaged assets.
- **Upgrade impact:** Refresh the installed application/desktop cache to see new icons. This asset interval introduces no profile, pairing or theme-policy migration.

### 05c897a7 — checked publication 2026-09-24

Source: [05c897a790c40eb01ab6f177d99589de71b65df1](https://github.com/Busnes-app/KyPost-for-Linux/commit/05c897a790c40eb01ab6f177d99589de71b65df1) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/35984709125)

- **Changes:** Improve native OpenPGP handling: transient protected subjects/attachments and inline images, exact-byte signature verification, encrypted drafts and reopening, and confirmed/current recipient-key selection. Add complete-ring import and v3 crypto preparation.
- **Upgrade impact:** Retain GnuPG's historical keys for decryption. Drafts in client custody need the account key and cannot fall back to plaintext after encryption fails. V3 importer/vector support here does not by itself claim complete-ring enrollment was advertised or conversion-ready.

### ebcd85d7 — checked publication 2026-09-15

Source: [ebcd85d7b17fdfbb04ab52321f91a12bfe7d18ab](https://github.com/Busnes-app/KyPost-for-Linux/commit/ebcd85d7b17fdfbb04ab52321f91a12bfe7d18ab) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/34955982972)

- **Changes:** Release the 0.4.0 source milestone with corrected startup theme/icon behavior, reorganized settings, immediate interface-mode changes and persistent keyword ordering. Pairing uses the verified transport result rather than persisted endpoint announcements.
- **Upgrade impact:** Keep profile and secret-store contents. Review a certificate-change banner against the real relay before reconnecting; do not replace key material to quiet it. This milestone has an AppStream entry, not a currently observed matching Git tag/GitHub Release.

### 6d9840d6 — checked publication 2026-08-30

Source: [6d9840d68462678fd4fecd171f51388352c77e2f](https://github.com/Busnes-app/KyPost-for-Linux/commit/6d9840d68462678fd4fecd171f51388352c77e2f) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/33306581064)

- **Changes:** Add project funding metadata.
- **Upgrade impact:** This is repository metadata only; application behavior and stored formats are unchanged.

### 4f0473f7 — checked publication 2026-08-28

Source: [4f0473f77c6b9ae2ab5da1df49e85938605de2a0](https://github.com/Busnes-app/KyPost-for-Linux/commit/4f0473f77c6b9ae2ab5da1df49e85938605de2a0) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/33170232952)

- **Changes:** Sanitize untrusted HTML before seeding the composer and bound MIME traversal so oversized or hostile content cannot silently become editor markup.
- **Upgrade impact:** Expect malformed/oversized messages or seeds to be refused or limited rather than rendered. This interval does not require re-pairing or replacement of stored keys.

### 1250c657 — checked publication 2026-08-27

Source: [1250c65719a1f9463036ccc082d0510b97792e22](https://github.com/Busnes-app/KyPost-for-Linux/commit/1250c65719a1f9463036ccc082d0510b97792e22) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/33127530064)

- **Changes:** Honor the relay-published TLS pin in the pairing flow and document how re-registration establishes the anchor.
- **Upgrade impact:** A mismatched pin refuses registration; verify the relay rather than bypassing the check. Later source builds in this archive refine the anchor to the verified transport result. No database migration is introduced here.

### 2f31fa83 — checked publication 2026-08-27

Source: [2f31fa83ce671688316a9ae176ff35688c4b3916](https://github.com/Busnes-app/KyPost-for-Linux/commit/2f31fa83ce671688316a9ae176ff35688c4b3916) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/33093558658)

- **Changes:** Use Argon2id for the app-lock verifier, upgrade legacy PIN verifiers after a correct unlock, and keep memory-allocation failures from counting as wrong guesses. Strengthen database/key erasure, reopen handling, legacy-keyring cleanup and TLS pin checks.
- **Upgrade impact:** Unlock once to allow a legacy verifier upgrade; older builds cannot read the new verifier format, so avoid downgrading afterward. Keep the OS keyring available. Normal upgrades retain mail and keys; explicit wipe actions now erase the encryption key and database together.

### b2965fa3 — checked publication 2026-08-27

Source: [b2965fa320b4ee6ef1150b2b6ae4bf6fd41552b0](https://github.com/Busnes-app/KyPost-for-Linux/commit/b2965fa320b4ee6ef1150b2b6ae4bf6fd41552b0) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/33033456254)

- **Changes:** Include interrupted encryption-migration copies in wipe paths, correctly quote profile paths containing apostrophes during encryption, and improve pairing-persistence error reporting and UI wording.
- **Upgrade impact:** Preserve profile/keyring state during a normal upgrade. A profile whose path previously prevented encryption can now complete conversion; check the encryption result. Wipe actions remain deliberately destructive and now account for leftover copies.

### d1049b35 — checked publication 2026-08-27

Source: [d1049b357d32e0f42474df12d6ed49a405fd926d](https://github.com/Busnes-app/KyPost-for-Linux/commit/d1049b357d32e0f42474df12d6ed49a405fd926d) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/33025333747)

- **Changes:** Correct the security policy's disclosure timeline to describe the actual process.
- **Upgrade impact:** No application update procedure or data migration is introduced by this policy-only interval.

### 0cbad895 — checked publication 2026-08-26

Source: [0cbad8953f69b8308cfcd3bf6f6194d8ceab4c1d](https://github.com/Busnes-app/KyPost-for-Linux/commit/0cbad8953f69b8308cfcd3bf6f6194d8ceab4c1d) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/32994028332)

- **Changes:** Add structured bug/feature intake and a repository security-reporting policy.
- **Upgrade impact:** Use the documented reporting channels. This interval changes project guidance without an application or profile migration.

### fab1ace6 — checked publication 2026-08-26

Source: [fab1ace67599b3f2b4fd523b61263e3470c59177](https://github.com/Busnes-app/KyPost-for-Linux/commit/fab1ace67599b3f2b4fd523b61263e3470c59177) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/32935620434)

- **Changes:** Show the installed version and newer-release information from the paired relay, with an update notice/toast that survives the lock screen and rejects malformed version claims.
- **Upgrade impact:** The notice does not install updates; continue using the signed Flatpak remote. A relay without release metadata cannot establish that the client is current. No profile-format migration is added here.

### e1a1a9c0 — checked publication 2026-08-25

Source: [e1a1a9c0a2e6544a48eef2ad5b42f1ed0cd5f993](https://github.com/Busnes-app/KyPost-for-Linux/commit/e1a1a9c0a2e6544a48eef2ad5b42f1ed0cd5f993) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/32881992363)

- **Changes:** Render mail according to the relay's parsed HTML/plain classification rather than guessing from text, and persist that classification with cache migration 007.
- **Upgrade impact:** Keep the encrypted cache for its automatic migration. Some messages previously guessed to be HTML now display as plain text; this is intentional. No key replacement is needed.

### fbc404c5 — checked publication 2026-08-25

Source: [fbc404c5bd2947c010d2d02f4efb1bb7c47ce02c](https://github.com/Busnes-app/KyPost-for-Linux/commit/fbc404c5bd2947c010d2d02f4efb1bb7c47ce02c) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/32814240284)

- **Changes:** Document the working signed channel and the separate limitation that standalone bundle installs have no configured update origin.
- **Upgrade impact:** Install through the documented remote for ongoing updates. A downloaded bundle alone does not establish an updating, verified remote; no application data migration occurs in this documentation interval.

### 0e070948 — checked publication 2026-08-24

Source: [0e070948f6343bb2a2bf452bc2a51f572ad0ea5b](https://github.com/Busnes-app/KyPost-for-Linux/commit/0e070948f6343bb2a2bf452bc2a51f572ad0ea5b) · [Publication evidence](https://github.com/Busnes-app/KyPost-for-Linux/actions/runs/32763177682)

- **Changes:** First observed signed-channel publication: relay-only desktop/mobile mail, contacts, device pairing, local OpenPGP through GnuPG, and SQLCipher profile encryption are delivered for x86_64 and aarch64.
- **Upgrade impact:** Preserve the profile, OS secret store and GnuPG keyring. Existing plaintext/old-application-ID profiles are migrated on launch; keep recovery copies until the encrypted profile opens successfully. Use the signed remote for updates.
