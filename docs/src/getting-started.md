# Getting started

## Install

Use the signed Flatpak remote or the source-build instructions in the product reference. Keep your OS keyring and GnuPG keyring available. Source builds need the documented Qt/KDE, SQLCipher and GPGME dependencies.

## Pair

In Krotri Mail, choose "Continue with Krotri Account" to sign in with your browser. If you run your own server, choose "Use a self-hosted server" and enter its https address; its page opens in your browser. With the self-hosted KyPost build, open your own KyPost server. Use an everyday mailbox account to generate a native-device pairing link. Paste it into the app or open its `kypost://` link, confirm the server identity and check the inbox. Test a controlled send and reply.

UnifiedPush is optional; polling remains available. Client-held PGP enrollment is a separate operation and requires the account's key and recovery material. Preserve the local profile and GnuPG keys when updating.
