#include "stores/SettingsStore.h"

#include "stores/StoreGate.h"

namespace {
constexpr auto kThemeIdKey = "appearance/themeId";
constexpr auto kPreferredModeKey = "interface/preferredMode";
constexpr auto kTrayIconEnabledKey = "general/trayIconEnabled";
constexpr auto kMinimizeToTrayOnCloseKey = "general/minimizeToTrayOnClose";
constexpr auto kHostileLocationKey = "security/hostileLocationProtection";
constexpr auto kAppLockOfferedKey = "security/appLockOffered";
constexpr auto kDeviceErasedKey = "security/deviceErased";
constexpr auto kEraseFinishedKey = "security/eraseFinished";
constexpr auto kUnpairedCacheSubscriberKey = "account/unpairedCacheSubscriber";
constexpr auto kUnpairedCacheServerKey = "account/unpairedCacheServer";
constexpr auto kDeliveryModeKey = "push/deliveryMode";
constexpr auto kPullEndpointKey = "push/pullEndpoint";
constexpr auto kTransportKey = "push/transport";
// Keep the order outside keywords/<name>: "order" is itself a valid
// keyword and must retain an independent visibility value.
constexpr auto kKeywordOrderKey = "keywordSettings/order";

const QString kDefaultThemeId = QStringLiteral("Follow system");
const QString kDefaultPreferredMode = QStringLiteral("auto");

QString keywordVisibleKey(const QString& keyword)
{
    return QStringLiteral("keywords/%1").arg(keyword);
}
} // namespace

SettingsStore::SettingsStore(const QString& filePath)
    : m_settings(filePath, QSettings::IniFormat)
{
}

// Every value goes through here, except the wipe's own marks (saveErased).
void SettingsStore::put(const QString& key, const QVariant& value)
{
    if (!StoreGate::closed())
        m_settings.setValue(key, value);
}

bool SettingsStore::flush()
{
    m_settings.sync();
    return !StoreGate::closed() && m_settings.status() == QSettings::NoError;
}

QString SettingsStore::themeId() const
{
    return m_settings.value(kThemeIdKey, kDefaultThemeId).toString();
}

void SettingsStore::setThemeId(const QString& themeId)
{
    put(kThemeIdKey, themeId);
}

QString SettingsStore::preferredMode() const
{
    return m_settings.value(kPreferredModeKey, kDefaultPreferredMode).toString();
}

bool SettingsStore::setPreferredMode(const QString& mode)
{
    put(kPreferredModeKey, mode);
    return flush();
}

bool SettingsStore::trayIconEnabled() const
{
    return m_settings.value(kTrayIconEnabledKey, true).toBool();
}

void SettingsStore::setTrayIconEnabled(bool enabled)
{
    put(kTrayIconEnabledKey, enabled);
}

bool SettingsStore::minimizeToTrayOnClose() const
{
    return m_settings.value(kMinimizeToTrayOnCloseKey, false).toBool();
}

void SettingsStore::setMinimizeToTrayOnClose(bool enabled)
{
    put(kMinimizeToTrayOnCloseKey, enabled);
}

bool SettingsStore::hostileLocationProtectionEnabled() const
{
    return m_settings.value(kHostileLocationKey, false).toBool();
}

bool SettingsStore::setHostileLocationProtectionEnabled(bool enabled)
{
    put(kHostileLocationKey, enabled);
    // Flushed immediately, and the result CHECKED -- same rule as
    // CursorStore::flush(). The caller's very next act is to relaunch, so
    // QSettings' lazy write would otherwise be lost; and a read-only
    // settings.ini or a full disk is visible only through status() after
    // sync(). Reading the value back would prove nothing: QSettings answers
    // from its in-memory copy, which holds the new value either way.
    return flush(); // Hostile-location relaunch requires durable settings.
}

bool SettingsStore::appLockOffered() const
{
    return m_settings.value(kAppLockOfferedKey, false).toBool();
}

bool SettingsStore::setAppLockOffered()
{
    put(kAppLockOfferedKey, true);
    return flush();
}

void SettingsStore::forgetAllButPreferences()
{
    // What stays, not what goes: a value added later is erased unless it is named here.
    static const QStringList kept{
        QLatin1String(kThemeIdKey),        QLatin1String(kPreferredModeKey),
        QLatin1String(kTrayIconEnabledKey), QLatin1String(kMinimizeToTrayOnCloseKey),
        QLatin1String(kHostileLocationKey), QLatin1String(kDeviceErasedKey),
        QLatin1String(kEraseFinishedKey),
    };
    const QStringList keys = m_settings.allKeys();
    for (const auto& key : keys)
        if (!kept.contains(key))
            m_settings.remove(key);
}

bool SettingsStore::deviceErased() const
{
    return m_settings.value(kDeviceErasedKey, false).toBool();
}

bool SettingsStore::eraseFinished() const
{
    return m_settings.value(kEraseFinishedKey, false).toBool();
}

bool SettingsStore::setDeviceErased(bool erased)
{
    return saveErased(erased, /*finished=*/false);
}

bool SettingsStore::setEraseFinished()
{
    return saveErased(/*erased=*/true, /*finished=*/true);
}

bool SettingsStore::saveErased(bool erased, bool finished)
{
    if (!erased && StoreGate::closed()) // a pairing that began just before the wipe
        return false;
    const bool wasErased = deviceErased();
    const bool wasFinished = eraseFinished();
    if (wasErased == erased && wasFinished == finished)
        return true;
    // Written through an object of its own: a QSettings keeps its first error for good,
    // and a retry must be able to succeed. Both work on the same file and memory.
    QSettings file(m_settings.fileName(), m_settings.format());
    const auto write = [&file](bool isErased, bool isFinished) {
        isErased ? file.setValue(kDeviceErasedKey, true) : file.remove(kDeviceErasedKey);
        isFinished ? file.setValue(kEraseFinishedKey, true) : file.remove(kEraseFinishedKey);
    };
    write(erased, finished);
    file.sync(); // the wipe's next act is a relaunch
    if (file.status() == QSettings::NoError)
        return true;
    write(wasErased, wasFinished);
    return false;
}

std::optional<std::pair<QString, QString>> SettingsStore::unpairedCacheOwner() const
{
    const QString subscriberId = m_settings.value(kUnpairedCacheSubscriberKey).toString();
    if (subscriberId.isEmpty())
        return std::nullopt;
    return std::make_pair(subscriberId, m_settings.value(kUnpairedCacheServerKey).toString());
}

bool SettingsStore::setUnpairedCacheOwner(const QString& subscriberId, const QString& serverBaseUrl)
{
    put(kUnpairedCacheSubscriberKey, subscriberId);
    put(kUnpairedCacheServerKey, serverBaseUrl);
    return flush();
}

std::optional<qint64> SettingsStore::pgpMaterialGeneration(const QString& subscriberId,
                                                         const QString& serverBaseUrl) const
{
    if (subscriberId.isEmpty() || m_settings.value(QStringLiteral("pgp/generationSubscriber")).toString() != subscriberId
        || m_settings.value(QStringLiteral("pgp/generationServer")).toString() != serverBaseUrl
        || !m_settings.contains(QStringLiteral("pgp/materialGeneration")))
        return std::nullopt;
    return m_settings.value(QStringLiteral("pgp/materialGeneration")).toLongLong();
}

bool SettingsStore::setPgpMaterialGeneration(const QString& subscriberId, const QString& serverBaseUrl,
                                             qint64 generation)
{
    put(QStringLiteral("pgp/generationSubscriber"), subscriberId);
    put(QStringLiteral("pgp/generationServer"), serverBaseUrl);
    put(QStringLiteral("pgp/materialGeneration"), generation);
    return flush();
}

namespace {
constexpr auto kAddedKeysSubscriberKey = "pgp/addedKeysSubscriber";
constexpr auto kAddedKeysServerKey = "pgp/addedKeysServer";
constexpr auto kAddedKeysKey = "pgp/addedKeys"; // "<fingerprint>:<keygrip>:<keygrip>..." each
constexpr auto kAddedKeysAwaitRemovalKey = "pgp/addedKeysAwaitRemoval";

QList<AddedPgpKey> readAddedPgpKeys(const QSettings& settings)
{
    QList<AddedPgpKey> out;
    for (const QString& entry : settings.value(kAddedKeysKey).toStringList()) {
        QStringList parts = entry.split(QLatin1Char(':'));
        const QString fingerprint = parts.takeFirst();
        out.append({fingerprint, parts});
    }
    return out;
}
} // namespace

QList<AddedPgpKey> SettingsStore::addedPgpKeys(const QString& subscriberId, const QString& serverBaseUrl) const
{
    if (subscriberId.isEmpty() || m_settings.value(kAddedKeysSubscriberKey).toString() != subscriberId
        || m_settings.value(kAddedKeysServerKey).toString() != serverBaseUrl)
        return {};
    return readAddedPgpKeys(m_settings);
}

bool SettingsStore::recordAddedPgpKeys(const QString& subscriberId, const QString& serverBaseUrl,
                                       const QList<AddedPgpKey>& keys)
{
    QStringList entries;
    for (const AddedPgpKey& key : addedPgpKeys(subscriberId, serverBaseUrl) + keys)
        entries.append((QStringList{key.fingerprint} + key.keygrips).join(QLatin1Char(':')));
    entries.removeDuplicates();
    m_settings.setValue(kAddedKeysSubscriberKey, subscriberId);
    m_settings.setValue(kAddedKeysServerKey, serverBaseUrl);
    m_settings.setValue(kAddedKeysKey, entries);
    m_settings.sync();
    return m_settings.status() == QSettings::NoError;
}

void SettingsStore::forgetAddedPgpKeys()
{
    for (const auto* key : {kAddedKeysSubscriberKey, kAddedKeysServerKey, kAddedKeysKey, kAddedKeysAwaitRemovalKey})
        m_settings.remove(key);
}

std::optional<SettingsStore::PgpKeyRemovalRequest> SettingsStore::pgpKeyRemovalRequest() const
{
    if (!m_settings.value(kAddedKeysAwaitRemovalKey).toBool())
        return std::nullopt;
    return PgpKeyRemovalRequest{m_settings.value(kAddedKeysSubscriberKey).toString(),
                                m_settings.value(kAddedKeysServerKey).toString(), readAddedPgpKeys(m_settings)};
}

void SettingsStore::requestPgpKeyRemoval(const QString& subscriberId, const QString& serverBaseUrl)
{
    if (addedPgpKeys(subscriberId, serverBaseUrl).isEmpty()) {
        forgetAddedPgpKeys(); // another account's record is not this one's to delete
        m_settings.setValue(kAddedKeysSubscriberKey, subscriberId);
        m_settings.setValue(kAddedKeysServerKey, serverBaseUrl);
    }
    m_settings.setValue(kAddedKeysAwaitRemovalKey, true);
}

void SettingsStore::clearUnpairedCacheOwner()
{
    m_settings.remove(kUnpairedCacheSubscriberKey);
    m_settings.remove(kUnpairedCacheServerKey);
}

QString SettingsStore::deliveryMode() const
{
    return m_settings.value(kDeliveryModeKey, QString()).toString();
}

void SettingsStore::setDeliveryMode(const QString& mode)
{
    put(kDeliveryModeKey, mode);
}

QString SettingsStore::pullEndpoint() const
{
    return m_settings.value(kPullEndpointKey, QString()).toString();
}

void SettingsStore::setPullEndpoint(const QString& endpoint)
{
    put(kPullEndpointKey, endpoint);
}

QString SettingsStore::transport() const
{
    return m_settings.value(kTransportKey, QString()).toString();
}

void SettingsStore::setTransport(const QString& transport)
{
    put(kTransportKey, transport);
}

bool SettingsStore::keywordVisible(const QString& keyword) const
{
    return m_settings.value(keywordVisibleKey(keyword), true).toBool();
}

void SettingsStore::setKeywordVisible(const QString& keyword, bool visible)
{
    put(keywordVisibleKey(keyword), visible);
}

QStringList SettingsStore::keywordOrder() const
{
    return m_settings.value(kKeywordOrderKey).toStringList();
}

void SettingsStore::setKeywordOrder(const QStringList& keywords)
{
    put(kKeywordOrderKey, keywords);
}
