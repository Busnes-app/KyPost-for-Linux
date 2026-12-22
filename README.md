# KyPost for Linux

<p align="center">
  <img src="kypost.png" alt="KyPost" width="160" height="160">
</p>

[![OpenSSF Best Practices](https://www.bestpractices.dev/projects/15929/badge)](https://www.bestpractices.dev/projects/15929)
[![OpenSSF Scorecard](https://api.scorecard.dev/projects/github.com/Busnes-app/KyPost-for-Linux/badge)](https://scorecard.dev/viewer/?uri=github.com/Busnes-app/KyPost-for-Linux)

A relay-only email client for Linux desktops and phones, built with Qt6/Kirigami. One source
builds two brands: **Krotri Mail** for the hosted service (the default) and **KyPost** for a
server you run yourself; see [Brand](docs/BUILDING.md#brand).

## What is this?

KyPost is the Linux desktop and KDE Mobile client for a relay-based mail service. It does not
use IMAP or SMTP. The KyPost relay backend carries all mail, contact, and push-notification
traffic. One codebase targets two layouts:

- **Desktop** — KDE Plasma and GNOME on Wayland or X11, packaged as a Flatpak, with a 3-column
  sidebar, list, and detail layout.
- **Phone** — Plasma Mobile and Phosh, the same Flatpak, with a bottom-tab layout from 360 pixels
  wide.

KyPost is a sibling client to [KyPost for Android](https://github.com/Busnes-app/KyPost-for-Android)
and [KyPost for macOS and iOS](https://github.com/Busnes-app/KyPost-for-Mac). All three clients
use the same Go relay backend.

## Standalone client setup

The hosted build signs in at `mail.krotri.app` and needs no server of your own; it
can also use one ("Use a self-hosted server"). For your own server,
the client needs a separate [KyPost server](https://github.com/Busnes-app/KyPost-Server)
over HTTPS and an everyday mailbox account. It cannot use IMAP/SMTP directly. Install the
server first, configure its mail service, then build this client or install from its signed Flatpak remote.

Launch KyPost, generate a device pairing link in the server’s web security settings, paste
it into the client and confirm the server. Check mail access and a controlled send/reply.
UnifiedPush is optional; polling remains available. PGP key enrollment is a separate step
and requires the account’s key/recovery material. Preserve your profile, OS keyring and
GnuPG keyring on updates. See [setup](docs/SETUP.md) and [manual testing](TESTING.md).

## Installing

Read the [release notes](CHANGELOG.md) before upgrading. They cover named versions
and the rolling channel's source builds, with profile/keyring compatibility and
relay requirements. Future channel publications also provide
[current notes](https://busnes-app.github.io/KyPost-for-Linux/release-notes.md)
and per-source notes; verify the package signature as described below.

> **Available channel (checked 2026-10-20):** GitHub release `v0.4.2`, the
> `gh-pages` branch and the public `.flatpakrepo` endpoint exist (HTTP 200).
> Install from the signed remote below for updates. This availability check is not
> a fresh installation or signer-verification result; follow
> [distribution verification](docs/DISTRIBUTION.md) before relying on the package.

KyPost has its own signed Flatpak remote:

```sh
flatpak remote-add --if-not-exists flathub https://flathub.org/repo/flathub.flatpakrepo
flatpak remote-add --if-not-exists kypost https://busnes-app.github.io/KyPost-for-Linux/kypost.flatpakrepo
flatpak install kypost com.kysecurity.mail
```

The normal `flatpak update` command then installs new versions. The Flathub remote supplies the
`org.kde.Platform//6.11` runtime. KyPost uses its own distribution channel rather than a Flathub listing. Each
[release](https://github.com/Busnes-app/KyPost-for-Linux/releases) also attaches a
single-file `.flatpak` bundle, but a bundle gives you no automatic updates. For more
information, see [Distribution](docs/DISTRIBUTION.md).

## Documentation

- [User manual](https://busnes.app/manuals/kypost-linux/) ([Markdown sources](docs/src/introduction.md)) — build and check locally with `mdbook build docs` and `python3 docs/check-links.py`, then open `docs/book/index.html`. The documentation workflow also uploads a `documentation-book` artifact.
- [Features](docs/FEATURES.md) — mail, folders, contacts, PGP, push, security, themes, pairing and localization. <a id="features"></a>
- [Building](docs/BUILDING.md) — native build and dependencies, SQLCipher encryption at rest, the Qt 5.15 core-only build and the Flatpak. <a id="building"></a><a id="encryption-at-rest-needs-sqlcipher"></a><a id="core-only-on-qt-515"></a><a id="flatpak"></a>
- [Architecture](docs/ARCHITECTURE.md) — the source layout, the `core/` boundary and the design records. <a id="architecture"></a>
- [Distribution](docs/DISTRIBUTION.md) — the self-hosted signed Flatpak channel.
- [Strong cryptography](docs/STRONG-CRYPTO.md) — the keys KyPost selects or accepts, and their minimums.
- [Assurance case](docs/ASSURANCE-CASE.md) — the threat model, the trust boundaries and the argument that the security requirements are met.
- [Verifying releases](docs/VERIFYING-RELEASES.md) — how to check the Flatpak signing key, the remote and a release bundle.
- [Calendar RSVP](docs/KYCALENDAR-RSVP.md) — wire contract for answering invitations through KyCalendar and the mail fallback.
- [Threading](docs/THREADING.md) — how message threads are grouped and displayed.
- [Android parity](docs/PARITY.md) — which Android features the Linux client has.
- [Manual testing](TESTING.md) — the human verification checklist.
- [Contributing](CONTRIBUTING.md) — how to propose a change and what it must pass.
- [Security policy](SECURITY.md) — how to report a vulnerability privately.
- [Release notes](CHANGELOG.md) — what changed in each release, and its upgrade impact.

## License

MIT, developed by Busnes.app — see [LICENSE.txt](LICENSE.txt).

[![OctoCounts](https://api.octocounts.com/badge/Busnes-app/KyPost-for-Linux/branch/main)](https://octocounts.com/github/Busnes-app/KyPost-for-Linux/tree/main)
