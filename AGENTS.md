# KyPost — Linux Qt Client

## 1. Project identity

KyPost is a **relay-only** Qt/C++/QML email client: there is no IMAP or
SMTP anywhere on-device, and the paired KyPost relay is the sole
transport for mail, contacts, and push. The app (`app/`) targets
**Qt6/Kirigami KF6 only** across two surfaces from one codebase — **Linux
Desktop** (KDE Plasma primary, packaged as a Flatpak) and **KDE Mobile**
(Plasma Mobile, same Flatpak, mobile UI root). **Ubuntu Touch (Lomiri)** gets
a separate Qt 5.15 app that shares `core/`, so `core/` builds and passes its
tests on both Qt 5.15 and Qt 6 (Section 5). The Qt 6 and Ubuntu Touch apps
share one look, matching Android. It is the fourth sibling client after
the Android app (`~/git/busnes.app/kypost-android`) and the SwiftUI macOS/iOS
app (`~/git/busnes.app/kypost-for-Mac`); the relay is
`~/git/busnes.app/kypost-server`. **This file and `docs/PARITY.md` describe
what exists today.**

## 2. Repo layout map

Terse repository layout map (see `docs/ARCHITECTURE.md` for component boundaries):

```
core/       — libkypostcore: models/net/db/stores/domain/theme/version, QtCore+Network+Sql only
app/        — main.cpp, push/ (KUnifiedPush glue, Qt6-only), platform/ (SecureStore backends), qml/ (AppShell root, pages, components, icons/)
tests/      — QtTest, stubbed HttpClient; ctest-driven. tests/qml/ is the QML suite (QmlTests); tests/guards.tsv is the security-guard manifest (§5a)
packaging/  — brand/ (both ky-ui brand configs; KY_BRAND picks one), flatpak/ (manifest, desktop/metainfo/notifyrc templates, icons), dbus/ (session D-Bus activation .service), click/ (empty .gitkeep placeholder — the Ubuntu Touch app does not exist yet, there is no Clickable manifest)
fuzz/       — libFuzzer targets (-DKYPOST_FUZZ=ON, clang only) and their seed corpora; CI's `fuzz` job runs them on every non-draft PR
po/         — gettext catalogs
scripts/    — build-sqlcipher.sh, verify-guards.sh, verify-version.sh, release-notes.py, verify-pgp-against-relay.sh
docs/       — local tooling/setup notes (see docs/SETUP.md); docs/PARITY.md is the authoritative Android-parity matrix; docs/THREADING.md records the async-controller constraints; docs/STRONG-CRYPTO.md is the key-strength profile (§6k); docs/ASSURANCE-CASE.md is the security argument (a change that moves a trust boundary or a cited path updates it in the same PR); docs/VERIFYING-RELEASES.md is the user-facing signature check (its commands and outputs are from a dated run against a real release); docs/KYCALENDAR-RSVP.md is the owned copy of the KyCalendar RSVP wire contract
```

## 3. Build instructions

The Flatpak Go module cache lives inside the build tree; keep `GOFLAGS=-modcacherw`
so flatpak-builder can remove extracted module directories during cleanup.

The app build requires Go 1.27+ with CGO and Qt6/KF6:

```sh
cmake -B build -S . -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
ctest --test-dir build
```

A change is not verified until this builds cleanly and `ctest` is green.

Release/workflow changes also run `python3 -B -m unittest discover -s scripts -p
test_release_notes.py` and `python3 scripts/release-notes.py --base origin/main`
after fetching the target. `CHANGELOG.md` owns named and source-build notes.
Every main update replaces Current source changes/upgrade impact, including docs
updates (changes only under `.github/` are exempt); archive the previous shipped
summary under its known commit. New tags also need their exact version section.
CI fetches two commits and compares against the tested commit's first parent.
Publication prepares notes before signing, binds tagged output to its commit, and
publishes current/per-source notes on the channel. Review factual accuracy
separately from the text gate.

`core/` and `tests/core` alone, on Qt 5.15 (the shared core of the Ubuntu
Touch app). Drop `-DQT_DIR` to get Qt 6 if both are installed; configure prints
`kypostcore: Qt <version>`. CI's `core-qt5` job runs this on stock Ubuntu 26.04:

```sh
cmake -B build-qt5 -S . -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DKYPOST_CORE_ONLY=ON \
  -DQT_DIR=/usr/lib/cmake/Qt5 -DKYPOST_SQLCIPHER_ROOT=/tmp/sqlcipher
cmake --build build-qt5
ctest --test-dir build-qt5 --output-on-failure
```

A change to `core/` or `tests/core` is not verified until both builds pass.
`KYPOST_CORE_ONLY` never builds `app/`, `po/` or an app/QML test, and without
it the build is always Qt 6.

`RelWithDebInfo` is part of the command, not decoration: the hardening flags
in `CMakeLists.txt` include `_FORTIFY_SOURCE=3`, which does nothing without
`-O`. A build with no configuration verifies unfortified code. Use
`-DCMAKE_BUILD_TYPE=Debug -DKYPOST_SANITIZE=ON` for the sanitizer build, which
CI runs as a parallel leg over the same tree.

**Add `-DKYPOST_SQLCIPHER_ROOT=...` before believing a green `ctest`.** Without
it, configure prints `SQLCipher: not configured` and the encryption tests
`QSKIP` rather than fail — so the suite goes green having never exercised the
at-rest encryption path, and `scripts/verify-guards.sh` reports the guards on
that path as `NOT RUN`. `./scripts/build-sqlcipher.sh /tmp/sqlcipher` builds one
with the SONAME and the column-metadata flag §6h requires; both CI and the
Flatpak manifest do exactly this.

`ctest` covers both the C++ tests and the QML suite (`QmlTests`, Qt Quick
Test, added 2026-07-26 — see `tests/qml/`). The QML tests run against fake
`com.kysecurity.mail` singletons (`tests/qml/FakeSingletons.h`) and load their
components from the shipped `app/qml/qml.qrc`, so a component missing from
the resource bundle fails there rather than at runtime.

`ShellTests` and `ShellTestsScaled` load the whole AppShell under a
resident-memory limit (`KYPOST_RSS_LIMIT_MB`): 800 MB, or 1600 MB in the
sanitizer build, where the same suite measures 785-860 MB against about 230 MB
normally. A shell test that opens a message starts WebEngine, which takes the
sanitizer build past that limit, so it goes in `tests/shell-reader/`
(`ShellReaderTests`, its own process), not `tests/shell/`. Keep both limits.

`ProtectedImageHandlerTest` also runs real WebEngine pages. Inside a Flatpak
build, its CTest environment points at the BaseApp's `/app` resources and
disables the nested Chromium sandbox, whose portal requires an installed app.
This applies only to that test inside the build sandbox, never to the shipped
application or native tests.

`fuzz/MimeBodyReaderFuzzer` fuzzes `readMimeBody()`, the parser of decrypted,
sender-controlled MIME. A change to `core/pgp/MimeBodyReader.cpp` runs it
locally (commands in `fuzz/CMakeLists.txt`). A crash input stays in
`fuzz/corpus/mime/` as a seed with a matching `MimeBodyReaderTest` case, so it
keeps being replayed after the fix.

## 5. Qt version rules

`app/` is Qt6/KF6 only; `core/` is shared with the Qt 5.15 Ubuntu Touch app
(Section 1 and the locked decision in Section 4). There is no KF5/KF6
divergence to guard against: KF is never used in `core/`.

- **`core/` builds and passes its tests on Qt 5.15 and Qt 6 from one
  source.** A Qt 6-only API in `core/` or `tests/core` needs a
  Qt 5.15-compatible form, or a `#if QT_VERSION` guard where no common API
  exists (today only `MimeBodyReader.cpp`'s charset decoder). Typical traps:
  `QByteArray::operator[]` with a `qsizetype` index is ambiguous on Qt 5 (use
  `at()`), `std::min` of `qsizetype` and Qt 5's `int` `size()` does not deduce,
  a test-data type needs `Q_DECLARE_METATYPE`, and Qt 6 headers pull in
  includes Qt 5 needs spelled out. The `core-qt5` CI job is the proof, not a
  grep. `core/` stays on C++20: resolute's gcc compiles Qt 5.15 headers under
  it.

- `core/`'s **QtCore/QtNetwork/QtSql-only boundary** is the rule most likely
  to be accidentally violated in a single commit: nothing in `core/` may
  pull in QtDBus, QtGui/QtQuick, KUnifiedPush, KNotifications, KF6::I18n, or
  any Lomiri glue. That code belongs in `app/`. Check `core/`'s own
  CMakeLists/includes before adding a dependency there.
  - Practical consequence seen in the PGP work: user-facing strings cannot
    live in `core/`, because `i18n()` needs KF6::I18n. The *decision* stays
    in core (`core/domain/PgpMessageState.h`); its *wording* lives in
    `app/mail/PgpMessagePresentation.h`.
  - **`core/` links OpenSSL, Argon2, GPGME and the Go crypto c-archive PRIVATE; no type
    from any of them appears in a public header**: OpenSSL's libcrypto
    (>= 3.2 for `OSSL_HPKE_*`, so neither CI job runs on noble's 3.0;
    `core/security/CredentialCipher.cpp` — Qt exposes no AEAD anywhere in
    its public API, and hand-rolling encrypt-then-MAC would be worse than
    linking what Qt already links for TLS), libargon2 (the memory-hard KDF
    behind the same seal), and gpgme — **the C API, never the `gpgmepp` C++
    wrapper**, which broke CI: KDE neon's `libgpgmepp-dev` wants gpgme >= 2.0
    while Ubuntu noble carried 1.x, and CI then layered both archives. SQLCipher is linked PUBLIC and only when `KYPOST_SQLCIPHER_ROOT` is set;
    §6h is why it cannot be an ordinary distro package. Spec A Q6 authorizes
    the Go archive; see `core/pgp/gobridge/AGENTS.md` before changing it. `org.kde.Platform` ships libssl, so the
    Flatpak needs no module for it; libargon2, sqlcipher, qtkeychain,
    zxing-cpp and kunifiedpush are all built from source in the manifest.

### 5a. A guard is not proven until removing it turns a test red

`scripts/verify-guards.sh` does that for every guard in `tests/guards.tsv`:
neutralises one at a time, requires the named test to fail, and puts the file
back. Run it after touching anything in the table, and add an entry when you
add a guard whose failure means reading somebody else's mail, sending
plaintext, or handing a message to the wrong account.

It exists because doing this by hand is unreliable in a specific way. Twice on
2026-08-23 a hand-applied neutralisation did not match the source -- once
because the replacement ignored an if-init-statement -- so nothing was
neutralised, the test passed, and the guard went into a commit message as
"proven by neutralisation" having proven nothing. A neutralisation that cannot
be applied is indistinguishable from a passing test unless something checks,
so the script checks: an absent or ambiguous search line is a FAILURE, and so
is a replacement that leaves the bytes unchanged.

Search lines are matched WHOLE, indentation included. A deeper-indented copy
of the same statement is a different guard, and substring matching reported
the two as one ambiguous entry.

A test that SKIPPED is reported as `NOT RUN`, not as proven and not as still
green. QtTest exits 0 for a skip, so a build without SQLCipher — which skips
the whole migration case in `initTestCase()` — looked exactly like a guard
that had been removed without the test noticing. It counts against the run
either way: a guard this build cannot speak to is a guard nobody has checked.

The first run found two real things, which is the argument for having it:
`oneMissingRecipientKeyFailsTheWholeMessage` proved only the pre-flight key
lookup and stayed green when the post-encryption `invalid_recipients` check was
removed -- a second, uncovered branch, then tested with an expired key.
The 2026-09-15 key-usability preflight now catches that expired key first,
so its post-operation mutation is explicitly unproven in the manifest; the
post-operation check remains defense in depth. And the
decrypt path's `stillCurrent` check cannot be proven from outside at all,
because the read-time guard already refuses to hand the plaintext out; that is
recorded in the manifest rather than papered over.

The PIN field's Component.onCompleted focus is also not listed: the lock
regression still passes without it because onVisibleChanged focuses the PIN
field too. Keep both production paths; that test proves the effective focus
contract, not each handler independently.

## 6. Ponytail, lazy senior dev mode

Use the smallest correct change.

1. Reuse what already exists.
2. Prefer stdlib and native platform APIs.
3. Add dependencies only when they remove meaningful code.
4. Fix shared root causes, not one caller.
5. If a shortcut has a limit, mark it with `ponytail:` and name the upgrade path.

Non-trivial logic must include one runnable check (unit test or minimal self-check).

## 7. DOX framework

### Core Contract

- AGENTS.md files are binding contracts for their subtree.
- Read from root to nearest AGENTS.md before editing.
- The nearest AGENTS.md controls local details; parent docs keep global rules.

### Update After Editing

- Run a DOX pass for every meaningful change.
- Update nearest owning AGENTS.md when behavior, responsibilities, or verification changes.
- Keep Child DOX Index entries current and delete stale rules.

- Keep this root file under 16 KB; put new detail in the child doc that owns it.
### User Preferences

- Best-effort 90-second keyword refresh policy (foreground cadence; background catch-up on resume).
- Relay-only: never add IMAP/SMTP client code.
- DOX hierarchy scope is app-only.

### Child DOX Index

- `docs/AGENTS.md` — mdBook manual, chapter ownership and documentation checks.
- `docs/agents/AGENTS.md` - ownership and index for detailed agent guidance; read before changing files under `docs/agents/`.
- `core/pgp/gobridge/AGENTS.md` — Go C ABI, crypto limits, source builds and shared fixtures.


- `docs/agents/client-contracts.md` - locked product, security, crypto, synchronization and storage decisions; read before changing client behavior or protocols.
- `docs/agents/live-system-gotchas.md` - known live-system operational constraints; read before changing related integrations.
## Product name

`-DKY_BRAND=krotri` (default, hosted: **Krotri Mail**, Heather, legal links, built-in
`mail.krotri.app`) or `ky` (self-hosted: **KyPost**, Busnes). Everything the brand picks
comes from `packaging/brand/brand.cmake` (vendored ky-ui `brand-krotri.json` and
`brand.json`; refresh steps in the file): `KY_BRAND_*` compile definitions for `core/`
and `app/`, the `.in` desktop entry, metainfo, notifyrc and Flatpak page, the icon set,
and QML's `brand*` properties (`app/Brand.h`). Never write a product name in a string: use a
`%N` with `KY_BRAND_NAME`/`brandName`. Identifiers never change with the brand
(`com.kysecurity.mail`, `kypost`, `kypost://`, `KyPost.notifyrc`,
`setApplicationName("mail")`, PRODID); ctest `BrandIdentity` pins them. New encrypted mail
uses the brand's outer subject; recognise the placeholder with
`isOuterPlaceholderSubject()`, which accepts both brands' and the legacy one.
A brand change is verified by building and running `ctest` for both values.

## Product icon

`packaging/flatpak/icons-krotri/` holds Krotri's icon (krotri-site `assets/icons/mail.svg`);
`packaging/flatpak/icons/` holds Ky's Systems stamp, from the master in `../Busnes.app-site`.
Regenerate the PNG sizes from the SVG and keep the file names.

## CI merge gate

- Merge gate `build (x86_64, ubuntu-24.04)` requires both Flatpak builds and all native CI suites on pull requests and merge-queue candidates.
