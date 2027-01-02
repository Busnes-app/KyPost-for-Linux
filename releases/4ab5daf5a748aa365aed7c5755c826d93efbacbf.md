# KyPost source 4ab5daf5a748

Source: https://github.com/Busnes-app/KyPost-for-Linux/commit/4ab5daf5a748aa365aed7c5755c826d93efbacbf

[Full release history](https://github.com/Busnes-app/KyPost-for-Linux/blob/4ab5daf5a748aa365aed7c5755c826d93efbacbf/CHANGELOG.md)

### Changes
- Erasing this device after too many wrong PINs now also deletes the mail keys the app keeps itself: OpenPGP v6 and post-quantum keys in the system's secret store and, in the Flatpak, every key in the app's own GnuPG folder. A key that could not be deleted is deleted at the next start, also when the disk was full. Until an erase is complete, no account can be paired; the app says why and what is left. The app lock is removed last, so an erase that was cut short leaves the PIN in place. While the app erases, and until it has started again, it saves nothing new: an answer from the server that arrives meanwhile, for example to a pairing, is dropped. Keys in your GnuPG keyring stay. The unlock screen warns with the number of attempts you chose, and the pairing page says after an erase what is gone.
- **Flatpak:** an enrolled GnuPG key stays after the app is closed. The Flatpak kept GnuPG's list of keys in memory only, so encrypted mail could not be read or signed after a restart. The list is now kept in `~/.var/app/com.kysecurity.mail/.gnupg`. The app closes this folder to other users of the computer, and adds no key and says why if it can't, or if the folder is reached through a link or a mount, another folder is mounted in it, or GnuPG uses another one. That is so if you gave the app access to your whole home folder (`--filesystem=home`): it then adds no keys to your own keyring, and with a keyring there, erasing the device can't be completed until you take that access back. On a computer without a running GnuPG agent the key itself is stored there too, with the same protection as in `~/.gnupg` with the other packages: a key without a passphrase is not encrypted.
- **Flatpak:** people who have `GNUPGHOME` set on the computer could not enroll a GnuPG key at all. Now they can. The app doesn't use the folder it names, and that folder stays as it is.
- **Flatpak:** **Keep nothing on this device** also erases the keys in the app's own GnuPG folder, when you turn it on and each time the app starts or closes in this mode. Unpairing keeps mail keys, and the dialog says so.

### Upgrade impact
- Erase after wrong PINs: nothing to do until one happens. After one, pair and enroll the device again to read encrypted mail.
- Flatpak: if a GnuPG key was enrolled before, enroll this device once more from webmail. Other packages: nothing to do. No data, account or configuration migration is required.
