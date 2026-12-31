#include "stores/CursorStore.h"

#include "stores/StoreGate.h"

#include <QUrl>

namespace {
// The pre-scoping single mail cursor. Never read any more -- a global cursor
// has no correct interpretation once cursors are per (subscriber, folder) --
// but reset() still names it so an upgraded profile does not keep the stale
// value forever in a file nothing else touches.
constexpr auto kLegacyMailCursorKey = "sync/mailCursor";
// One full cursor window per folder backfills pgpSigned after migration 008.
// Namespace the cursor by the cache representation: existing old cursors
// cannot skip rows whose signature flag this client never persisted.
constexpr auto kOldMailCursorGroup = "sync/mail";
constexpr auto kMailCursorGroup = "sync/mail-signed-v1";
constexpr auto kContactBaseCursorKey = "sync/contactBaseCursor";
constexpr auto kNotificationCursorKey = "sync/notificationCursor";

// QSettings reads '/' as a group separator, and both halves of the key are
// attacker-adjacent free text: an IMAP folder path contains '/' by design
// ("INBOX/Receipts"), and a subscriber id is whatever the relay minted.
// Percent-encoding leaves only [A-Za-z0-9-._~%], so neither half can inject a
// group boundary and collide with another folder's slot.
QString mailCursorKey(const QString& subscriberId, const QString& folder)
{
    return QLatin1String(kMailCursorGroup) + QLatin1Char('/')
        + QString::fromLatin1(QUrl::toPercentEncoding(subscriberId)) + QLatin1Char('/')
        + QString::fromLatin1(QUrl::toPercentEncoding(folder));
}
} // namespace

CursorStore::CursorStore(const QString& filePath)
    : m_settings(filePath, QSettings::IniFormat)
{
}

QString CursorStore::mailCursor(const QString& subscriberId, const QString& folder) const
{
    return m_settings.value(mailCursorKey(subscriberId, folder), QString()).toString();
}

bool CursorStore::setMailCursor(const QString& subscriberId, const QString& folder, const QString& cursor)
{
    return put(mailCursorKey(subscriberId, folder), cursor) && flush();
}

QString CursorStore::contactBaseCursor() const
{
    return m_settings.value(kContactBaseCursorKey, QString()).toString();
}

bool CursorStore::setContactBaseCursor(const QString& cursor)
{
    return put(kContactBaseCursorKey, cursor) && flush();
}

qint64 CursorStore::notificationCursor() const
{
    return m_settings.value(kNotificationCursorKey, qint64(0)).toLongLong();
}

bool CursorStore::setNotificationCursor(qint64 cursor)
{
    return put(kNotificationCursorKey, cursor) && flush();
}

// Every value goes through here. Removing is possible during a full wipe, this is not.
bool CursorStore::put(const QString& key, const QVariant& value)
{
    if (StoreGate::closed())
        return false;
    m_settings.setValue(key, value);
    return true;
}

bool CursorStore::wipeAll()
{
    m_settings.clear();
    return flush();
}

bool CursorStore::contactCarryPending() const
{
    return m_settings.value(QStringLiteral("contacts/carryPending"), false).toBool();
}

bool CursorStore::setContactCarryPending(bool pending)
{
    if (pending)
        return put(QStringLiteral("contacts/carryPending"), true) && flush();
    m_settings.remove(QStringLiteral("contacts/carryPending"));
    return flush();
}

bool CursorStore::advancedPastTheDiskCache() const
{
    return m_settings.value(QStringLiteral("cursors/inMemorySession"), false).toBool();
}

bool CursorStore::setAdvancedPastTheDiskCache(bool advanced)
{
    if (advanced)
        return put(QStringLiteral("cursors/inMemorySession"), true) && flush();
    m_settings.remove(QStringLiteral("cursors/inMemorySession"));
    return flush();
}

bool CursorStore::diskCacheIsAnotherAccounts() const
{
    return m_settings.value(QStringLiteral("cache/diskIsAnotherAccounts"), false).toBool();
}

bool CursorStore::setDiskCacheIsAnotherAccounts(bool another)
{
    if (another)
        return put(QStringLiteral("cache/diskIsAnotherAccounts"), true) && flush();
    m_settings.remove(QStringLiteral("cache/diskIsAnotherAccounts"));
    return flush();
}

bool CursorStore::reset()
{
    m_settings.remove(kMailCursorGroup); // the whole per-(subscriber, folder) tree
    m_settings.remove(kLegacyMailCursorKey);
    m_settings.remove(kOldMailCursorGroup);
    m_settings.remove(kContactBaseCursorKey);
    return flush();
}

// Every mutator goes through here rather than leaving the value in
// QSettings' in-memory copy. setValue() alone reports nothing: a read-only
// file or a full disk is visible only after sync(), through status(), and
// until then the getter happily returns a value that is not on the disk. A
// cursor that only ever existed in memory is the worst of both worlds -- the
// sync that wrote it reported success, and the next launch resumes from an
// older position against a cache that has already moved on.
bool CursorStore::flush()
{
    m_settings.sync();
    return m_settings.status() == QSettings::NoError;
}
