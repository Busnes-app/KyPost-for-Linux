# Troubleshooting

- **Direct IMAP settings cannot be found:** configure the KyPost relay server; the client deliberately has no direct IMAP/SMTP path.
- **Pairing fails:** request a fresh link, verify the HTTPS origin and investigate certificate warnings.
- **"Finish encryption setup" instead of mail:** the server holds your mail until email encryption setup is finished. Choose **Open Krotri Mail on the web**, finish setup there, then return to the app or choose **Check again**. This device stays paired and nothing local is deleted.
- **Encrypted send refused:** check every recipient's usable key and trust state; do not remove encryption just to dismiss an error.
- **Old encrypted mail cannot open:** check that the required retired key is still in GnuPG or, for modern keys, in the OS secret store. Unlock the relevant keyring and retry.
- **Flatpak: "no key" after a restart:** versions up to 0.6.1 lost the enrolled GnuPG key when the app ended. Update, then enroll this device once more from webmail; the key stays from then on.
- **Flatpak: "no key" after a GnuPG agent was set up:** without a GnuPG agent on the computer the app keeps the key in its own folder, `~/.var/app/com.kysecurity.mail/.gnupg`. Once an agent runs, the app uses that one and no longer the old copy. Enroll this device once more. The old copy stays in the folder; to remove it, close the app and delete the files in `private-keys-v1.d` there.
- **Flatpak: "No key was added: other users of this computer may be able to read the folder":** the app keeps mail keys in `~/.var/app/com.kysecurity.mail/.gnupg` and adds none while others could read them. The folder must be a normal folder, not a link, belong to you and have the mode 700: `chmod 700 ~/.var/app/com.kysecurity.mail/.gnupg`. Then try again. Reading mail works meanwhile.
- **"GnuPG on this computer refused to use your key":** the key is there, and GnuPG answered "Bad secret key". The message is not the problem, and nothing is sent or saved unencrypted because of it. libgcrypt 1.12.0 (shipped with Ubuntu 26.04) does this to good keys now and then ([T8094](https://dev.gnupg.org/T8094), fixed in 1.12.1). Install your system's updates and try again, or use webmail.
- **"The passphrase was wrong" although it is right:** if your key has a passphrase, the same libgcrypt fault looks like a cancelled unlock or a wrong passphrase, and the app can't tell them apart. Check the version with `gpg --version`, install updates and try again.
- **No notifications:** inspect UnifiedPush or wait for the polling fallback, then check actual synchronization.
- **"Has not finished erasing this device" when pairing:** an erase after too many wrong PINs could not delete everything. Check that the OS secret store is running and unlocked, then restart the app; it tries again at every start. If the message stays, it names what is left and where: delete that by hand and restart. Your mail on the server is not affected.
- **Keyring waits on startup:** unlock the session keyring and inspect Secret Service availability.

When reporting a problem, include the product version, platform, failed task and a redacted error. Exclude pairing links, device secrets, recovery codes, custodian shares and private content.
