# Everyday tasks

## Mail and contacts

Browse folders and keyword tabs, compose mail, add attachments, and use reply and forward actions. Contacts can be edited offline and their changes queued for sync. Verify the result on the server when reconnecting.

## OpenPGP

Classical keys use your GnuPG keyring and `gpg-agent`; hardware tokens retain their usual behavior. In the Flatpak, a computer without a running GnuPG agent has no keyring the app could use, so the key is stored in the app's own folder, `~/.var/app/com.kysecurity.mail/.gnupg`. It is not encrypted there if it has no passphrase, which is normal for an enrolled key, and any program that runs as the same user can read it. The other packages store keys in `~/.gnupg` with the same protection. Other users of the computer can't read the folder: the app closes it and adds no key if it can't. Other Flatpak apps can't read it by default, only if you give them access to that folder or your home folder. OpenPGP v6 and post-quantum keys use binary entries in the OS secret store. Keep both keyrings when updating or moving the profile. Enrollment shows a code to compare in webmail and only succeeds after the whole keyring is saved and read back. Locally encrypted sends require usable keys for all recipients and do not silently downgrade to plaintext. Preserve retired keys needed for older messages.

**Remove pairing** keeps the account's mail key on this computer unless you tick **Also remove this account's mail key from this computer**. Pairing another account asks the same question. Tick it only if no other program needs the key: mail encrypted with it can't be read here afterwards. A key that was already in GnuPG before you enrolled is yours and isn't offered. In the Flatpak, when the computer runs a GnuPG agent, the key in GnuPG isn't offered either: the app can't see your own keyring and so can't tell whether one of your keys uses the same private key. Delete it there yourself if you want it gone, for example with Kleopatra or `gpg --delete-secret-keys`. If the key can't be removed, Settings → Connection shows **Try again** until it has worked. A v6 or post-quantum key that stays is used only for the account it was enrolled for.

## Notifications

A UnifiedPush distributor delivers notifications when configured. Otherwise the app falls back to polling. Lack of push does not by itself mean mail synchronization is broken.

## Local protection

Security settings offer a PIN lock, background-lock grace period and erase threshold. The local database uses SQLCipher. After the chosen number of wrong PINs the app erases its local database, the pairing, the lock and the mail keys it keeps itself: OpenPGP v6 and post-quantum keys in the OS secret store and, in the Flatpak, every key in the app's own folder `~/.var/app/com.kysecurity.mail/.gnupg`. What it cannot delete, it tries again at the next start; until that has worked, the lock stays and no account can be paired. Keys in your GnuPG keyring are yours and stay there: delete them with GnuPG if you want them gone. That includes a Flatpak you gave access to your own `~/.gnupg`: nothing in that folder is erased. To read encrypted mail again, pair and enroll the device once more. Removing the pairing keeps the mail keys on purpose, so that other programs and a new pairing can use them. Hostile Location Protection removes persistent state before switching to memory-only behavior; in the Flatpak that includes the keys in the app's own folder, also each time the app starts and closes in this mode, so enroll the device again after a restart. Keys in your GnuPG keyring and in the OS secret store stay; arrange recovery before enabling it.
