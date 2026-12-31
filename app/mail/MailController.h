#pragma once

#include "domain/FolderRepository.h" // FolderMutationFetch -- carried across the thread hop below
#include "domain/MailRepository.h"   // MailRefreshPlan -- likewise
#include "domain/Snooze.h"
#include "mail/EmailListModel.h"
#include "db/PushDao.h" // PushRecord
#include "models/Email.h"
#include "models/StandardFolder.h"
#include "net/PgpPayloadClient.h"
#include "net/RelayMailSource.h" // MailAttachmentUpload -- held by value in PendingSend below
#include "pgp/EncryptedMessageReader.h" // PgpReadResult/PgpReadStatus -- carried across the hop
#include "pgp/MimeBodyReader.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include <functional>
#include <optional>

enum class PgpMessageState;
class QFile;
class QTimer;

class SettingsStore;
class RelayMailSource;
class KeywordRepository;
class NetworkExecutor;
class PairingStore;
class PgpBootstrapClient;
class PgpRecipientChecker;
class QUrl;

// Hands a written attachment to the desktop's handler for its type, and says
// whether that actually happened. Injectable for the reason given on
// setAttachmentLauncher(); defaults to QDesktopServices::openUrl().
using AttachmentLauncher = std::function<bool(const QUrl&)>;

// QML-facing bridge (Task 32) over the core/domain mail stack: MailRepository
// (cache + delta-merge), RelayMailSource (direct relay calls for actions/
// send/attachments -- MailRepository itself only wraps fetchInbox), and
// KeywordRepository (per-folder keyword tab derivation). Registered as the
// "MailApp" QML singleton in main.cpp.
//
// THREADING: every network-reaching method here dispatches to the
// NetworkExecutor thread and returns immediately. None of them blocks the GUI
// thread, and none of them can be re-entered, so this class no longer needs
// ReentrancyGuard. The flags that remain (m_refreshInFlight,
// m_preflightInFlight, m_pgpBootstrapInFlight) are coalescing, not guards --
// they stop a second request piling up behind one already out.
//
// Methods that used to return a result now return either nothing or a token,
// and report through a signal. See docs/THREADING.md.
//
// Task 39: allKeywordSettings()/setKeywordVisible() (Settings > Keywords
// pane) are folded in here rather than a new KeywordSettingsController --
// this class already holds the keywordRepository reference and a cached
// email set to derive the keyword universe from, so a second controller
// would just be a thin pass-through with no state of its own.
class MailController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QObject* emailModel READ emailModel CONSTANT)
    Q_PROPERTY(QString currentFolder READ currentFolder NOTIFY currentFolderChanged)
    Q_PROPERTY(QString selectedKeyword READ selectedKeyword NOTIFY selectedKeywordChanged)
    Q_PROPERTY(QVariantList keywordTabs READ keywordTabs NOTIFY keywordTabsChanged)
    // Unread rows in the current folder's cache: the "All" tab's count.
    Q_PROPERTY(int currentFolderUnread READ currentFolderUnread NOTIFY keywordTabsChanged)
    // Folder path -> unread rows cached there, as Android shows them: Archive
    // totals its subfolders, and Drafts, Sent and Snoozed are absent.
    Q_PROPERTY(QVariantMap unreadCounts READ unreadCounts NOTIFY unreadCountsChanged)
    Q_PROPERTY(bool isBusy READ isBusy NOTIFY isBusyChanged)
    Q_PROPERTY(QString snoozedFolder READ snoozedFolder CONSTANT)

    // --- Server search (GET /api/mail/search) ---------------------------
    // Results live in searchModel and in memory only: never in the cache, so
    // folder sync cursors and Hostile Location Protection are unaffected.
    // Scope is the current folder; the relay searches one mailbox per call.
    Q_PROPERTY(QObject* searchModel READ searchModel CONSTANT)
    Q_PROPERTY(QString searchQuery READ searchQuery NOTIFY searchChanged)
    // True while the query has text worth sending; the lists show searchModel.
    Q_PROPERTY(bool searchActive READ searchActive NOTIFY searchChanged)
    // Debounce pending or request out.
    Q_PROPERTY(bool searchBusy READ searchBusy NOTIFY searchChanged)

    // --- Client-side OpenPGP decryption ---------------------------------
    //
    // The decrypted message lives in these members and NOWHERE ELSE. It is
    // never written to the cache and never reaches disk: the sender chose
    // end-to-end encryption, and the database key sits in the platform
    // secret store rather than behind their OpenPGP passphrase, so caching
    // the plaintext would quietly demote the message to the protection level
    // of every other mail in the app. Enforced by
    // MailDecryptionTest::aDecryptedMessageNeverReachesTheDatabase.
    //
    // Only one message is held at a time, and forgetDecrypted() drops it.
    Q_PROPERTY(bool decryptBusy READ decryptBusy NOTIFY decryptedChanged)
    // Which message the plaintext below belongs to; empty when none is held.
    // The view MUST check this against the message it is showing -- holding
    // the id with the body is what stops one message's plaintext appearing
    // under another's headers after the reader moves on.
    Q_PROPERTY(QString decryptedMessageId READ decryptedMessageId NOTIFY decryptedChanged)
    Q_PROPERTY(QString decryptedHtml READ decryptedHtml NOTIFY decryptedChanged)
    Q_PROPERTY(QString decryptedPlain READ decryptedPlain NOTIFY decryptedChanged)
    Q_PROPERTY(QVariantList decryptedAttachments READ decryptedAttachments NOTIFY decryptedChanged)
    Q_PROPERTY(QString decryptedImageBase READ decryptedImageBase NOTIFY decryptedChanged)
    Q_PROPERTY(QString decryptedToken READ decryptedToken NOTIFY decryptedChanged)
    Q_PROPERTY(QString decryptedSubject READ decryptedSubject NOTIFY decryptedChanged)
    // True when the protected Subject header was there, even blank: a blank
    // one is the sender's subject, not a cue to show the outer placeholder.
    Q_PROPERTY(bool decryptedHasSubject READ decryptedHasSubject NOTIFY decryptedChanged)
    Q_PROPERTY(QString decryptedFolder READ decryptedFolder NOTIFY decryptedChanged)
    // Localized sentence for the last failed decryption, or empty. Paired
    // with decryptRetryable so the UI knows whether a Retry button can help.
    Q_PROPERTY(QString decryptFailure READ decryptFailure NOTIFY decryptedChanged)
    // Who signed the held message, in words, and whether that is a warning.
    // Empty when the message is unsigned -- saying "not signed" beside every
    // unsigned message trains people to ignore the line that matters.
    Q_PROPERTY(QString decryptedSignature READ decryptedSignature NOTIFY decryptedChanged)
    Q_PROPERTY(bool decryptedSignatureIsWarning READ decryptedSignatureIsWarning NOTIFY decryptedChanged)
    Q_PROPERTY(bool decryptRetryable READ decryptRetryable NOTIFY decryptedChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    // Last refresh the relay answered and the cache took. Memory only.
    Q_PROPERTY(QDateTime lastSyncAt READ lastSyncAt NOTIFY lastSyncAtChanged)
    // The relay withholds mail until encryption setup is finished on the web
    // (NetworkError::EncryptionSetupRequired). Mail sync stops until
    // checkEncryptionSetup() gets an answer; pairing, keys and drafts stay.
    Q_PROPERTY(bool encryptionSetupRequired READ encryptionSetupRequired NOTIFY encryptionSetupChanged)
    // The relay's own sentence, or empty for the UI's default wording.
    Q_PROPERTY(QString encryptionSetupMessage READ encryptionSetupMessage NOTIFY encryptionSetupChanged)
    // <server>/setup/encryption, or empty when the pairing is not https.
    Q_PROPERTY(QUrl encryptionSetupUrl READ encryptionSetupUrl NOTIFY encryptionSetupChanged)
    Q_PROPERTY(bool pgpCanEncrypt READ pgpCanEncrypt NOTIFY pgpComposeStateChanged)
    Q_PROPERTY(bool pgpCanSign READ pgpCanSign NOTIFY pgpComposeStateChanged)
    Q_PROPERTY(bool pgpHandoffToWebmail READ pgpHandoffToWebmail NOTIFY pgpComposeStateChanged)
    // True when this device can encrypt and sign the message itself: the
    // account is client-custody AND there is a usable gpg here. Compose offers
    // a real Send in that case instead of the webmail hand-off, which stays
    // for everyone else.
    Q_PROPERTY(bool pgpCanSendFromThisDevice READ pgpCanSendFromThisDevice NOTIFY pgpComposeStateChanged)
    // Set when a send succeeded but no copy could be filed in Sent. Not an
    // error -- the mail went out -- but the user's outbox will not have it.
    Q_PROPERTY(bool lastSendMissingSentCopy READ lastSendMissingSentCopy NOTIFY pgpComposeStateChanged)
    Q_PROPERTY(QStringList pgpKeylessRecipients READ pgpKeylessRecipients NOTIFY pgpKeylessRecipientsChanged)
    // The account's Drafts and Archive paths, by special-use role (plan L15).
    Q_PROPERTY(QString draftsFolder READ draftsFolder NOTIFY foldersChanged)
    Q_PROPERTY(QString archiveFolder READ archiveFolder NOTIFY foldersChanged)

public:
    // Deepest subfolder level mailFolders() shows and refreshFolders() lists.
    static constexpr int kMaxFolderDepth = 4;

    MailController(MailRepository& mailRepository, RelayMailSource& relayMailSource,
                    KeywordRepository& keywordRepository, PairingStore& pairingStore,
                    FolderRepository& folderRepository, SettingsStore& settingsStore,
                    PgpBootstrapClient& pgpBootstrapClient, PgpRecipientChecker& pgpRecipientChecker,
                    NetworkExecutor& networkExecutor, QObject* parent = nullptr);

    QObject* emailModel() const;
    QString currentFolder() const;
    QString selectedKeyword() const; // "" = All
    QVariantList keywordTabs() const; // [{name, unread}, ...] -- "All" NOT included, see Task 38
    int currentFolderUnread() const;
    QVariantMap unreadCounts() const { return m_unreadCounts; }
    // Re-reads the current folder's cache into the model and recounts unread.
    // Public for the pairing-change hook: the purge empties the cache under it.
    void reloadCurrentFolder();
    bool isBusy() const;
    QString lastError() const; // "" when none
    QObject* searchModel() const { return m_searchModel; }
    QString searchQuery() const { return m_searchQuery; }
    bool searchActive() const;
    bool searchBusy() const;
    static constexpr int kSearchDebounceMs = 300;
    bool decryptBusy() const { return m_decryptInFlight; }
    // Protected fields answer as though nothing is held once the account has been
    // replaced. See decryptedStillOurs().
    QString decryptedMessageId() const { return decryptedStillOurs() ? m_decryptedMessageId : QString(); }
    QString decryptedHtml() const { return decryptedStillOurs() ? m_decryptedHtml : QString(); }
    QString decryptedPlain() const { return decryptedStillOurs() ? m_decryptedPlain : QString(); }
    QString decryptedSubject() const { return decryptedStillOurs() ? m_decryptedSubject : QString(); }
    bool decryptedHasSubject() const { return decryptedStillOurs() && m_decryptedHasSubject; }
    QString decryptedFolder() const { return decryptedStillOurs() ? m_decryptedFolder : QString(); }
    void setAppLocked(bool locked);
    QVariantList decryptedAttachments() const;
    QString decryptedToken() const { return decryptedStillOurs() ? m_decryptedToken : QString(); }
    QString decryptedImageBase() const { return decryptedStillOurs() ? QStringLiteral("kypost-cid://") + m_decryptedToken + QLatin1Char('/') : QString(); }
    QPair<QByteArray, QByteArray> protectedImage(const QUrl& url) const;
    Q_INVOKABLE bool saveDecryptedAttachment(const QString& token, int index, const QUrl& destination);
    Q_INVOKABLE bool openDecryptedAttachmentTemporarily(const QString& token, int index);

    QString decryptFailure() const { return m_decryptFailure; }
    QString decryptedSignature() const { return decryptedStillOurs() ? m_decryptedSignature : QString(); }
    bool decryptedSignatureIsWarning() const { return m_decryptedSignatureIsWarning; }
    bool decryptRetryable() const { return m_decryptRetryable; }
    bool pgpCanEncrypt() const;
    bool pgpCanSign() const;
    bool pgpHandoffToWebmail() const;
    bool pgpCanSendFromThisDevice() const;
    bool lastSendMissingSentCopy() const { return m_lastSendMissingSentCopy; }
    QStringList pgpKeylessRecipients() const;
    bool encryptionSetupRequired() const { return m_encryptionSetupRequired; }
    QString encryptionSetupMessage() const { return m_encryptionSetupMessage; }
    QUrl encryptionSetupUrl() const;

public slots:
    // Sets currentFolder, resets selectedKeyword to "", loads the on-disk
    // cache for the new folder so the model has something to show
    // immediately, then calls refresh() to hit the network.
    void selectFolder(const QString& wireFolder);
    // Re-filters the model from the already-cached folder emails. No
    // network call.
    void selectKeyword(const QString& keyword);
    void refresh(bool forceFullResync = false);
    // Enters the encryption-setup state when `answeredBy` is the paired
    // relay; main.cpp routes HttpClient's EncryptionSetupRequiredHandler here.
    void noteEncryptionSetupRequired(const QUrl& answeredBy, const QString& message);
    // One mailbox request while in that state; success clears it. For the
    // "Check again" button and the return to the foreground.
    void checkEncryptionSetup();
    // The next page of older mail in currentFolder, for a list that reached
    // its end. One at a time; nothing while locked, while searching, or once
    // the relay has said there is no more below the oldest row held.
    void loadOlder();
    // All four dispatch and return; the outcome arrives as actionCompleted().
    // They no longer return a bool because there is nothing to return yet --
    // see that signal for how a caller learns whether its own action landed.
    void archiveEmails(const QStringList& messageIds);
    void deleteEmails(const QStringList& messageIds);
    void markSpam(const QStringList& messageIds);
    void moveEmails(const QStringList& messageIds, const QString& targetFolder);
    // The relay moves them to Snoozed and back to INBOX at wakeAt. A time
    // outside the window (Snooze.h) is refused before any request.
    void snoozeEmails(const QStringList& messageIds, const QDateTime& wakeAt);
    // There is no unsnooze verb: it is a move from Snoozed to INBOX.
    void unsnoozeEmails(const QStringList& messageIds);
    // [{kind, at}] for now; kind is "laterToday", "thisEvening", "tomorrow"
    // or "nextWeek", and the label is the QML's.
    Q_INVOKABLE QVariantList snoozePresets() const;
    // The typed time, or null when snoozeCustomTime() refuses it.
    Q_INVOKABLE QVariant snoozeCustomTime(const QString& date, const QString& time) const;
    QString snoozedFolder() const { return kSnoozedFolder; }
    // Optimistic: the cache and list change now, and roll back if the relay
    // refuses. An unsynced search hit changes in memory only. Messages already in the requested state, unknown, or with a
    // change still in flight are skipped, so a repeat call sends nothing.
    // markRead is incidental to opening a message and fails silently (the row
    // simply turns unread again); markUnread is the user's request and
    // reports failure through lastError. Both do nothing while the app is
    // locked; EmailDetail marks an opened message read once it is unlocked.
    void markRead(const QString& folder, const QStringList& messageIds);
    void markUnread(const QString& folder, const QStringList& messageIds);
    // mode is hardcoded "html" -- Compose.qml's RichBodyEditor is the sole
    // caller and always produces sanitized HTML (see
    // docs/superpowers/specs/2026-07-18-html-compose-design.md). Reads each
    // local file path via QFile, derives mimeType via QMimeDatabase, and
    // enforces a 25 MB total-bytes cap across all attachments before calling
    // relayMailSource.sendMail -- returns false + sets lastError (without
    // truncating) if the cap is exceeded.
    //
    // sign/encrypt have no default -- Task 7 wires the real toggle states
    // through from Compose.qml; leaving them defaulted would let a call site
    // silently drift back to "never encrypt" instead of a compile error.
    //
    // RETURNS A SEND TOKEN, not a result -- 0 if the send was refused before
    // any request was built (not paired, unreadable or oversized
    // attachment), otherwise an identifier for this one send. Every later
    // signal about it carries the same token.
    //
    // That token is how a composer knows an answer is its own. Before, the
    // test was "is my sendMail() call on the stack", which worked only
    // because the request ran synchronously inside the invokable. Nothing has
    // a call on the stack now, so ownership has to be a value the caller
    // holds -- and it is the same token that already existed for the
    // pickup-fallback round trip, so the two mechanisms the old comment here
    // described separately are now one.
    //
    // replyToMessageId/replyToMailbox thread a reply (see RelayMailSource);
    // only this plain /api/mail/send path carries them, never a draft or a
    // client-encrypted send, same as Android.
    // sendAtMs (ms since the epoch, 0 = now) schedules it; see acceptSendAt().
    quint64 sendMail(const QString& to, const QString& cc, const QString& bcc, const QString& subject,
                     const QString& body, const QStringList& attachmentFilePaths, bool sign, bool encrypt,
                     const QString& draftToken = QString(), const QString& replyToMessageId = QString(),
                     const QString& replyToMailbox = QString(), qint64 sendAtMs = 0);
    // Dispatches; the list arrives as attachmentsListed().
    void listAttachments(const QString& mailbox, const QString& messageId);
    // Writes the downloaded bytes to QStandardPaths::DownloadLocation,
    // deduping the filename against anything already there -- or, under
    // Hostile Location Protection, opens them from a tmpfs file instead.
    // Dispatches; the outcome arrives as attachmentDownloaded(), with the
    // reason for a failure in lastError.
    void downloadAttachment(const QString& mailbox, const QString& messageId, int index,
                             const QString& suggestedName);
    QVariantList standardFolders() const; // [{wireName, displayName}, ...], enum order
    // Task 35: looks up a single cached Email by messageId (independent of
    // folder, see MailRepository::findCachedEmail) as a QVariantMap keyed
    // the same way as EmailListModel::roleNames() (messageId/folder/sender/
    // sentTo/cc/bcc/subject/preview/body/bodyMode/label/keywords/status/atUtc/
    // hasAttachments/sourceMode), so EmailDetail.qml can bind to
    // result.subject/result.sender/etc. the same way it already binds to
    // emailModel row properties. Returns an empty map if the messageId
    // isn't cached locally -- this is a pure local-cache read (no network
    // call), so a miss just means "not fetched/cached yet", not an error.
    Q_INVOKABLE QVariantMap findByMessageId(const QString& messageId, const QString& folder = QString()) const;

    // What EmailDetail's link confirm dialog shows and opens; see
    // domain/LinkTarget.h. {host, shownUrl, mismatchHost}, or empty when
    // `url` is not a web link. `anchors` is kLinkAnchorScript's result.
    Q_INVOKABLE QVariantMap linkTarget(const QUrl& url, const QVariantList& anchors) const;
    Q_INVOKABLE QString linkAnchorScript() const;

    // Fetches this message's ciphertext and decrypts it with the user's own
    // gpg-agent. Dispatches and returns; the result arrives on the
    // decrypted* properties.
    //
    // Deliberately NOT automatic on opening a message. Decryption prompts
    // pinentry, which for a hardware token means the user has to physically
    // touch it -- so it happens when they ask for it, not when a list
    // selection changes.
    // Classifies older/search-only rows without importing keys or invoking GnuPG.
    // Only the status is retained; explicit reads re-fetch the bounded payload.
    Q_INVOKABLE void loadMessagePgp(const QString& folder, const QString& messageId, bool retry = false);
    Q_INVOKABLE void decryptMessage(const QString& messageId, const QString& folder = QString());

    // Drops the held plaintext. Called when the reader moves on, and wired
    // to the app lock in main.cpp: a locked app must not still be holding a
    // decrypted message for whoever picks the machine up next.
    Q_INVOKABLE void forgetDecrypted();
    Q_INVOKABLE QVariantMap reopenDecryptedDraft(const QString& token);
    // Plaintext counterpart for a Drafts row (cached, or a search hit whose
    // body is loaded). Same session shape, so Compose treats both alike.
    // Saving or sending through the session deletes the source draft once the
    // new copy has landed; see settleDraftReplacement().
    Q_INVOKABLE QVariantMap reopenDraft(const QString& folder, const QString& messageId);
    Q_INVOKABLE void releaseDraft(const QString& token);
    // Forward carrying the original's attachments (Android's
    // ForwardAttachmentHandoff). Downloads every listed one into memory, then
    // emits forwardComposeRequested with an in-memory draft session that has
    // no source to replace. False when refused before any request: locked,
    // one already in flight, unpaired, or a client-protected message.
    // `notice` (why the quote was left out, or "") leads the session's own
    // notice about attachments that could not come along.
    Q_INVOKABLE bool forwardWithAttachments(const QString& mailbox, const QString& messageId,
                                            const QVariantList& attachments, const QString& subject,
                                            const QString& bodyHtml, const QString& notice = QString());

    // Debounced by kSearchDebounceMs. Text the relay would refuse (blank, or
    // over its byte limit) clears the results instead of searching. Ignored
    // while the app is locked; a search the lock held back runs on unlock.
    Q_INVOKABLE void setSearchQuery(const QString& query);
    Q_INVOKABLE void clearSearch();
    // Fetches a search hit's body (GET /api/mail/body) into memory, then
    // emits searchBodyLoaded. No-op for cached rows, loaded hits, and while
    // the app is locked.
    Q_INVOKABLE void loadSearchBody(const QString& folder, const QString& messageId);

public:
    // `folder`'s path on this account: the cached top-level listing's
    // special-use role, else the standard name.
    QString folderPath(StandardFolder folder) const;
    QString draftsFolder() const { return folderPath(StandardFolder::Drafts); }
    QString archiveFolder() const { return folderPath(StandardFolder::Archive); }

    // What sendClientEncrypted() does off-thread, as one value so the GUI
    // thread only ever sees the outcome. Public because the worker that fills
    // it is a free function -- deliberately, so it cannot touch anything this
    // controller owns on the other thread.
    struct ClientEncryptedOutcome
    {
        bool ok = false;
        bool missingSentCopy = false;
        // The relay sent it but warned, and there were Bcc recipients, whose
        // separate deliveries are what such a warning can be about.
        bool bccMayHaveFailed = false;
        // Already-localized? No -- core/ owns no wording. This is a key into
        // the switch in finishClientEncryptedSend().
        enum class Failure {
            None, NotConfigured, RecipientWithoutKey, NoSigningKey, Cancelled,
            KeyRefused, KeyImportRefused, EncryptionFailed, SendFailed, EngineUnavailable,
            ServerEncryptsInstead, TooLarge, ScheduleUnavailable, KeyMaterialChanged,
            ReplyThreadingRefused, KeyFolderOpen
        } failure = Failure::None;
        QStringList namedRecipients;
        QString detail;
        QDateTime scheduledAt; // valid when the relay is holding it for later
    };

public slots:
    // Sends a message this device encrypts and signs itself, for an account
    // whose PGP key the relay does not hold.
    //
    // Dispatches and returns a token, the same shape as sendMail(); the answer
    // arrives as sendCompleted(token, ok). Everything blocking happens on the
    // executor thread, and one of those steps is pinentry, which waits for the
    // user indefinitely.
    //
    // Attachments travel INSIDE the encrypted part, so their names and bytes
    // are encrypted with the message -- for mail somebody chose to encrypt,
    // the filenames are often the most telling thing about it.
    //
    // The size limit that bites here is not the attachment's. The request
    // carries one full copy of the message per delivery, and each blind-copied
    // recipient gets their own, so a file that is fine for one recipient can
    // put the request over the relay's cap with three.
    //
    // A scheduled send (sendAtMs) stays end-to-end encrypted: every delivery
    // is dated sendAt and an encrypted copy rides along for Drafts. If that
    // copy cannot be made, nothing is sent.
    Q_INVOKABLE quint64 sendClientEncrypted(const QString& to, const QString& cc, const QString& bcc,
                                             const QString& subject, const QString& body,
                                             const QStringList& attachmentFilePaths, const QString& draftToken = QString(),
                                             qint64 sendAtMs = 0, const QString& replyToMessageId = QString(),
                                             const QString& replyToMailbox = QString());

    // The notification tap-through entry point.
    //
    // A push notification is generated server-side the instant mail arrives,
    // and this client only learns of the message on its next sync -- up to 90
    // seconds later on the polling tier. So the overwhelmingly common case
    // for "the user tapped View" is a message this device has never seen:
    // both roots used to hydrate it from the cache, miss, and push a blank
    // detail page. The mail was one refresh away and nothing said so.
    //
    // Answers immediately when the message is already cached; otherwise
    // selects the Inbox, refreshes, and answers when that lands. Either way
    // the answer arrives as notificationEmailResolved().
    Q_INVOKABLE void openFromNotification(const QString& messageId);

    // The 30 newest notification history rows, each {messageId, receivedAt,
    // sender, subject}; sender/subject are empty when the message is not
    // cached. History holds ids only, so the source is set from main.cpp.
    Q_INVOKABLE QVariantList notificationHistory() const;
    void setNotificationHistorySource(std::function<QVector<PushRecord>()> source)
    {
        m_notificationHistory = std::move(source);
    }
    QDateTime lastSyncAt() const { return m_lastSyncAt; }
    // Task 39: Settings > Keywords pane. Wraps keywordRepository.allSettings()
    // over the Inbox's cached emails specifically (m_mailRepository.
    // cachedEmails("INBOX")), NOT m_currentFolderEmails/whatever folder is
    // currently selected -- this is the one deliberate exception to "read
    // from the already-filtered current folder" elsewhere in this class,
    // since a Settings screen should show a stable keyword universe
    // independent of whatever folder the mail list happens to be showing.
    // Known limitation (matches the task-39 brief's own note): a keyword
    // only ever seen on emails in folders OTHER than Inbox won't appear
    // here -- deriving the universe from every folder's cache would need a
    // repository method this task doesn't add (Global Constraint 7). Result
    // shape: [{keyword, visible}, ...], alphabetical (case-insensitive),
    // same ordering as keywordTabs()/allSettings() itself.
    // Sidebar folder list: the six standard mailboxes in their fixed order,
    // with any server-side subfolders nested under their parent. Each entry
    // is {wireName, displayName, depth, deletable, isStandard} -- a
    // superset of standardFolders()'s shape, so the QML delegate binds the
    // same way and simply indents by `depth`.
    //
    // Reads the local cache only; call refreshFolders() to go to the
    // network. Standard folders are always present even when unpaired or
    // the fetch failed, so the sidebar never empties out on a bad
    // connection.
    Q_INVOKABLE QVariantList mailFolders() const;

    // Lists the top level (for special-use roles) and Archive's subfolder
    // tree, one listing per folder down to kMaxFolderDepth, and emits
    // foldersChanged() once the walk is done.
    // A call while a walk is running is dropped.
    Q_INVOKABLE void refreshFolders();

    // Each dispatches and returns; the outcome arrives as
    // folderMutationCompleted(), and foldersChanged() is emitted first on
    // success. The backend refuses to rename or delete a built-in mailbox or
    // any top-level folder, so entries with deletable == false must not offer
    // the action. All three do nothing, and report nothing, while the app is
    // locked.
    Q_INVOKABLE void createFolder(const QString& parent, const QString& name);
    Q_INVOKABLE void renameFolder(const QString& folder, const QString& name);
    Q_INVOKABLE void deleteFolder(const QString& folder);

    // Saves the current composition to the Drafts mailbox via
    // POST /api/mail/draft. Same arguments as sendMail() so Compose.qml can
    // call either with the same expression, and the same token contract: 0
    // if refused up front, otherwise an identifier that draftSaveCompleted()
    // carries back. `encrypt` is Compose's Encrypt choice: with it set, an
    // account that cannot encrypt a draft to a key of its own gets
    // draftEncryptionUnavailable() and nothing is uploaded.
    Q_INVOKABLE quint64 saveDraft(const QString& to, const QString& cc, const QString& bcc,
                                   const QString& subject, const QString& body,
                                   const QStringList& attachmentFilePaths, const QString& draftToken = QString(),
                                   bool encrypt = false);
    // Where the web sets up the account's own key; empty when the pairing is
    // not https.
    Q_INVOKABLE QUrl keySetupUrl() const;

    // Deletes every ephemeral attachment still on disk. Called on shutdown
    // so a clean quit leaves nothing behind, rather than waiting for timers
    // that will never fire.
    Q_INVOKABLE void clearEphemeralAttachments();

    // Swaps out the desktop handoff. QDesktopServices::openUrl() needs a
    // QGuiApplication and every test binary here is guiless, so without this
    // the launch always fails under test and the "the file was written and
    // handed over" path could not be covered at all -- which is how the
    // dropped openUrl() result went unnoticed. Same idea as
    // PgpQrTargetValidator's HostResolver.
    void setAttachmentLauncher(AttachmentLauncher launcher);

    Q_INVOKABLE QVariantList allKeywordSettings() const;
    // Task 39: KeywordRepository::setVisible() -- also re-emits
    // keywordTabsChanged() since toggling a keyword's visibility can change
    // whether it appears in the currently-filtered folder's keyword tab row
    // (see keywordTabs()'s own doc comment).
    Q_INVOKABLE void setKeywordVisible(const QString& keyword, bool visible);
    Q_INVOKABLE void setKeywordOrder(const QStringList& keywords);

    // Called when Compose opens. Sets pgpCanEncrypt/pgpCanSign/
    // pgpHandoffToWebmail from GET /api/pgp/bootstrap. A failed or
    // unreachable bootstrap is never "no PGP" -- it leaves every control
    // hidden rather than guessing a custody mode.
    //
    // The bootstrap fetch happens at most ONCE per session (see
    // m_pgpComposeStateFetched): this runs synchronously on the GUI thread,
    // from Compose.qml's Component.onCompleted, so every compose open would
    // otherwise spin a nested event loop while the object tree is still being
    // built. Custody mode is fixed at key creation with no downgrade path, so
    // a cached answer cannot go stale within a session. Pass force = true to
    // go to the network anyway. Every call still clears
    // pgpKeylessRecipients, which IS per-composition state.
    Q_INVOKABLE void refreshPgpComposeState(bool force = false);
    // Inline, non-blocking recipient-key warning. Reads the user's contacts
    // only -- a lower bound, since the send path also runs WKD/keyserver
    // discovery -- so this never gates the send; the server's 409 is the
    // gate. Updates pgpKeylessRecipients.
    //
    // Re-entrant by construction (the HTTP call below runs a nested event
    // loop, which keeps firing Compose.qml's debounce timer), so an in-flight
    // call makes this a no-op rather than nesting a second one -- see
    // m_preflightInFlight.
    Q_INVOKABLE void preflightRecipients(const QString& to, const QString& cc, const QString& bcc);
    // Fetches the account's own addresses (bootstrap) unless this pairing's
    // are already held. Called when a message opens, ahead of Reply and
    // Reply All.
    Q_INVOKABLE void loadAccountAddresses();
    // replyAllRecipients() (core/domain/ReplyAll.h) with the account's own
    // addresses, once loadAccountAddresses() has them for this pairing.
    Q_INVOKABLE QStringList replyAllRecipients(const QString& sender, const QString& to, const QString& cc) const;
    // replyRecipients() (core/domain/ReplyAll.h), the same way: Reply to the
    // account's own sent mail answers its other recipients.
    Q_INVOKABLE QStringList replyRecipients(const QString& sender, const QString& to) const;
    // Re-sends the exact payload the server refused with 409 +
    // keylessRecipients, with allowPickupFallback set. `token` is the value
    // pickupFallbackRequired() carried: this returns false without sending
    // unless it still matches the cached pending send, so a confirmation for
    // an older, already-resolved or already-replaced send cannot mail
    // anything. Also returns false when there is no pending send at all.
    // Returns the token it was given (so the caller keeps waiting on the same
    // one -- the confirmed re-send is the same logical send), or 0 when there
    // is no matching pending send and nothing was dispatched.
    Q_INVOKABLE quint64 confirmPickupFallbackSend(quint64 token);
    // Drops the cached pending send. Called when the user cancels the
    // pickup-fallback confirmation dialog rather than confirming it.
    Q_INVOKABLE void discardPendingSend(quint64 token);
    // Saves the composition to Drafts, then opens webmail there in the user's
    // system browser (never an embedded view) -- in that order, and only if
    // the save actually landed: opening a browser onto a draft that is not
    // there loses the user's message. Returns 0 without dispatching anything
    // when unpaired or when the pairing's base URL is not https; otherwise a
    // draftSaveCompleted() token, whose `ok` covers both the save and the
    // browser launch.
    Q_INVOKABLE quint64 openWebmailDrafts(const QString& to, const QString& cc, const QString& bcc,
                                           const QString& subject, const QString& body,
                                           const QStringList& attachmentFilePaths, const QString& draftToken = QString());

signals:
    void currentFolderChanged();
    void selectedKeywordChanged();
    void searchChanged();
    void searchBodyLoaded(const QString& folder, const QString& messageId);
    void keywordTabsChanged();
    void unreadCountsChanged();
    void isBusyChanged();
    void lastErrorChanged();
    void lastSyncAtChanged();
    void encryptionSetupChanged();
    void decryptedChanged();
    void messagePgpChanged(const QString& folder, const QString& messageId);
    void foldersChanged();
    // Outcome of archiveEmails/deleteEmails/markSpam/moveEmails. `action` is
    // the wire verb ("archive"/"delete"/"spam"/"move") and `messageIds` is
    // the exact list that was requested.
    //
    // This class is a QML SINGLETON, so every live view receives this. The
    // messageIds are how a receiver decides whether it was theirs -- a
    // detail view checks its own messageId is in the list, a swipe row
    // checks its row's. That is deliberately a value carried by the signal
    // rather than an "is a call of mine on the stack" test, because with the
    // request off-thread nobody has one.
    //
    // `ok` is false for a refused pairing and for a rejected request. It is
    // TRUE when the server accepted the request but reported per-message
    // failures in `failed` -- those are in lastError, and the action itself
    // did happen for the rest.
    void actionCompleted(const QString& action, const QStringList& messageIds, bool ok);
    // A message's cached read state changed: optimistically or by rollback.
    void readStateChanged(const QString& folder, const QString& messageId, bool unread);
    // Outcome of createFolder/renameFolder/deleteFolder. Unlike
    // actionCompleted there is nothing to disambiguate with: the folder
    // dialogs are modal and singular, so "which one was mine" cannot arise.
    void folderMutationCompleted(bool ok);
    // Result of listAttachments(). Carries the mailbox/messageId it was asked
    // for, for the same reason actionCompleted carries its ids: this is a
    // singleton, more than one EmailDetail can be open, and each has to be
    // able to tell whether the answer describes the message IT is showing.
    // Empty on failure, with the reason in lastError.
    void attachmentsListed(const QString& mailbox, const QString& messageId, const QVariantList& attachments);
    // Result of downloadAttachment(). `ok` false leaves the reason in
    // lastError. Note this reports that the bytes were SAVED (or opened
    // ephemerally), not merely fetched.
    void attachmentDownloaded(const QString& messageId, int index, bool ok);
    // Emitted when sendMail() is refused with 409 + keylessRecipients: the
    // server's own list of addresses with no usable PGP key, naming the
    // pending send confirmPickupFallbackSend() would re-send.
    //
    // `token` is the value sendMail() returned for the send being refused,
    // and must be handed back to confirmPickupFallbackSend(). This class is a
    // QML SINGLETON, so this signal reaches every live Compose instance --
    // two coexist easily (a pop-out compose window plus Ctrl+N in the main
    // window). The token answers both questions that keeps one message's
    // consent from being collected in another message's window:
    //
    //   * Ownership -- "is this signal mine?" The composer compares against
    //     the token sendMail() handed it. This used to be a sendInFlight flag
    //     instead, which worked only because the emit was SYNCHRONOUS, inside
    //     sendMail(), so the true owner was the one with that call on its
    //     stack. The request runs on the executor thread now and nobody has a
    //     call on the stack, so ownership had to become a carried value.
    //   * Staleness/replay -- "is this confirmation still valid?" The confirm
    //     path re-checks the token against the cached pending send, so a
    //     confirmation for a send already replaced or resolved is refused.
    void pickupFallbackRequired(quint64 token, const QStringList& recipients);
    // Terminal outcome of one sendMail()/confirmPickupFallbackSend(),
    // identified by the token that call returned. `ok` is false for an
    // outright failure AND for a pickup-fallback refusal -- the latter is
    // preceded by pickupFallbackRequired, which is what the composer acts on;
    // this one just says the attempt is over.
    void sendCompleted(quint64 token, bool ok);
    // The relay refused to thread this reply and sent nothing; precedes
    // sendCompleted(token, false). The composer drops the reply reference so
    // the user's next Send goes out as a new conversation.
    void replyThreadingRefused(quint64 token);
    // Terminal outcome of one saveDraft()/openWebmailDrafts().
    void draftSaveCompleted(quint64 token, bool ok);
    // Encrypt was chosen and there is no key of the account's own to encrypt
    // the draft to, so nothing was uploaded. Precedes
    // draftSaveCompleted(token, false); the composer says so and offers the
    // way out, so lastError stays empty.
    void draftEncryptionUnavailable(quint64 token);
    // Emitted on a 200 response carrying a non-empty warning: the message
    // WAS sent, with partial trouble (e.g. the Sent copy failed, or a pickup
    // link did not deliver to everyone). Never a failure signal.
    //
    // Deliberately NOT displayed by Compose.qml: a successful send makes the
    // hosts destroy that component, so a notice parented to it would die in
    // the same turn it appeared. The sinks live in
    // AppShell.qml (and AppShell's pop-out compose Window), which
    // outlive the composer. This class is a singleton, so those receive it
    // regardless of which composer sent.
    void sendWarning(const QString& warning);
    void pgpComposeStateChanged();
    void pgpKeylessRecipientsChanged();
    // Task 42: forwarded straight from NotificationDispatcher::openRequested
    // (main.cpp connects the two directly -- signal-to-signal, no lambda,
    // since the shapes already match) when the user activates a
    // notification's "View" action. MailController itself has no window/
    // pageStack access (same constraint every other controller in this repo
    // respects -- see PairingController's deep-link routing for the closest
    // precedent), so this only carries the bare messageId to QML;
    // AppShell.qml has a
    // `Connections { target: MailApp }` block that hydrates the full email
    // via findByMessageId() and does the actual navigation + window
    // raise/focus.
    void openEmailRequested(const QString& messageId);

    // The answer to openFromNotification(): which mailbox `messageId` turned
    // out to be in, or an EMPTY folder when it could not be found even after
    // a refresh.
    //
    // A separate signal from openEmailRequested above rather than a return
    // value, because the answer may only arrive after a network round trip.
    // The roots open the detail page on a non-empty folder and stay put on an
    // empty one -- pushing a blank detail page for a message that is not
    // there is what this whole path exists to stop.
    void notificationEmailResolved(const QString& messageId, const QString& folder);

    // The id a notification carried is cached in more than one mailbox, and
    // nothing here can break the tie -- the UnifiedPush envelope carries no
    // mailbox at all (PushPayloadParser.h).
    //
    // Its own signal rather than an empty notificationEmailResolved, because
    // the two need opposite UI. "Not found" is terminal and the roots show the
    // error; this one the user can settle in one tap, and rendering it as a
    // blank page -- which is what happened until 2026-08-23 -- gave them
    // nothing to act on for a question only they can answer.
    void notificationEmailAmbiguous(const QString& messageId, const QStringList& folders);
    // forwardWithAttachments() finished: open Compose on this draft session.
    void forwardComposeRequested(const QVariantMap& draft);
    // Every forwardWithAttachments() completion, opened or not. `composerBusy`:
    // refused because a draft session (a message being written) is live.
    void forwardFinished(bool composerBusy);

private:
    friend class MailDecryptionTest; // Inspect retained plaintext, not access-filtered getters.
    friend class MailControllerTest; // Same, for forwarded attachments.
    // Cache first; then a search hit, if the search still belongs to this account.
    std::optional<Email> lookupEmail(const QString& folder, const QString& messageId) const;
    PgpMessageState messagePgpState(const Email& email) const;
    QVariantMap emailMap(const Email& email) const;
    void startSearch();
    void applySearchQuery(const QString& query); // setSearchQuery minus the lock check
    void resetSearchResults();
    // Source draft of a reopened session, captured when a save/send is
    // dispatched and settled when it finishes (ok: delete it; else forget).
    struct DraftReplacement
    {
        PairingIdentity identity;
        QString messageId;
        QString token;
        bool encrypted = false;
        QString folder;
    };
    void captureDraftReplacement(quint64 token, const QString& draftToken);
    void settleDraftReplacement(quint64 token, bool ok);
    QHash<quint64, DraftReplacement> m_draftReplacements;
    void applyFilter(); // recomputes m_model from m_currentFolderEmails + m_selectedKeyword
    void recountUnread();
    // isBusy is a DEPTH, not a flag. With refresh() asynchronous and the rest
    // of this class still synchronous, the two overlap: a click on Archive
    // while a refresh is in flight used to run setBusy(true)/setBusy(false)
    // around itself and clear the indicator out from under the refresh, so
    // the UI reported idle with a request still outstanding. Every
    // network-reaching method brackets itself with these instead.
    void pushBusy();
    void popBusy();
    // Completion of the asynchronous refresh, on this object's own thread.
    void finishRefresh(const MailRefreshPlan& plan, const InboxFetchResult& result);
    void setLastError(const QString& error);
    // Runs on the GUI thread once the reader has answered. Takes the
    // identity the request was planned against so a reply for a replaced
    // account can be discarded rather than displayed.
    void applyDecryptResult(const PairingIdentity& identity, const QString& folder, const QString& messageId,
                             const PgpReadResult& result, const MimeBody& body);
    void finishClientEncryptedSend(quint64 token, const ClientEncryptedOutcome& outcome);
    // Loads pairing state via m_pairingStore.load() into serverBaseUrl/auth.
    // Returns false (and sets lastError to "Not paired") without touching
    // either out-param when there is no saved pairing -- every network-
    // calling method below short-circuits on this before making a request.
    bool requirePairing(QUrl& serverBaseUrl, RelayAuth& auth);
    // Shared by sendMail() and saveDraft() -- see the .cpp.
    bool readAttachments(const QStringList& paths, QVector<MailAttachmentUpload>& out, const QString& draftToken = QString());
    bool draftSessionCurrent(const QString& token);
    // The half of downloadAttachment() that must stay on this thread.
    bool storeDownloadedAttachment(const QString& suggestedName, const DownloadAttachmentResult& result);
    void applyKeylessRecipients(const QStringList& keyless);
    // sendAtMs 0 is now; otherwise it must be a time the relay accepts. False
    // (lastError set) refuses the send before any work.
    bool acceptSendAt(qint64 sendAtMs, QDateTime& sendAt);
    void announceScheduled(const QDateTime& at);
    // GET /api/pgp/bootstrap: compose state and account addresses.
    void fetchPgpBootstrap();

    // These existed because the public entry points held a ReentrancyGuard
    // and several of them legitimately call each other (deleteFolder ->
    // selectFolder -> refresh, openWebmailDrafts -> saveDraft), so an inner
    // step would have been suppressed by the outer call's own guard.
    //
    // No guards remain, so the split is now only about the extra arguments
    // the internal callers need: saveDraftInternal takes the webmail URL to
    // open afterwards, which the QML-facing saveDraft() must not expose.
    void selectFolderInternal(const QString& wireFolder);
    void refreshInternal(bool forceFullResync);
    void clearEncryptionSetup();
    quint64 saveDraftInternal(const QString& to, const QString& cc, const QString& bcc, const QString& subject,
                               const QString& body, const QStringList& attachmentFilePaths,
                               const QUrl& thenOpenWebmail, const QString& draftToken, bool encrypt);
    void finishSend(quint64 sendToken, const SendMailResult& result);

    // Hostile Location Protection's replacement for save-to-Downloads: a
    // tmpfs-backed temporary file, opened with the OS handler and removed
    // shortly after. See the .cpp for the honest limits of the guarantee.
    //
    // `declaredMimeType` is the server's own type for the attachment and is
    // the gate: only an allowlisted type is opened at all, and the file's
    // extension is forced to match it. This path hands attacker-supplied
    // bytes to the desktop's handler for that extension, so trusting the
    // filename would make "Invoice.pdf.desktop" an execution primitive.
    bool openAttachmentEphemerally(const QString& name, const QString& declaredMimeType,
                                    const QByteArray& data);

    // Creates `path` with O_EXCL semantics (fails if it exists) -- closes the
    // check-then-use race between dedupedFilePath()'s exists() test and the
    // open that follows it. See the .cpp.
    static bool openForExclusiveWrite(QFile& file, const QString& path);
    // Writes `data` in full or removes the partial file and returns false, so
    // a full disk cannot produce a truncated attachment reported as saved.
    static bool writeAllOrRemove(QFile& file, const QByteArray& data);

    // How long an ephemeral attachment survives before it is deleted. Long
    // enough for a viewer to open and read it, short enough not to linger.
    static constexpr int kEphemeralAttachmentLifetimeMs = 5 * 60 * 1000;

    QStringList m_ephemeralAttachments;
    AttachmentLauncher m_launchAttachment = [](const QUrl& url) { return QDesktopServices::openUrl(url); };
    // Base URL for webmail deep links, or an empty QUrl when unpaired. See
    // the .cpp for why this is separate from requirePairing().
    QUrl webmailBaseUrl() const;
    // Shared body of archiveEmails/deleteEmails/markSpam/moveEmails.
    void performActionCommon(const QStringList& messageIds, const QString& action,
                              const std::optional<QString>& targetMailbox,
                              const std::optional<QDateTime>& wakeAt = std::nullopt);
    void finishAction(const QString& action, const QStringList& messageIds, const QString& mailbox,
                      const PairingIdentity& owner, const ActionResult& result);
    void setReadState(const QString& folder, const QStringList& messageIds, bool read);
    void applyStatus(const QString& folder, const QString& messageId, const QString& status);
    void listFolderTree(const RelayRequestPlan& plan, const QString& parent, int depth);
    int m_folderListsInFlight = 0;
    // Shared body of createFolder/renameFolder/deleteFolder -- see the .cpp.
    void runFolderMutation(const QString& failureMessage,
                            std::function<FolderRepository::FolderMutationFetch(HttpClient&, const RelayEndpoint&)> work,
                            std::function<void(const QString& resultingFolder)> onApplied);
    static QString dedupedFilePath(const QString& directory, const QString& fileName);

    // The exact payload of a send the server refused with 409 +
    // keylessRecipients, held so confirmPickupFallbackSend() can re-send it
    // byte-identically with allowPickupFallback flipped. Rebuilding from the
    // QML fields would re-read and re-base64 every attachment off disk, and
    // any drift between the refused request and the confirmed one is a
    // message the user did not review.
    //
    // Holds the composed plaintext in memory until cleared, so it is cleared
    // on success, on cancel, and whenever a fresh send starts. Under Hostile
    // Location Protection this never reaches disk, matching the rest of that
    // mode.
    struct PendingSend
    {
        bool valid = false;
        QString to;
        QString cc;
        QString bcc;
        QString subject;
        QString body;
        QString mode;
        QVector<MailAttachmentUpload> attachments;
        bool sign = false;
        bool encrypt = false;
        // Identifies this one pending send across the pickupFallbackRequired
        // -> confirmPickupFallbackSend round trip. Appended after the ten
        // fields above so the existing aggregate initialization in the .cpp
        // keeps reading correctly. Never 0 for a valid pending send: the
        // counter starts at 1, so a default-constructed PendingSend can never
        // accidentally match a real token.
        quint64 token = 0;
        QString replyToMessageId;
        QString replyToMailbox;
        // The account that was refused: subscriber and relay. A confirm after
        // a re-pair would send this account's message from the next one.
        PairingIdentity owner;
        QUrl ownerServer;
    };
    PendingSend m_pendingSend;
    // Monotonic, per-session. quint64 crosses into QML as a JS number, which
    // is exact below 2^53 -- unreachable for a counter incremented once per
    // send attempt.
    quint64 m_nextPendingSendToken = 1;

    MailRepository& m_mailRepository;
    FolderRepository& m_folderRepository;
    SettingsStore& m_settingsStore;
    // Folders refreshed in this session (see refreshInternal()).
    QSet<QString> m_refreshedThisSession;
    RelayMailSource& m_relayMailSource;
    KeywordRepository& m_keywordRepository;
    PairingStore& m_pairingStore;
    PgpBootstrapClient& m_pgpBootstrapClient;
    PgpRecipientChecker& m_pgpRecipientChecker;
    NetworkExecutor& m_executor;
    EmailListModel* m_model; // owned, parented to this
    QVector<Email> m_currentFolderEmails; // last cachedEmails(currentFolder) result, pre-keyword-filter
    QSet<QString> m_readStateInFlight; // folder + '\n' + messageId
    QString m_currentFolder = QStringLiteral("INBOX");
    QString m_selectedKeyword;
    QVariantMap m_unreadCounts;

    EmailListModel* m_searchModel; // owned, parented to this
    QTimer* m_searchDebounce;      // owned, parented to this
    QString m_searchQuery;
    QString m_searchFolder;         // mailbox the held results came from
    PairingIdentity m_searchIdentity;
    QVector<Email> m_searchResults; // body nullopt until loadSearchBody lands
    QSet<QString> m_searchBodyInFlight;
    QSet<QString> m_searchBodyFailed;
    // Bumped by every query or folder change; a reply from an older one is dropped.
    quint64 m_searchGeneration = 0;
    bool m_searchInFlight = false;
    bool m_searchPending = false;
    bool m_searchDeferred = false; // a search the lock held back; sent on unlock
    int m_busyDepth = 0;
    // A refresh is out on the executor thread. Coalescing state, NOT a
    // re-entrancy guard: the request cannot re-enter this object any more.
    // Pull-to-refresh, the toolbar button and selectFolder() can all fire
    // within one round trip, and N of them must cost one follow-up request,
    // not N.
    bool m_refreshInFlight = false;
    bool m_refreshPending = false;
    // forceFullResync is sticky across coalescing: folding a user-initiated
    // full resync into a background delta refresh would silently downgrade
    // the one request the user explicitly asked for.
    bool m_refreshPendingFullResync = false;
    bool m_olderInFlight = false;
    // (subscriber, device, folder) -> the oldest row the relay said nothing
    // lies below. A different oldest row asks again.
    QHash<QString, QString> m_olderExhausted;
    // Set by openFromNotification() while it waits for a refresh to land.
    // Empty when no tap-through is outstanding.
    QString m_pendingNotificationMessageId;
    QString m_lastError;
    QDateTime m_lastSyncAt;
    bool m_encryptionSetupRequired = false;
    bool m_encryptionSetupCheck = false; // the next refresh is the re-check
    QString m_encryptionSetupMessage;
    std::function<QVector<PushRecord>()> m_notificationHistory;
    bool m_pgpCanEncrypt = false;
    bool m_pgpCanSign = false;
    bool m_pgpHandoffToWebmail = false;
    QStringList m_pgpKeylessRecipients;
    // True once a bootstrap fetch has actually reached the server this
    // session -- see refreshPgpComposeState(). A short-circuited pairing
    // lookup does NOT set it, so pairing later still gets a real answer.
    bool m_pgpComposeStateFetched = false;
    // suggestedUserIDs from the last bootstrap, and the pairing it answered
    // for: another account's list is never used.
    QStringList m_accountAddresses;
    PairingIdentity m_accountAddressesOwner;
    // Coalescing flags for the two PGP compose-state calls. Both used to be
    // re-entrancy defences against the nested event loop; the requests are
    // off-thread now, so they only stop a second call piling up behind one
    // already out.
    bool m_draftInFlight = false;
    bool m_preflightInFlight = false;
    bool m_pgpBootstrapInFlight = false;

    // The held plaintext. See the decrypt* properties above for why it lives
    // here and not in the cache.
    // Whether what is held still belongs to the account this device is paired
    // to.
    //
    // Enforced on every READ rather than only by clearing on a signal,
    // because the identifier alone is not evidence of anything:
    // decryptedMessageId is an IMAP UID, UIDs are per-mailbox rather than
    // per-account, and "5" exists again in the next account and means
    // somebody else's message. Everything that decides whether to show the
    // held body compares that id, so a match after a replacement is a
    // coincidence and not a permission.
    //
    // Clearing on a signal is also done -- main.cpp wires it to
    // PairingController -- because that actually frees the memory. This is
    // what makes the property true regardless of whether anyone remembered
    // to wire it.
    bool decryptedStillOurs() const;

    PairingIdentity m_decryptedIdentity;
    QString m_decryptedMessageId;
    QString m_decryptedHtml;
    QString m_decryptedPlain;
    QVector<MimeAttachment> m_decryptedAttachments;
    QString m_decryptedToken;
    QString m_decryptedSubject;
    bool m_decryptedHasSubject = false;
    QString m_decryptedTo, m_decryptedCc, m_decryptedBcc;
    // ponytail: one restored draft at a time; use bounded per-composer sessions
    // if simultaneous restored drafts become necessary. A replacement invalidates the old token.
    PairingIdentity m_draftIdentity;
    QString m_draftToken;
    QVector<MimeAttachment> m_draftAttachments;
    // Only an encrypted session forces encrypted sending and saving.
    bool m_draftEncrypted = false;
    QString m_draftSourceId; // Drafts message the session replaces; empty once replaced
    QString m_draftSourceFolder; // the Drafts path it was reopened from
    bool m_forwardInFlight = false;
    quint64 m_forwardGeneration = 0; // advanced by every lock
    QString m_decryptedFolder;
    quint64 m_decryptGeneration = 0;
    std::optional<quint64> m_readSearchGeneration; // pending/held uncached search read
    struct MessagePgpLookup {
        PairingIdentity identity;
        quint64 request;
        quint64 readerGeneration;
        std::optional<PgpPayloadStatus> status; // absent while pending; never payload/key bytes
    };
    QHash<QString, MessagePgpLookup> m_messagePgp;
    quint64 m_messagePgpRequest = 0;
    bool m_appLocked = false;
    QString m_decryptFailure;
    QString m_decryptedSignature;
    bool m_decryptedSignatureIsWarning = false;
    bool m_decryptRetryable = false;
    bool m_decryptInFlight = false;
    bool m_lastSendMissingSentCopy = false;
};
