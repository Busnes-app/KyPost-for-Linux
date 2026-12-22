import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import QtCore
import QtWebEngine
import com.kysecurity.mail 1.0
import "../components"
import "../utils/format.js" as Format

// Task 35 -- plain reusable Item, deliberately NOT a Kirigami.Page (see
// Phase 6 global constraint 4): the old MobileRoot wraps this in a thin
// Kirigami.Page shell when it pushes it (Task 38); AppShell embeds it
// directly inside its detail-pane Item (Task 39). This file itself must not
// assume which root is hosting it -- Reply/Reply All/Forward surface their
// pre-filled fields via composeRequested() instead of pushing Compose.qml
// themselves, and Archive/Junk/Delete surface completion via
// actionCompleted() instead of popping pageStack/clearing a selection
// directly.
Item {
    id: root

    // Public API.
    property string messageId: ""
    property string folder: "" // wire folder name, e.g. "INBOX"
    // True for the instance AppShell's emailWindowComponent embeds inside
    // an already-standalone pop-out Window -- hides the "Open in New Window"
    // button there (see below), since a pop-out of a pop-out has nowhere
    // more standalone to go.
    property bool isPoppedOut: false

    signal draftRequested(var draft)
    // A pop-out reader's host passes AppShell.leaveCompose: Edit draft and
    // Forward with attachments start a draft session, which ends the one a
    // message being written in the main window holds, so they ask first.
    property var beforeLeavingCompose: function (proceed) { proceed() }
    // replyTo: {messageId, mailbox} for Reply/Reply All, {} for Forward.
    // notice: why the quote or attachments were left out, or "".
    signal composeRequested(string to, string subject, string body, var replyTo, string notice)
    signal actionCompleted(string action) // action: "archive" | "junk" | "delete" | "move"
    // Detach into a standalone top-level window (Desktop mode only -- see
    // the pop-out IconButton below, gated on General.isDesktopMode). The
    // host (AppShell) owns the actual Window creation and is expected to
    // clear its own embedded selection in response, same "host decides what
    // to do" shape as composeRequested/actionCompleted above.
    signal popOutRequested()

    implicitWidth: 360
    implicitHeight: 640

    // MailApp.findByMessageId() result -- a QVariantMap keyed the same way
    // as EmailListModel's roles (see MailController::findByMessageId's doc
    // comment). {} (empty map) means "nothing loaded yet" or "not cached".
    property var email: ({})
    property var attachments: [] // [{index, name, mimeType, size}, ...]
    readonly property bool hasProtectedMessage: Format.protectedMessageMatches(root.messageId,
        MailApp.decryptedMessageId, root.folder, MailApp.decryptedFolder)
    readonly property var visibleAttachments: root.hasProtectedMessage ? MailApp.decryptedAttachments : root.attachments
    readonly property string localImageBase: root.hasProtectedMessage ? MailApp.decryptedImageBase : ""
    property string attachmentStatus: ""
    // Invites.inviteLoaded's card for this message, or {}; inviteRequest is
    // this reader's own load of it, 0 when none is out or held.
    property var invite: ({})
    property int inviteRequest: 0
    // A Forward is downloading this message's attachments.
    property bool forwarding: false
    // Remote images are blocked by default (see WebEngineView's
    // settings.autoLoadImages below) -- true once the user has explicitly
    // opted in via the "Show images" affordance, for the message currently
    // loaded. Reset on every reload() so switching to a different email
    // re-blocks images until asked again.
    property bool imagesLoaded: false

    // Whether there is any message content for the image-blocking notices
    // below to sit under.
    //
    // The `!!` is load-bearing, not decoration. `email` is {} until a message
    // is loaded, so both member reads are undefined then, and JavaScript's
    // `a || b` yields undefined rather than false -- which QML cannot assign
    // to a bool, and logged "Unable to assign [undefined] to bool" twice on
    // every startup. Hoisted to one property because the expression was
    // duplicated across the two notices that share it.
    readonly property bool hasRenderableBody: root.hasDecryptedBody
        || !!(root.email && root.email.body)

    // The decrypted body, but ONLY when the one MailApp is holding belongs to
    // the message this view is showing. MailApp is a singleton and holds at
    // most one plaintext, so without the id comparison a decrypted message
    // would appear under the next message's headers the moment the reader
    // moved on.
    // The id comparison inside is the control -- see Format.decryptedBodyFor,
    // where it lives so it can be tested without this file's singleton graph.
    readonly property var decrypted: Format.decryptedBodyFor(root.messageId,
                                                              MailApp.decryptedMessageId,
                                                              MailApp.decryptedHtml,
                                                              MailApp.decryptedPlain, root.folder, MailApp.decryptedFolder)
    readonly property string displaySubject: Format.protectedSubjectFor(root.messageId,
        MailApp.decryptedMessageId, root.folder, MailApp.decryptedFolder,
        MailApp.decryptedSubject, root.email.subject, MailApp.decryptedHasSubject)
    readonly property bool hasDecryptedBody: root.hasProtectedMessage // includes attachment-only mail
    // Which form it is comes from the message's own MIME Content-Type, not
    // from sniffing the characters -- see Format.renderedEmailHtml.
    readonly property bool decryptedIsHtml: root.decrypted.isHtml
    readonly property string decryptedBody: root.decrypted.body

    // Mirrors the cache or search hit; updated by MailApp.readStateChanged.
    property bool unread: false

    onMessageIdChanged: {
        // The reader has moved on, so the held plaintext is no longer
        // anybody's business. Dropped rather than merely hidden.
        MailApp.forgetDecrypted()
        reload()
        Qt.callLater(root.markOpenedRead)
    }
    onFolderChanged: {
        MailApp.forgetDecrypted()
        reload()
        Qt.callLater(root.markOpenedRead)
    }

    // Opening marks read; reload() alone does not, so a "Mark as unread"
    // sticks while the message stays on screen. Deferred so a selection that
    // changes messageId and folder together is seen as one consistent pair.
    // Not while locked: a reader opened behind the PIN overlay (a notification
    // tap) marks its message read only once the overlay is gone.
    function markOpenedRead() {
        if (AppLock.locked)
            return
        if (root.unread && root.email.messageId === root.messageId && root.email.folder === root.folder)
            MailApp.markRead(root.folder, [root.messageId])
    }
    Connections {
        target: AppLock
        function onLockedChanged() {
            if (AppLock.locked)
                return
            Qt.callLater(root.markOpenedRead)
            // Lock invalidates pending local checks as well as protected reads.
            root.reload()
        }
    }

    // MailApp is a singleton and the plaintext arrives asynchronously, so the
    // web view has to be told to re-render when it does -- and again when it
    // is forgotten, so the decrypted page does not stay on screen after the
    // app has dropped it.
    Connections {
        target: MailApp
        function onDecryptedChanged() {
            if (protectedSaveDialog.visible && protectedSaveDialog.messageToken !== MailApp.decryptedToken)
                protectedSaveDialog.close()
            webViewLoader.applyContent()
        }
    }
    // root.email is a copy of the cached row. An account replacement purges
    // the cache, so re-read it: the message is gone, and with it the previous
    // account's sender, subject and body.
    Connections {
        target: Pairing
        function onPairingChanged() { root.reload() }
    }
    Component.onCompleted: {
        reload()
        Qt.callLater(root.markOpenedRead)
    }
    Component.onDestruction: {
        MailApp.forgetDecrypted()
        root.clearInvite()
    }

    // Archive/Junk/Delete dispatch and return; the answer arrives here.
    //
    // MailApp is a singleton, so this fires for every EmailDetail alive --
    // AppShell can have an embedded one and a popped-out Window showing a
    // different message at the same time. `messageIds` is what tells them
    // apart: only the instance whose own message was acted on reacts. The
    // old code could rely on "my call is on the stack" instead, because the
    // request ran synchronously inside the click handler; nothing has a call
    // on the stack any more.
    Connections {
        target: MailApp
        function onActionCompleted(action, messageIds, ok) {
            if (!ok || root.messageId === "" || messageIds.indexOf(root.messageId) === -1)
                return
            // "spam" is the wire verb; this component's own signal has always
            // called it "junk", matching the button.
            root.actionCompleted(action === "spam" ? "junk" : action)
        }

        // Both checks matter. mailbox/messageId keeps another EmailDetail's
        // answer out of this one, and it also drops a reply for a message
        // this instance has since navigated away from -- otherwise a slow
        // list would repopulate the chips with the previous mail's
        // attachments after the user had already moved on.
        function onReadStateChanged(folder, messageId, unread) {
            if (folder === root.folder && messageId === root.messageId)
                root.unread = unread
        }

        function onSearchChanged() {
            if (root.email.searchOnly || !root.email.messageId)
                root.reload()
        }

        function onMessagePgpChanged(folder, messageId) {
            if (folder !== root.folder || messageId !== root.messageId)
                return
            root.email = MailApp.findByMessageId(root.messageId, root.folder)
            if (root.email.pgpLookupNeeded)
                MailApp.loadMessagePgp(root.folder, root.messageId)
            webViewLoader.applyContent()
        }

        function onSearchBodyLoaded(folder, messageId) {
            if (folder === root.folder && messageId === root.messageId)
                root.reload()
        }

        // This forward's own completion, not the shared busy state.
        function onForwardFinished(composerBusy) {
            if (root.forwarding) {
                root.forwarding = false
                root.attachmentStatus = ""
            }
        }

        function onAttachmentsListed(mailbox, messageId, attachments) {
            if (mailbox !== root.folder || messageId !== root.messageId)
                return
            root.attachments = attachments
            // After the chips: a slow or hostile invite must not hold them up.
            // Once per reload: another reader's listing of the same message
            // reaches here too, and must not reopen this reader's invite.
            if (root.inviteRequest === 0)
                root.inviteRequest = Invites.load(mailbox, messageId, attachments, root.email.sender || "",
                                                  phishingBanner.flagged)
        }

        function onAttachmentDownloaded(messageId, index, ok) {
            if (messageId !== root.messageId)
                return
            // Under Hostile Location Protection the file is opened from a
            // temporary location rather than saved, so say so -- claiming
            // "Saved to Downloads" would be wrong, and claiming "never
            // touched disk" would oversell a tmpfs file. See
            // MailController::openAttachmentEphemerally.
            root.attachmentStatus = ok
                ? (AppLock.hostileLocationEnabled
                    ? i18n("Opened temporarily — not saved")
                    : i18n("Saved to Downloads"))
                : MailApp.lastError
            attachmentStatusTimer.restart()
        }
    }

    // Only this reader's own load: another reader's card, or one for a
    // message this reader has left, is not shown here.
    Connections {
        target: Invites
        function onInviteLoaded(request, card) {
            if (request !== 0 && request === root.inviteRequest)
                root.invite = card
        }
    }

    // A card no reader shows must not keep an answer being asked about: that
    // would hold every other RSVP back.
    function clearInvite() {
        if (root.invite.token !== undefined)
            Invites.forget(root.invite.token)
        root.invite = {}
        root.inviteRequest = 0
    }

    // Clears the refused-link notice a few seconds after it appears.
    Timer {
        id: blockedLinkTimer
        interval: 4000
        running: root.blockedLinkScheme !== ""
        onTriggered: root.blockedLinkScheme = ""
    }

    // ---- data loading -------------------------------------------------

    function reload() {
        root.imagesLoaded = false
        root.replyRefused = false
        root.clearInvite()
        if (root.messageId === "") {
            root.email = {}
            root.unread = false
            root.attachments = []
            return
        }
        root.email = MailApp.findByMessageId(root.messageId, root.folder)
        root.unread = root.email.status === "unread"
        // Reply and Reply All leave these out; fetched once per pairing.
        MailApp.loadAccountAddresses()
        // Metadata rows need classification even when their body was cached.
        if (root.email.searchOnly)
            MailApp.loadMessagePgp(root.folder, root.messageId)
        // A search hit this device has not synced: its body arrives later
        // through onSearchBodyLoaded.
        if (root.email.bodyPending)
            MailApp.loadSearchBody(root.folder, root.messageId)
        // Cleared, then refilled by onAttachmentsListed below. The list is
        // fetched off-thread now, so it cannot be assigned here -- and
        // leaving the previous message's attachments up while the new
        // message's are in flight would offer downloads that belong to the
        // mail the user just navigated away from.
        root.attachments = []
        // Search rows carry no attachment hint, so ask.
        if (root.email && (root.email.hasAttachments || root.email.searchOnly) && root.email.pgpState !== 1)
            MailApp.listAttachments(root.folder, root.messageId)
        webViewLoader.applyContent()
    }

    // Re-parses the same HTML with settings.autoLoadImages now true --
    // toggling that setting alone doesn't retroactively fetch images a
    // completed parse already skipped, so this is a real reload, not just a
    // property flip.
    function showImages() {
        root.imagesLoaded = true
        webViewLoader.applyContent()
    }

    // ---- string-transform helpers (ported from Android's
    // EmailDetailActivity, per Task 35's brief -- kept here as plain JS
    // helpers rather than promoted to MailController, since none of them
    // touch anything beyond string manipulation of already-loaded QML data)
    // ---------------------------------------------------------------

    // If `raw` contains "<...>", returns the content between the first '<'
    // and the matching '>'; otherwise returns `raw` trimmed as-is.
    // Delegates to Format (utils/format.js) so the rule is testable on its own
    // and stays identical to the webmail and Android clients -- see
    // tests/qml/tst_AddressText.qml for why a display name must never win.
    function extractAddress(raw) {
        return Format.addressFromHeader(raw)
    }

    // What the composer says about a quote or attachments left out.
    function quoteNotice(attachmentsLeftOut) {
        switch (Format.quoteWithheld(root.email, root.hasDecryptedBody)) {
        case "protected": return i18n("Protected content is not quoted or attached.")
        case "unloaded": return i18n("The original message is not quoted: its text had not loaded yet.")
        case "tooLarge": return i18n("The original message is too long to quote.")
        }
        return attachmentsLeftOut ? i18n("The original's attachments are not included.") : ""
    }

    // Reply and Reply All quote the real body, as HTML for Compose's seedScript.
    function replyQuote() {
        return Format.replyQuoteHtml(i18n("%1 wrote:", root.email.sender),
                                     Format.quotedBodyHtml(root.email, root.hasDecryptedBody))
    }

    // The answered message, so the relay can thread the reply.
    function replyReference() {
        return { messageId: root.messageId, mailbox: root.folder }
    }

    // Why Reply, Reply all and Forward are refused; "" when they are not.
    // They stay enabled when refused, so the tooltip can say why (Android
    // keeps them tappable too). An unloaded message is not called encrypted.
    readonly property string replyRefusal: Format.mayReplyOrForward(root.email) ? ""
        : root.email && root.email.pgpState === 1
            ? i18n("Replying to encrypted mail isn't available in the app yet — use webmail.")
            : i18n("This message hasn't loaded, so it can't be replied to or forwarded yet.")
    // Set by a refused click, shown under the action row until the reader moves on.
    property bool replyRefused: false
    function refuseReplyOrForward() {
        root.replyRefused = true
    }
    function replyTooltip(action) {
        return root.replyRefusal === "" ? action
            : i18nc("@info:tooltip %1 is a reply action, %2 why it is unavailable", "%1 (unavailable): %2", action, root.replyRefusal)
    }

    // Prepends "<prefix> " unless `subject` already starts with `prefix`
    // case-insensitively (no double "Re: Re:"/"Fwd: Fwd:" prefixing).
    function withPrefix(subject, prefix) {
        const s = subject || ""
        if (s.toLowerCase().indexOf(prefix.toLowerCase()) === 0)
            return s
        return prefix + " " + s
    }

    function formatSize(size) {
        if (size < 1024)
            return i18n("%1 B", size)
        if (size < 1048576)
            return i18n("%1 KB", (size / 1024).toFixed(1))
        return i18n("%1 MB", (size / 1048576).toFixed(1))
    }

    // ---- body HTML scaffold --------------------------------------------

    function colorToHex(c) {
        function pad(v) {
            const h = Math.round(v * 255).toString(16)
            return h.length === 1 ? "0" + h : h
        }
        return "#" + pad(c.r) + pad(c.g) + pad(c.b)
    }

    // Schemes a message is allowed to open in the outside world live in
    // Format (utils/format.js) so the rule is testable on its own -- see
    // isExternallyOpenableUrl() there for what it protects against.
    function isExternallyOpenable(url) {
        return Format.isExternallyOpenableUrl(url)
    }

    // Non-empty for a moment after a link with a refused scheme was clicked,
    // so the user gets told the click did something rather than silently
    // nothing. Cleared by the notice's own timer.
    property string blockedLinkScheme: ""

    // The theme half of the body document. Colours come from the Theme
    // singleton, which is why this stays here and the security-relevant half
    // (the CSP, the HTML-vs-text decision, the escaping) lives in Format --
    // see utils/format.js. Those three are what a test needs to reach, and
    // they must not require QtWebEngine and the singleton graph to reach.
    //
    // The UI font by name only: the app's bundled fonts are invisible to
    // Chromium and the CSP refuses @font-face, so this falls back to the
    // system sans where Space Grotesk is not installed.
    function bodyStyle() {
        const family = Theme.fontUi.replace(/[^A-Za-z0-9 -]/g, "")
        return "html { scrollbar-color: " + colorToHex(Theme.line) + " " + colorToHex(Theme.panel) + "; }"
            + "body { font-family: '" + family + "', system-ui, sans-serif;"
            + " font-size: " + Math.round(16 * Theme.fontScale) + "px; line-height: 1.5;"
            + " color: " + colorToHex(Theme.inkStrong) + "; background-color: " + colorToHex(Theme.panel) + ";"
            + " margin: 0; padding: 4px 0; word-break: break-word; }"
            + "a { color: " + colorToHex(Theme.accent) + "; }"
            + "img { max-width: 100%; height: auto; }"
            + "pre { white-space: pre-wrap; font-family: inherit; font-size: inherit; margin: 0; }"
    }

    function renderedHtml(body, forcePlainText) {
        return Format.renderedEmailHtml(body, root.imagesLoaded, root.bodyStyle(), forcePlainText, root.localImageBase)
    }

    // ---- layout ----------------------------------------------------

    // Wrapped in a Flickable rather than anchored straight to root: the sum
    // of the header/actions/WebEngineView/attachments' minimum heights can
    // exceed whatever fixed-size pane/Kirigami.Page ends up hosting this
    // component (a long email plus a full attachment row, on a short
    // window), and plain ColumnLayout doesn't clip or scroll its own
    // overflow. Scrolling here, internally, means this component behaves
    // correctly regardless of how AppShell (Task 38/39) end
    // up sizing it, rather than relying on every future host to remember to
    // wrap it in a scrollable container itself.
    Flickable {
        id: flickable
        anchors.fill: parent
        contentWidth: width
        contentHeight: contentColumn.implicitHeight + contentColumn.anchors.margins * 2
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ThemedScrollBar {}

        ColumnLayout {
            id: contentColumn
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 16
            spacing: 12

        // Everything above the WebEngineView, grouped under one id so
        // webViewLoader below can size itself against "whatever's left"
        // of the available height (see that Loader's Layout.preferredHeight
        // binding) without manually summing each row's height.
        ColumnLayout {
            id: aboveWebView
            Layout.fillWidth: true
            spacing: contentColumn.spacing

        // Action row, as Android's: reply, reply all and forward on the
        // left, mailbox actions on the right. Where both groups do not fit
        // on one line (a phone), the mailbox actions wrap under the replies.
        // Pop-out is desktop-only: a phone has no separate window to detach
        // into.
        GridLayout {
            id: actionBar
            Layout.fillWidth: true
            Layout.leftMargin: -10
            Layout.rightMargin: -10
            columns: contentColumn.width + 20 >= replyGroup.implicitWidth + manageGroup.oneLine + 16 ? 3 : 1
            columnSpacing: 0
            rowSpacing: 0

        Row {
            id: replyGroup
            spacing: 4

                IconButton {
                    objectName: "editProtectedDraft"
                    icon: "edit"
                    tooltip: i18n("Edit draft")
                    visible: root.folder === MailApp.draftsFolder && root.hasProtectedMessage && root.email.pgpState === 1
                    enabled: !MailApp.isBusy && !AppLock.locked
                    onClicked: root.beforeLeavingCompose(function () {
                        const draft = MailApp.reopenDecryptedDraft(MailApp.decryptedToken)
                        if (draft.token) root.draftRequested(draft)
                    })
                }

                IconButton {
                    objectName: "editDraft"
                    icon: "edit"
                    tooltip: i18n("Edit draft")
                    visible: root.folder === MailApp.draftsFolder && root.email.pgpState === 0 && (!root.email.searchOnly || !!root.email.body)
                    enabled: !MailApp.isBusy && !AppLock.locked
                    onClicked: root.beforeLeavingCompose(function () {
                        const draft = MailApp.reopenDraft(root.folder, root.messageId)
                        if (draft.token) root.draftRequested(draft)
                    })
                }

                IconButton {
                    objectName: "replyButton"
                    icon: "reply"
                    tooltip: root.replyTooltip(i18n("Reply"))
                    muted: root.replyRefusal !== ""
                    enabled: !MailApp.isBusy
                    onClicked: {
                        if (!Format.mayReplyOrForward(root.email))
                            return root.refuseReplyOrForward()
                        const to = MailApp.replyRecipients(root.email.sender || "", root.email.sentTo || "")
                        const subject = root.withPrefix(root.email.subject, "Re:")
                        root.composeRequested(to.join(", "), subject, root.replyQuote(), root.replyReference(), root.quoteNotice(false))
                    }
                }
                IconButton {
                    objectName: "replyAllButton"
                    icon: "reply-all"
                    tooltip: root.replyTooltip(i18n("Reply all"))
                    muted: root.replyRefusal !== ""
                    enabled: !MailApp.isBusy
                    onClicked: {
                        if (!Format.mayReplyOrForward(root.email))
                            return root.refuseReplyOrForward()
                        const to = MailApp.replyAllRecipients(root.email.sender || "", root.email.sentTo || "", root.email.cc || "")
                        const subject = root.withPrefix(root.email.subject, "Re:")
                        root.composeRequested(to.join(", "), subject, root.replyQuote(), root.replyReference(), root.quoteNotice(false))
                    }
                }
                IconButton {
                    objectName: "forwardButton"
                    icon: "forward"
                    tooltip: root.replyTooltip(i18n("Forward"))
                    muted: root.replyRefusal !== ""
                    enabled: !MailApp.isBusy
                    onClicked: {
                        if (!Format.mayReplyOrForward(root.email))
                            return root.refuseReplyOrForward()
                        root.beforeLeavingCompose(function () {
                            // The leave-compose prompt is async; the message may have changed.
                            if (!Format.mayReplyOrForward(root.email))
                                return root.refuseReplyOrForward()
                            const subject = root.withPrefix(root.email.subject, "Fwd:")
                            const body = Format.forwardQuoteHtml(i18n("---------- Forwarded message ----------"),
                                i18n("From: %1", root.email.sender), i18n("Subject: %1", root.email.subject),
                                Format.quotedBodyHtml(root.email, root.hasDecryptedBody))
                            // Attachments arrive through forwardComposeRequested,
                            // which AppShell opens. Never a decrypted message's.
                            if (root.attachments.length > 0 && !root.hasDecryptedBody && root.email.pgpState !== 1
                                    && MailApp.forwardWithAttachments(root.folder, root.messageId, root.attachments, subject, body,
                                                                      root.quoteNotice(false))) {
                                root.forwarding = true
                                root.attachmentStatus = i18n("Downloading attachments to forward…")
                                return
                            }
                            root.composeRequested("", subject, body, ({}), root.quoteNotice(root.attachments.length > 0))
                        })
                    }
                }
        }

        Item {
            visible: actionBar.columns === 3
            Layout.fillWidth: true
        }

        Flow {
            id: manageGroup
            // Every button side by side. Not implicitWidth, which shrinks
            // once the Flow wraps (a 360px window with the pop-out button).
            readonly property real oneLine: {
                let total = 0
                for (let i = 0; i < children.length; ++i)
                    if (children[i].visible) total += children[i].width + spacing
                return total
            }
            Layout.fillWidth: actionBar.columns === 1
            Layout.preferredWidth: oneLine
            spacing: 4

                IconButton {
                    objectName: "toggleRead"
                    icon: root.unread ? "drafts" : "mark-unread"
                    tooltip: root.unread ? i18n("Mark as read") : i18n("Mark as unread")
                    visible: root.email.messageId !== undefined
                    onClicked: root.unread ? MailApp.markRead(root.folder, [root.messageId])
                                           : MailApp.markUnread(root.folder, [root.messageId])
                }
                IconButton {
                    icon: "archive"
                    tooltip: i18n("Archive")
                    enabled: !MailApp.isBusy && root.folder === MailApp.currentFolder
                    onClicked: MailApp.archiveEmails([root.messageId])
                }
                IconButton {
                    objectName: "moveTo"
                    icon: "move"
                    tooltip: i18n("Move to…")
                    // moveEmails acts on MailApp's current folder, so a pop-out
                    // left behind by a folder switch must not offer it.
                    enabled: !MailApp.isBusy && root.folder === MailApp.currentFolder
                    onClicked: moveDialog.open([root.messageId], root.folder, MailApp.mailFolders())
                }
                IconButton {
                    // In Snoozed, snoozing again would only move the wake time,
                    // so the button wakes it instead. Same folder rule as Move.
                    objectName: "snooze"
                    readonly property bool inSnoozed: root.folder === MailApp.snoozedFolder
                    icon: inSnoozed ? "undo" : "snooze"
                    tooltip: inSnoozed ? i18n("Unsnooze") : i18n("Snooze…")
                    enabled: !MailApp.isBusy && root.folder === MailApp.currentFolder
                    onClicked: inSnoozed ? MailApp.unsnoozeEmails([root.messageId])
                                         : snoozeDialog.open([root.messageId], MailApp.snoozePresets())
                }
                IconButton {
                    icon: "spam"
                    tooltip: i18n("Junk")
                    enabled: !MailApp.isBusy && root.folder === MailApp.currentFolder
                    onClicked: MailApp.markSpam([root.messageId])
                }
                IconButton {
                    icon: "delete"
                    tooltip: i18n("Delete")
                    enabled: !MailApp.isBusy && root.folder === MailApp.currentFolder
                    onClicked: MailApp.deleteEmails([root.messageId])
                }
                IconButton {
                    // "Images blocked" affordance -- settings.autoLoadImages is
                    // false by default below (tracking-pixel/read-receipt
                    // protection, see that property's own comment); this is the
                    // opt-in way back for a message the user trusts. Inline with
                    // the other actions rather than its own row, so it reads as
                    // one more toolbar action instead of a separate banner.
                    icon: "image"
                    tooltip: i18n("Show images")
                    visible: !root.imagesLoaded && root.hasRenderableBody
                    onClicked: root.showImages()
                }
                IconButton {
                    icon: "open-in-new"
                    tooltip: i18n("Open in new window")
                    visible: General.isDesktopMode && !root.isPoppedOut
                    onClicked: root.popOutRequested()
                }
        }
        }

        // A refused Reply/Forward says why here, next to the buttons, not
        // below a body that may run past the fold.
        Rectangle {
            id: replyRefusalBanner
            objectName: "replyRefusalBanner"
            Layout.fillWidth: true
            visible: root.replyRefused && root.replyRefusal !== ""
            implicitHeight: visible ? replyRefusalText.implicitHeight + 24 : 0
            radius: Theme.shapePanel
            color: Theme.panel
            border.width: 1
            border.color: Theme.line

            Text {
                id: replyRefusalText
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: 12
                textFormat: Text.PlainText
                text: root.replyRefusal
                color: Theme.inkStrong
                font.family: Theme.fontUi
                font.pixelSize: Theme.fontSender
                wrapMode: Text.WordWrap
                Accessible.role: Accessible.AlertMessage
                Accessible.name: text
            }
        }

        Text {
            Layout.fillWidth: true
            textFormat: Text.PlainText
            text: root.displaySubject
            color: Theme.inkStrong
            font.family: Theme.fontUi
            font.pixelSize: Math.round(22 * Theme.fontScale)
            font.weight: Font.Medium
            wrapMode: Text.WordWrap
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4

            Text {
                Layout.fillWidth: true
                textFormat: Text.PlainText
                text: i18n("From: %1", root.email.sender || "")
                color: Theme.ink
                font.family: Theme.fontUi
                font.pixelSize: Theme.fontSender
                wrapMode: Text.Wrap
            }
            Text {
                Layout.fillWidth: true
                visible: !!root.email.sentTo
                textFormat: Text.PlainText
                text: i18n("To: %1", root.email.sentTo || "")
                color: Theme.ink
                font.family: Theme.fontUi
                font.pixelSize: Theme.fontSender
                wrapMode: Text.Wrap
            }
            Text {
                // Local date and time; an unparseable value is shown as sent.
                readonly property date when: new Date(root.email.atUtc)
                textFormat: Text.PlainText
                text: !root.email.atUtc ? ""
                    : isNaN(when.getTime()) ? String(root.email.atUtc)
                    : when.toLocaleString(Qt.locale(), Locale.ShortFormat)
                color: Theme.ink
                opacity: 0.7
                font.family: Theme.fontUi
                font.pixelSize: Theme.fontDate
            }
        }

        Flow {
            Layout.fillWidth: true
            spacing: 6
            visible: (root.email.keywords || []).length > 0

            Repeater {
                model: root.email.keywords || []
                delegate: PillTab {
                    // Non-interactive display mode: always selected:true,
                    // no onClicked wired up -- a stray tap just plays
                    // PillTab's own press-opacity animation with no effect,
                    // which reads fine for a read-only chip.
                    text: modelData
                    selected: true
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            color: Theme.line
        }

        // Refused-link notice. A click that does nothing at all reads as a
        // broken app and invites the user to go find the link some other
        // way, which is exactly the outcome the refusal is trying to avoid.
        MutedHint {
            Layout.fillWidth: true
            visible: root.blockedLinkScheme !== ""
            wrapMode: Text.WordWrap
            textFormat: Text.PlainText
            text: i18n("That link uses an address type %2 will not open (%1:). It was blocked.",
                       root.blockedLinkScheme, brandName)
        }

        MutedHint {
            objectName: "bodyNotice"
            Layout.fillWidth: true
            visible: !!root.email.bodyNotice
            wrapMode: Text.WordWrap
            textFormat: Text.PlainText
            text: root.email.bodyNotice || ""
        }

        Text {
            Layout.fillWidth: true
            visible: !root.imagesLoaded && root.hasRenderableBody
            text: i18n("Images are hidden to protect your privacy.")
            color: Theme.ink
            font.family: Theme.fontUi
            font.pixelSize: Theme.fontSender
            wrapMode: Text.WordWrap
        }

        // Anti-phishing banner, above the PGP one because it is the more urgent
        // thing to read: PGP describes how a message was protected, this says
        // the message is trying to take over this device.
        //
        // Driven by the $Phishing IMAP keyword the server sets (see
        // backend/internal/processor/phish_scan.go). Advisory only -- the actual
        // refusal already happened locally and unconditionally, in
        // Format.isExternallyOpenableUrl below, which is what keeps this banner
        // from being load-bearing: if the server never flagged the message, the
        // kypost:// link still does not open.
        //
        // Deliberately shaped like pgpBanner's problem state rather than
        // extracted into a shared component: factoring the two together would
        // mean reworking the PGP banner's neutral/problem split for no
        // behavioural gain.
        Rectangle {
            id: phishingBanner

            readonly property bool flagged:
                Format.hasPhishingKeyword(root.email ? root.email.keywords : undefined)

            Layout.fillWidth: true
            visible: phishingBanner.flagged
            implicitHeight: visible ? phishingBannerLayout.implicitHeight + 24 : 0
            radius: Theme.shapePanel
            color: Theme.dangerSoft
            border.width: 1
            border.color: Theme.dangerBorder

            ColumnLayout {
                id: phishingBannerLayout
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 12
                spacing: 6

                Text {
                    Layout.fillWidth: true
                    textFormat: Text.PlainText
                    text: i18n("This message impersonates %1", brandName)
                    color: Theme.inkStrong
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    font.bold: true
                    wrapMode: Text.WordWrap
                }
                Text {
                    Layout.fillWidth: true
                    textFormat: Text.PlainText
                    text: i18n("Links to %1 app addresses have been blocked. %1 will never "
                               + "ask you to confirm a pairing request by email — never approve "
                               + "one you did not start yourself, on this device.", brandName)
                    color: Theme.ink
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    wrapMode: Text.WordWrap
                }
            }
        }

        // OpenPGP protection-mode banner. Every string and the decision
        // behind it come from C++ (MailController::findByMessageId ->
        // app/mail/PgpMessagePresentation.h -> core/domain/PgpMessageState.h),
        // so this file never re-derives the rule -- it only picks whether to
        // show the block and which accent to paint it.
        //
        // pgpState mirrors the PgpMessageState enum: 0 None, 1
        // ClientProtected, 2 DecryptFailed, 3 DecryptedByServer.
        Rectangle {
            id: pgpBanner

            readonly property int state: root.email.pgpState !== undefined ? root.email.pgpState : 0
            readonly property bool isProblem: (state === 1 || state === 2)
                                              || (root.hasDecryptedBody && MailApp.decryptedSignatureIsWarning)

            Layout.fillWidth: true
            // Stays up after a successful decryption too: the signature line
            // lives here, and it is the one thing about a decrypted message
            // the reader cannot work out for themselves.
            visible: !!root.email.pgpBannerTitle
                     || (root.hasDecryptedBody && !!MailApp.decryptedSignature)
            implicitHeight: visible ? pgpBannerLayout.implicitHeight + 24 : 0
            radius: Theme.shapePanel
            // A problem state gets the warning accent; "the server decrypted
            // this" is disclosure, not a fault, so it stays neutral.
            color: pgpBanner.isProblem ? Theme.dangerSoft : Theme.panel
            border.width: 1
            border.color: pgpBanner.isProblem ? Theme.dangerBorder : Theme.line

            ColumnLayout {
                id: pgpBannerLayout
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 12
                spacing: 6

                Text {
                    Layout.fillWidth: true
                    textFormat: Text.PlainText
                    text: root.email.pgpBannerTitle || ""
                    color: Theme.inkStrong
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    font.bold: true
                    wrapMode: Text.WordWrap
                }

                Text {
                    Layout.fillWidth: true
                    textFormat: Text.PlainText
                    text: root.email.pgpBannerBody || ""
                    color: Theme.ink
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    wrapMode: Text.WordWrap
                }

                // Why the decryption is not automatic: it prompts pinentry,
                // and for a hardware token that means the user has to
                // physically touch the key. That belongs to a deliberate
                // action, not to a list selection changing.
                Text {
                    objectName: "signatureLabel"
                    Layout.fillWidth: true
                    // PlainText, and the sentence comes from C++. It names the
                    // address the RELAY resolved from the From header -- never
                    // the display form, which the sender chooses freely and
                    // which this app does not parse.
                    textFormat: Text.PlainText
                    visible: root.hasDecryptedBody && !!MailApp.decryptedSignature
                    text: MailApp.decryptedSignature || ""
                    color: MailApp.decryptedSignatureIsWarning ? Theme.danger : Theme.ink
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    font.bold: MailApp.decryptedSignatureIsWarning
                    wrapMode: Text.WordWrap
                }

                PrimaryButton {
                    objectName: "pgpLookupRetryButton"
                    visible: !!root.email.pgpLookupRetryable && !root.email.pgpLookupPending
                    text: i18n("Check OpenPGP again")
                    onClicked: MailApp.loadMessagePgp(root.folder, root.messageId, true)
                }

                PrimaryButton {
                    objectName: "decryptButton"
                    // C++ decides: ClientProtected AND a usable gpg on this
                    // machine. Already decrypted, or busy, and it goes away.
                    visible: !!root.email.canDecryptHere && !root.hasDecryptedBody
                             && !MailApp.decryptBusy
                    text: root.email.pgpReadAction || i18n("Decrypt with your key")
                    onClicked: MailApp.decryptMessage(root.messageId, root.folder)
                }

                Text {
                    objectName: "decryptBusyLabel"
                    Layout.fillWidth: true
                    textFormat: Text.PlainText
                    visible: MailApp.decryptBusy
                    text: root.email.pgpState === 4 ? i18n("Checking signature…") : i18n("Waiting for your key…")
                    color: Theme.ink
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    wrapMode: Text.WordWrap
                }

                Text {
                    objectName: "decryptFailureLabel"
                    Layout.fillWidth: true
                    // PlainText, not AutoText: this sentence is chosen by
                    // C++, but it sits beside relay-influenced content and
                    // Text.AutoText is banned in this repo for that reason.
                    textFormat: Text.PlainText
                    visible: !!MailApp.decryptFailure && !MailApp.decryptBusy
                    text: MailApp.decryptFailure || ""
                    color: Theme.ink
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    wrapMode: Text.WordWrap
                }

                PrimaryButton {
                    objectName: "decryptRetryButton"
                    // Offered only where retrying can actually change the
                    // answer. C++ owns that classification -- every other
                    // failure returns the same result however often it is
                    // asked.
                    visible: MailApp.decryptRetryable && !MailApp.decryptBusy
                    text: i18n("Try again")
                    onClicked: MailApp.decryptMessage(root.messageId, root.folder)
                }

                PrimaryButton {
                    // C++ leaves webmailUrl empty unless the message really
                    // is unreadable here AND the pairing has a usable https
                    // base URL, so an emptiness test is the whole rule.
                    // Still offered alongside decryption: a key kept on
                    // another machine is an ordinary setup, and decrypting
                    // here cannot help there.
                    visible: !!root.email.webmailUrl && !root.hasDecryptedBody
                    text: i18n("Open in webmail")
                    onClicked: Qt.openUrlExternally(root.email.webmailUrl)
                }
            }
        }

        InviteCard {
            id: inviteCard
            Layout.fillWidth: true
            invite: root.invite
            onReloadRequested: {
                root.clearInvite()
                root.inviteRequest = Invites.load(root.folder, root.messageId, root.attachments,
                                                  root.email.sender || "", phishingBanner.flagged)
            }
        }
        } // aboveWebView

        // Loader, not a directly-embedded WebEngineView -- active only once
        // there's a real message to show. QtWebEngine's view owns a native
        // compositor surface that isn't always fully suppressed by a plain
        // `visible: false` on an ancestor (observed as a stray rendered
        // rectangle showing through on the empty "Select an email" state);
        // not instantiating it at all until there's content to render is a
        // more robust fix than fighting that visibility quirk, and it also
        // means an idle detail pane isn't keeping a full web-rendering
        // process alive for nothing.
        Loader {
            id: webViewLoader
            Layout.fillWidth: true
            // Not a plain fillHeight -- this sits inside contentColumn,
            // which is wrapped in a content-sized Flickable rather than a
            // bounded parent, so there's no ambient "remaining space" to
            // fill implicitly. Instead this computes it explicitly: the
            // pane's real height (flickable.height, kept in sync with
            // whatever hosts this component via that anchors.fill: parent)
            // minus everything else sharing contentColumn, floored at 360
            // so a long aboveWebView/attachments section still leaves the
            // body a usable minimum rather than being squeezed to nothing
            // (the outer Flickable takes over and scrolls in that case).
            Layout.preferredHeight: active
                ? Math.max(360, flickable.height
                    - aboveWebView.implicitHeight
                    - (attachmentsColumn.visible ? attachmentsColumn.implicitHeight : 0)
                    - contentColumn.spacing * (attachmentsColumn.visible ? 2 : 1)
                    - contentColumn.anchors.margins * 2)
                : 0
            active: root.messageId !== ""

            function applyContent() {
                if (!item)
                    return
                // The decrypted body wins when there is one for THIS
                // message: the cached row for a client-protected message has
                // no body at all, so the alternative is a blank page.
                if (root.hasDecryptedBody) {
                    item.awaitingInitialLoad = true
                    item.loadHtml(root.renderedHtml(root.decryptedBody, !root.decryptedIsHtml))
                    return
                }
                // Never the preview: a summary is not the message.
                const source = (root.email && root.email.body) ? root.email.body : ""
                // Whether this is HTML comes from the server's own MIME parse
                // (`bodyMode`, carried on every inbox row), not from sniffing
                // the characters. The sniff is still the fallback for a row
                // cached before this client stored the mode, and only then --
                // see Format.emailBodyIsHtml for what the guess costs.
                const isHtml = Format.emailBodyIsHtml(root.email ? root.email.bodyMode : "", source || "")
                // Rearm the one-shot gate in onNavigationRequested below
                // before triggering the loadHtml() call that it needs to
                // let through.
                item.awaitingInitialLoad = true
                item.loadHtml(root.renderedHtml(source || "", !isHtml))
            }

            Connections {
                target: Theme
                function onThemeChanged() { webViewLoader.applyContent() }
            }

            sourceComponent: WebEngineView {
                backgroundColor: Theme.panel

                // Email body HTML is untrusted content -- it comes from
                // whatever sender wrote the message, not from this app or
                // the paired relay server. Two settings changed from
                // WebEngineView's defaults to close the two classic
                // mail-client HTML risks: running the sender's JavaScript,
                // and auto-fetching remote HTML image sources (a standard
                // tracking-pixel/read-receipt leak -- it would fire on every
                // open even though the HTML itself is rendered via
                // loadHtml(), since <img src="https://..."> is still a real
                // network fetch regardless of the base content being
                // local). JavaScript is never needed for anything this view
                // does (link clicks are already intercepted below via
                // navigationRequested/openUrlExternally, not JS);
                // autoLoadImages follows root.imagesLoaded so the "Show
                // images" affordance above can opt back in per-message.
                settings.javascriptEnabled: false
                settings.autoLoadImages: root.imagesLoaded || root.hasProtectedMessage

                // VibeSec fix: settings.autoLoadImages above only gates
                // Blink's "Image" resource-loading policy -- a sender's
                // <link rel="stylesheet">, CSS @import, or <video>/<audio>
                // source fired a tracking-pixel-equivalent remote request
                // even with autoLoadImages false, since those are separate
                // "Stylesheet"/"Media" policies AutoLoadImages doesn't
                // touch. This profile's interceptor blocks every request
                // except the initial document load while imagesLoaded is
                // false, closing that gap; see RemoteContentInterceptor's
                // own class doc comment.
                // QQuickWebEngineProfile.setUrlRequestInterceptor() is a
                // plain C++ method in Qt6 (not a Q_PROPERTY as it was in
                // Qt5's QML API), so it can't be assigned declaratively --
                // wired up imperatively via RemoteContentInterceptor's own
                // installOn() Q_INVOKABLE instead.
                profile: WebEngineProfile {
                    id: emailProfile
                    Component.onCompleted: {
                        contentInterceptor.installOn(emailProfile)
                        ProtectedImages.installOn(emailProfile)
                    }
                }

                property RemoteContentInterceptor contentInterceptor: RemoteContentInterceptor {
                    imagesLoaded: root.imagesLoaded
                    localImageBase: root.localImageBase
                }

                // VibeSec fix: this used to only reject LinkClickedNavigation,
                // leaving every other navigationType -- including a
                // RedirectNavigation/OtherNavigation triggered by an
                // in-message `<meta http-equiv="refresh" ...>` (no
                // JavaScript required) -- free to auto-navigate in place.
                // That let a sender's HTML silently fetch an attacker URL
                // the instant the message was opened, exactly the
                // read-receipt/tracking leak autoLoadImages above is meant
                // to prevent, just via a different navigation vector. Only
                // the single navigationRequested that applyContent()'s own
                // loadHtml() call produces (flagged via awaitingInitialLoad,
                // reset there right before each loadHtml()) is allowed
                // through now; every other navigation is rejected, and a
                // real link click is additionally routed to the system
                // browser.
                property bool awaitingInitialLoad: true

                // A link click, in this view or one that asked for a new
                // window (target="_blank", a middle-click, <base target>):
                // WebEngine sends those to onNewWindowRequested instead, and
                // with no handler they did nothing at all.
                function handleLinkClick(url) {
                    // Scheme allowlist, not a bare handoff. This URL is
                    // written by whoever sent the message, and
                    // Qt.openUrlExternally hands it to xdg-open, which
                    // dispatches on scheme to whatever handler the
                    // desktop has registered. This app registers itself
                    // for kypost:// (packaging's .desktop MimeType), so
                    // an <a href="kypost://native-pair?...&srv=evil">
                    // in a message used to bounce straight back into
                    // PairingController and raise this app's own
                    // pairing-confirm dialog for an attacker's server --
                    // phishing wearing the trusted UI. Every other
                    // scheme the session happens to have a handler for
                    // was reachable the same way.
                    if (!root.isExternallyOpenable(url)) {
                        root.blockedLinkScheme = Format.urlScheme(url)
                        return
                    }
                    if (Format.urlScheme(url) === "mailto") {
                        Qt.openUrlExternally(url)
                        return
                    }
                    // A web link opens only from the confirm dialog. The
                    // link text comes from an isolated-world script (the
                    // sender's own JS stays off) and is advisory: the
                    // dialog's host is parsed from url alone, and
                    // that parse is what opens.
                    const clicked = url
                    const messageId = root.messageId
                    runJavaScript(MailApp.linkAnchorScript(), WebEngineScript.ApplicationWorld, function (anchors) {
                        if (root.messageId !== messageId)
                            return
                        const target = MailApp.linkTarget(clicked, anchors || [])
                        if (target.host)
                            linkConfirmDialog.show(target, phishingBanner.flagged)
                        else
                            root.blockedLinkScheme = Format.urlScheme(clicked)
                    })
                }

                onNewWindowRequested: function (request) {
                    // Never given a view of its own: no second view of sender content.
                    if (request.userInitiated)
                        handleLinkClick(request.requestedUrl)
                }

                onNavigationRequested: function (request) {
                    if (request.navigationType === WebEngineNavigationRequest.LinkClickedNavigation) {
                        request.reject()
                        handleLinkClick(request.url)
                        return
                    }
                    if (awaitingInitialLoad) {
                        awaitingInitialLoad = false
                        return
                    }
                    request.reject()
                }

                Component.onCompleted: webViewLoader.applyContent()
            }
        }

        ColumnLayout {
            id: attachmentsColumn
            Layout.fillWidth: true
            spacing: 8
            visible: root.visibleAttachments.length > 0

            SectionLabel { text: i18n("Attachments") }

            Flow {
                Layout.fillWidth: true
                spacing: 8

                Repeater {
                    model: root.visibleAttachments
                    delegate: Rectangle {
                        radius: height / 2
                        color: Theme.panel
                        border.width: 1
                        border.color: Theme.line
                        implicitWidth: chipRow.implicitWidth + 28
                        implicitHeight: Math.max(36, chipRow.implicitHeight + 12)

                        Row {
                            id: chipRow
                            anchors.centerIn: parent
                            spacing: 6

                            MaterialIcon {
                                anchors.verticalCenter: parent.verticalCenter
                                size: 18
                                name: "attach"
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                textFormat: Text.PlainText
                                text: i18n("%1 (%2)", modelData.name, root.formatSize(modelData.size))
                                color: Theme.inkStrong
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.fontDate
                            }
                        }

                        TapHandler {
                            // Fire and forget -- the outcome is reported by
                            // root's onAttachmentDownloaded handler, which
                            // has to live up there rather than here: the
                            // status line outlives this chip, and the chip
                            // does not survive a reload().
                            onTapped: {
                                if (!root.hasProtectedMessage) {
                                    MailApp.downloadAttachment(root.folder, root.messageId, modelData.index, modelData.name)
                                } else if (AppLock.hostileLocationEnabled) {
                                    const ok = MailApp.openDecryptedAttachmentTemporarily(modelData.token, modelData.index)
                                    root.attachmentStatus = ok ? i18n("Opened temporarily — not saved") : MailApp.lastError
                                } else {
                                    protectedSaveDialog.messageToken = modelData.token
                                    protectedSaveDialog.partIndex = modelData.index
                                    protectedSaveDialog.selectedFile = protectedSaveDialog.currentFolder.toString().replace(/\/?$/, "/") + encodeURIComponent(modelData.name)
                                    protectedSaveDialog.open()
                                }
                            }
                        }
                    }
                }
            }

            Text {
                textFormat: Text.PlainText
                text: root.attachmentStatus
                visible: root.attachmentStatus !== ""
                color: Theme.ink
                font.family: Theme.fontUi
                font.pixelSize: Theme.fontSender
            }
        }
        } // contentColumn
    } // flickable

    FileDialog {
        id: protectedSaveDialog
        property string messageToken: ""
        property int partIndex: -1
        title: i18n("Save attachment")
        fileMode: FileDialog.SaveFile
        currentFolder: StandardPaths.writableLocation(StandardPaths.DownloadLocation)
        onAccepted: {
            const ok = MailApp.saveDecryptedAttachment(messageToken, partIndex, selectedFile)
            root.attachmentStatus = ok ? i18n("Attachment saved") : MailApp.lastError
        }
    }

    // No dedicated Toast component exists yet (Task 35 brief allows either
    // choice) -- a plain Text that self-clears via this Timer is enough for
    // a one-off "Saved to Downloads"/error line.
    Timer {
        id: attachmentStatusTimer
        interval: 3000
        onTriggered: root.attachmentStatus = ""
    }

    LinkConfirmDialog {
        id: linkConfirmDialog
        onOpenRequested: function (url) { Qt.openUrlExternally(url) }
    }

    // Hosted here, not by the root, so a pop-out window's picker opens in
    // that window. The move's outcome arrives as actionCompleted("move").
    MoveToFolderDialog {
        id: moveDialog
        anchors.fill: parent
        z: 900
        onChosen: function (messageIds, folder) {
            MailApp.moveEmails(messageIds, folder)
        }
    }

    RsvpConfirmDialog {
        anchors.fill: parent
        z: 900
        token: root.invite.token !== undefined ? root.invite.token : -1
    }

    SnoozeDialog {
        id: snoozeDialog
        anchors.fill: parent
        z: 900
        parseCustom: function (date, time) { return MailApp.snoozeCustomTime(date, time) }
        onChosen: function (messageIds, at) {
            MailApp.snoozeEmails(messageIds, at)
        }
    }
}
