## 8. Known live-system gotchas

- **Re-registration silently 401s once the pairing token expires.** Token
  rotation after pairing never reaches the server (latent, unfixed
  server-side). Don't re-register on every launch and assume it worked —
  handle the 401 explicitly.
  **Handled 2026-07-26:** both `reregisterIfPaired()` call sites in
  `main.cpp` go through a `reregisterAndReport` lambda that inspects the
  `std::optional<NativeRegistrationResult>` and sets
  `PairingController::reregistrationRejected`, which both QML roots bind to
  a persistent banner (`components/StatusBanner.qml`). Before that, both
  sites discarded the result and the only symptom was push silently
  stopping behind a green "Paired" badge.
  **Superseded 2026-11-04 (owner answer Q4):** the token is single-use and
  expires in 90 s, so re-registering with it never worked. An endpoint
  rotation now goes to `POST /api/notifications/native/refresh`
  (`NativeRegistrationClient::refreshPushEndpoint`) under the device's own
  credential and the pairing's pin, keeping its push keys; only a 404 (a
  relay without the route) falls back to re-registering, and a 401 raises
  the banner.
- **The live test relay sits behind Cloudflare** (its bare apex domain → 530) and
  needs a real, non-default User-Agent set on QNAM for every request from
  day one — a bare/default UA gets blocked. Any non-default product token
  works; the version inside it is not part of the rule, so bumping
  `KYPOST_VERSION` does not affect access.
- **Cloudflare rotates the TLS leaf every ~90 days with a NEW KEY, so the
  TLS pin is anchored to the ISSUER, not the leaf.** Measured 2026-08-24:
  the leaf (CN = the relay's apex domain) was valid 2026-07-20 → 2026-10-18, while its
  issuer (Google Trust Services `WE1`) runs to 2029-02-20; both edge IPs
  served the same key, so this is rotation, not per-PoP variance. A
  leaf-SPKI pin therefore fired the "server is being impersonated" banner
  roughly quarterly with no attacker involved, and the only remedy on
  offer was a "reconnect" button — i.e. it was training users to click
  through the one dialog that exists to stop a real impersonation.
  `HttpClient::pinnedSpkiFromChain()` now pins `chain[1]`, guarded by a
  check that it really did issue `chain[0]` so a reordered chain cannot
  silently anchor to the root. That check is the issuer's SIGNATURE on the
  leaf (OpenSSL `X509_verify`), not the issuer name: the chain is the one the
  server sent, so a proxy with a locally trusted CA can put the real,
  same-named issuer at index 1 while OpenSSL validates through its own. Two things this does NOT do: catch
  mis-issuance by that same CA, and protect the Cloudflare↔origin leg —
  Cloudflare terminates TLS, so the pinned key is Cloudflare's and the
  plaintext is visible to it regardless. Devices paired before the change
  carry a leaf pin, which is still accepted; those get exactly one banner
  at the next rotation, and Reconnect re-anchors them to the issuer.
- **Deployment lag.** The backend deploys via a separate Docker pipeline on
  a remote host; a commit landing in the backend repo does not mean it is
  live yet. Verify the relevant backend commits are actually deployed to
  the live relay before running any live end-to-end test — this has
  previously produced a "committed but 404s live" window.
- **The Flatpak pipeline was red from its first run (2026-07-26) until
  2026-08-22 — 40 consecutive failures, never once green.** Four independent
  faults, stacked, each only reachable once the one above it was fixed:
  1. `appstreamcli compose` could not read the scalable icon, because
     ubuntu-24.04's appstream 1.0.2 decodes via gdk-pixbuf and the runner had
     no librsvg loader. Fixed by installing `librsvg2-common`.
  2. `flatpak build-finish` rejected `--socket=pipewire`; that socket type
     needs flatpak 1.15.4 and the runner has 1.14.6. Now spelled
     `--filesystem=xdg-run/pipewire-0`, which is the same grant and works on
     every version.
  3. **A real defect in the shipped artifact**: qtkeychain and zxing-cpp
     resolved `CMAKE_INSTALL_LIBDIR` to `lib64`, but a flatpak's linker path
     is `/app/lib`. Any bundle this workflow had published would have failed
     to launch anywhere. Both modules now pass `-DCMAKE_INSTALL_LIBDIR=lib`.
  4. The launch smoke test had no D-Bus session bus, which
     `KDBusService(Unique)` requires. Now wrapped in `dbus-run-session`.

  Two lessons worth more than the four fixes. **A permanently-red job hides
  everything behind it**: the smoke test that caught fault 3 — a bug in what
  users would have installed — had never executed once. And **when a tool
  reports an issue name with no detail, make it talk before theorising**:
  `appstreamcli compose` is invoked by flatpak-builder without
  `--print-report`, so for a month the log said `file-read-error` and nothing
  else. A failure-only diagnostic step that re-runs compose with
  `--print-report=full` now lives in the workflow; it named the icon in one
  run. Do not delete it.

  Build success alone does not establish publication. Check the actual
  `Publish OSTree repo to gh-pages`/release-attachment step results, then verify
  the live channel/signature as described in docs/DISTRIBUTION.md. Publication
  needs the configured signing key; preserve that key rather than replacing
  it to repair an unrelated build failure.

- **The Secret Service costs ~25 s on its first call when a collection is
  locked.** Measured on a live gnome-keyring, 2026-08-22: `QKeychain::Job`
  `start()` returns instantly, the first `QEventLoop::exec()` blocks for
  ~25.0 s (Qt's default D-Bus call timeout), and `finished` is then never
  emitted at all. Later calls in the same process are instant. Two
  consequences worth remembering: a first-run test against a real keyring
  legitimately takes ~25 s and is not hung, and no `QEventLoop` timer can
  shorten that window because the thread is not processing events during it.
  `SecureStoreKeychain` bounds it; see AGENTS.md §6f.
- **Never put a version on a Qt QML import.** Qt shares a type's property
  cache across files, so one `import QtQuick 2.15` file with a DragHandler made
  Kirigami's DrawerHandle (needs `DragAxis.activeValue`, 6.5) fail to compile
  in 14 of 20 mobile launches ("Type Kirigami.GlobalDrawer unavailable"),
  host and Flatpak runtime alike, depending on load order. Measured
  2026-10-11; `QmlPropertyLint` gate 3 now rejects versioned Qt imports.
- **Never `Kirigami.Page`; the shell draws its own chrome.** Kirigami paints
  pages and title bars from the platform palette, and a Window-level
  `Kirigami.Theme` override does not reach items, so the app's light-on-dark
  text landed on light grey (found 2026-10-12). AppShell sets
  `globalToolBar.style: None` and draws AppHeader/SubHeader from Theme tokens;
  `components/ThemedPage.qml` remains for anything that must be a page.
  `tst_MobileFit` guards it.
- **A copy of account data in QML must be re-read on `Pairing.pairingChanged`.**
  An account replacement purges the cache on disk, but a list or map copied
  out of a controller (`notificationHistory()`, `mailFolders()`,
  `allKeywordSettings()`, `findByMessageId()`, `contactAt()`, the PGP QR code)
  lives as long as its component, and AppShell keeps Settings, the folder
  drawer and the detail pane alive. Notification history showed the previous
  account's subjects that way (found 2026-10-12). Clear the copy, then re-read
  it; `tst_ConnectionStatus` guards the history.
- **CI Pipline Failes** Before commiting any change check the CI pipline code.
  EVERY Push to main not ment to fix the CI pipeline has broken the CI pipeline.

- **One root, adaptive by width (2026-10-20).** `app/qml/AppShell.qml` replaced
  the launch-time DesktopRoot/MobileRoot pair. `utils/layout.js` owns the size
  classes: bottom bar below 600px, left rail from 600, list | detail at 0.4
  from 840 (Android's layout-w600dp / list-detail). `General.isDesktopMode`
  no longer picks a layout; it only picks platform behaviour (tray, pop-out
  windows, window-visibility vs app-state locking). `tst_Breakpoints` guards
  the classes; tests that need root wiring read `qrc:/qml/AppShell.qml`.
- **Look like Android, and prove it with screenshots.** The UI follows
  kypost-android `origin/main` (store shots, `res/layout*/`, `AppTheme.kt`):
  AppHeader, Card for every panel, Chip for filters, bundled outline icons
  (lucide, ISC, stroke 1.75; council round 2 replaced the filled Material
  set) in `app/qml/icons/` through MaterialIcon/IconButton, never theme icon
  names and never a filled glyph.
- **The suite shell rules win over Android where they differ (council round
  1, 2026-11-01).** AppHeader is the logo and an ink text wordmark (`brandName`) with
  nothing under it; the page name is a separate sentence-case title
  (`headerPlace`). NavBar sits on `Theme.bg` with a hairline, outline
  `nav-*.svg` icons and an accent-soft pill on the current item. Labels are
  sentence case, never all caps or tracked. Selection is `Theme.accentSoft`
  plus a 3px accent bar, never an accent fill; accent dots mark status or
  unread only, never chips. Cards are flat with a 1px line, no shadow. Never
  accent text on accent-soft: use `Theme.inkStrong`. The mail list is flat
  rows with hairlines, about 72px (64 on a phone). Folder names come from
  `standardFolderDisplayName()` ("INBOX" shows as "Inbox"). After a UI change
  run `scripts/screenshots.sh` (offscreen, fixture data from Android's demo
  mailbox in `tests/screenshots/`, mobile 360x720 and desktop 1280x800,
  the build's Heather or Busnes, light and dark) and look at `build-shots/compare.html` beside the
  Android shots before calling it done.
