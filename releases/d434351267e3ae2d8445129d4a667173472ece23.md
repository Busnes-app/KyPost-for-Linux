# KyPost source d434351267e3

Source: https://github.com/Busnes-app/KyPost-for-Linux/commit/d434351267e3ae2d8445129d4a667173472ece23

[Full release history](https://github.com/Busnes-app/KyPost-for-Linux/blob/d434351267e3ae2d8445129d4a667173472ece23/CHANGELOG.md)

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
