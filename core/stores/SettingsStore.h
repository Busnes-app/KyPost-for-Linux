#pragma once

#include "pgp/AddedPgpKey.h"

#include <QList>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <optional>
#include <utility>

// Thin typed wrapper around QSettings for app-wide preferences. The
// Connection and Keywords sections from the plan have no fields yet (see
// task notes) and are intentionally not represented here. Construct with an
// explicit file path so callers (real app or tests) control where settings
// live; core/ never decides the real on-disk location itself.
class SettingsStore
{
public:
    explicit SettingsStore(const QString& filePath);

    // Appearance
    QString themeId() const;
    void setThemeId(const QString& themeId);

    // Interface mode: "auto" (defer to QT_QUICK_CONTROLS_MOBILE), "desktop",
    // or "mobile" -- an explicit value here overrides the env var. Read once
    // at startup (see main.cpp's convergent root selection); changing it
    // triggers a relaunch through GeneralController.
    QString preferredMode() const;
    [[nodiscard]] bool setPreferredMode(const QString& mode);

    // System tray (desktop mode only -- see GeneralController::isDesktopMode).
    bool trayIconEnabled() const;
    void setTrayIconEnabled(bool enabled);

    bool minimizeToTrayOnClose() const;
    void setMinimizeToTrayOnClose(bool enabled);

    // Hostile Location Protection: no mail, contacts, folders or attachments
    // cached on disk. Deliberately an ordinary preference here rather than a
    // SecureStore field (unlike the app lock's own flags, see
    // core/security/AppLockStore.h): the UI only lets it be toggled behind an
    // already-enabled, SecureStore-protected PIN, so an attacker who can edit
    // settings.ini still cannot reach anything this would have protected.
    //
    // Read by main.cpp BEFORE Database is constructed -- it decides whether
    // the database opens ":memory:" or the real file -- so changing it takes
    // effect only on the next launch, which is why toggling it relaunches.
    //
    // The setter returns false when the flag did not reach the disk. It has
    // to: the caller's next two acts are to erase the profile and relaunch,
    // and a flag that only ever existed in memory brings the replacement
    // process up unprotected -- over mail the erase already destroyed.
    bool hostileLocationProtectionEnabled() const;
    [[nodiscard]] bool setHostileLocationProtectionEnabled(bool enabled);

    // The one-time "Lock KyPost?" offer after pairing (Android #181) has been
    // shown on this install. An ordinary preference, as on Android: editing
    // it only brings back or suppresses a suggestion. The setter flushes and
    // reports failure, so an offer that was not recorded is not shown.
    bool appLockOffered() const;
    [[nodiscard]] bool setAppLockOffered();
    // For a full wipe, which makes this a new install again: only how the app looks and behaves and
    // the wipe's own notes stay. Nothing that names the account, its server or its keywords.
    void forgetAllButPreferences();

    QString filePath() const { return m_settings.fileName(); }

    // A full wipe began and no account was paired since. Outlives the relaunch
    // that follows a wipe, so the pairing page can say what is gone.
    bool deviceErased() const;
    // Every part of that wipe reported success. Apart from deviceErased(), because without
    // this one the next launch has to run the whole wipe again.
    bool eraseFinished() const;
    // setDeviceErased() takes eraseFinished() back, for a new wipe as for a new account.
    // False when the file could not be written; the old values then stay.
    bool setDeviceErased(bool erased);
    bool setEraseFinished();

    // The account whose cached mail and contacts outlived "Remove pairing"
    // (which keeps the cache). The pairing store is empty after that, so this
    // is what tells the next pairing whether it is the same account:
    // {subscriberId, serverBaseUrl}, or nullopt. Cleared with the cache.
    std::optional<std::pair<QString, QString>> unpairedCacheOwner() const;
    [[nodiscard]] bool setUnpairedCacheOwner(const QString& subscriberId, const QString& serverBaseUrl);
    void clearUnpairedCacheOwner();

    // The key-material generation this device was enrolled at (a v5 keyring
    // delivery), for {subscriberId, serverBaseUrl}. A converted account's
    // relay refuses every client-encrypted send that does not assert it
    // (KyPost-Server requireCurrentGeneration). nullopt for another account.
    std::optional<qint64> pgpMaterialGeneration(const QString& subscriberId, const QString& serverBaseUrl) const;
    [[nodiscard]] bool setPgpMaterialGeneration(const QString& subscriberId, const QString& serverBaseUrl,
                                                qint64 generation);

    // The private keys enrollment added to GnuPG for {subscriberId,
    // serverBaseUrl}: what unpair may offer to remove. One account at a time;
    // recording for another account forgets the previous one's, which then
    // count as the user's own. Fingerprints and keygrips, no secret.
    QList<AddedPgpKey> addedPgpKeys(const QString& subscriberId, const QString& serverBaseUrl) const;
    [[nodiscard]] bool recordAddedPgpKeys(const QString& subscriberId, const QString& serverBaseUrl,
                                          const QList<AddedPgpKey>& keys);
    void forgetAddedPgpKeys();
    // Accounts whose mail keys are to be removed and aren't yet. Kept apart from
    // the record above, which the next account takes over, and until the removal
    // has worked, so that it can be tried again after a restart. `keys` are the
    // recorded ones, empty when the account had none in GnuPG.
    struct PgpKeyRemovalRequest
    {
        QString subscriberId;
        QString serverBaseUrl;
        QList<AddedPgpKey> keys;
    };
    QList<PgpKeyRemovalRequest> pgpKeyRemovalRequests() const;
    // Both: false when it isn't on the disk. Nothing may be removed then; the
    // requests are still held here, so saving them again can succeed.
    [[nodiscard]] bool setPgpKeyRemovalRequests(const QList<PgpKeyRemovalRequest>& requests);
    // Moves what is recorded for that account into a request.
    [[nodiscard]] bool requestPgpKeyRemoval(const QString& subscriberId, const QString& serverBaseUrl);

    // pushServerBaseUrl (the embedded ntfy subscriber's server, default
    // https://ntfy.sh) lived here until 2026-07-26. It went away with that
    // tier -- see core/domain/TransportStateMachine.h. The key it wrote,
    // "notifications/pushServerBaseUrl", is simply left unread in any
    // settings.ini that still has it; nothing migrates or removes it.

    // Push delivery (set by DeviceRegistrationService on successful (re-)registration)
    QString deliveryMode() const;      // "push" or "pull", empty if never registered
    void setDeliveryMode(const QString& mode);

    QString pullEndpoint() const;
    void setPullEndpoint(const QString& endpoint);

    QString transport() const;         // server-normalized value from the last successful registration
    void setTransport(const QString& transport);

    // Keywords -- per-keyword inbox-tab visibility, sparse map with no upper
    // bound on keyword count. "Never toggled" is distinct from "explicitly
    // hidden": true is the default, matching KeywordSettingsStore.swift's
    // isVisible default (KeywordSettings::visible's own struct-level `false`
    // default is unrelated -- that's just the zero-value for the type, not
    // this store's default-visible policy).
    bool keywordVisible(const QString& keyword) const; // true if never toggled
    void setKeywordVisible(const QString& keyword, bool visible);
    QStringList keywordOrder() const;
    void setKeywordOrder(const QStringList& keywords);

private:
    bool saveErased(bool erased, bool finished);

    void put(const QString& key, const QVariant& value);
    // Whether what was put is on the disk; false during a full wipe, which refuses it.
    bool flush();

    QSettings m_settings;
};
