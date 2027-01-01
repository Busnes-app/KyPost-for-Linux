#include "mail/MailController.h"

#include "domain/DevicePairing.h"
#include "domain/KeywordRepository.h"
#include "domain/LinkTarget.h"
#include "domain/FolderRepository.h"
#include "domain/MailRepository.h"
#include "stores/SettingsStore.h"
#include "stores/StoreGate.h"
#include "domain/PairingStore.h"
#include "models/KeywordSettings.h"
#include "models/StandardFolder.h"
#include "net/RelayAuth.h"
#include "models/MailFolder.h"
#include "net/FolderClient.h"
#include "net/NetworkExecutor.h"
#include "net/PgpBootstrapClient.h"
#include "net/PgpPayloadClient.h"
#include "net/PgpResolveClient.h"
#include "net/PgpSendClient.h"
#include "pgp/PgpSendPlanner.h"
#include "pgp/KeyFolderText.h"
#include "pgp/EncryptedMessageReader.h"
#include "pgp/GoPgpBackend.h"
#include "pgp/OpenPgpEncryptor.h"
#include "pgp/OpenPgpKeyImporter.h"
#include "pgp/MimeBodyReader.h"
#include "pgp/OpenPgpDecryptor.h"
#include "security/PrivatePath.h"
#include "net/PgpRecipientChecker.h"
#include "net/RelayMailSource.h"

#include "domain/PgpComposeState.h"
#include "domain/ReplyAll.h"
#include "domain/SendLater.h"
#include "mail/PgpMessagePresentation.h"
#include "net/HttpClient.h"

#include <KLocalizedString>

#include <QDesktopServices>
#include <QDir>
#include <QBuffer>
#include <QImageReader>
#include <QSaveFile>
#include <QUuid>
#include <QFile>
#include <QHash>
#include <QDateTime>
#include <QLocale>
#include <QTimer>
#include <QTextDocument>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QMimeType>
#include <QStandardPaths>
#include <QUrl>
#include <QVariantMap>
#include <QSet>
#include <algorithm>

namespace {

QString safeAttachmentName(QString name)
{
    name.removeIf([](QChar c) {
        // Format characters too: U+202E turned "Invoice_\u202Efdp.html" into
        // a name that reads "Invoice_lmth.pdf" and opens as HTML.
        return c.unicode() < 0x20 || c.unicode() == 0x7f || c.category() == QChar::Other_Format;
    });
    name.replace(QLatin1Char('\\'), QLatin1Char('/'));
    name = QFileInfo(name).fileName();
    return name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral("..")
        ? QStringLiteral("attachment") : name;
}

// Probed once. engineAvailable() stats the gpg installation, and this is
// read while building the map for every message the reader opens.
bool openPgpEngineAvailable()
{
    static const bool available = OpenPgpDecryptor::engineAvailable();
    return available;
}

// A relay without scheduled send ignores sendAt and sends at once, so it is
// asked first. Empty when it can schedule; otherwise why nothing was sent.
QString schedulingRefusal(const RelayMailSource& source, const QUrl& serverBaseUrl, const RelayAuth& auth)
{
    const ScheduledListResult probe = source.listScheduled(serverBaseUrl, auth);
    if (probe.unsupported)
        return i18n("This server can't schedule mail. Nothing was sent.");
    if (probe.error.has_value())
        return i18n("Could not check that the server can schedule mail. Nothing was sent.");
    return {};
}

} // namespace

MailController::MailController(MailRepository& mailRepository, RelayMailSource& relayMailSource,
                                KeywordRepository& keywordRepository, PairingStore& pairingStore,
                                FolderRepository& folderRepository, SettingsStore& settingsStore,
                                PgpBootstrapClient& pgpBootstrapClient, PgpRecipientChecker& pgpRecipientChecker,
                                NetworkExecutor& networkExecutor, QObject* parent)
    : QObject(parent)
    , m_mailRepository(mailRepository)
    , m_folderRepository(folderRepository)
    , m_settingsStore(settingsStore)
    , m_relayMailSource(relayMailSource)
    , m_keywordRepository(keywordRepository)
    , m_pairingStore(pairingStore)
    , m_pgpBootstrapClient(pgpBootstrapClient)
    , m_pgpRecipientChecker(pgpRecipientChecker)
    , m_executor(networkExecutor)
    , m_model(new EmailListModel(this))
    , m_searchModel(new EmailListModel(this))
    , m_searchDebounce(new QTimer(this))
{
    m_searchDebounce->setSingleShot(true);
    m_searchDebounce->setInterval(kSearchDebounceMs);
    connect(m_searchDebounce, &QTimer::timeout, this, &MailController::startSearch);
}

QObject* MailController::emailModel() const
{
    return m_model;
}

QString MailController::currentFolder() const
{
    return m_currentFolder;
}

QString MailController::selectedKeyword() const
{
    return m_selectedKeyword;
}

QVariantList MailController::keywordTabs() const
{
    const QVector<KeywordTab> tabs = m_keywordRepository.visibleTabs(m_currentFolderEmails);
    QVariantList list;
    list.reserve(tabs.size());
    for (const KeywordTab& tab : tabs) {
        QVariantMap entry;
        entry[QStringLiteral("name")] = tab.name;
        entry[QStringLiteral("unread")] = tab.unread;
        list.append(entry);
    }
    return list;
}

int MailController::currentFolderUnread() const
{
    return int(std::count_if(m_currentFolderEmails.cbegin(), m_currentFolderEmails.cend(),
                             [](const Email& email) { return email.isUnread(); }));
}

// One grouped query over the cache, so it is called after every change
// rather than adjusted by arithmetic, as Android does.
void MailController::recountUnread()
{
    const QHash<QString, int> byFolder = m_mailRepository.unreadCounts();
    QVariantMap counts;
    for (auto it = byFolder.cbegin(); it != byFolder.cend(); ++it)
        counts.insert(it.key(), it.value());

    // Archive totals the subfolders mailFolders() lists under it.
    const std::function<int(const QString&, int)> tree = [&](const QString& parent, int depth) {
        int sum = byFolder.value(parent);
        if (depth <= kMaxFolderDepth) {
            for (const MailFolder& child : m_folderRepository.cachedFolders(parent))
                sum += tree(child.path, depth + 1);
        }
        return sum;
    };
    const QString archive = folderPath(StandardFolder::Archive);
    counts.insert(archive, tree(archive, 1));
    counts.remove(folderPath(StandardFolder::Drafts));
    counts.remove(folderPath(StandardFolder::Sent));
    counts.remove(kSnoozedFolder);

    if (counts == m_unreadCounts)
        return;
    m_unreadCounts = counts;
    emit unreadCountsChanged();
}

bool MailController::isBusy() const
{
    return m_busyDepth > 0;
}

QString MailController::lastError() const
{
    return m_lastError;
}

bool MailController::pgpCanEncrypt() const
{
    return m_pgpCanEncrypt;
}

bool MailController::pgpCanSign() const
{
    return m_pgpCanSign;
}

bool MailController::pgpHandoffToWebmail() const
{
    return m_pgpHandoffToWebmail;
}

QStringList MailController::pgpKeylessRecipients() const
{
    return m_pgpKeylessRecipients;
}

void MailController::pushBusy()
{
    if (++m_busyDepth == 1)
        emit isBusyChanged();
}

void MailController::popBusy()
{
    Q_ASSERT(m_busyDepth > 0);
    if (--m_busyDepth == 0)
        emit isBusyChanged();
}

void MailController::setLastError(const QString& error)
{
    if (m_lastError == error)
        return;
    m_lastError = error;
    emit lastErrorChanged();
}

QVariantList MailController::notificationHistory() const
{
    QVariantList rows;
    if (!m_notificationHistory)
        return rows;
    for (const PushRecord& record : m_notificationHistory()) {
        const std::optional<Email> email = m_mailRepository.findCachedEmail(record.messageId);
        rows.append(QVariantMap{
            { QStringLiteral("messageId"), record.messageId },
            { QStringLiteral("receivedAt"), QDateTime::fromString(record.receivedAt, Qt::ISODate).toLocalTime() },
            { QStringLiteral("sender"), email ? email->sender : QString() },
            { QStringLiteral("subject"), email ? email->subject : QString() },
        });
    }
    return rows;
}

void MailController::applyFilter()
{
    if (m_selectedKeyword.isEmpty()) {
        m_model->setEmails(m_currentFolderEmails);
        return;
    }
    QVector<Email> filtered;
    for (const Email& email : m_currentFolderEmails) {
        if (email.keywords.contains(m_selectedKeyword))
            filtered.append(email);
    }
    m_model->setEmails(filtered);
}

// Read-only pairing lookup for link building. Unlike requirePairing() below
// it sets no lastError and emits nothing: an unpaired client simply has no
// webmail URL to offer, which the caller renders as "no button", not as a
// failure.
QUrl MailController::webmailBaseUrl() const
{
    const std::optional<DevicePairing> pairing = m_pairingStore.load();
    if (!pairing.has_value())
        return {};
    return QUrl(pairing->serverBaseUrl);
}

bool MailController::requirePairing(QUrl& serverBaseUrl, RelayAuth& auth)
{
    const std::optional<DevicePairing> pairing = m_pairingStore.load();
    if (!pairing) {
        setLastError(i18n("Not paired"));
        return false;
    }
    serverBaseUrl = QUrl(pairing->serverBaseUrl);
    auth = RelayAuth{ pairing->deviceId, pairing->deviceSecret };
    return true;
}

// No entry point here takes a re-entrancy guard any more. Every request runs
// on the executor thread, so nothing is ever suspended inside a nested event
// loop and there is nothing to re-enter. Taking a guard would now be actively
// wrong: it would be released the instant the method returned, while the
// request was still outstanding -- guarding nothing, while still blocking a
// genuine second call.
void MailController::selectFolder(const QString& wireFolder)
{
    selectFolderInternal(wireFolder);
}

void MailController::selectFolderInternal(const QString& wireFolder)
{
    if (m_currentFolder != wireFolder) {
        forgetDecrypted();
        m_currentFolder = wireFolder;
        emit currentFolderChanged();
    }
    if (!m_selectedKeyword.isEmpty()) {
        m_selectedKeyword.clear();
        emit selectedKeywordChanged();
    }
    reloadCurrentFolder();
    refreshInternal(false);
    if (searchActive() && m_searchFolder != m_currentFolder) {
        ++m_searchGeneration;
        resetSearchResults();
        m_searchDebounce->stop();
        startSearch();
        emit searchChanged();
    }
}

void MailController::reloadCurrentFolder()
{
    m_currentFolderEmails = m_mailRepository.cachedEmails(m_currentFolder);
    emit keywordTabsChanged();
    applyFilter();
    recountUnread();
}

void MailController::selectKeyword(const QString& keyword)
{
    if (m_selectedKeyword == keyword)
        return;
    m_selectedKeyword = keyword;
    emit selectedKeywordChanged();
    applyFilter();
}

void MailController::refresh(bool forceFullResync)
{
    refreshInternal(forceFullResync);
}

QUrl MailController::encryptionSetupUrl() const
{
    return webmailEncryptionSetupUrl(webmailBaseUrl());
}

QUrl MailController::keySetupUrl() const
{
    return webmailKeySetupUrl(webmailBaseUrl());
}

void MailController::noteEncryptionSetupRequired(const QUrl& answeredBy, const QString& relayMessage)
{
    // Another server (a scanned contact-key QR host) cannot pause this account.
    if (!sameUrlOrigin(answeredBy, webmailBaseUrl()))
        return;
    // Relay-supplied text: one bounded plain line, never a wall of it.
    const QString message = relayMessage.simplified().left(300);
    if (m_encryptionSetupRequired && m_encryptionSetupMessage == message)
        return;
    m_encryptionSetupRequired = true;
    m_encryptionSetupMessage = message;
    emit encryptionSetupChanged();
}

void MailController::clearEncryptionSetup()
{
    if (!m_encryptionSetupRequired)
        return;
    m_encryptionSetupRequired = false;
    m_encryptionSetupMessage.clear();
    emit encryptionSetupChanged();
}

void MailController::checkEncryptionSetup()
{
    if (!m_encryptionSetupRequired || m_appLocked)
        return;
    m_encryptionSetupCheck = true;
    refreshInternal(false);
}

void MailController::refreshInternal(bool forceFullResync)
{
    // Coalescing, not re-entrancy. Pull-to-refresh, the toolbar button and a
    // folder switch can all land inside one round trip; N of them must cost
    // one follow-up request rather than N queued behind each other on the
    // single executor thread.
    if (m_refreshInFlight) {
        m_refreshPending = true;
        m_refreshPendingFullResync = m_refreshPendingFullResync || forceFullResync;
        return;
    }

    // A folder holding rows below the relay's window from an earlier session
    // gets, on its first refresh in this one, a full window that replaces
    // them: deltas never mention those rows again, so nothing else refreshes
    // them. Only then, never mid-session, so rows the user is paging through
    // do not vanish under them.
    const bool firstThisSession = !m_refreshedThisSession.contains(m_currentFolder);
    if (firstThisSession && m_mailRepository.holdsMoreThanAWindow(m_currentFolder))
        forceFullResync = true;

    // Phase 1 on this thread: PairingStore caches and is mutated by the
    // credential gate, CursorStore is a QSettings file. Only the request that
    // uses what they produce may leave.
    const std::optional<MailRefreshPlan> plan = m_mailRepository.planRefresh(m_currentFolder, forceFullResync);
    if (!plan.has_value()) {
        clearEncryptionSetup(); // nothing is withheld from no account
        setLastError(i18n("Not paired"));
        reloadCurrentFolder();
        return;
    }
    // Withheld mail is not retried: only an explicit re-check goes out.
    if (m_encryptionSetupRequired && !m_encryptionSetupCheck) {
        reloadCurrentFolder();
        return;
    }
    m_encryptionSetupCheck = false;
    // Spent only by a refresh that goes out: an unpaired start used to spend
    // it, and the folder's older rows then never got their replacing resync.
    m_refreshedThisSession.insert(m_currentFolder);

    m_refreshInFlight = true;
    pushBusy();
    m_executor.run(
        this, [plan = *plan](HttpClient& http) { return MailRepository::fetchWith(http, plan); },
        [this, plan = *plan](const InboxFetchResult& result) { finishRefresh(plan, result); });
}

void MailController::finishRefresh(const MailRefreshPlan& plan, const InboxFetchResult& result)
{
    m_refreshInFlight = false;
    popBusy();

    // Phase 3 back on this thread: the delta merge writes through EmailDao,
    // whose QSqlDatabase connection was opened here and may not be touched
    // anywhere else.
    const MailFetchOutcome outcome = m_mailRepository.applyRefresh(plan, result);
    // A replacing resync that did not land is tried again on the next refresh.
    if (plan.replaceOlder && outcome.outcome != MailRepositoryOutcome::Success)
        m_refreshedThisSession.remove(plan.folder);
    if (outcome.outcome == MailRepositoryOutcome::CacheWriteFailed) {
        // Worded here, not in core/ (AGENTS.md 6c). Named separately from the
        // generic failure because the relay answered fine -- the local cache
        // is what refused -- and because the sync cursor was deliberately
        // held back, so this really will be retried rather than skipped.
        setLastError(i18n("Downloaded mail could not be saved to this device. "
                           "Check free disk space; the next refresh will try again."));
    } else if (outcome.outcome == MailRepositoryOutcome::PairingChanged) {
        // Silent, and not an error: this reply belonged to the account that
        // was paired when the request went out, and the repository discarded
        // it rather than write it into the account paired now. "Refresh
        // failed" would be a lie about a refresh that worked, shown to
        // someone who has just successfully paired.
        setLastError(QString());
    } else if (result.error == NetworkError::EncryptionSetupRequired) {
        // Its own screen, not a sync failure (noteEncryptionSetupRequired).
        setLastError(QString());
    } else if (outcome.outcome != MailRepositoryOutcome::Success) {
        setLastError(outcome.detail.isEmpty() ? i18n("Refresh failed") : outcome.detail);
    } else {
        setLastError(QString());
        if (m_encryptionSetupRequired) {
            clearEncryptionSetup();
            refreshFolders(); // resume what the setup state held back
        }
        // The relay is answering again: a body that failed to load may be retried.
        m_searchBodyFailed.clear();
        m_lastSyncAt = QDateTime::currentDateTime();
        emit lastSyncAtChanged();
    }

    // m_currentFolder, deliberately -- NOT plan.folder. The user can switch
    // folders while the request is out, and the reply for the folder they
    // left must still be written to the database (it is, above, keyed on
    // plan.folder) without repainting the list with it.
    reloadCurrentFolder();

    // Answer an outstanding notification tap-through, if this was the refresh
    // it was waiting for. Cleared before the lookup so a miss cannot leave it
    // set and hijack the next unrelated refresh.
    if (!m_pendingNotificationMessageId.isEmpty()) {
        const QString pendingId = m_pendingNotificationMessageId;
        m_pendingNotificationMessageId.clear();
        const std::optional<Email> found = m_mailRepository.findCachedEmail(pendingId);
        // The refresh can CREATE the ambiguity: the message was not cached
        // when the notification arrived, and the sync that fetched it found it
        // in more than one mailbox. Same question, so the same answer.
        //
        // NOT an early return. The coalesced-refresh block below still has to
        // run, or a refresh requested while this one was in flight is dropped
        // and the app simply stops syncing until something else asks.
        const QStringList ambiguous =
            found.has_value() ? QStringList() : m_mailRepository.foldersHolding(pendingId);
        if (ambiguous.size() > 1) {
            setLastError(QString());
            emit notificationEmailAmbiguous(pendingId, ambiguous);
        } else {
            if (!found.has_value()) {
                // Worded here rather than left to the roots: this is the one
                // outcome the user cannot act on by waiting, and a blank
                // detail page said nothing at all.
                setLastError(i18n("That message could not be found. It may have been moved or "
                                   "deleted, or it may be in a folder %1 has not synced.", QStringLiteral(KY_BRAND_NAME)));
            }
            emit notificationEmailResolved(pendingId, found.has_value() ? found->folder : QString());
        }
    }

    if (m_refreshPending) {
        const bool fullResync = m_refreshPendingFullResync;
        m_refreshPending = false;
        m_refreshPendingFullResync = false;
        refreshInternal(fullResync);
    }
}

void MailController::loadOlder()
{
    if (m_appLocked || searchActive() || m_olderInFlight) // no older page while locked
        return;
    const std::optional<MailOlderPlan> plan = m_mailRepository.planOlder(m_currentFolder);
    if (!plan.has_value())
        return;
    const QString exhaustedKey = plan->subscriberId + QLatin1Char('\n') + plan->endpoint.auth.deviceId
        + QLatin1Char('\n') + plan->folder;
    if (m_olderExhausted.value(exhaustedKey) == plan->before)
        return;

    m_olderInFlight = true;
    m_executor.run(
        this, [plan = *plan](HttpClient& http) { return MailRepository::fetchOlderWith(http, plan); },
        [this, plan = *plan, exhaustedKey](const InboxFetchResult& result) {
            m_olderInFlight = false;
            const MailOlderOutcome outcome = m_mailRepository.applyOlder(plan, result);
            if (outcome.outcome == MailRepositoryOutcome::PairingChanged)
                return;
            if (outcome.outcome != MailRepositoryOutcome::Success) {
                setLastError(i18n("Older mail could not be loaded."));
                return;
            }
            if (!outcome.more)
                m_olderExhausted.insert(exhaustedKey, outcome.endsAt);
            // Stored under plan.folder; the list always shows currentFolder.
            if (plan.folder == m_currentFolder)
                reloadCurrentFolder();
            else
                recountUnread();
        });
}

void MailController::performActionCommon(const QStringList& messageIds, const QString& action,
                                          const std::optional<QString>& targetMailbox,
                                          const std::optional<QDateTime>& wakeAt)
{
    // A server write: a reader or a move picker left under the PIN overlay
    // must not archive, delete, flag or move anything before unlock. The QML
    // controls check the lock too; this is the backstop for every caller.
    // Reported as a failure, with no error text, so a swipe row that latched
    // on dispatch lets go again.
    if (m_appLocked) { // no mailbox action while locked
        emit actionCompleted(action, messageIds, false);
        return;
    }
    QUrl serverBaseUrl;
    RelayAuth auth;
    if (!requirePairing(serverBaseUrl, auth)) {
        emit actionCompleted(action, messageIds, false);
        return;
    }

    // Captured at DISPATCH time, not read in the completion handler: the
    // action applies to the mailbox that was on screen when the user
    // triggered it. Reading m_currentFolder when the reply lands would send
    // the request against whatever folder they had switched to since.
    const QString mailbox = m_currentFolder;
    const PairingIdentity owner = m_pairingStore.currentIdentity();

    pushBusy();
    m_executor.run(
        this,
        [serverBaseUrl, auth, action, messageIds, mailbox, targetMailbox, wakeAt](HttpClient& http) {
            RelayMailSource source(http);
            return source.performAction(serverBaseUrl, auth, action, messageIds, mailbox, targetMailbox, wakeAt);
        },
        [this, action, messageIds, mailbox, owner](const ActionResult& result) {
            finishAction(action, messageIds, mailbox, owner, result);
        });
}

void MailController::finishAction(const QString& action, const QStringList& messageIds, const QString& mailbox,
                                   const PairingIdentity& owner, const ActionResult& result)
{
    popBusy();

    // The relay answers ok:false whenever ANY id failed, with the rest
    // already done and the failures listed. Only a reply that did nothing is
    // a failed action; treating a partial one as failed left the processed
    // messages listed here, and a retry failed on every one of them.
    const bool nothingDone = !result.ok && (result.failed.isEmpty() || result.failed.size() >= messageIds.size());
    if (result.error.has_value() || nothingDone) {
        setLastError(result.detail.isEmpty() ? i18n("Action failed") : result.detail);
        emit actionCompleted(action, messageIds, false);
        return;
    }

    // Optimistic local update (mirrors Android's InboxActivity/
    // EmailDetailActivity swipe-action pattern): drop every messageId the
    // server actually processed from the cached folder emails and re-apply
    // the filter immediately, rather than forcing a full refresh() after
    // every action. Per-message failures reported in result.failed are left
    // in place locally (the server did not act on them) and surfaced via
    // lastError, but the call itself still counts as a success since the
    // server accepted and partially processed the request (ActionResult::ok).
    QSet<QString> failedIds;
    for (const ActionFailure& failure : result.failed)
        failedIds.insert(failure.messageId);

    // Out of the cache too, so the unread counts drop now. Only for the
    // account that acted: ids are per-mailbox UIDs and repeat across accounts.
    const bool sameAccount = m_pairingStore.stillCurrent(owner);
    if (sameAccount) {
        QStringList processed;
        for (const QString& id : messageIds) {
            if (!failedIds.contains(id))
                processed.append(id);
        }
        m_mailRepository.removeCached(mailbox, processed);
        recountUnread();
    }

    // Only from the mailbox acted on. Ids repeat across mailboxes, so after a
    // folder switch -- to a move's target, say -- they name other copies.
    if (sameAccount && m_currentFolder == mailbox) {
        m_currentFolderEmails.erase(std::remove_if(m_currentFolderEmails.begin(), m_currentFolderEmails.end(),
                                                    [&](const Email& email) {
                                                        return messageIds.contains(email.messageId)
                                                            && !failedIds.contains(email.messageId);
                                                    }),
                                     m_currentFolderEmails.end());
        emit keywordTabsChanged();
        applyFilter();
    }
    if (sameAccount && m_searchFolder == mailbox) {
        m_searchResults.removeIf([&](const Email& email) {
            return messageIds.contains(email.messageId) && !failedIds.contains(email.messageId);
        });
        m_searchModel->setEmails(m_searchResults);
    }

    if (!result.failed.isEmpty()) {
        QStringList details;
        for (const ActionFailure& failure : result.failed)
            details << failure.messageId + QStringLiteral(": ") + failure.error;
        setLastError(details.join(QStringLiteral("; ")));
    } else {
        setLastError(QString());
    }

    // Reported as success even when result.failed names individual messages:
    // the server accepted and partially processed the request, and the
    // per-message trouble is in lastError. Same rule the synchronous form
    // used when it returned true here.
    emit actionCompleted(action, messageIds, true);
}

void MailController::archiveEmails(const QStringList& messageIds)
{
    performActionCommon(messageIds, QStringLiteral("archive"), std::nullopt);
}

void MailController::deleteEmails(const QStringList& messageIds)
{
    performActionCommon(messageIds, QStringLiteral("delete"), std::nullopt);
}

void MailController::markSpam(const QStringList& messageIds)
{
    performActionCommon(messageIds, QStringLiteral("spam"), std::nullopt);
}

void MailController::moveEmails(const QStringList& messageIds, const QString& targetFolder)
{
    performActionCommon(messageIds, QStringLiteral("move"), targetFolder);
}

void MailController::snoozeEmails(const QStringList& messageIds, const QDateTime& wakeAt)
{
    if (!snoozeTimeInWindow(wakeAt, QDateTime::currentDateTime())) {
        setLastError(i18n("That time is in the past or too far ahead"));
        emit actionCompleted(QStringLiteral("snooze"), messageIds, false);
        return;
    }
    performActionCommon(messageIds, QStringLiteral("snooze"), std::nullopt, wakeAt);
}

void MailController::unsnoozeEmails(const QStringList& messageIds)
{
    // The source mailbox is the current folder; from anywhere else this
    // would be an ordinary move to INBOX under another name.
    if (m_currentFolder != kSnoozedFolder) {
        emit actionCompleted(QStringLiteral("move"), messageIds, false);
        return;
    }
    performActionCommon(messageIds, QStringLiteral("move"), standardFolderWireName(StandardFolder::Inbox));
}

QVariantList MailController::snoozePresets() const
{
    const auto kindName = [](SnoozePreset::Kind kind) {
        switch (kind) {
        case SnoozePreset::Kind::LaterToday:
            return QStringLiteral("laterToday");
        case SnoozePreset::Kind::ThisEvening:
            return QStringLiteral("thisEvening");
        case SnoozePreset::Kind::Tomorrow:
            return QStringLiteral("tomorrow");
        case SnoozePreset::Kind::NextWeek:
            return QStringLiteral("nextWeek");
        }
        return QString();
    };
    QVariantList list;
    for (const SnoozePreset& preset : ::snoozePresets(QDateTime::currentDateTime()))
        list.append(QVariantMap{ { QStringLiteral("kind"), kindName(preset.kind) },
                                 { QStringLiteral("at"), preset.at } });
    return list;
}

QVariant MailController::snoozeCustomTime(const QString& date, const QString& time) const
{
    const std::optional<QDateTime> at = ::snoozeCustomTime(date, time, QDateTime::currentDateTime());
    return at.has_value() ? QVariant(*at) : QVariant();
}

void MailController::markRead(const QString& folder, const QStringList& messageIds)
{
    setReadState(folder, messageIds, true);
}

void MailController::markUnread(const QString& folder, const QStringList& messageIds)
{
    setReadState(folder, messageIds, false);
}

void MailController::applyStatus(const QString& folder, const QString& messageId, const QString& status)
{
    if (folder == m_currentFolder) {
        for (Email& email : m_currentFolderEmails) {
            if (email.messageId == messageId)
                email.status = status;
        }
    }
    m_model->setStatus(folder, messageId, status);
    if (folder == m_searchFolder) {
        for (Email& email : m_searchResults) {
            if (email.messageId == messageId)
                email.status = status;
        }
        m_searchModel->setStatus(folder, messageId, status);
    }
    emit readStateChanged(folder, messageId, status == QLatin1String("unread"));
}

void MailController::setReadState(const QString& folder, const QStringList& messageIds, bool read)
{
    // A server write like any other: a reader left open behind the PIN
    // overlay (a notification tap, say) must not change it before unlock.
    if (m_appLocked || messageIds.isEmpty())
        return;
    const QString target = read ? QStringLiteral("read") : QStringLiteral("unread");
    QUrl serverBaseUrl;
    RelayAuth auth;
    if (read) {
        const std::optional<DevicePairing> pairing = m_pairingStore.load();
        if (!pairing.has_value())
            return;
        serverBaseUrl = QUrl(pairing->serverBaseUrl);
        auth = RelayAuth{ pairing->deviceId, pairing->deviceSecret };
    } else if (!requirePairing(serverBaseUrl, auth)) {
        return;
    }
    const PairingIdentity owner = m_pairingStore.currentIdentity();

    QStringList changed;
    QHash<QString, QString> previous;
    for (const QString& id : messageIds) {
        const QString key = folder + QLatin1Char('\n') + id;
        if (m_readStateInFlight.contains(key) || changed.contains(id))
            continue;
        // An unsynced search hit changes in memory only.
        const bool cached = m_mailRepository.cachedEmail(folder, id).has_value();
        const std::optional<Email> email = lookupEmail(folder, id);
        if (!email.has_value() || email->isUnread() != read)
            continue;
        if (cached && !m_mailRepository.setCachedStatus(folder, id, target)) {
            if (!read)
                setLastError(i18n("Could not save the change on this device."));
            continue;
        }
        previous.insert(id, email->status);
        changed.append(id);
        m_readStateInFlight.insert(key);
        applyStatus(folder, id, target);
    }
    if (changed.isEmpty())
        return;
    emit keywordTabsChanged(); // their unread counts
    recountUnread();

    m_executor.run(
        this,
        [serverBaseUrl, auth, target, changed, folder](HttpClient& http) {
            RelayMailSource source(http);
            return source.performAction(serverBaseUrl, auth, target, changed, folder, std::nullopt);
        },
        [this, folder, target, changed, previous, read, owner](const ActionResult& result) {
            for (const QString& id : changed)
                m_readStateInFlight.remove(folder + QLatin1Char('\n') + id);
            // The pairing changed while this was out: the cache and search now
            // belong to another account, whose same-UID message a rollback would flip.
            if (!m_pairingStore.stillCurrent(owner))
                return;

            QStringList failed;
            if (result.error.has_value() || (!result.ok && result.failed.isEmpty())) {
                failed = changed;
            } else {
                for (const ActionFailure& failure : result.failed) {
                    if (changed.contains(failure.messageId))
                        failed.append(failure.messageId);
                }
            }
            for (const QString& id : failed) {
                // Changed since dispatch (a refresh or search brought the relay's answer): keep it.
                const std::optional<Email> email = lookupEmail(folder, id);
                if (!email.has_value() || email->status != target)
                    continue;
                if (!m_mailRepository.cachedEmail(folder, id).has_value()
                    || m_mailRepository.setCachedStatus(folder, id, previous.value(id)))
                    applyStatus(folder, id, previous.value(id));
            }
            if (!failed.isEmpty()) {
                emit keywordTabsChanged();
                recountUnread();
            }
            if (!read && !failed.isEmpty()) {
                setLastError(result.detail.isEmpty() ? i18n("Could not mark the message as unread.")
                                                     : result.detail);
            }
        });
}

// Shared by sendMail() and saveDraft(): both post the identical request
// body, so reading/encoding attachments must not diverge between them.
// Returns false and sets lastError on the first unreadable file or once the
// running total passes the cap.
bool MailController::readAttachments(const QStringList& paths, QVector<MailAttachmentUpload>& out, const QString& draftToken)
{
    // Matches Android's MAX_ATTACHMENT_BYTES / the backend's own cap.
    static constexpr qint64 kMaxAttachmentBytes = 25LL * 1024 * 1024;

    if (!draftSessionCurrent(draftToken))
        return false;
    QMimeDatabase mimeDb;
    out.clear();
    out.reserve(paths.size());
    qint64 totalBytes = 0;
    for (const QString& path : paths) {
        if (path.startsWith(QStringLiteral("kypost-draft:"))) {
            bool ok = false;
            const int index = path.mid(13).toInt(&ok);
            if (draftToken.isEmpty() || !ok || index < 0 || index >= m_draftAttachments.size()) {
                setLastError(i18n("This restored draft is no longer available. Reopen it from Drafts."));
                return false;
            }
            const auto& part = m_draftAttachments[index];
            totalBytes += part.data.size();
            if (totalBytes > kMaxAttachmentBytes) {
                setLastError(i18n("Attachments exceed the 25 MB limit"));
                return false;
            }
            out.append({part.name, part.mimeType, part.data});
            continue;
        }
        QFile file(path);
        if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly)) {
            setLastError(i18n("Could not open attachment: %1", path));
            return false;
        }
        // Never more than the cap allows: a multi-gigabyte file used to be
        // read whole, on this thread, before the limit was checked.
        if (totalBytes + file.size() > kMaxAttachmentBytes) {
            setLastError(i18n("Attachments exceed the 25 MB limit"));
            return false;
        }
        const QByteArray data = file.read(kMaxAttachmentBytes - totalBytes + 1);
        totalBytes += data.size();
        if (totalBytes > kMaxAttachmentBytes) {
            setLastError(i18n("Attachments exceed the 25 MB limit"));
            return false;
        }
        MailAttachmentUpload upload;
        upload.name = QFileInfo(path).fileName();
        upload.mimeType = mimeDb.mimeTypeForFile(path).name();
        upload.data = data;
        out.append(upload);
    }
    return true;
}

QVariantList MailController::mailFolders() const
{
    static constexpr StandardFolder kFolders[] = {
        StandardFolder::Inbox, StandardFolder::Drafts, StandardFolder::Junk,
        StandardFolder::Sent,  StandardFolder::Trash,  StandardFolder::Archive,
    };

    const auto entry = [](const QString& wireName, int depth, bool deletable, bool isStandard) {
        QVariantMap map;
        map[QStringLiteral("wireName")] = wireName;
        map[QStringLiteral("displayName")] = standardFolderDisplayName(wireName);
        map[QStringLiteral("depth")] = depth;
        map[QStringLiteral("deletable")] = deletable;
        map[QStringLiteral("isStandard")] = isStandard;
        return QVariant::fromValue(map);
    };

    QVariantList list;
    // Children come straight after their parent so the flat list reads as a
    // tree once the delegate indents by `depth`. Walking down from the roots
    // also hides rows orphaned by a rename or delete of their parent.
    const std::function<void(const QString&, int)> appendChildren = [&](const QString& parent, int depth) {
        if (depth > kMaxFolderDepth)
            return;
        for (const MailFolder& child : m_folderRepository.cachedFolders(parent)) {
            list.append(entry(child.path, depth, child.deletable, /*isStandard=*/false));
            appendChildren(child.path, depth + 1);
        }
    };
    const QVector<MailFolder> topLevel = m_folderRepository.cachedFolders(QString());
    for (StandardFolder folder : kFolders) {
        const QString wireName = standardFolderPath(folder, topLevel);
        // Standard mailboxes are never deletable -- the backend rejects it
        // outright (isBuiltinMailbox), so don't offer it.
        list.append(entry(wireName, 0, /*deletable=*/false, /*isStandard=*/true));
        appendChildren(wireName, 1);
    }
    // Top-level, so the relay refuses to delete it.
    list.append(entry(kSnoozedFolder, 0, /*deletable=*/false, /*isStandard=*/true));
    return list;
}

void MailController::refreshFolders()
{
    if (m_folderListsInFlight > 0)
        return;
    const std::optional<RelayRequestPlan> plan = m_folderRepository.planRequest();
    if (!plan.has_value())
        return; // unpaired: an ordinary state at startup, not an error

    // The top level, one level only: it carries the special-use roles.
    listFolderTree(*plan, QString(), kMaxFolderDepth);
    // Only Archive's tree, matching Android's folder picker: the other five
    // standard mailboxes have no subfolder UI, so listing them would be five
    // extra round-trips for nothing to render. A role learned by the listing
    // above takes effect on the next refresh.
    listFolderTree(*plan, folderPath(StandardFolder::Archive), 1);
}

// The relay lists one level per request, so the tree costs one listing per
// folder. The depth cap bounds a server that keeps answering with children.
void MailController::listFolderTree(const RelayRequestPlan& plan, const QString& parent, int depth)
{
    ++m_folderListsInFlight;
    m_executor.run(
        this,
        [endpoint = plan.endpoint, parent](HttpClient& http) {
            return FolderRepository::listWith(http, endpoint, parent);
        },
        [this, plan, parent, depth](const FolderListResult& result) {
            --m_folderListsInFlight;
            const MailFetchOutcome outcome = m_folderRepository.applyList(plan, parent, result);
            if (outcome.outcome == MailRepositoryOutcome::Success) {
                if (depth < kMaxFolderDepth) {
                    for (const MailFolder& child : result.folders)
                        listFolderTree(plan, child.path, depth + 1);
                }
            } else if (outcome.outcome != MailRepositoryOutcome::PairingChanged) {
                // Deliberately quiet: the sidebar still shows all six
                // standard mailboxes, so there is nothing for the user to act
                // on. PairingChanged is the correct outcome for a listing
                // that belongs to an account this device no longer has.
                qWarning("Folder refresh failed: %s", qUtf8Printable(outcome.detail));
            }
            if (m_folderListsInFlight == 0) {
                recountUnread(); // Archive's subtree may have changed
                emit foldersChanged();
            }
        });
}

// The three mutating verbs share everything but which request to make and
// which message to show, so they share a body. `onApplied` runs on this
// thread after the cache has been updated and is where the per-verb
// follow-up (re-selecting a renamed folder, say) goes.
void MailController::runFolderMutation(const QString& failureMessage,
                                        std::function<FolderRepository::FolderMutationFetch(HttpClient&,
                                                                                             const RelayEndpoint&)> work,
                                        std::function<void(const QString& resultingFolder)> onApplied)
{
    // A server write: a folder dialog left open under the PIN overlay must not
    // create, rename or delete anything before unlock. FolderDialog closes on
    // lock; this is the backstop for any other caller.
    if (m_appLocked) // no folder mutation while locked
        return;
    const std::optional<RelayRequestPlan> plan = m_folderRepository.planRequest();
    if (!plan.has_value()) {
        setLastError(i18n("Not paired"));
        emit folderMutationCompleted(false);
        return;
    }

    pushBusy();
    m_executor.run(
        this,
        [endpoint = plan->endpoint, work = std::move(work)](HttpClient& http) { return work(http, endpoint); },
        [this, plan = *plan, failureMessage, onApplied = std::move(onApplied)](
            const FolderRepository::FolderMutationFetch& fetched) {
            popBusy();
            const FolderRepository::FolderMutationOutcome outcome =
                m_folderRepository.applyMutation(plan, fetched);
            // The mutation did happen, on the account that is now gone. It is
            // neither a success to celebrate in this account's sidebar nor a
            // failure to blame the user for, so the completion is reported
            // false and no error text is shown.
            if (outcome.outcome == MailRepositoryOutcome::PairingChanged) {
                setLastError(QString());
                emit folderMutationCompleted(false);
                return;
            }
            if (outcome.outcome != MailRepositoryOutcome::Success) {
                setLastError(outcome.detail.isEmpty() ? failureMessage : outcome.detail);
                emit folderMutationCompleted(false);
                return;
            }
            setLastError(QString());
            onApplied(outcome.folder);
            recountUnread();
            emit foldersChanged();
            emit folderMutationCompleted(true);
        });
}

void MailController::createFolder(const QString& parent, const QString& name)
{
    runFolderMutation(
        i18n("Could not create folder"),
        [parent, name](HttpClient& http, const RelayEndpoint& endpoint) {
            return FolderRepository::createWith(http, endpoint, parent, name);
        },
        [](const QString&) {});
}

void MailController::renameFolder(const QString& folder, const QString& name)
{
    runFolderMutation(
        i18n("Could not rename folder"),
        [folder, name](HttpClient& http, const RelayEndpoint& endpoint) {
            return FolderRepository::renameWith(http, endpoint, folder, name);
        },
        [this, folder](const QString& resultingFolder) {
            // Selecting a folder that no longer exists under its old name
            // would fetch an empty mailbox, so fall back to Inbox when the
            // current selection was the one renamed.
            if (m_currentFolder == folder) {
                selectFolderInternal(resultingFolder.isEmpty()
                                          ? standardFolderWireName(StandardFolder::Inbox)
                                          : resultingFolder);
            }
        });
}

void MailController::deleteFolder(const QString& folder)
{
    runFolderMutation(
        i18n("Could not delete folder"),
        [folder](HttpClient& http, const RelayEndpoint& endpoint) {
            return FolderRepository::removeWith(http, endpoint, folder);
        },
        [this, folder](const QString&) {
            if (m_currentFolder == folder)
                selectFolderInternal(standardFolderWireName(StandardFolder::Inbox));
        });
}

quint64 MailController::saveDraft(const QString& to, const QString& cc, const QString& bcc, const QString& subject,
                                    const QString& body, const QStringList& attachmentFilePaths, const QString& draftToken,
                                    bool encrypt)
{
    return saveDraftInternal(to, cc, bcc, subject, body, attachmentFilePaths, /*thenOpenWebmail=*/QUrl(), draftToken, encrypt);
}

// `thenOpenWebmail`, when non-empty, is opened in the user's browser once the
// draft has actually reached the server. openWebmailDrafts() needs that
// ordering and cannot get it any other way now: the save no longer finishes
// before the call returns, and opening a browser onto a draft that is not
// there yet loses the user's message.
quint64 MailController::saveDraftInternal(const QString& to, const QString& cc, const QString& bcc,
                                            const QString& subject, const QString& body,
                                            const QStringList& attachmentFilePaths, const QUrl& thenOpenWebmail, const QString& draftToken,
                                            bool encrypt)
{
    if (m_appLocked || m_draftInFlight)
        return 0;
    QUrl serverBaseUrl;
    RelayAuth auth;
    if (!requirePairing(serverBaseUrl, auth))
        return 0;
    const auto pairing = m_pairingStore.load();
    if (!pairing)
        return 0;
    const PairingIdentity requestedBy = identityOf(*pairing);

    // A stale token stays "restored": readAttachments refuses it below.
    const bool restored = !draftToken.isEmpty() && (draftToken != m_draftToken || m_draftEncrypted);
    QVector<MailAttachmentUpload> attachments;
    if (!readAttachments(attachmentFilePaths, attachments, draftToken))
        return 0;

    enum class Failure { None, CustodyUnknown, NoOwnKey, IdentityMissing, Encryption };
    struct Outcome {
        SaveDraftResult saved;
        Failure failure = Failure::None;
        PgpEncryptStatus encryption = PgpEncryptStatus::Encrypted;
    };
    const quint64 token = m_nextPendingSendToken++;
    captureDraftReplacement(token, draftToken);
    const QString date = QDateTime::currentDateTime().toString(Qt::RFC2822Date);
    m_draftInFlight = true;
    pushBusy();
    m_executor.run(
        this,
        [serverBaseUrl, auth, to, cc, bcc, subject, body, attachments, date, restored, encrypt](HttpClient& http) {
            Outcome out;
            const auto identity = PgpBootstrapClient(http).fetch(serverBaseUrl, auth);
            const bool client = identity.protection == QStringLiteral("client");
            if (restored && !client) {
                out.failure = Failure::CustodyUnknown;
                return out;
            }
            const bool plaintextAllowed = identity.protection == QStringLiteral("server")
                || (identity.protection.isEmpty() && !identity.hasIdentity);
            if (!identity.ok || (!client && !plaintextAllowed)) {
                out.failure = Failure::CustodyUnknown;
                return out;
            }
            // Only a client-custody account can encrypt a draft to itself.
            if (encrypt && !client) {
                out.failure = Failure::NoOwnKey;
                return out;
            }
            QString encryptedDraft;
            if (client) {
                if (!identity.hasIdentity || identity.fingerprint.isEmpty() || identity.primaryAddress.isEmpty()) {
                    out.failure = Failure::IdentityMissing;
                    return out;
                }
                OutgoingMessage message;
                message.from = identity.primaryAddress;
                // Preserve display names and commas inside quoted names; the
                // relay parses the To list. The MIME writer sanitizes headers.
                message.to = {to};
                message.cc = {cc};
                message.subject = subject;
                message.body = body;
                message.mode = QStringLiteral("html");
                message.date = date;
                message.attachments = attachments;
                const EncryptedDraft encrypted = buildEncryptedDraft(message, bcc, identity.fingerprint);
                if (encrypted.status != PgpEncryptStatus::Encrypted) {
                    out.failure = Failure::Encryption;
                    out.encryption = encrypted.status;
                    return out;
                }
                encryptedDraft = QString::fromUtf8(encrypted.message);
            }
            out.saved = RelayMailSource(http).saveDraft(serverBaseUrl, auth, to, cc, bcc, subject, body,
                                                        QStringLiteral("html"), attachments, encryptedDraft);
            return out;
        },
        [this, token, requestedBy, thenOpenWebmail](const Outcome& outcome) {
            m_draftInFlight = false;
            popBusy();
            if (!m_pairingStore.stillCurrent(requestedBy)) {
                settleDraftReplacement(token, false);
                emit draftSaveCompleted(token, false);
                return;
            }
            const auto& result = outcome.saved;
            settleDraftReplacement(token, outcome.failure == Failure::None && !result.error.has_value() && result.ok);
            if (outcome.failure == Failure::NoOwnKey) {
                setLastError(QString());
                emit draftEncryptionUnavailable(token);
                emit draftSaveCompleted(token, false);
                return;
            }
            if (outcome.failure != Failure::None || result.error.has_value() || !result.ok) {
                if (outcome.failure == Failure::CustodyUnknown)
                    setLastError(i18n("Could not check this account's draft protection. Nothing was uploaded. Try again."));
                else if (outcome.failure == Failure::IdentityMissing)
                    setLastError(i18n("This account has no usable OpenPGP identity. The draft was not uploaded."));
                else if (outcome.failure == Failure::Encryption) {
                    if (outcome.encryption == PgpEncryptStatus::EngineUnavailable)
                        setLastError(i18n("GnuPG is unavailable. Install GnuPG to save an encrypted draft."));
                    else if (outcome.encryption == PgpEncryptStatus::NoSigningKey)
                        setLastError(i18n("Your OpenPGP key is unavailable. Enroll this device before saving the draft."));
                    else if (outcome.encryption == PgpEncryptStatus::CancelledOrWrongPassphrase)
                        setLastError(i18n("Key unlock was cancelled or failed. The draft was not uploaded."));
                    else if (outcome.encryption == PgpEncryptStatus::KeyRefused)
                        setLastError(i18n("GnuPG on this computer refused to use your key, so the draft was not uploaded. "
                                          "Install your system's updates, or write it in webmail."));
                    else
                        setLastError(i18n("Could not encrypt the draft. Nothing was uploaded."));
                } else if (result.error == NetworkError::ResponseTooLarge)
                    setLastError(i18n("The draft exceeds the server's 25 MiB request limit. Remove an attachment and try again."));
                else
                    setLastError(result.detail.isEmpty() ? i18n("Could not save draft") : result.detail);
                emit draftSaveCompleted(token, false);
                return;
            }
            setLastError(QString());
            if (!thenOpenWebmail.isEmpty() && (m_appLocked || !QDesktopServices::openUrl(thenOpenWebmail))) {
                setLastError(i18n("Saved to Drafts, but %1 could not open your browser.", QStringLiteral(KY_BRAND_NAME)));
                emit draftSaveCompleted(token, false);
                return;
            }
            emit draftSaveCompleted(token, true);
        });
    return token;
}

quint64 MailController::sendMail(const QString& to, const QString& cc, const QString& bcc, const QString& subject,
                                   const QString& body, const QStringList& attachmentFilePaths, bool sign,
                                   bool encrypt, const QString& draftToken, const QString& replyToMessageId,
                                   const QString& replyToMailbox, qint64 sendAtMs)
{
    // FIRST statement, before any early return below: PendingSend's own doc
    // comment promises the cached plaintext dies when a fresh send starts,
    // and the guards below (not paired, unreadable/oversized attachment) used
    // to return without honoring that, leaving a previous refusal's payload
    // alive past the composition that made it.
    m_pendingSend = {};
    // A stale token goes the encrypted way too, where readAttachments refuses it.
    if (!draftToken.isEmpty() && (draftToken != m_draftToken || m_draftEncrypted))
        return sendClientEncrypted(to, cc, bcc, subject, body, attachmentFilePaths, draftToken, sendAtMs,
                                   replyToMessageId, replyToMailbox);

    QDateTime sendAt;
    if (!acceptSendAt(sendAtMs, sendAt))
        return 0;
    QUrl serverBaseUrl;
    RelayAuth auth;
    if (!requirePairing(serverBaseUrl, auth))
        return 0;

    QVector<MailAttachmentUpload> attachments;
    if (!readAttachments(attachmentFilePaths, attachments, draftToken))
        return 0;

    const QString sendMode = QStringLiteral("html");
    const quint64 sendToken = m_nextPendingSendToken++;
    captureDraftReplacement(sendToken, draftToken);

    // Field order matters -- PendingSend is aggregate-initialized. Fifteen
    // fields: valid, to, cc, bcc, subject, body, mode, attachments, sign,
    // encrypt, token, replyToMessageId, replyToMailbox, owner, ownerServer.
    m_pendingSend = PendingSend{ true, to, cc, bcc, subject, body, sendMode, attachments,
                                 sign, encrypt, sendToken, replyToMessageId, replyToMailbox,
                                 m_pairingStore.currentIdentity(), serverBaseUrl };
    // The pickup re-send carries no sendAt, so a scheduled send never offers it.
    if (sendAt.isValid())
        m_pendingSend = {};

    // What this plain send asks of the account is checked first, as a draft
    // save does: Compose took this path because the custody answer was
    // missing or stale, and for an account that encrypts on this device that
    // used to mean the message went out unencrypted, without a word.
    struct Outcome {
        SendMailResult result;
        bool encryptsHere = false;
    };
    pushBusy();
    m_executor.run(
        this,
        [serverBaseUrl, auth, to, cc, bcc, subject, body, sendMode, attachments, sign, encrypt, replyToMessageId,
         replyToMailbox, sendAt](HttpClient& http) {
            Outcome out;
            const PgpBootstrapResult custody = PgpBootstrapClient(http).fetch(serverBaseUrl, auth);
            if (!custody.ok) {
                out.result.error = NetworkError::Server;
                out.result.detail = i18n("Could not check how this account protects mail. Nothing was sent. Try again.");
                return out;
            }
            // Never a plain send for such an account, with or without GnuPG
            // here: without it, the refreshed controls offer webmail instead.
            if (custody.protection == QStringLiteral("client")) {
                out.encryptsHere = true;
                out.result.error = NetworkError::Server;
                out.result.detail = openPgpEngineAvailable()
                    ? i18n("This account's mail is encrypted on this computer. Nothing was sent; press Send again to send it encrypted.")
                    : i18n("This account's mail is encrypted, and GnuPG is not available on this computer. Nothing was sent; continue in webmail to send it.");
                return out;
            }
            out.result = [&] {
                RelayMailSource source(http);
                if (sendAt.isValid()) {
                    if (const QString refusal = schedulingRefusal(source, serverBaseUrl, auth); !refusal.isEmpty()) {
                        SendMailResult refused;
                        refused.error = NetworkError::Server;
                        refused.detail = refusal;
                        return refused;
                    }
                }
                return source.sendMail(serverBaseUrl, auth, to, cc, bcc, subject, body, sendMode, attachments, sign,
                                        encrypt, /*allowPickupFallback=*/false, replyToMessageId, replyToMailbox,
                                        sendAt);
            }();
            return out;
        },
        [this, sendToken](const Outcome& outcome) {
            if (outcome.encryptsHere) {
                if (m_pendingSend.token == sendToken) // never another composer's
                    m_pendingSend = {};
                refreshPgpComposeState(/*force=*/true); // Compose then takes the encrypted path
            }
            finishSend(sendToken, outcome.result);
        });
    return sendToken;
}

void MailController::finishSend(quint64 sendToken, const SendMailResult& result)
{
    popBusy();

    if (result.pickupFallbackNeeded) {
        // Nothing was delivered; the pending payload stays cached for the
        // confirmed re-send. The server's list is authoritative -- it ran
        // WKD discovery too, and may name an address typed since the last
        // preflight.
        //
        // A refusal that opens a confirmation is not an error to read: clear
        // any stale lastError so a leftover red line doesn't sit under the
        // dialog contradicting it.
        setLastError(QString());
        emit pickupFallbackRequired(sendToken, result.keylessRecipients);
        emit sendCompleted(sendToken, false);
        return;
    }
    settleDraftReplacement(sendToken, result.ok && !result.clientSideNeeded);
    if (result.clientSideNeeded) {
        // Categorical: no re-send from this client can fix it.
        m_pendingSend = {};
        m_pgpHandoffToWebmail = true;
        // One source of truth rather than a compound `visible` expression in
        // QML: a client-custody account must show the handoff block INSTEAD OF
        // the Encrypt/Sign toggles, never both, so clear the two flags that
        // draw them here.
        m_pgpCanEncrypt = false;
        m_pgpCanSign = false;
        emit pgpComposeStateChanged();
        setLastError(i18n("This account's PGP key is held only in your browser, so this app cannot "
                           "encrypt on its behalf. Continue in webmail to send it."));
        emit sendCompleted(sendToken, false);
        return;
    }

    // Only clear the pending send if it is still THIS send's. A second
    // composer that started its own send while this reply was in flight has
    // already replaced m_pendingSend, and clearing it here would throw away
    // that composition's payload -- so its user's confirmation would find
    // nothing to re-send.
    if (m_pendingSend.token == sendToken)
        m_pendingSend = {};

    if (result.replyThreadingRefused) {
        // Nothing was sent. Re-sending unthreaded is the user's call.
        setLastError(i18n("Not sent: the server could not link this reply to the message it answers (%1). "
                          "Press Send again to send it as a new conversation.",
                          result.detail));
        emit replyThreadingRefused(sendToken);
        emit sendCompleted(sendToken, false);
        return;
    }
    if (!result.ok) {
        // Same shape as every other failure in this class: prefer the
        // server's own detail, fall back to localized wording.
        setLastError(result.detail.isEmpty() ? i18n("Could not send message") : result.detail);
        emit sendCompleted(sendToken, false);
        return;
    }
    if (result.scheduledAt.isValid())
        announceScheduled(result.scheduledAt);
    if (!result.warning.isEmpty())
        emit sendWarning(result.warning);
    setLastError(QString());
    emit sendCompleted(sendToken, true);
}

bool MailController::acceptSendAt(qint64 sendAtMs, QDateTime& sendAt)
{
    if (sendAtMs == 0)
        return true;
    sendAt = QDateTime::fromMSecsSinceEpoch(sendAtMs);
    if (sendAtAccepted(sendAt, QDateTime::currentDateTime()))
        return true;
    setLastError(i18n("That time is in the past or too far ahead. Nothing was sent."));
    return false;
}

// Through the after-send notice: the composer closes on success.
void MailController::announceScheduled(const QDateTime& at)
{
    emit sendWarning(i18n("Scheduled for %1. Cancel it from Scheduled.",
                          QLocale().toString(at.toLocalTime(), QLocale::ShortFormat)));
}

// Re-sends the exact payload the server refused, with allowPickupFallback
// set. Byte-identical by construction: nothing is rebuilt, no file is
// re-read, and the preflight is not re-run. Returns false without sending
// when there is no pending send, or when `token` names a different one, so
// neither a stray confirm nor a confirmation collected in some other
// composer's dialog can mail anything.
quint64 MailController::confirmPickupFallbackSend(quint64 token)
{
    if (!m_pendingSend.valid || m_pendingSend.token != token)
        return 0;
    QUrl serverBaseUrl;
    RelayAuth auth;
    if (!requirePairing(serverBaseUrl, auth))
        return 0;
    // The account, not the registration: a Reconnect of the same account
    // mints a new device id, and its refused message is still its own. The
    // relay is part of the account; subscriber ids are only unique per relay.
    const QString currentSubscriber = m_pairingStore.currentIdentity().subscriberId;
    if (currentSubscriber.isEmpty() || currentSubscriber != m_pendingSend.owner.subscriberId || serverBaseUrl != m_pendingSend.ownerServer) {
        discardPendingSend(token);
        return 0;
    }

    const PendingSend pending = m_pendingSend;
    // Cleared before the call, not after: the opt-in is per-message, and a
    // failure here must not leave a payload a second confirm could re-send.
    m_pendingSend = {};

    // Re-uses the SAME token rather than minting a fresh one. The confirmed
    // re-send is the same logical send the composer started, so the composer
    // that is waiting on `token` is the one that must hear about it.
    const quint64 sendToken = token;

    // Bracketed the same way sendMail()/saveDraft() are. Without it the
    // "Sending…" indicator never appears and Send stays enabled for the whole
    // 30s HttpClient timeout, so a user who sees nothing happen presses Send
    // again -- which takes another 409, another confirmation, and delivers
    // the message twice.
    pushBusy();
    m_executor.run(
        this,
        [serverBaseUrl, auth, pending](HttpClient& http) {
            RelayMailSource source(http);
            return source.sendMail(serverBaseUrl, auth, pending.to, pending.cc, pending.bcc, pending.subject,
                                    pending.body, pending.mode, pending.attachments, pending.sign,
                                    pending.encrypt, /*allowPickupFallback=*/true, pending.replyToMessageId,
                                    pending.replyToMailbox);
        },
        // Same outcomes as a first send, including a threading refusal.
        [this, sendToken](const SendMailResult& result) { finishSend(sendToken, result); });
    return sendToken;
}

// Cancelling the dialog drops the cached plaintext rather than holding it
// for a confirm that may never come. Only the send the dialog was opened for:
// another composer's newer refusal may be pending by now.
void MailController::discardPendingSend(quint64 token)
{
    if (!m_pendingSend.valid || m_pendingSend.token != token)
        return;
    settleDraftReplacement(m_pendingSend.token, false);
    m_pendingSend = {};
}

// Called when Compose opens. A failure leaves every control hidden --
// "couldn't check" is never "no PGP".
void MailController::refreshPgpComposeState(bool force)
{
    // Unconditional, ahead of the cache check below: pgpKeylessRecipients is
    // singleton state belonging to whatever was composed last, so a fresh
    // composer that ticks Encrypt would otherwise flash the PREVIOUS
    // message's keyless addresses until this session's debounce lands.
    if (!m_pgpKeylessRecipients.isEmpty()) {
        m_pgpKeylessRecipients.clear();
        emit pgpKeylessRecipientsChanged();
    }

    // At most one bootstrap fetch per session. Custody mode is fixed at key
    // creation and cannot change within a session, so re-asking on every
    // compose open buys nothing. The original reason for the cache was
    // sharper -- this was a synchronous call from Compose.qml's
    // Component.onCompleted, i.e. a nested event loop while the object tree
    // was still being built -- and that reason is gone; the cache is kept
    // for the remaining one.
    if (m_pgpComposeStateFetched && !force && m_pairingStore.stillCurrent(m_accountAddressesOwner))
        return;
    // Another account's answer, or none: no controls until this one's lands.
    if (m_pgpComposeStateFetched && !m_pairingStore.stillCurrent(m_accountAddressesOwner)) {
        m_pgpComposeStateFetched = false;
        m_pgpCanEncrypt = false;
        m_pgpCanSign = false;
        m_pgpHandoffToWebmail = false;
        emit pgpComposeStateChanged();
    }
    fetchPgpBootstrap();
}

void MailController::loadAccountAddresses()
{
    if (!m_pairingStore.stillCurrent(m_accountAddressesOwner))
        fetchPgpBootstrap();
}

QStringList MailController::replyAllRecipients(const QString& sender, const QString& to, const QString& cc) const
{
    const bool ours = m_pairingStore.stillCurrent(m_accountAddressesOwner);
    return ::replyAllRecipients(sender, to, cc, ours ? m_accountAddresses : QStringList());
}

QStringList MailController::replyRecipients(const QString& sender, const QString& to) const
{
    const bool ours = m_pairingStore.stillCurrent(m_accountAddressesOwner);
    return ::replyRecipients(sender, to, ours ? m_accountAddresses : QStringList());
}

void MailController::fetchPgpBootstrap()
{
    // Coalescing: Compose can be opened twice before the first answer lands.
    if (m_pgpBootstrapInFlight)
        return;

    QUrl serverBaseUrl;
    RelayAuth auth;
    if (!requirePairing(serverBaseUrl, auth))
        return; // not cached: pairing later must still get a real answer

    const PairingIdentity requestedBy = m_pairingStore.currentIdentity();

    m_pgpBootstrapInFlight = true;
    m_executor.run(
        this,
        [serverBaseUrl, auth](HttpClient& http) {
            PgpBootstrapClient client(http);
            return client.fetch(serverBaseUrl, auth);
        },
        [this, requestedBy](const PgpBootstrapResult& bootstrap) {
            m_pgpBootstrapInFlight = false;
            // This answer describes the PREVIOUS account's key custody, and
            // it decides whether compose offers to sign and encrypt at all.
            // Applying it to the account paired now would either hide those
            // controls from someone entitled to them or offer them to someone
            // whose server has no identity to use. Left unfetched instead, so
            // the next compose open asks again.
            if (!m_pairingStore.stillCurrent(requestedBy))
                return;
            const PgpComposeState state = bootstrap.ok
                ? pgpComposeStateOf(bootstrap.hasIdentity, bootstrap.protection)
                : pgpComposeStateOf(std::nullopt, std::nullopt);

            // Only a real answer is cached. "Couldn't check" is not a custody
            // mode, so caching a failure would hide the PGP controls for the
            // rest of the session over one transient 503; the next compose
            // open retries instead.
            m_pgpComposeStateFetched = bootstrap.ok;
            if (bootstrap.ok) {
                m_accountAddresses = bootstrap.addresses;
                m_accountAddressesOwner = requestedBy;
            }
            m_pgpCanEncrypt = state.canEncrypt;
            m_pgpCanSign = state.canSign;
            m_pgpHandoffToWebmail = state.handoffToWebmail;
            emit pgpComposeStateChanged();
        });
}

// Inline, non-blocking warning only. This is a LOWER BOUND: check reads the
// user's contacts, while the send path also runs WKD/keyserver discovery, so
// an address named here may still be encrypted to successfully. Never
// phrase the result as a prediction, and never let it gate the send -- the
// server's 409 is the gate.
//
// Deliberately NOT bracketed with setBusy(): that would disable Send while
// the user is still typing recipients.
void MailController::preflightRecipients(const QString& to, const QString& cc, const QString& bcc)
{
    // Still dropped while one is in flight, but for a plainer reason than
    // before. This used to be a re-entrancy defence: check() ran a nested
    // QEventLoop that kept firing Compose.qml's 500ms debounce, so typing
    // landed back here one frame deeper per half-second, and the results
    // unwound LIFO -- the LAST write to m_pgpKeylessRecipients was the OLDEST
    // request's answer, an inline warning naming an address already removed.
    // Nothing re-enters now, so this is ordinary coalescing; dropping is
    // still right because this is a debounced advisory lower bound, not a
    // gate, and the next keystroke restarts the timer anyway.
    if (m_preflightInFlight)
        return;

    QUrl serverBaseUrl;
    RelayAuth auth;
    if (!requirePairing(serverBaseUrl, auth))
        return;

    QStringList addresses;
    for (const QString& field : { to, cc, bcc })
        addresses += field.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (QString& address : addresses)
        address = address.trimmed();
    addresses.removeAll(QString());

    if (addresses.isEmpty()) {
        applyKeylessRecipients({});
        return;
    }

    const PairingIdentity requestedBy = m_pairingStore.currentIdentity();

    m_preflightInFlight = true;
    m_executor.run(
        this,
        [serverBaseUrl, auth, addresses](HttpClient& http) {
            PgpRecipientChecker checker(http);
            return checker.check(serverBaseUrl, auth, addresses);
        },
        [this, requestedBy](const RecipientKeyCheckResult& result) {
            m_preflightInFlight = false;
            // Which recipients the PREVIOUS account had keys for says nothing
            // about this one. Clear rather than keep: a stale all-clear is
            // the one outcome this warning must never show.
            if (!m_pairingStore.stillCurrent(requestedBy)) {
                applyKeylessRecipients(QStringList());
                return;
            }
            // A failed preflight shows nothing rather than a false all-clear
            // -- and clears whatever it showed before, rather than leaving a
            // stale list standing in for an answer this call did not get.
            applyKeylessRecipients(result.ok ? result.keylessRecipients : QStringList());
        });
}

void MailController::applyKeylessRecipients(const QStringList& keyless)
{
    if (keyless == m_pgpKeylessRecipients)
        return;
    m_pgpKeylessRecipients = keyless;
    emit pgpKeylessRecipientsChanged();
}

// Saves the composition to Drafts, then opens webmail there in the user's
// browser -- never an embedded view, which shares no session and would put
// an account-password field inside this app.
//
// Returns false without opening anything if the draft did not save: opening
// a browser onto a draft that is not there loses the user's message. Also
// returns false when the pairing's base URL is not https, since
// webmailMailboxUrl() refuses to build a link from a downgraded base.
quint64 MailController::openWebmailDrafts(const QString& to, const QString& cc, const QString& bcc,
                                            const QString& subject, const QString& body,
                                            const QStringList& attachmentFilePaths, const QString& draftToken)
{
    // Pairing is checked first so the two distinct failures read distinctly:
    // webmailMailboxUrl() returns an empty URL for an unpaired client just as
    // it does for a plain-http one, and reporting "paired over an insecure
    // connection" to someone who is not paired at all is simply wrong.
    QUrl serverBaseUrl;
    RelayAuth auth;
    if (!requirePairing(serverBaseUrl, auth)) // sets "Not paired"
        return 0;

    const QUrl url = webmailMailboxUrl(webmailBaseUrl(), folderPath(StandardFolder::Drafts));
    // Checked BEFORE saving: a draft saved for a handoff that cannot open
    // leaves the user with a silently duplicated draft and no browser.
    if (url.isEmpty()) {
        setLastError(i18n("This device is paired over an insecure connection, so %1 cannot open "
                           "webmail for you. Open your mail in a browser to send this message.", QStringLiteral(KY_BRAND_NAME)));
        return 0;
    }
    // The browser is opened by the save's completion handler, not here: the
    // save no longer finishes before this returns, and opening a browser onto
    // a draft that has not landed yet loses the user's message.
    // Offered only where Encrypt is not: the account's key is in the browser.
    return saveDraftInternal(to, cc, bcc, subject, body, attachmentFilePaths, url, draftToken, /*encrypt=*/false);
}

void MailController::listAttachments(const QString& mailbox, const QString& messageId)
{
    QUrl serverBaseUrl;
    RelayAuth auth;
    if (!requirePairing(serverBaseUrl, auth)) {
        emit attachmentsListed(mailbox, messageId, {});
        return;
    }

    // The names, sizes and types belong to the account that asked (AGENTS.md
    // 6g): a reader left open across a re-pair would show them under the next.
    const PairingIdentity listedFor = m_pairingStore.currentIdentity();
    pushBusy();
    m_executor.run(
        this,
        [serverBaseUrl, auth, mailbox, messageId](HttpClient& http) {
            RelayMailSource source(http);
            return source.listAttachments(serverBaseUrl, auth, mailbox, messageId);
        },
        [this, mailbox, messageId, listedFor](const ListAttachmentsResult& result) {
            popBusy();
            if (!m_pairingStore.stillCurrent(listedFor)) {
                emit attachmentsListed(mailbox, messageId, {});
                return;
            }
            if (result.error.has_value()) {
                setLastError(result.detail.isEmpty() ? i18n("Could not list attachments") : result.detail);
                emit attachmentsListed(mailbox, messageId, {});
                return;
            }
            setLastError(QString());

            QVariantList list;
            list.reserve(result.attachments.size());
            for (const MailAttachmentInfo& info : result.attachments) {
                QVariantMap entry;
                entry[QStringLiteral("index")] = info.index;
                entry[QStringLiteral("name")] = safeAttachmentName(info.name); // as shown, not only as saved
                entry[QStringLiteral("mimeType")] = info.mimeType;
                entry[QStringLiteral("size")] = info.size;
                // For the invite card (Invites.load): a relay without it
                // would send an RSVP as plain mail, so it gets no buttons.
                entry[QStringLiteral("calendarMethod")] = info.calendarMethod;
                list.append(entry);
            }
            emit attachmentsListed(mailbox, messageId, list);
        });
}

QString MailController::dedupedFilePath(const QString& directory, const QString& fileName)
{
    const QFileInfo info(fileName);
    const QString baseName = info.completeBaseName();
    const QString suffix = info.suffix();

    // Bounded. The original loop had no cap, so a directory already holding
    // every candidate name (or a filesystem whose exists() keeps answering
    // true) spun forever on the GUI thread.
    static constexpr int kMaxDedupeAttempts = 1000;

    QString candidate = fileName;
    for (int suffixCounter = 1; suffixCounter <= kMaxDedupeAttempts; ++suffixCounter) {
        if (!QFile::exists(directory + QStringLiteral("/") + candidate))
            return directory + QStringLiteral("/") + candidate;
        candidate = suffix.isEmpty()
            ? QStringLiteral("%1 (%2)").arg(baseName).arg(suffixCounter)
            : QStringLiteral("%1 (%2).%3").arg(baseName).arg(suffixCounter).arg(suffix);
    }
    return QString(); // caller reports "could not write"
}

// Creates `path` for writing, failing rather than truncating if something is
// already there.
//
// QFile::open(WriteOnly) happily clobbers an existing file, which turns
// dedupedFilePath()'s exists() check into a check-then-use race: two
// downloads of the same attachment name resolve to the same path (entirely
// reachable given how easily these blocking calls interleave) and one
// silently overwrites the other. QIODevice::NewOnly is Qt's O_EXCL
// equivalent and closes it by construction.
bool MailController::openForExclusiveWrite(QFile& file, const QString& path)
{
    if (path.isEmpty() || StoreGate::closed()) // a download that arrives during a full wipe
        return false;
    file.setFileName(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly);
}

// Writes `data` in full or leaves nothing behind.
//
// Every attachment write used to discard both the mkpath() result and the
// qint64 that write() returns, so a full disk produced a truncated file on
// disk and a "saved" message in the UI.
bool MailController::writeAllOrRemove(QFile& file, const QByteArray& data)
{
    const qint64 written = file.write(data);
    const bool flushed = file.flush();
    file.close();
    if (written == data.size() && flushed)
        return true;
    file.remove();
    return false;
}

void MailController::downloadAttachment(const QString& mailbox, const QString& messageId, int index,
                                         const QString& suggestedName)
{
    QUrl serverBaseUrl;
    RelayAuth auth;
    if (!requirePairing(serverBaseUrl, auth)) {
        emit attachmentDownloaded(messageId, index, false);
        return;
    }

    // Captured at dispatch: which account this attachment belongs to.
    const PairingIdentity requestedBy = m_pairingStore.currentIdentity();

    pushBusy();
    m_executor.run(
        this,
        [serverBaseUrl, auth, mailbox, messageId, index](HttpClient& http) {
            RelayMailSource source(http);
            return source.downloadAttachment(serverBaseUrl, auth, mailbox, messageId, index);
        },
        [this, requestedBy, messageId, index, suggestedName](const DownloadAttachmentResult& result) {
            popBusy();
            // Nothing is written, and nothing is opened. The ephemeral branch
            // of storeDownloadedAttachment() hands the file straight to the
            // desktop, so proceeding here would not merely leave the previous
            // account's attachment on disk -- it would open it in front of
            // whoever is using the device now.
            if (!m_pairingStore.stillCurrent(requestedBy)) {
                emit attachmentDownloaded(messageId, index, false);
                return;
            }
            // Nor in front of the PIN screen: the app locked while this was
            // downloading, and the ephemeral branch would open it over the lock.
            if (m_appLocked && !result.data.isEmpty()) {
                setLastError(i18n("%1 locked before the download finished, so it was not saved. Download it again.", QStringLiteral(KY_BRAND_NAME)));
                emit attachmentDownloaded(messageId, index, false);
                return;
            }
            // Everything below -- the filename hardening, the exclusive
            // create, the ephemeral open -- stays on THIS thread. Only the
            // fetch moved. QStandardPaths, the 5-minute delete QTimer and
            // m_ephemeralAttachments all belong here, and the security
            // properties of that code are hard-won; running it somewhere
            // else would be a rewrite, not a move.
            emit attachmentDownloaded(messageId, index, storeDownloadedAttachment(suggestedName, result));
        });
}

// The half of downloadAttachment() that must not leave this thread: turns a
// fetched attachment into either a file in Downloads or an ephemeral open.
bool MailController::storeDownloadedAttachment(const QString& suggestedName,
                                                 const DownloadAttachmentResult& result)
{
    if (result.error.has_value()) {
        setLastError(result.detail.isEmpty() ? i18n("Download failed") : result.detail);
        return false;
    }

    // Prefer the caller-supplied name (QML typically already has the
    // attachment's display name from listAttachments()); fall back to
    // whatever filename the download response's Content-Disposition header
    // carried, and finally to a generic name if both are somehow empty.
    QString name = suggestedName.isEmpty() ? result.filename : suggestedName;
    // Both sources are attacker-influenced (an attachment's display name and
    // Content-Disposition filename both originate from the mail message
    // itself), so strip any path component before using it to build a
    // filesystem path below -- QFileInfo::fileName() keeps only the segment
    // after the last '/', which neutralizes a "../../.ssh/authorized_keys"-
    // style name regardless of how many traversal segments it contains.
    //
    // C0 controls are stripped FIRST, and NUL is the one that matters:
    // QFile::open() passes the encoded path to open(2), which truncates at a
    // NUL, while QFile::exists()/QFileInfo::exists()/QFile::remove() all
    // reject the same string. A sender-chosen "Invoice.desktop\0.pdf"
    // therefore satisfied the ephemeral path's MIME-driven extension forcing
    // -- which computes ".pdf" from what it believes is the whole name --
    // while creating "Invoice.desktop" on disk, handing the desktop's
    // handler choice back to the sender. The same split silently no-ops the
    // 5-minute delete timer, the exit cleanup and the write rollback, so the
    // file outlived the session in the one mode that promises it cannot.
    name.removeIf([](QChar c) {
        // Format characters too: U+202E turned "Invoice_\u202Efdp.html" into
        // a name that reads "Invoice_lmth.pdf" and opens as HTML.
        return c.unicode() < 0x20 || c.unicode() == 0x7f || c.category() == QChar::Other_Format;
    });
    name = QFileInfo(name).fileName();
    if (name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral(".."))
        name = QStringLiteral("attachment");

    if (m_settingsStore.hostileLocationProtectionEnabled())
        return openAttachmentEphemerally(name, result.mimeType, result.data);

    const QString downloadDir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (!QDir().mkpath(downloadDir)) {
        setLastError(i18n("Could not create the download folder %1", downloadDir));
        return false;
    }
    const QString targetPath = dedupedFilePath(downloadDir, name);

    QFile outFile;
    if (!openForExclusiveWrite(outFile, targetPath)) {
        setLastError(i18n("Could not write attachment to %1", downloadDir));
        return false;
    }
    if (!writeAllOrRemove(outFile, result.data)) {
        setLastError(i18n("The attachment could not be written in full (is the disk full?)."));
        return false;
    }

    setLastError(QString());
    return true;
}

// Attachment types this app is willing to hand to the desktop's own handler.
//
// Deliberately short and deliberately not derived from the filename. The
// ephemeral-open path below invokes QDesktopServices::openUrl on bytes that
// came out of a mail message, and the handler the desktop picks is chosen by
// suffix -- so "Invoice.pdf.desktop", "notes.pdf.html" or any of the other
// double-extension classics used to be enough to get an arbitrary handler
// launched with the user's full session privileges. Worse, this only ever
// happened in Hostile Location Protection mode: the one mode meant for users
// who expect to be attacked was the only one that auto-opened hostile input.
//
// The declared MIME type from the server's attachment listing is the gate,
// and the extension is then forced to match it, so a mismatch cannot smuggle
// a different handler in.
static const QHash<QString, QString>& viewableAttachmentTypes()
{
    static const QHash<QString, QString> kTypes = {
        { QStringLiteral("application/pdf"), QStringLiteral("pdf") },
        { QStringLiteral("image/png"), QStringLiteral("png") },
        { QStringLiteral("image/jpeg"), QStringLiteral("jpg") },
        { QStringLiteral("image/gif"), QStringLiteral("gif") },
        { QStringLiteral("image/webp"), QStringLiteral("webp") },
        { QStringLiteral("text/plain"), QStringLiteral("txt") },
    };
    return kTypes;
}

// Hostile Location Protection: never write an attachment to Downloads.
//
// The nearest Linux equivalent to Android's disk-free ContentProvider pipe
// is a file in XDG_RUNTIME_DIR, which on essentially every current distro is
// a tmpfs mount -- so the bytes stay in RAM rather than reaching persistent
// storage. This is a real improvement but NOT identical to "never touches
// disk": tmpfs pages can be swapped, and a distro that backs
// XDG_RUNTIME_DIR differently would lose the property entirely. The UI says
// "View (temporary)" rather than "Save" so the weaker guarantee is not
// oversold.
bool MailController::openAttachmentEphemerally(const QString& name, const QString& declaredMimeType,
                                                const QByteArray& data)
{
    if (m_appLocked)
        return false;
    // Type gate, before a single byte is written. See
    // viewableAttachmentTypes() for why the server-declared type decides and
    // the filename does not.
    const auto typeEntry = viewableAttachmentTypes().constFind(declaredMimeType.trimmed().toLower());
    if (typeEntry == viewableAttachmentTypes().constEnd()) {
        setLastError(i18n("%2 will not open attachments of this type (%1). Turn off Hostile "
                           "Location Protection to save it and open it yourself.",
                           declaredMimeType.isEmpty() ? i18n("unknown") : declaredMimeType, QStringLiteral(KY_BRAND_NAME)));
        return false;
    }

    // Prefer XDG_RUNTIME_DIR (tmpfs, 0700, per-user) over TempLocation,
    // which is usually /tmp and usually disk-backed and world-traversable.
    QString baseDir = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (baseDir.isEmpty())
        baseDir = QStandardPaths::writableLocation(QStandardPaths::TempLocation);

    // Fail closed on a PREDICTABLE path. Another local user can create
    // /tmp/kypost-attachments first: mkpath() then succeeds because it
    // exists, the chmod fails because it is not ours, and both results used
    // to be dropped -- so the mail went in anyway.
    const QString dir = baseDir + QStringLiteral("/kypost-attachments");
    // Symlink first: a link sends the bytes wherever it points, and the
    // permission check below would only ever see the target's mode.
    if (QFileInfo(dir).isSymLink()) {
        setLastError(i18n("%2 will not write this attachment: the temporary location (%1) is a link "
                           "to somewhere else.",
                           dir, QStringLiteral(KY_BRAND_NAME)));
        return false;
    }
    if (PrivatePath::ensureDirectory(dir) != PrivatePath::Status::Ready) {
        setLastError(i18n("%2 will not write this attachment: the temporary location (%1) cannot be "
                           "made private to you.",
                           dir, QStringLiteral(KY_BRAND_NAME)));
        return false;
    }

    // Force the extension to the one the allowlisted MIME type implies,
    // rather than keeping whatever the message asked for. Without this,
    // "report.pdf.desktop" declared as application/pdf would pass the gate
    // above and still be launched as a .desktop file.
    const QString safeBaseName = QFileInfo(name).completeBaseName();
    const QString safeName = (safeBaseName.isEmpty() ? QStringLiteral("attachment") : safeBaseName)
        + QLatin1Char('.') + typeEntry.value();

    const QString path = dedupedFilePath(dir, safeName);
    QFile outFile;
    if (!openForExclusiveWrite(outFile, path)) {
        setLastError(i18n("Could not open the attachment"));
        return false;
    }
    // Owner-only before any bytes are written, so the content is never
    // briefly readable by other local users -- and proven on the file that is
    // now on the disk, because chmod reports success and changes nothing on a
    // filesystem with no permission bits.
    if (!outFile.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
        || !PrivatePath::isPrivate(path)) {
        outFile.close();
        QFile::remove(path);
        setLastError(i18n("%1 will not write this attachment: it cannot be kept unreadable to other "
                           "users of this machine.", QStringLiteral(KY_BRAND_NAME)));
        return false;
    }
    if (!writeAllOrRemove(outFile, data)) {
        setLastError(i18n("The attachment could not be written in full (is the disk full?)."));
        return false;
    }

    // Tracked only once there is something to hand over. A launch that never
    // happened leaves no file for a viewer to read, so it leaves none here.
    if (!m_launchAttachment(QUrl::fromLocalFile(path))) {
        QFile::remove(path);
        setLastError(i18n("%1 could not open the attachment with any installed application.", QStringLiteral(KY_BRAND_NAME)));
        return false;
    }
    m_ephemeralAttachments.append(path);

    // There is no reliable signal for "the external viewer closed" -- the
    // handler may be a long-running process that was already open. A timer
    // is the honest fallback: long enough for the viewer to read the file,
    // short enough that it does not linger. It is also deleted on exit (see
    // clearEphemeralAttachments) so a crash-free quit leaves nothing.
    QTimer::singleShot(kEphemeralAttachmentLifetimeMs, this, [this, path]() {
        // Forgetting a file we failed to delete is how "ephemeral" turns into
        // "on disk until the disk is wiped": it stays on the list so quit
        // retries it.
        if (QFile::remove(path) || !QFile::exists(path))
            m_ephemeralAttachments.removeAll(path);
        else
            qWarning("MailController: could not remove the temporary attachment; retrying on quit");
    });

    setLastError(QString());
    return true;
}

void MailController::setAttachmentLauncher(AttachmentLauncher launcher)
{
    if (launcher)
        m_launchAttachment = std::move(launcher);
}

void MailController::clearEphemeralAttachments()
{
    QStringList stillThere;
    for (const QString& path : m_ephemeralAttachments) {
        if (!QFile::remove(path) && QFile::exists(path)) {
            qCritical("MailController: a temporary attachment could not be deleted and is still on disk "
                       "at %s",
                       qUtf8Printable(path));
            stillThere.append(path);
        }
    }
    m_ephemeralAttachments = stillThere;
}

void MailController::openFromNotification(const QString& messageId)
{
    if (messageId.isEmpty())
        return;

    // Already here: answer without a round trip.
    if (const std::optional<Email> cached = m_mailRepository.findCachedEmail(messageId)) {
        emit notificationEmailResolved(messageId, cached->folder);
        return;
    }

    // Cached in several mailboxes. findCachedEmail refuses to pick one, and it
    // is right to -- opening the Archive copy of a message the notification
    // announced in INBOX is a wrong-message bug. But refusing is not an
    // answer on its own: this used to fall through to a refresh that cannot
    // disambiguate anything and then to a blank page.
    //
    // Asked BEFORE the refresh, and no request is made: a delta cannot remove
    // an ambiguity that is already in the cache, so spending a round trip to
    // arrive at the same question is just a slower way to ask it.
    if (const QStringList folders = m_mailRepository.foldersHolding(messageId); folders.size() > 1) {
        setLastError(QString());
        emit notificationEmailAmbiguous(messageId, folders);
        return;
    }

    m_pendingNotificationMessageId = messageId;

    // A delta refresh, not a forced full resync. The relay's cursor protocol
    // returns everything after the stored cursor, and a message that has just
    // arrived is by definition after it -- so a delta finds it, while a full
    // resync would re-download the entire window including every body to
    // learn the same thing.
    //
    // The Inbox specifically: the notification carries no mailbox (see
    // PushPayloadParser.h), and new mail arrives there. A message filed
    // somewhere else by a server-side rule will not be found, and that is
    // reported rather than papered over.
    const QString inbox = standardFolderWireName(StandardFolder::Inbox);
    if (m_currentFolder == inbox)
        refreshInternal(false);
    else
        selectFolderInternal(inbox);
}

QVariantMap MailController::linkTarget(const QUrl& url, const QVariantList& anchors) const
{
    const auto target = linkTargetOf(url);
    if (!target)
        return {};
    return {{QStringLiteral("host"), target->host},
            {QStringLiteral("shownUrl"), target->url.toString(QUrl::FullyEncoded)},
            {QStringLiteral("mismatchHost"), linkTextMismatch(anchors, url)}};
}

QString MailController::linkAnchorScript() const
{
    return QString::fromLatin1(kLinkAnchorScript);
}

QVariantMap MailController::findByMessageId(const QString& messageId, const QString& folder) const
{
    // An empty map now means one of TWO things: the id isn't cached, or it is
    // cached under more than one folder and there is no way to tell which
    // copy the caller meant. The second case is not hypothetical -- the
    // UnifiedPush envelope carries no mailbox at all (see
    // PushPayloadParser.h's verified wire shape), so a message sitting in
    // both INBOX and Archive has no tie-breaker. Returning either copy would
    // silently open the wrong one, so MailRepository::findCachedEmail
    // refuses; see its header.
    //
    // Resolved 2026-08-23. An ambiguous id is no longer an empty result:
    // openFromNotification() asks MailRepository::foldersHolding() and emits
    // notificationEmailAmbiguous(), which the shell answers with
    // NotificationFolderDialog. Readers that know their folder pass it
    // explicitly; notification callers without one retain the unique-ID rule.
    const std::optional<Email> email = folder.isEmpty()
        ? m_mailRepository.findCachedEmail(messageId)
        : lookupEmail(folder, messageId);
    if (!email.has_value())
        return {};
    QVariantMap map = emailMap(*email);
    if (folder.isEmpty() || (!email->metadataOnly && m_mailRepository.cachedEmail(folder, messageId).has_value()))
        return map;

    // A search hit this device has not synced, or a row from an older page:
    // no PGP flags or attachment hint, and a body fetched on demand (held in
    // memory for a hit, cached for an older row).
    map[QStringLiteral("searchOnly")] = true;
    const QString key = folder + QLatin1Char('\n') + messageId;
    if (m_searchBodyFailed.contains(key)) {
        map[QStringLiteral("bodyNotice")] = email->metadataOnly
            ? i18n("This message could not be loaded. Refresh, then open it again.")
            : i18n("This message could not be loaded. Search again to retry.");
    } else if (!email->body.has_value()) {
        map[QStringLiteral("bodyPending")] = true;
        map[QStringLiteral("bodyNotice")] = i18n("Loading message…");
    } else if (email->body->isEmpty() && messagePgpState(*email) != PgpMessageState::ClientProtected
               && messagePgpState(*email) != PgpMessageState::SignedOnly) {
        // Without the list's PGP flags an empty body cannot be told apart:
        // say so and offer webmail rather than show a blank message.
        map[QStringLiteral("bodyNotice")] =
            i18n("%1 cannot show this message's text here. It may be encrypted; open it in webmail.", QStringLiteral(KY_BRAND_NAME));
        map[QStringLiteral("webmailUrl")] = webmailReadUrl(webmailBaseUrl(), folder, messageId).toString();
    }
    return map;
}

PgpMessageState MailController::messagePgpState(const Email& email) const
{
    if (email.metadataOnly || !m_mailRepository.cachedEmail(email.folder, email.messageId)) {
        const auto lookup = m_messagePgp.constFind(email.folder + QLatin1Char('\n') + email.messageId);
        if (lookup != m_messagePgp.cend() && m_pairingStore.stillCurrent(lookup->identity)) {
            if (lookup->status == PgpPayloadStatus::Fetched)
                return PgpMessageState::ClientProtected;
            if (lookup->status == PgpPayloadStatus::SignedOnly)
                return PgpMessageState::SignedOnly;
        }
    }
    return pgpMessageStateOf(email);
}

QVariantMap MailController::emailMap(const Email& email) const
{
    QVariantMap map;
    map[QStringLiteral("messageId")] = email.messageId;
    map[QStringLiteral("folder")] = email.folder;
    map[QStringLiteral("sender")] = email.sender;
    map[QStringLiteral("sentTo")] = email.sentTo;
    map[QStringLiteral("cc")] = email.cc;
    map[QStringLiteral("bcc")] = email.bcc;
    map[QStringLiteral("subject")] = email.subject;
    map[QStringLiteral("preview")] = email.preview;
    map[QStringLiteral("body")] = email.body.value_or(QString());
    // Empty string when the server did not say. QML's emailBodyIsHtml() reads
    // "" as "fall back to the sniff", which is the same answer the absent
    // optional means -- see Format.emailBodyIsHtml.
    map[QStringLiteral("bodyMode")] = email.bodyMode.value_or(QString());
    map[QStringLiteral("label")] = email.label;
    map[QStringLiteral("keywords")] = QVariant::fromValue(email.keywords);
    map[QStringLiteral("status")] = email.status;
    map[QStringLiteral("atUtc")] = email.atUtc;
    map[QStringLiteral("hasAttachments")] = email.hasAttachments;
    map[QStringLiteral("sourceMode")] = email.sourceMode;

    // Everything EmailDetail.qml needs to render the PGP banner without
    // re-deriving the rule. `pgpState` is the raw enum value so QML can
    // switch on it; the two strings are the localized copy for that state.
    const PgpMessageState pgpState = messagePgpState(email);
    const bool metadata = email.metadataOnly || !m_mailRepository.cachedEmail(email.folder, email.messageId);
    const auto lookup = m_messagePgp.constFind(email.folder + QLatin1Char('\n') + email.messageId);
    const bool currentLookup = metadata && lookup != m_messagePgp.cend()
        && m_pairingStore.stillCurrent(lookup->identity);
    map[QStringLiteral("pgpLookupNeeded")] = metadata && !currentLookup;
    map[QStringLiteral("pgpLookupPending")] = currentLookup && !lookup->status;
    if (metadata && pgpState == PgpMessageState::ClientProtected)
        map[QStringLiteral("body")] = QString();
    map[QStringLiteral("pgpState")] = static_cast<int>(pgpState);
    map[QStringLiteral("pgpBannerTitle")] = pgpBannerTitle(pgpState);
    map[QStringLiteral("pgpBannerBody")] = pgpBannerBody(pgpState, email.pgpDecryptError);
    // Empty unless the message is unreadable here AND the pairing has a
    // usable https base URL, so QML can just test for emptiness rather than
    // duplicating the safety rules.
    map[QStringLiteral("webmailUrl")] = pgpState == PgpMessageState::ClientProtected
        ? webmailReadUrl(webmailBaseUrl(), email.folder, email.messageId).toString()
        : QString();
    // Whether to offer decryption on this row at all. Webmail stays offered
    // either way: a key kept on another machine is a perfectly ordinary
    // setup, and this button cannot help there.
    map[QStringLiteral("canDecryptHere")] =
        (pgpState == PgpMessageState::ClientProtected || pgpState == PgpMessageState::SignedOnly)
        && openPgpEngineAvailable();
    map[QStringLiteral("pgpReadAction")] = pgpState == PgpMessageState::SignedOnly
        ? i18n("Verify signature") : i18n("Decrypt with your key");
    if (metadata && pgpState == PgpMessageState::None) {
        map[QStringLiteral("pgpBannerTitle")] = i18n("OpenPGP check");
        map[QStringLiteral("webmailUrl")] = webmailReadUrl(webmailBaseUrl(), email.folder, email.messageId).toString();
        if (!currentLookup || !lookup->status) {
            map[QStringLiteral("pgpBannerBody")] = i18n("Checking whether this message can be decrypted or verified here…");
        } else {
            QString notice;
            switch (*lookup->status) {
            case PgpPayloadStatus::NoCiphertext:
                if (email.body && !email.body->isEmpty()) {
                    map[QStringLiteral("pgpBannerTitle")] = QString();
                    break; // readable ordinary mail needs no protection claim
                }
                // A 404 also covers missing messages and older relays without
                // the route. It is not proof that this is unprotected mail.
                notice = i18n("No local OpenPGP payload was available. If you expected protected mail, check it in webmail or update your relay.");
                break;
            case PgpPayloadStatus::ServerCustody: notice = pgpReadFailureMessage(PgpReadStatus::ServerCustody); break;
            case PgpPayloadStatus::TooLarge: notice = pgpReadFailureMessage(PgpReadStatus::TooLarge); break;
            case PgpPayloadStatus::Malformed: notice = pgpReadFailureMessage(PgpReadStatus::Malformed); break;
            case PgpPayloadStatus::Failed: notice = pgpReadFailureMessage(PgpReadStatus::FetchFailed); break;
            case PgpPayloadStatus::Fetched:
            case PgpPayloadStatus::SignedOnly: break;
            }
            map[QStringLiteral("pgpBannerBody")] = notice;
            map[QStringLiteral("pgpLookupRetryable")] = *lookup->status == PgpPayloadStatus::Failed
                || *lookup->status == PgpPayloadStatus::NoCiphertext || *lookup->status == PgpPayloadStatus::ServerCustody;
        }
    }
    return map;
}

bool MailController::pgpCanSendFromThisDevice() const
{
    // Both halves matter. A client-custody account on a machine with no gpg
    // still needs the webmail hand-off, and offering a Send button that
    // cannot work would be worse than not offering one.
    return m_pgpHandoffToWebmail && openPgpEngineAvailable();
}

// Everything a client-encrypted send does, on the executor thread.
//
// Split out as a free function because it must touch nothing owned by the GUI
// thread: no DAO, no PairingStore, no member of this controller. The endpoint
// and the composed message are copied in; one value comes back.
namespace {

MailController::ClientEncryptedOutcome runClientEncryptedSend(
    HttpClient& http, const RelayEndpoint& endpoint, const QString& to, const QString& cc,
    const QString& bcc, const QString& subject, const QString& body, const QString& date,
    const QVector<MailAttachmentUpload>& attachments, const QDateTime& sendAt,
    std::optional<qint64> materialGeneration, const QString& replyToMessageId, const QString& replyToMailbox)
{
    using Failure = MailController::ClientEncryptedOutcome::Failure;
    MailController::ClientEncryptedOutcome outcome;

    if (sendAt.isValid()) {
        outcome.detail = schedulingRefusal(RelayMailSource(http), endpoint.serverBaseUrl, endpoint.auth);
        if (!outcome.detail.isEmpty()) {
            outcome.failure = Failure::ScheduleUnavailable;
            return outcome;
        }
    }

    const auto split = [](const QString& list) {
        QStringList out;
        for (const QString& piece : list.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            const QString trimmed = piece.trimmed();
            if (!trimmed.isEmpty())
                out.append(trimmed);
        }
        return out;
    };
    const QStringList toList = split(to);
    const QStringList ccList = split(cc);
    const QStringList bccList = split(bcc);

    // The account's own address, which nothing else in this app knows: the
    // pairing carries a subscriber id, not a mailbox. Fetched per send rather
    // than cached, because the relay binds every delivery's From to it and a
    // stale value fails the whole send at the last step.
    const PgpBootstrapClient bootstrap(http);
    const PgpBootstrapResult identity = bootstrap.fetch(endpoint.serverBaseUrl, endpoint.auth);
    if (!identity.ok || identity.primaryAddress.isEmpty()) {
        outcome.failure = Failure::NotConfigured;
        outcome.detail = identity.detail;
        return outcome;
    }

    if (identity.fingerprint.isEmpty()) {
        outcome.failure = Failure::NoSigningKey;
        return outcome;
    }

    QStringList everyone = toList;
    everyone.append(ccList);
    everyone.append(bccList);
    if (everyone.isEmpty()) {
        outcome.failure = Failure::RecipientWithoutKey;
        return outcome;
    }

    const PgpResolveClient resolver(http);
    const PgpResolveResult resolved = resolver.resolve(endpoint.serverBaseUrl, endpoint.auth, everyone);
    if (resolved.status == PgpResolveStatus::ServerEncryptsInstead) {
        outcome.failure = Failure::ServerEncryptsInstead;
        return outcome;
    }
    if (resolved.status != PgpResolveStatus::Resolved) {
        outcome.failure = Failure::SendFailed;
        outcome.detail = resolved.detail;
        return outcome;
    }

    // Unusable is unusable. There is no downgrade here on purpose: the
    // relay's own plaintext fallback works by storing the message on the
    // relay, which is the thing this mode exists to prevent.
    QHash<QString, QString> fingerprints;
    for (const ResolvedRecipientKey& key : resolved.keys) {
        if (!key.canEncryptWithoutConfirmation() || key.publicKey.isEmpty()) {
            if (key.tier == QStringLiteral("expired"))
                outcome.namedRecipients.append(i18n("%1 (expired key)", key.address));
            else if (key.tier == QStringLiteral("revoked"))
                outcome.namedRecipients.append(i18n("%1 (revoked key)", key.address));
            else if (key.tier == QStringLiteral("keyserver_confirm") || key.tier == QStringLiteral("key_changed"))
                outcome.namedRecipients.append(i18n("%1 (confirm the key in webmail)", key.address));
            else
                outcome.namedRecipients.append(key.address);
            continue;
        }
        // Into the user's own keyring, so gpg owns the record -- AGENTS.md 4b.
        const PgpImportResult imported =
            importPublicKey(key.publicKey.toUtf8(), key.fingerprint, QString());
        if (imported.status == PgpImportStatus::KeyFolderOpen) {
            outcome.failure = Failure::KeyFolderOpen; // no key can be added, whoever's
            return outcome;
        }
        if (imported.status != PgpImportStatus::Imported
            && imported.status != PgpImportStatus::Unchanged) {
            // A key whose fingerprint disagrees with what the relay claimed
            // about it is not one to encrypt to.
            //
            // WHEN IT CLAIMED ONE. `fingerprint` is omitempty on the wire and
            // a pinned contact key can reach us without it, so this comparison
            // does not always happen and requiring it would refuse sends that
            // are perfectly possible. It was never a defence against a hostile
            // relay in any case -- one that wants to substitute a key sends a
            // matching fingerprint with it, or none at all. What it catches is
            // a relay whose key and whose claim disagree, which is a bug or a
            // partial compromise rather than a determined one.
            outcome.namedRecipients.append(key.address);
            outcome.detail = imported.detail;
            continue;
        }
        fingerprints.insert(key.address, imported.fingerprint);
    }
    if (!outcome.namedRecipients.isEmpty()) {
        outcome.failure = Failure::RecipientWithoutKey;
        return outcome;
    }

    OutgoingMessage message;
    message.from = identity.primaryAddress;
    message.to = toList;
    message.cc = ccList;
    message.subject = subject;
    message.body = body;
    // The composer hands every send its editor HTML (sendMail() sends the same
    // body as "html"). Labelled text/plain, recipients saw the markup.
    message.mode = QStringLiteral("html");
    message.date = date;
    // Inside the encrypted part, so the filenames are encrypted too.
    message.attachments = attachments;

    const PgpSendPlan plan = buildPgpSendPlan(message, bccList, fingerprints,
                                               identity.fingerprint);
    switch (plan.status) {
    case PgpSendPlanStatus::Built:
        break;
    case PgpSendPlanStatus::RecipientWithoutKey:
        outcome.failure = Failure::RecipientWithoutKey;
        outcome.namedRecipients = plan.recipientsWithoutKeys;
        return outcome;
    case PgpSendPlanStatus::SigningUnavailable:
        outcome.failure = Failure::NoSigningKey;
        return outcome;
    case PgpSendPlanStatus::KeyRefused:
        outcome.failure = Failure::KeyRefused;
        return outcome;
    case PgpSendPlanStatus::EngineUnavailable:
        outcome.failure = Failure::EngineUnavailable;
        return outcome;
    case PgpSendPlanStatus::EncryptionFailed:
        outcome.failure = Failure::EncryptionFailed;
        outcome.detail = plan.detail;
        return outcome;
    }

    // What the relay returns to Drafts if a scheduled send cannot go out.
    // Encrypted or not at all: there is no plaintext fallback.
    QByteArray draftCopy;
    if (sendAt.isValid()) {
        OutgoingMessage draft = message;
        draft.mode = QStringLiteral("html"); // as saveDraft() stores it
        const EncryptedDraft encrypted =
            buildEncryptedDraft(draft, bccList.join(QStringLiteral(", ")), identity.fingerprint);
        switch (encrypted.status) {
        case PgpEncryptStatus::Encrypted:
            break;
        case PgpEncryptStatus::CancelledOrWrongPassphrase:
            outcome.failure = Failure::Cancelled;
            return outcome;
        case PgpEncryptStatus::NoSigningKey:
            outcome.failure = Failure::NoSigningKey;
            return outcome;
        case PgpEncryptStatus::KeyRefused:
            outcome.failure = Failure::KeyRefused;
            return outcome;
        case PgpEncryptStatus::EngineUnavailable:
            outcome.failure = Failure::EngineUnavailable;
            return outcome;
        default:
            outcome.failure = Failure::EncryptionFailed;
            return outcome;
        }
        draftCopy = encrypted.message;
    }

    const PgpSendClient sender(http);
    const PgpSendResult sent = sender.send(endpoint.serverBaseUrl, endpoint.auth,
                                            identity.primaryAddress, plan, toList, ccList, bccList,
                                            QStringLiteral("plain"), sendAt, draftCopy, materialGeneration,
                                            replyToMessageId, replyToMailbox);
    if (!sent.ok) {
        outcome.failure = sent.replyThreadingRefused ? Failure::ReplyThreadingRefused
            : sent.tooLarge ? Failure::TooLarge
            : sent.keyMaterialChanged   ? Failure::KeyMaterialChanged
                                        : Failure::SendFailed;
        outcome.detail = sent.detail;
        return outcome;
    }

    outcome.ok = true;
    outcome.scheduledAt = sent.scheduledAt;
    // Either the planner never built a copy, or the relay did not file it. A
    // held message has filed nothing yet.
    outcome.missingSentCopy = plan.sentCopyUnavailable || (!sent.sentSaved && !sendAt.isValid());
    // Without Bcc the warning can only be about Sent, which missingSentCopy
    // says. With Bcc, only the relay's delivery wording counts: "blind
    // copies" over SMTP (partialDeliveryWarning), "follow-on deliveries" on a
    // native mailbox (native_outbound.go). A Sent-filing or completion warning
    // says nothing about the Bcc.
    outcome.bccMayHaveFailed = sent.warned && !bccList.isEmpty()
        && (sent.warningDetail.contains(QLatin1String("blind cop"), Qt::CaseInsensitive)
            || sent.warningDetail.contains(QLatin1String("follow-on deliver"), Qt::CaseInsensitive));
    return outcome;
}

} // namespace

quint64 MailController::sendClientEncrypted(const QString& to, const QString& cc, const QString& bcc,
                                             const QString& subject, const QString& body,
                                             const QStringList& attachmentFilePaths, const QString& draftToken,
                                             qint64 sendAtMs, const QString& replyToMessageId,
                                             const QString& replyToMailbox)
{
    m_pendingSend = {};
    m_lastSendMissingSentCopy = false;

    QDateTime sendAt;
    if (!acceptSendAt(sendAtMs, sendAt))
        return 0;
    QVector<MailAttachmentUpload> attachments;
    if (!readAttachments(attachmentFilePaths, attachments, draftToken))
        return 0; // readAttachments has already said what went wrong

    const std::optional<DevicePairing> pairing = m_pairingStore.load();
    if (!pairing.has_value()) {
        setLastError(i18n("Not paired"));
        return 0;
    }

    const RelayEndpoint endpoint{ QUrl(pairing->serverBaseUrl),
                                   RelayAuth{ pairing->deviceId, pairing->deviceSecret } };
    const PairingIdentity identity = identityOf(*pairing);
    // The keyring generation this device was enrolled at, for this account only.
    const std::optional<qint64> generation =
        m_settingsStore.pgpMaterialGeneration(pairing->subscriberId, pairing->serverBaseUrl);
    const quint64 sendToken = m_nextPendingSendToken++;
    captureDraftReplacement(sendToken, draftToken);
    // Stamped here, on the thread that knows when the user pressed Send --
    // not inside the worker, where pinentry may have been open for minutes.
    // A scheduled message is dated when it goes out, as the relay requires.
    const QString date = (sendAt.isValid() ? sendAt : QDateTime::currentDateTime()).toString(Qt::RFC2822Date);

    pushBusy();
    m_executor.run(
        this,
        [endpoint, to, cc, bcc, subject, body, date, attachments, sendAt, generation, replyToMessageId,
         replyToMailbox, account = goPgpAccount(pairing->subscriberId, pairing->serverBaseUrl)](HttpClient& http) {
            const GoPgpAccountScope scope(account);
            return runClientEncryptedSend(http, endpoint, to, cc, bcc, subject, body, date,
                                           attachments, sendAt, generation, replyToMessageId, replyToMailbox);
        },
        [this, sendToken, identity](const ClientEncryptedOutcome& outcome) {
            popBusy();
            // The account may have been replaced while pinentry was open.
            // Reporting this send's outcome into the new account's compose
            // screen would be the stale-reply defect again, on a screen where
            // it reads as "your message was sent".
            settleDraftReplacement(sendToken, outcome.ok && m_pairingStore.stillCurrent(identity));
            if (!m_pairingStore.stillCurrent(identity)) {
                setLastError(QString());
                emit sendCompleted(sendToken, false);
                return;
            }
            finishClientEncryptedSend(sendToken, outcome);
        });
    return sendToken;
}

void MailController::finishClientEncryptedSend(quint64 token, const ClientEncryptedOutcome& outcome)
{
    using Failure = ClientEncryptedOutcome::Failure;

    if (outcome.ok) {
        m_lastSendMissingSentCopy = outcome.missingSentCopy;
        if (outcome.scheduledAt.isValid())
            announceScheduled(outcome.scheduledAt);
        // The relay's warning is prose and is not shown (PgpSendClient). The
        // composer closes on success, so a Bcc delivery that may have failed
        // is said here.
        if (outcome.bccMayHaveFailed)
            emit sendWarning(outcome.missingSentCopy
                ? i18n("Sent, but some Bcc recipients may not have received it, and it may be missing from Sent. Don't send it to everyone again.")
                : i18n("Sent, but some Bcc recipients may not have received it. Don't send it to everyone again."));
        setLastError(QString());
        emit pgpComposeStateChanged();
        emit sendCompleted(token, true);
        return;
    }

    if (outcome.failure == Failure::ReplyThreadingRefused) {
        // As on a plain send: nothing went out, and unthreaded is the user's call.
        setLastError(i18n("Not sent: the server could not link this reply to the message it answers (%1). "
                          "Press Send again to send it as a new conversation.",
                          outcome.detail));
        emit replyThreadingRefused(token);
        emit sendCompleted(token, false);
        return;
    }

    switch (outcome.failure) {
    case Failure::None:
    case Failure::ReplyThreadingRefused:
    case Failure::SendFailed:
        setLastError(i18n("The message could not be sent. Try again."));
        break;
    case Failure::KeyMaterialChanged:
        // Also what a device enrolled before KyPost recorded the generation sees.
        setLastError(i18n("The server needs this device to be enrolled again before it sends encrypted mail "
                          "for this account. Nothing was sent. Enroll this device again in Settings, then send it."));
        break;
    case Failure::NotConfigured:
        setLastError(i18n("This account has no mail configuration, so there is no address to send "
                           "from."));
        break;
    case Failure::RecipientWithoutKey:
        // Named, so the user can act. Never a downgrade offer: sending this
        // message unencrypted is not something to suggest on an account whose
        // key the server deliberately does not hold.
        setLastError(outcome.namedRecipients.isEmpty()
                          ? i18n("A recipient has no usable encryption key, so this message was not "
                                  "sent.")
                          : i18n("No usable encryption key for %1, so this message was not sent.",
                                  outcome.namedRecipients.join(QStringLiteral(", "))));
        break;
    case Failure::NoSigningKey:
        setLastError(i18n("Your own OpenPGP key is not available, so this message could not be "
                           "signed. It was not sent unsigned."));
        break;
    case Failure::Cancelled:
        setLastError(i18n("Unlocking your key was cancelled, so the message was not sent."));
        break;
    case Failure::KeyRefused:
        setLastError(i18n("GnuPG on this computer refused to use your key, so the message was not sent. "
                          "Install your system's updates, or send it from webmail."));
        break;
    case Failure::KeyImportRefused:
        setLastError(i18n("A recipient's key did not match what the server said about it, so this "
                           "message was not sent."));
        break;
    case Failure::EncryptionFailed:
        setLastError(i18n("The message could not be encrypted, so it was not sent."));
        break;
    case Failure::EngineUnavailable:
        setLastError(i18n("GnuPG is not available on this computer, so this message cannot be "
                           "encrypted here."));
        break;
    case Failure::KeyFolderOpen:
        setLastError(keyFolderOpenText());
        break;
    case Failure::TooLarge:
        // Names the real constraint rather than "too big": this request
        // carries one copy of the message per recipient who gets their own
        // ciphertext, so the number of recipients matters as much as the
        // attachment does, and only saying "smaller attachment" would send
        // somebody trimming the wrong thing.
        setLastError(i18n("This message is too large to send encrypted. Each blind-copied "
                           "recipient receives their own encrypted copy, so removing an "
                           "attachment or some recipients will bring it under the limit."));
        break;
    case Failure::ServerEncryptsInstead:
        setLastError(i18n("This account's key is held by the server, which encrypts on its own. "
                           "Send it the usual way."));
        break;
    case Failure::ScheduleUnavailable:
        setLastError(outcome.detail);
        break;
    }
    emit sendCompleted(token, false);
}

bool MailController::decryptedStillOurs() const
{
    if (m_appLocked || m_decryptedMessageId.isEmpty())
        return false;
    return m_pairingStore.stillCurrent(m_decryptedIdentity);
}

QVariantList MailController::decryptedAttachments() const
{
    QVariantList result;
    if (!decryptedStillOurs())
        return result;
    for (qsizetype i = 0; i < m_decryptedAttachments.size(); ++i) {
        const auto& file = m_decryptedAttachments[i];
        const QString name = safeAttachmentName(file.name);
        result.append(QVariantMap{{QStringLiteral("index"), i}, {QStringLiteral("name"), name},
            {QStringLiteral("mimeType"), file.mimeType}, {QStringLiteral("size"), file.data.size()},
            {QStringLiteral("token"), m_decryptedToken}});
    }
    return result;
}

QPair<QByteArray, QByteArray> MailController::protectedImage(const QUrl& url) const
{
    if (!decryptedStillOurs() || url.scheme() != QStringLiteral("kypost-cid")
        || url.host() != m_decryptedToken || url.hasQuery() || url.hasFragment()
        || !url.userInfo().isEmpty() || url.port() != -1)
        return {};
    const QString cid = url.path(QUrl::FullyDecoded).mid(1);
    const MimeAttachment* match = nullptr;
    for (const auto& file : m_decryptedAttachments) {
        if (!cid.isEmpty() && file.contentId == cid) {
            if (match)
                return {}; // ambiguous Content-ID never picks a sibling arbitrarily
            match = &file;
        }
    }
    if (!match)
        return {};
    QBuffer buffer;
    buffer.setData(match->data);
    if (!buffer.open(QIODevice::ReadOnly))
        return {};
    QImageReader reader(&buffer);
    reader.setDecideFormatFromContent(true);
    const QByteArray format = reader.format();
    if (format != "png" && format != "jpeg" && format != "gif" && format != "webp")
        return {}; // SVG/HTML and unknown types are downloadable, never inline
    const QSize size = reader.size();
    if (size.width() <= 0 || size.height() <= 0 || qint64(size.width()) * size.height() > 16 * 1024 * 1024)
        return {};
    return {"image/" + format, match->data};
}

bool MailController::saveDecryptedAttachment(const QString& token, int index, const QUrl& destination)
{
    if (StoreGate::closed()) // a full wipe is running
        return false;
    if (!decryptedStillOurs() || token != m_decryptedToken || index < 0 || index >= m_decryptedAttachments.size())
        return false;
    if (m_settingsStore.hostileLocationProtectionEnabled()) { // protected file export
        setLastError(i18n("Hostile Location Protection does not permit saving attachments."));
        return false;
    }
    if (!destination.isLocalFile() || !destination.host().isEmpty() || destination.toLocalFile().contains(QChar::Null)) {
        setLastError(i18n("Choose a local file for this attachment."));
        return false;
    }
    QSaveFile file(destination.toLocalFile());
    // No direct-write fallback: a failed write must leave an existing file intact.
    const auto& bytes = m_decryptedAttachments[index].data;
    if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFile::ReadOwner | QFile::WriteOwner)
        || file.write(bytes) != bytes.size() || !file.commit()) {
        setLastError(i18n("Could not save the attachment."));
        return false;
    }
    setLastError({});
    return true;
}

bool MailController::openDecryptedAttachmentTemporarily(const QString& token, int index)
{
    if (!decryptedStillOurs() || token != m_decryptedToken || index < 0 || index >= m_decryptedAttachments.size()
        || !m_settingsStore.hostileLocationProtectionEnabled())
        return false;
    const auto& file = m_decryptedAttachments[index];
    return openAttachmentEphemerally(safeAttachmentName(file.name), file.mimeType, file.data);
}

bool MailController::draftSessionCurrent(const QString& token)
{
    if (m_appLocked)
        return false;
    if (token.isEmpty())
        return true;
    if (token == m_draftToken && m_pairingStore.stillCurrent(m_draftIdentity))
        return true;
    releaseDraft(token);
    setLastError(i18n("This restored draft is no longer available. Reopen it from Drafts."));
    return false;
}

void MailController::releaseDraft(const QString& token)
{
    if (token != m_draftToken)
        return;
    m_draftToken.clear();
    m_draftIdentity = {};
    m_draftAttachments.clear();
    m_draftEncrypted = false;
    m_draftSourceId.clear();
    m_draftSourceFolder.clear();
}

QVariantMap MailController::reopenDecryptedDraft(const QString& token)
{
    if (!decryptedStillOurs() || token.isEmpty() || token != m_decryptedToken
        || m_decryptedFolder != folderPath(StandardFolder::Drafts))
        return {};
    const auto email = lookupEmail(m_decryptedFolder, m_decryptedMessageId);
    if (!email || messagePgpState(*email) != PgpMessageState::ClientProtected)
        return {};
    m_draftToken = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_draftIdentity = m_decryptedIdentity;
    m_draftAttachments = m_decryptedAttachments;
    m_draftEncrypted = true;
    m_draftSourceId = m_decryptedMessageId;
    m_draftSourceFolder = m_decryptedFolder;
    QStringList paths;
    QVariantMap names;
    for (qsizetype i = 0; i < m_draftAttachments.size(); ++i) {
        auto& file = m_draftAttachments[i];
        file.name = safeAttachmentName(file.name);
        const QString path = QStringLiteral("kypost-draft:") + QString::number(i);
        paths.append(path);
        names.insert(path, file.name);
    }
    return {{QStringLiteral("token"), m_draftToken},
            {QStringLiteral("to"), m_decryptedTo.isEmpty() ? email->sentTo : m_decryptedTo},
            {QStringLiteral("cc"), m_decryptedCc.isEmpty() ? email->cc : m_decryptedCc},
            {QStringLiteral("bcc"), m_decryptedBcc},
            {QStringLiteral("subject"), m_decryptedHasSubject || !m_decryptedSubject.isEmpty() ? m_decryptedSubject : email->subject},
            {QStringLiteral("body"), m_decryptedHtml.isEmpty() ? m_decryptedPlain.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")) : m_decryptedHtml},
            {QStringLiteral("paths"), paths}, {QStringLiteral("names"), names},
            {QStringLiteral("encrypted"), true}};
}

void MailController::setAppLocked(bool locked)
{
    const bool wasLocked = m_appLocked;
    m_appLocked = locked;
    if (locked) {
        m_messagePgp.clear();
        ++m_forwardGeneration; // a forward dispatched before the lock never opens
        releaseDraft(m_draftToken);
        forgetDecrypted();
        // A query typed just before the lock is sent after unlock, not under it.
        if (m_searchDebounce->isActive()) {
            m_searchDebounce->stop();
            m_searchDeferred = true;
            emit searchChanged();
        }
    } else if (wasLocked && m_searchDeferred) {
        m_searchDeferred = false;
        startSearch();
    }
}

void MailController::forgetDecrypted()
{
    // Pairing changes must release the composer's separate plaintext holder,
    // even if the reader was already closed. Ordinary reader navigation keeps
    // the current account's restored draft alive for the composer.
    if (!m_draftToken.isEmpty() && !m_pairingStore.stillCurrent(m_draftIdentity))
        releaseDraft(m_draftToken); // Stale pairing, regardless of reader state.
    // Invalidate work still waiting for pinentry or a relay reply, even when
    // there is no result in memory yet. Clearing strings alone cannot do that.
    ++m_decryptGeneration;
    m_readSearchGeneration.reset();
    // Reads the MEMBERS, not the getters: the getters answer empty once the
    // account has been replaced, which is exactly when there is most to clear.
    if (m_decryptedMessageId.isEmpty() && m_decryptedHtml.isEmpty() && m_decryptedPlain.isEmpty()
        && m_decryptFailure.isEmpty() && m_decryptedSignature.isEmpty()) {
        return;
    }
    m_decryptedIdentity = {};
    m_decryptedMessageId.clear();
    m_decryptedHtml.clear();
    m_decryptedPlain.clear();
    m_decryptedAttachments.clear();
    m_decryptedToken.clear();
    m_decryptedSubject.clear();
    m_decryptedHasSubject = false;
    m_decryptedTo.clear();
    m_decryptedCc.clear();
    m_decryptedBcc.clear();
    m_decryptedFolder.clear();
    m_decryptFailure.clear();
    m_decryptedSignature.clear();
    m_decryptedSignatureIsWarning = false;
    m_decryptRetryable = false;
    emit decryptedChanged();
}

void MailController::loadMessagePgp(const QString& folder, const QString& messageId, bool retry)
{
    if (m_appLocked || folder.isEmpty() || messageId.isEmpty())
        return;
    const auto email = lookupEmail(folder, messageId);
    if (!email || (!email->metadataOnly && m_mailRepository.cachedEmail(folder, messageId)))
        return;
    const auto pairing = m_pairingStore.load();
    if (!pairing)
        return;
    const PairingIdentity identity = identityOf(*pairing);
    const QString key = folder + QLatin1Char('\n') + messageId;
    auto held = m_messagePgp.find(key);
    if (held != m_messagePgp.end() && held->identity == identity) {
        const bool pending = !held->status;
        if ((pending && held->readerGeneration == m_decryptGeneration) || (!pending && !retry))
            return;
    }
    const quint64 request = ++m_messagePgpRequest;
    const quint64 generation = m_decryptGeneration;
    const quint64 searchGeneration = m_searchGeneration;
    const bool olderRow = email->metadataOnly;
    const RelayEndpoint endpoint{QUrl(pairing->serverBaseUrl), RelayAuth{pairing->deviceId, pairing->deviceSecret}};
    m_messagePgp.insert(key, {identity, request, generation, std::nullopt});
    emit messagePgpChanged(folder, messageId); // pending is visible before returning
    m_executor.run(this,
        [endpoint, folder, messageId](HttpClient& http) {
            // No GnuPG, signer-key import, or raw payload crosses back to QML.
            return PgpPayloadClient(http).fetch(endpoint.serverBaseUrl, endpoint.auth, folder, messageId).status;
        },
        [this, key, folder, messageId, identity, request, generation, searchGeneration, olderRow](PgpPayloadStatus status) {
            auto entry = m_messagePgp.find(key);
            if (entry != m_messagePgp.end() && entry->request == request) {
                if (!m_pairingStore.stillCurrent(identity) || m_appLocked || generation != m_decryptGeneration
                    || (!olderRow && searchGeneration != m_searchGeneration))
                    m_messagePgp.erase(entry);
                else
                    entry->status = status;
            }
            // Even an invalidated lookup releases the visible reader's busy
            // state. Only a reader still showing this row asks again.
            emit messagePgpChanged(folder, messageId);
        });
}

void MailController::decryptMessage(const QString& messageId, const QString& folder)
{
    if (m_appLocked || messageId.isEmpty() || m_decryptInFlight)
        return;

    const std::optional<DevicePairing> pairing = m_pairingStore.load();
    if (!pairing.has_value()) {
        setLastError(i18n("Not paired"));
        return;
    }

    // A folder may name this account's transient search hit. Without one,
    // retain unique-cache-only UID resolution.
    const std::optional<Email> email = folder.isEmpty()
        ? m_mailRepository.findCachedEmail(messageId)
        : lookupEmail(folder, messageId);
    if (!email.has_value())
        return;
    const PgpMessageState selected = messagePgpState(*email);
    if (selected != PgpMessageState::ClientProtected && selected != PgpMessageState::SignedOnly)
        return;
    const bool signedOnly = selected == PgpMessageState::SignedOnly;
    const bool searchOwned = !m_mailRepository.cachedEmail(email->folder, messageId);
    const quint64 searchGeneration = m_searchGeneration;

    // Anything already held belongs to a different attempt. Dropped before
    // the new one starts, so a failure cannot leave the previous message's
    // plaintext on screen under the new one's headers.
    forgetDecrypted();

    const RelayEndpoint endpoint{ QUrl(pairing->serverBaseUrl),
                                   RelayAuth{ pairing->deviceId, pairing->deviceSecret } };
    const PairingIdentity identity = identityOf(*pairing);

    const quint64 generation = m_decryptGeneration;
    if (searchOwned)
        m_readSearchGeneration = searchGeneration;
    m_decryptInFlight = true;
    emit decryptedChanged();

    m_executor.run(
        this,
        [endpoint, mailbox = email->folder, messageId, signedOnly,
         account = goPgpAccount(pairing->subscriberId, pairing->serverBaseUrl)](HttpClient& http) {
            const GoPgpAccountScope scope(account);
            // Constructed here, on the executor thread, for the same reason
            // FolderRepository::listWith constructs its client there: the
            // HttpClient belongs to that thread and these are stateless
            // wrappers over it.
            const PgpPayloadClient payloads(http);
            const OpenPgpDecryptor decryptor;
            const EncryptedMessageReader reader(payloads, decryptor);
            PgpReadResult result = reader.read(endpoint.serverBaseUrl, endpoint.auth, mailbox, messageId);
            if ((result.status == PgpReadStatus::SignedOnly && !signedOnly)
                || (result.status == PgpReadStatus::Decrypted && signedOnly)) {
                result.status = PgpReadStatus::Malformed;
            }
            MimeBody body;
            if (result.status == PgpReadStatus::Decrypted || result.status == PgpReadStatus::SignedOnly)
                body = readMimeBody(result.plaintext);
            result.plaintext.clear();
            return std::make_pair(std::move(result), std::move(body));
        },
        [this, identity, folder = email->folder, messageId, generation, searchOwned, searchGeneration](const std::pair<PgpReadResult, MimeBody>& result) {
            m_decryptInFlight = false;
            if (generation != m_decryptGeneration || m_appLocked
                || (searchOwned && searchGeneration != m_searchGeneration)) {
                emit decryptedChanged();
                return;
            }
            applyDecryptResult(identity, folder, messageId, result.first, result.second);
        });
}

void MailController::applyDecryptResult(const PairingIdentity& identity, const QString& folder, const QString& messageId,
                                         const PgpReadResult& result, const MimeBody& body)
{
    // The account may have been replaced while pinentry was open -- which is
    // an unbounded wait, so this window is wider here than anywhere else in
    // the app. Showing the previous account's decrypted mail in the new
    // account's reader is the stale-reply defect this repo has now fixed at
    // eleven sites; nothing is displayed and nothing is kept.
    if (!m_pairingStore.stillCurrent(identity)) {
        forgetDecrypted();
        emit decryptedChanged();
        return;
    }

    if (result.status != PgpReadStatus::Decrypted && result.status != PgpReadStatus::SignedOnly) {
        m_decryptFailure = pgpReadFailureMessage(result.status);
        m_decryptRetryable = pgpReadIsRetryable(result.status);
        emit decryptedChanged();
        return;
    }

    if (body.status != MimeBody::Status::Complete) {
        m_decryptFailure = body.status == MimeBody::Status::TooLarge
            ? i18n("This message exceeds the supported MIME size or complexity limits.")
            : i18n("This message contains malformed MIME content.");
        m_decryptRetryable = false;
        emit decryptedChanged();
        return;
    }
    if (body.isEmpty()) {
        // It decrypted, and there is no text in it -- an entity whose only
        // parts are attachments, or one shaped in a way this parser will not
        // guess at. Its own sentence rather than a decryption failure,
        // because the decryption did work and saying otherwise would send
        // the user to check their key.
        m_decryptFailure = i18n("This message contains no readable content.");
        m_decryptRetryable = false;
        emit decryptedChanged();
        return;
    }

    m_decryptedIdentity = identity;
    m_decryptedMessageId = messageId;
    m_decryptedHtml = body.html;
    m_decryptedPlain = body.plain;
    m_decryptedAttachments = body.attachments;
    m_decryptedToken = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_decryptedSubject = body.subject;
    m_decryptedHasSubject = body.hasSubject;
    m_decryptedTo = body.to;
    m_decryptedCc = body.cc;
    m_decryptedBcc = body.bcc;
    m_decryptedFolder = folder;
    // Against the RESOLVED sender, never the display form -- which this app
    // does not parse at all, precisely so it cannot end up here.
    m_decryptedSignature = pgpSignatureLabel(result.signature, result.signedBy);
    m_decryptedSignatureIsWarning = pgpSignatureIsWarning(result.signature);
    emit decryptedChanged();
}

QVariantList MailController::allKeywordSettings() const
{
    // See the header doc comment: deliberately INBOX's cache, not
    // m_currentFolderEmails.
    const QVector<Email> inboxEmails = m_mailRepository.cachedEmails(QStringLiteral("INBOX"));
    const QVector<KeywordSettings> settings = m_keywordRepository.allSettings(inboxEmails);

    QVariantList list;
    list.reserve(settings.size());
    for (const KeywordSettings& entry : settings) {
        QVariantMap map;
        map[QStringLiteral("keyword")] = entry.keyword;
        map[QStringLiteral("visible")] = entry.visible;
        list.append(map);
    }
    return list;
}

void MailController::setKeywordVisible(const QString& keyword, bool visible)
{
    m_keywordRepository.setVisible(keyword, visible);
    emit keywordTabsChanged();
}

void MailController::setKeywordOrder(const QStringList& keywords)
{
    m_keywordRepository.setOrder(keywords);
    emit keywordTabsChanged();
}

QVariantList MailController::standardFolders() const
{
    static constexpr StandardFolder kFolders[] = {
        StandardFolder::Inbox, StandardFolder::Drafts, StandardFolder::Junk,
        StandardFolder::Sent,  StandardFolder::Trash,  StandardFolder::Archive,
    };

    const QVector<MailFolder> topLevel = m_folderRepository.cachedFolders(QString());
    QVariantList list;
    list.reserve(6);
    for (StandardFolder folder : kFolders) {
        const QString wireName = standardFolderPath(folder, topLevel);
        QVariantMap entry;
        entry[QStringLiteral("wireName")] = wireName;
        entry[QStringLiteral("displayName")] = standardFolderDisplayName(wireName);
        list.append(entry);
    }
    return list;
}

QString MailController::folderPath(StandardFolder folder) const
{
    return standardFolderPath(folder, m_folderRepository.cachedFolders(QString()));
}

// ---- server search ---------------------------------------------------------

bool MailController::searchActive() const
{
    return RelayMailSource::isSearchableQuery(m_searchQuery);
}

bool MailController::searchBusy() const
{
    return m_searchDebounce->isActive() || m_searchInFlight;
}

void MailController::setSearchQuery(const QString& query)
{
    // The field is disabled under the PIN overlay; this is the backstop for
    // any other way in. The retained query is not edited before unlock.
    if (m_appLocked) // no search edit while locked
        return;
    applySearchQuery(query);
}

// Not gated on the lock: forgetting the query and its hits discloses nothing,
// and a pairing change while locked must still drop the old account's results.
void MailController::clearSearch()
{
    applySearchQuery(QString());
}

void MailController::applySearchQuery(const QString& query)
{
    if (query == m_searchQuery)
        return;
    m_searchQuery = query;
    ++m_searchGeneration;
    resetSearchResults(); // old hits no longer belong to the query being typed
    if (searchActive()) {
        m_searchDebounce->start();
    } else {
        m_searchDebounce->stop();
    }
    emit searchChanged();
}

void MailController::resetSearchResults()
{
    if (m_readSearchGeneration)
        forgetDecrypted(); // deliberate composer handoffs keep their separate lifetime
    m_messagePgp.clear();
    m_searchResults.clear();
    m_searchFolder.clear();
    m_searchIdentity = {};
    m_searchBodyFailed.clear();
    m_searchModel->setEmails({});
}

void MailController::startSearch()
{
    if (!searchActive())
        return;
    // Debounce, folder switch or a queued follow-up firing under the PIN
    // overlay: no request until unlock, which runs it then.
    if (m_appLocked) { // no search request while locked
        m_searchDeferred = true;
        return;
    }
    // One request at a time; the newest query follows when it lands.
    if (m_searchInFlight) {
        m_searchPending = true;
        return;
    }
    QUrl serverBaseUrl;
    RelayAuth auth;
    if (!requirePairing(serverBaseUrl, auth)) {
        resetSearchResults();
        emit searchChanged();
        return;
    }
    const PairingIdentity identity = m_pairingStore.currentIdentity();
    const quint64 generation = m_searchGeneration;
    const QString folder = m_currentFolder;
    const QString query = m_searchQuery;

    m_searchInFlight = true;
    emit searchChanged();
    m_executor.run(
        this,
        [serverBaseUrl, auth, query, folder](HttpClient& http) {
            return RelayMailSource(http).searchMail(serverBaseUrl, auth, query, folder);
        },
        [this, generation, identity, folder](const MailSearchResult& result) {
            m_searchInFlight = false;
            if (generation == m_searchGeneration && m_pairingStore.stillCurrent(identity)) {
                if (result.error.has_value()) {
                    setLastError(result.detail.isEmpty() ? i18n("Search failed") : result.detail);
                } else {
                    // A synced copy carries the body and PGP flags search lacks.
                    QVector<Email> hits;
                    hits.reserve(result.results.size());
                    for (const Email& hit : result.results)
                        hits.append(m_mailRepository.cachedEmail(folder, hit.messageId).value_or(hit));
                    m_searchResults = hits;
                    m_searchFolder = folder;
                    m_searchIdentity = identity;
                    m_searchBodyFailed.clear();
                    m_searchModel->setEmails(hits);
                }
            }
            if (m_searchPending) {
                m_searchPending = false;
                startSearch();
            }
            emit searchChanged();
        });
}

std::optional<Email> MailController::lookupEmail(const QString& folder, const QString& messageId) const
{
    if (std::optional<Email> cached = m_mailRepository.cachedEmail(folder, messageId))
        return cached;
    if (folder != m_searchFolder || !m_pairingStore.stillCurrent(m_searchIdentity))
        return std::nullopt;
    for (const Email& hit : m_searchResults) {
        if (hit.messageId == messageId)
            return hit;
    }
    return std::nullopt;
}

void MailController::loadSearchBody(const QString& folder, const QString& messageId)
{
    // EmailDetail asks again on unlock.
    if (m_appLocked) // no search body fetch while locked
        return;
    const std::optional<Email> hit = lookupEmail(folder, messageId);
    // A synced row came with its body, unless it came from an older page.
    const bool olderRow = hit.has_value() && hit->metadataOnly;
    if (!olderRow && m_mailRepository.cachedEmail(folder, messageId).has_value())
        return;
    const QString key = folder + QLatin1Char('\n') + messageId;
    if (!hit.has_value() || hit->body.has_value() || m_searchBodyInFlight.contains(key)
        || m_searchBodyFailed.contains(key))
        return;
    const std::optional<DevicePairing> pairing = m_pairingStore.load();
    if (!pairing.has_value())
        return;
    const RelayEndpoint endpoint{ QUrl(pairing->serverBaseUrl), RelayAuth{ pairing->deviceId, pairing->deviceSecret } };
    const PairingIdentity identity = olderRow ? m_pairingStore.currentIdentity() : m_searchIdentity;

    m_searchBodyInFlight.insert(key);
    m_executor.run(
        this,
        [endpoint, folder, messageId](HttpClient& http) {
            return RelayMailSource(http).fetchBody(endpoint.serverBaseUrl, endpoint.auth, folder, messageId);
        },
        [this, folder, messageId, identity, key, olderRow](const MailBodyResult& result) {
            m_searchBodyInFlight.remove(key);
            if (!m_pairingStore.stillCurrent(identity))
                return;
            const std::optional<QString> mode =
                result.bodyMode.isEmpty() ? std::nullopt : std::optional<QString>(result.bodyMode);
            if (olderRow) {
                if (result.error.has_value()
                    || !m_mailRepository.setOlderRowBody(folder, messageId, result.body, mode))
                    m_searchBodyFailed.insert(key);
                emit searchBodyLoaded(folder, messageId);
                return;
            }
            if (folder != m_searchFolder || identity != m_searchIdentity)
                return;
            const auto row = std::find_if(m_searchResults.begin(), m_searchResults.end(),
                                          [&](const Email& email) { return email.messageId == messageId; });
            if (row == m_searchResults.end())
                return;
            if (result.error.has_value()) {
                m_searchBodyFailed.insert(key);
            } else {
                row->body = result.body;
                row->bodyMode = mode;
            }
            emit searchBodyLoaded(folder, messageId);
        });
}

// ---- reopened drafts ---------------------------------------------------------

QVariantMap MailController::reopenDraft(const QString& folder, const QString& messageId)
{
    if (m_appLocked || folder != folderPath(StandardFolder::Drafts))
        return {};
    const std::optional<Email> email = lookupEmail(folder, messageId);
    // Encrypted drafts go through reopenDecryptedDraft(); never reopen them as plaintext.
    if (!email.has_value() || !email->body.has_value() || email->pgpEncrypted
        || messagePgpState(*email) != PgpMessageState::None)
        return {};
    // A search hit or an older-page row has no PGP flags: an empty body may be
    // an encrypted draft, which a replacing save would then delete unread.
    if (email->body->isEmpty() && (email->metadataOnly || !m_mailRepository.cachedEmail(folder, messageId).has_value()))
        return {};
    const PairingIdentity identity = m_pairingStore.currentIdentity();
    if (!m_pairingStore.stillCurrent(identity))
        return {};

    releaseDraft(m_draftToken);
    m_draftToken = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_draftIdentity = identity;
    m_draftEncrypted = false;
    m_draftSourceId = messageId;
    m_draftSourceFolder = folder;

    const QString mode = email->bodyMode.value_or(QString());
    const bool isHtml = mode == QStringLiteral("html") || (mode.isEmpty() && Qt::mightBeRichText(*email->body));
    return {{QStringLiteral("token"), m_draftToken},
            {QStringLiteral("to"), email->sentTo},
            {QStringLiteral("cc"), email->cc},
            {QStringLiteral("bcc"), email->bcc},
            {QStringLiteral("subject"), email->subject},
            {QStringLiteral("body"), isHtml ? *email->body
                                            : email->body->toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"))},
            {QStringLiteral("paths"), QStringList()},
            {QStringLiteral("names"), QVariantMap()},
            {QStringLiteral("encrypted"), false},
            {QStringLiteral("sourceHasAttachments"), email->hasAttachments}};
}

bool MailController::forwardWithAttachments(const QString& mailbox, const QString& messageId,
                                            const QVariantList& attachments, const QString& subject,
                                            const QString& bodyHtml, const QString& notice)
{
    if (m_appLocked || m_forwardInFlight || attachments.isEmpty())
        return false;
    // Decrypted content never rides along on a send that may go out in the
    // clear: neither a client-protected message nor one this view decrypted.
    const std::optional<Email> email = lookupEmail(mailbox, messageId);
    if (!email.has_value() || messagePgpState(*email) == PgpMessageState::ClientProtected
        || (m_decryptedMessageId == messageId && m_decryptedFolder == mailbox))
        return false;
    QUrl serverBaseUrl;
    RelayAuth auth;
    if (!requirePairing(serverBaseUrl, auth))
        return false;
    const PairingIdentity requestedBy = m_pairingStore.currentIdentity();
    const quint64 generation = m_forwardGeneration;

    // The listing's order is the sender's order, and its names are what the
    // reader showed.
    QVector<MimeAttachment> listed;
    QVector<int> indexes;
    QVector<qint64> sizes;
    for (const QVariant& entry : attachments) {
        const QVariantMap map = entry.toMap();
        listed.append({ safeAttachmentName(map.value(QStringLiteral("name")).toString()),
                        map.value(QStringLiteral("mimeType")).toString(), QString(), QByteArray() });
        indexes.append(map.value(QStringLiteral("index")).toInt());
        sizes.append(map.value(QStringLiteral("size")).toLongLong());
    }

    struct Fetched {
        QVector<MimeAttachment> kept;
        int failed = 0;
        int tooLarge = 0;
    };
    m_forwardInFlight = true;
    pushBusy();
    m_executor.run(
        this,
        [serverBaseUrl, auth, mailbox, messageId, listed, indexes, sizes](HttpClient& http) {
            // readAttachments' cap. Checked as each arrives, so no more than
            // the cap plus one attachment is ever held; one that would push
            // the total over is refused, never one already kept.
            static constexpr qint64 kMaxForwardBytes = 25LL * 1024 * 1024;
            RelayMailSource source(http);
            Fetched out;
            qint64 total = 0;
            for (qsizetype i = 0; i < listed.size(); ++i) {
                // The listing already says it cannot fit: not worth fetching.
                if (total + sizes[i] > kMaxForwardBytes) {
                    ++out.tooLarge;
                    continue;
                }
                const DownloadAttachmentResult result =
                    source.downloadAttachment(serverBaseUrl, auth, mailbox, messageId, indexes[i]);
                if (result.error.has_value()) {
                    ++out.failed;
                } else if (total + result.data.size() > kMaxForwardBytes) {
                    ++out.tooLarge;
                } else {
                    total += result.data.size();
                    MimeAttachment part = listed[i];
                    if (part.mimeType.isEmpty())
                        part.mimeType = result.mimeType;
                    part.data = result.data;
                    out.kept.append(part);
                }
            }
            return out;
        },
        [this, requestedBy, generation, subject, bodyHtml, notice](const Fetched& fetched) {
            popBusy();
            m_forwardInFlight = false;
            // The bytes belong to the account and the unlocked session that
            // asked (AGENTS.md 6g); otherwise nothing is kept or shown.
            if (generation != m_forwardGeneration || m_appLocked || !m_pairingStore.stillCurrent(requestedBy)) {
                emit forwardFinished(false);
                return;
            }
            // One draft session at a time, and a live one is a message the user
            // is writing: refused here, before anything of it is touched.
            if (!m_draftToken.isEmpty()) {
                emit forwardFinished(true);
                return;
            }
            // No source id: nothing is deleted when this session saves or sends.
            releaseDraft(m_draftToken); // clears the source fields
            m_draftToken = QUuid::createUuid().toString(QUuid::WithoutBraces);
            m_draftIdentity = requestedBy;
            m_draftAttachments = fetched.kept;
            QStringList paths;
            QVariantMap names;
            for (qsizetype i = 0; i < m_draftAttachments.size(); ++i) {
                const QString path = QStringLiteral("kypost-draft:") + QString::number(i);
                paths.append(path);
                names.insert(path, m_draftAttachments[i].name);
            }
            // In the session, not lastError: a later refresh would clear
            // that while the user is still writing.
            QStringList notices;
            if (!notice.isEmpty())
                notices.append(notice);
            if (fetched.failed > 0)
                notices.append(i18np("%1 attachment could not be downloaded and is not included.",
                                     "%1 attachments could not be downloaded and are not included.", fetched.failed));
            if (fetched.tooLarge > 0)
                notices.append(i18np("%1 attachment is too large to forward and is not included.",
                                     "%1 attachments are too large to forward and are not included.", fetched.tooLarge));
            emit forwardComposeRequested({ { QStringLiteral("token"), m_draftToken },
                                           { QStringLiteral("notice"), notices.join(QLatin1Char(' ')) },
                                           { QStringLiteral("subject"), subject },
                                           { QStringLiteral("body"), bodyHtml },
                                           { QStringLiteral("paths"), paths },
                                           { QStringLiteral("names"), names },
                                           { QStringLiteral("encrypted"), false },
                                           { QStringLiteral("forwarded"), true } });
            emit forwardFinished(false);
        });
    return true;
}

void MailController::captureDraftReplacement(quint64 token, const QString& draftToken)
{
    if (draftToken.isEmpty() || draftToken != m_draftToken || m_draftSourceId.isEmpty())
        return;
    m_draftReplacements.insert(token,
                               { m_draftIdentity, m_draftSourceId, draftToken, m_draftEncrypted, m_draftSourceFolder });
}

// The relay's draft save is an APPEND with no id to replace, so the source is
// removed with the ordinary delete action once the new copy has landed. A
// plaintext source is kept if it holds attachments: the session never
// reopened them, and deleting it would lose them.
void MailController::settleDraftReplacement(quint64 token, bool ok)
{
    const DraftReplacement replacement = m_draftReplacements.take(token);
    if (!ok || replacement.messageId.isEmpty() || !m_pairingStore.stillCurrent(replacement.identity))
        return;
    if (replacement.token == m_draftToken)
        m_draftSourceId.clear(); // later saves from this session append new copies
    const std::optional<DevicePairing> pairing = m_pairingStore.load();
    if (!pairing.has_value())
        return;
    const RelayEndpoint endpoint{ QUrl(pairing->serverBaseUrl), RelayAuth{ pairing->deviceId, pairing->deviceSecret } };
    // The mailbox it was reopened from: ids repeat across mailboxes, so never
    // a role re-resolved since.
    const QString drafts = replacement.folder;

    enum class Outcome { Deleted, KeptForAttachments, Failed };
    m_executor.run(
        this,
        [endpoint, drafts, replacement](HttpClient& http) {
            RelayMailSource source(http);
            if (!replacement.encrypted) {
                const ListAttachmentsResult listed =
                    source.listAttachments(endpoint.serverBaseUrl, endpoint.auth, drafts, replacement.messageId);
                if (listed.error.has_value())
                    return Outcome::Failed;
                if (!listed.attachments.isEmpty())
                    return Outcome::KeptForAttachments;
            }
            const ActionResult result = source.performAction(endpoint.serverBaseUrl, endpoint.auth,
                                                             QStringLiteral("delete"), { replacement.messageId },
                                                             drafts, std::nullopt);
            return result.error.has_value() || !result.ok || !result.failed.isEmpty() ? Outcome::Failed
                                                                                       : Outcome::Deleted;
        },
        [this, replacement, drafts](Outcome outcome) {
            if (!m_pairingStore.stillCurrent(replacement.identity))
                return;
            if (outcome == Outcome::KeptForAttachments) {
                setLastError(i18n("The original draft has attachments that were not reopened, so it was kept in Drafts."));
            } else if (outcome == Outcome::Failed) {
                setLastError(i18n("The original draft could not be removed from Drafts."));
            } else if (m_currentFolder == drafts) {
                m_currentFolderEmails.removeIf([&](const Email& email) { return email.messageId == replacement.messageId; });
                applyFilter();
                refreshInternal(false);
            }
        });
}
