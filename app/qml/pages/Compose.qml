import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import com.kysecurity.mail 1.0
import "../components"
import "../utils/format.js" as Format
import "../utils/layout.js" as Breakpoints

// Task 35 -- plain reusable Item, deliberately NOT a Kirigami.Page (see
// Phase 6 global constraint 4); AppShell hosts this
// directly (Tasks 38/39). Body is a RichBodyEditor (WYSIWYG HTML,
// see docs/superpowers/specs/2026-07-18-html-compose-design.md) --
// the earlier "plain text only" constraint no longer applies.
Item {
    id: root
    objectName: "composePage"

    // Public API -- pre-fill values, set by EmailDetail.qml for reply/
    // reply-all/forward, left empty for a fresh compose.
    property var restoredDraft: ({})
    property string initialTo: ""
    property string initialSubject: ""
    property string initialBody: ""
    // True for the hosts' seeds: Reply/Reply All/Forward quotes (built by
    // Format.replyQuoteHtml/forwardQuoteHtml) and the pop-out's editor HTML.
    // Either way the HTML enters the editor only through seedScript's clean().
    // False escapes initialBody as plain text.
    property bool initialBodyIsHtml: false
    // Why the quote or attachments were left out (EmailDetail's quoteNotice,
    // or a forward session's own). Shown until dismissed.
    property string initialNotice: ""
    property string notice: ""
    // {messageId, mailbox} of the message a reply answers (EmailDetail's
    // replyReference()), sent so the relay threads it; {} otherwise.
    property var replyTo: ({})
    // True for the instance AppShell's composeWindowComponent embeds
    // inside an already-standalone pop-out Window -- hides the pop-out
    // button there (see below), same reasoning as EmailDetail.isPoppedOut.
    property bool isPoppedOut: false

    // On a phone Send sits in the shell's top bar (AppShell's composeSend), so
    // an open keyboard never hides it; what a send refuses shows at the top too.
    readonly property bool sendInTopBar: !General.isDesktopMode && !root.isPoppedOut
    readonly property bool canSend: !root.sendInFlight && !root.draftInFlight
    readonly property string errorText: root.validationError !== "" ? root.validationError : MailApp.lastError

    // Emitted once MailApp.sendMail() reports success -- AppShell are expected to pop/close this screen in response; this
    // component doesn't assume push-navigation vs a pane, per constraint 4.
    signal sendSucceeded()
    // Emitted once MailApp.saveDraft() reports success. Unlike
    // sendSucceeded(), the composer deliberately stays open -- saving a
    // draft is not finishing with it -- so hosts should acknowledge rather
    // than navigate away.
    signal draftSaved()
    // Detach into a standalone top-level window (Desktop mode only -- see
    // the pop-out IconButton below). Carries the whole composition --
    // recipients, subject, body, attachment paths and the Encrypt/Sign
    // choice -- as currentDraftForPopOut()'s snapshot, which the new window
    // takes as a token-less restoredDraft. Dropping Encrypt here sent a
    // message the user had asked to encrypt in the clear. The host is
    // expected to close this embedded copy in response, same "host decides
    // what to do" shape as sendSucceeded() above.
    signal popOutRequested(var draft, var replyTo)

    implicitWidth: 360
    implicitHeight: 640

    property var attachmentPaths: []
    property string validationError: ""
    // The last Save draft was refused: Encrypt is on and the account has no
    // key of its own. Stays until the next save or send, or Encrypt goes off.
    property bool draftEncryptionBlocked: false

    // The token MailApp.sendMail() returned for the send THIS instance
    // started, or 0 when it has none outstanding.
    //
    // MailApp is a QML singleton, so its pickupFallbackRequired/sendCompleted
    // signals reach every live Compose -- and two coexist easily (a pop-out
    // compose window plus Ctrl+N in the main window). Comparing this token is
    // how each one asks "is this signal mine?".
    //
    // This used to be a `sendInFlight` bool, which worked only because
    // MailController emitted pickupFallbackRequired synchronously from inside
    // sendMail(): the true owner was the instance with that call on its
    // stack. The request runs on a worker thread now and nobody has a call on
    // the stack, so ownership had to become a value we hold. It is the same
    // token that already answered "is this confirmation still valid?", so the
    // two mechanisms collapsed into one rather than a second being invented.
    property var mySendToken: 0
    // Separately tracked because saveDraft and sendMail can both be
    // outstanding and their tokens come from the same counter.
    property var myDraftToken: 0

    // Disables Send/Save while this instance has something outstanding.
    // MailApp.isBusy is singleton-wide and would also disable this composer
    // while an unrelated inbox refresh ran.
    readonly property bool sendInFlight: root.mySendToken !== 0
    readonly property bool draftInFlight: root.myDraftToken !== 0
    // Which wording the draft acknowledgement uses. Set alongside the call
    // rather than derived, because openWebmailDrafts and saveDraft report
    // through the same signal.
    property bool draftHandoffToWebmail: false
    // True between the 409 refusal and the user answering the dialog. Keeps
    // sendCompleted from releasing mySendToken while the confirmation still
    // needs it -- see onSendCompleted below.
    property bool awaitingPickupConfirmation: false

    // Recipient fields joined into one value purely so a single change handler
    // can debounce the PGP key preflight. Watching the three TokenFields'
    // joinedText is enough -- every way an address enters or leaves a field
    // (typing, Enter/Tab/comma, the address book, removing a token) ends up
    // reflected there.
    readonly property string recipientsSnapshot:
        toField.joinedText + "|" + ccField.joinedText + "|" + bccField.joinedText

    onRecipientsSnapshotChanged: {
        // Only while Encrypt is on: the warning is meaningless otherwise, and
        // this would be a network call on every keystroke for nothing.
        if (encryptToggle.checked)
            preflightTimer.restart()
    }

    // Compose autocomplete (ContactAutocomplete.md): tracks whichever
    // TokenField most recently changed its query text, so the one shared
    // dropdown/picker below know which field to reposition under / add a
    // picked address into.
    property var activeField: null

    function seedTokensFromString(field, value) {
        // Commas inside quoted display names or angle addresses are not separators.
        const parts = []
        let start = 0, quoted = false, angle = false, escaped = false
        const text = value || ""
        for (let i = 0; i < text.length; ++i) {
            const c = text[i]
            if (escaped) { escaped = false; continue }
            if (quoted && c === "\\") { escaped = true; continue }
            if (c === '"') quoted = !quoted
            if (!quoted && c === '<') angle = true
            if (!quoted && c === '>') angle = false
            if (!quoted && !angle && c === ',') { parts.push(text.slice(start, i)); start = i + 1 }
        }
        parts.push(text.slice(start))
        for (let i = 0; i < parts.length; i++) {
            const trimmed = parts[i].trim()
            if (trimmed !== "") {
                // TokenField and recipient-key lookup use mailbox addresses, not display names.
                const mailbox = trimmed.match(/<([^<>]+)>$/)
                field.addToken(mailbox ? mailbox[1].trim() : trimmed)
            }
        }
    }

    function repositionDropdown(field) {
        const point = field.mapToItem(root, 0, field.height)
        autocompleteDropdown.x = point.x
        autocompleteDropdown.y = point.y
        autocompleteDropdown.width = field.width
    }

    function onFieldQueryChanged(field, query) {
        root.activeField = field
        root.repositionDropdown(field)
        autocompleteDropdown.search(query, field)
    }

    function targetField(target) {
        if (target === "cc")
            return ccField
        if (target === "bcc")
            return bccField
        return toField
    }

    Component.onCompleted: {
        // Own this snapshot; a later seed in the host must not change our session token.
        root.restoredDraft = Object.assign({}, root.restoredDraft)
        seedTokensFromString(toField, root.restoredDraft.to || root.initialTo)
        seedTokensFromString(ccField, root.restoredDraft.cc || "")
        seedTokensFromString(bccField, root.restoredDraft.bcc || "")
        root.attachmentPaths = root.restoredDraft.paths || []
        // Only a pop-out snapshot carries these; a saved draft leaves both off.
        encryptToggle.checked = root.restoredDraft.encrypt === true
        signToggle.checked = root.restoredDraft.sign === true
        subjectField.text = root.restoredDraft.subject || root.initialSubject
        root.notice = root.restoredDraft.notice || root.initialNotice
        // Every path goes through loadInitialHtml, so through seedScript's
        // clean(): a quote of sender HTML never reaches the live page uncleaned.
        bodyEditor.loadInitialHtml(root.restoredDraft.token ? root.restoredDraft.body
            : (root.initialBodyIsHtml ? root.initialBody : Format.escapeHtml(root.initialBody).replace(/\n/g, "<br>")))
        // Which PGP controls may appear at all depends on the account's key
        // custody, which only the relay knows. A failure leaves every control
        // hidden -- "couldn't check" is never "no PGP".
        MailApp.refreshPgpComposeState()
    }

    Component.onDestruction: {
        if (root.restoredDraft.token) MailApp.releaseDraft(root.restoredDraft.token)
    }

    // Hands the composition to webmail: saves it as a draft, then opens the
    // system browser at Drafts. Only reachable for a client-custody account,
    // whose private key exists solely in the user's browser.
    function tryWebmailHandoff() {
        if (root.poppingOut || root.readingBody)
            return
        toField.commitInputAsToken()
        ccField.commitInputAsToken()
        bccField.commitInputAsToken()

        root.readingBody = true
        bodyEditor.requestSendableHtml(function(result) {
            root.readingBody = false
            root.validationError = ""
            // Deliberately stays on the compose page on failure: the message
            // is still here, and navigating away would lose it. Shares
            // saveDraft's token and signal; draftHandoffToWebmail only picks
            // the wording of the acknowledgement.
            root.draftHandoffToWebmail = true
            root.myDraftToken = MailApp.openWebmailDrafts(toField.joinedText, ccField.joinedText,
                                                           bccField.joinedText, subjectField.text, result.html,
                                                           root.attachmentPaths, root.restoredDraft.token || "")
        })
    }

    // sendAtMs, when given, is the scheduled time (SendLaterDialog); absent sends now.
    // allowEmptySubject is the answer to "Send without a subject?".
    function trySend(sendAtMs, allowEmptySubject) {
        if (root.poppingOut || root.readingBody)
            return
        const sendAt = sendAtMs || 0
        // Any address still sitting uncommitted in a field's input box (the
        // user typed it but never hit Enter/Tab/comma) is committed first --
        // otherwise it would silently vanish from the sent message.
        toField.commitInputAsToken()
        ccField.commitInputAsToken()
        bccField.commitInputAsToken()
        const unusable = toField.unusableToken() || ccField.unusableToken() || bccField.unusableToken()
        if (unusable !== "") {
            root.validationError = i18n("\"%1\" isn't an email address. Complete it or remove it.", unusable)
            return
        }

        root.readingBody = true
        bodyEditor.requestSendableHtml(function(result) {
            root.readingBody = false
            // Cc/Bcc stay optional. A blank subject is legal -- the relay
            // accepts one -- so it is asked about, not refused.
            const readiness = Format.sendReadiness(toField.joinedText, subjectField.text,
                                                   result.isEmpty && root.attachmentPaths.length === 0,
                                                   allowEmptySubject)
            if (readiness === "incomplete") {
                root.validationError = i18n("Fill in the recipient and message.")
                return
            }
            root.validationError = ""
            root.draftEncryptionBlocked = false
            if (readiness === "confirmSubject") {
                emptySubjectDialog.sendAt = sendAt
                emptySubjectDialog.open()
                return
            }

            // A client-custody account whose key is in THIS machine's gpg:
            // encrypt and sign here rather than handing the user to webmail.
            // C++ owns both halves of that decision -- the account's custody
            // mode and whether there is a usable gpg -- so this is one test.
            if (MailApp.pgpCanSendFromThisDevice) {
                root.mySendToken = MailApp.sendClientEncrypted(toField.joinedText, ccField.joinedText,
                                                               bccField.joinedText, subjectField.text,
                                                               result.html, root.attachmentPaths, root.restoredDraft.token || "",
                                                               sendAt, root.replyTo.messageId || "", root.replyTo.mailbox || "")
                return
            }

            // Returns a token, not a result. 0 means it was refused before any
            // request was built (not paired, or an attachment that could not
            // be read or is over the cap) -- MailApp.lastError says which.
            // Anything else identifies this send, and every signal about it
            // carries the same value back.
            root.mySendToken = MailApp.sendMail(toField.joinedText, ccField.joinedText, bccField.joinedText,
                                                 subjectField.text, result.html, root.attachmentPaths,
                                                 signToggle.checked, encryptToggle.checked, root.restoredDraft.token || "",
                                                 root.replyTo.messageId || "", root.replyTo.mailbox || "",
                                                 sendAt)
        })
    }

    // Saves to the Drafts mailbox. Deliberately does NOT apply trySend()'s
    // recipient-and-message check -- a half-written draft is the normal thing
    // to save, and refusing to save it would be the opposite of useful.
    function trySaveDraft() {
        if (root.poppingOut || root.readingBody)
            return
        toField.commitInputAsToken()
        ccField.commitInputAsToken()
        bccField.commitInputAsToken()

        root.readingBody = true
        bodyEditor.requestSendableHtml(function(result) {
            root.readingBody = false
            root.validationError = ""
            root.draftEncryptionBlocked = false
            // Acknowledged by onDraftSaveCompleted below, once the draft has
            // actually reached the server.
            root.savedSnapshot = { to: toField.joinedText, cc: ccField.joinedText, bcc: bccField.joinedText,
                                   subject: subjectField.text, html: result.html, paths: root.attachmentPaths.join("\n") }
            root.myDraftToken = MailApp.saveDraft(toField.joinedText, ccField.joinedText, bccField.joinedText,
                                                   subjectField.text, result.html, root.attachmentPaths, root.restoredDraft.token || "",
                                                   encryptToggle.checked)
            root.draftHandoffToWebmail = false
            if (!root.myDraftToken)
                root.failDraftLeave() // refused before any request; lastError says why
        })
    }

    // { done, failed }: done runs once a draft save this instance started has
    // landed and nothing changed since; anything else runs failed (lastError
    // or a toast says why) and the composer stays open.
    property var afterDraftSaved: null
    // What the last draft save sent, so leaving after it can tell whether
    // anything was written since (Save draft in "Discard this message?").
    property var savedSnapshot: ({})

    // Set from the pop-out click until the window is made: a Send or Save
    // pressed in between would start a request this composer cannot see out.
    property bool poppingOut: false
    // Set while the editor's body is being read for a Send, Save or hand-off:
    // a second press in that gap (a double-click) started a second send.
    property bool readingBody: false
    function saveDraftThen(done, failed) {
        if (root.poppingOut || root.readingBody || root.sendInFlight || root.draftInFlight) {
            if (failed) failed() // something of this composer's is already out
            return
        }
        root.afterDraftSaved = { done: done, failed: failed || null }
        root.trySaveDraft()
    }
    function failDraftLeave() {
        const after = root.afterDraftSaved
        root.afterDraftSaved = null
        if (after && after.failed)
            after.failed()
    }

    // Synchronous and conservative, for a window close that cannot wait for
    // the page: false only when nothing can be in this composer.
    function mayHaveContent() {
        toField.commitInputAsToken()
        ccField.commitInputAsToken()
        bccField.commitInputAsToken()
        return toField.joinedText !== "" || ccField.joinedText !== "" || bccField.joinedText !== ""
            || subjectField.text.trim() !== "" || root.attachmentPaths.length > 0
            || (root.restoredDraft.body || root.initialBody || "") !== "" || bodyEditor.touched
    }

    // callback(true) when closing would lose something the user has here: a
    // recipient, subject, body text or attachment. A typed address is
    // committed first, as trySend() does, and the fields are read again
    // after the body, so nothing typed during that read is missed.
    function checkHasContent(callback) {
        const fieldsHaveContent = function () {
            toField.commitInputAsToken()
            ccField.commitInputAsToken()
            bccField.commitInputAsToken()
            return toField.joinedText !== "" || ccField.joinedText !== "" || bccField.joinedText !== ""
                || subjectField.text.trim() !== "" || root.attachmentPaths.length > 0
        }
        if (fieldsHaveContent()) {
            callback(true)
            return
        }
        bodyEditor.requestSendableHtml(function (result) { callback(!result.isEmpty || fieldsHaveContent()) })
    }

    // Commits any still-uncommitted address text the same way trySend()
    // does, so a pop-out doesn't silently drop a typed-but-not-yet-tokenized
    // address.
    function currentDraftForPopOut(callback) {
        toField.commitInputAsToken()
        ccField.commitInputAsToken()
        bccField.commitInputAsToken()
        bodyEditor.requestSendableHtml(function(result) {
            callback({ to: toField.joinedText, cc: ccField.joinedText, bcc: bccField.joinedText,
                       subject: subjectField.text, body: result.html, paths: root.attachmentPaths.slice(),
                       encrypt: encryptToggle.checked, sign: signToggle.checked })
        })
    }

    function fileNameOf(path) {
        if (root.restoredDraft.names && root.restoredDraft.names[path])
            return root.restoredDraft.names[path]
        const parts = path.split("/")
        return parts[parts.length - 1]
    }

    // FileDialog's selectedFiles are QML `url` values ("file:///home/…",
    // percent-encoded) -- MailApp.sendMail()'s attachmentFilePaths expects
    // plain local filesystem paths (it hands each one straight to QFile),
    // so strip the scheme and percent-decode here rather than passing the
    // url string through as-is.
    function urlToLocalPath(fileUrl) {
        let s = fileUrl.toString()
        if (s.indexOf("file://") === 0)
            s = s.substring(7)
        return decodeURIComponent(s)
    }

    // Explicit, guaranteed-opaque background -- root is a plain Item with
    // none of its own, previously relying entirely on whatever hosts this
    // component (AppShell's detail-column Rectangle when embedded, the
    // pop-out Window's own color when popped out) to paint behind every
    // pixel. That held for the embedded case, but the pop-out window left
    // at least one real gap unpainted (the ColumnLayout's inter-item
    // spacing between the body editor and the "Attach files" row showed
    // through to whatever's behind the window instead of Theme.bg). Rather
    // than track down every individual sliver a layout gap or a WebEngineView
    // rendering quirk might expose, this makes sure any gap anywhere in this
    // component's own bounds is covered by design.
    Rectangle {
        anchors.fill: parent
        color: Theme.panel
    }

    // Android's labelled rows ("To:", "Cc:", "Bcc:", "Subject") with a
    // hairline between them. From 840px, if it fits, the fields sit left of
    // the editor as on Android's 7-inch layout.
    component FieldLabel: Text {
        textFormat: Text.PlainText
        Layout.preferredWidth: 72
        color: Theme.inkStrong
        font.family: Theme.fontUi
        font.pixelSize: Theme.fontSender
    }
    component Hairline: Rectangle {
        Layout.fillWidth: true
        implicitHeight: 1
        color: Theme.line
    }

    component ErrorLine: Text {
        textFormat: Text.PlainText
        text: root.errorText
        color: Theme.danger
        font.family: Theme.fontUi
        font.pixelSize: Theme.fontSender
        wrapMode: Text.WordWrap
    }
    ErrorLine {
        id: topError
        objectName: "composeTopError"
        visible: root.sendInTopBar && root.errorText !== ""
        x: 16
        y: 8
        width: root.width - 32
    }

    // Scrolls only when the window is shorter than the form (a phone);
    // otherwise the editor takes the spare height.
    Flickable {
        id: composeFlick
        anchors.fill: parent
        anchors.topMargin: topError.visible ? topError.height + 8 : 0
        contentWidth: width
        contentHeight: composeColumn.height + 32
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ThemedScrollBar {}

    ColumnLayout {
        id: composeColumn
        x: 16
        y: 16
        width: composeFlick.width - 32
        height: Math.max(composeFlick.height - 32, implicitHeight)
        spacing: 10

        // Pop-out -- Desktop-only (General.isDesktopMode): popping out a
        // draft on Mobile has no separate-window concept to detach into.
        RowLayout {
            Layout.fillWidth: true
            visible: General.isDesktopMode && !root.isPoppedOut && !root.restoredDraft.token
            spacing: 8

            Item { Layout.fillWidth: true }
            IconButton {
                icon: "open-in-new"
                tooltip: i18n("Open in new window")
                // Popping out destroys this composer, and with it the only
                // owner of a send or save still in flight: the new window
                // would offer Send again over a message already going out.
                enabled: !root.sendInFlight && !root.draftInFlight && !root.awaitingPickupConfirmation
                         && !root.poppingOut
                onClicked: {
                    root.poppingOut = true
                    root.currentDraftForPopOut(function(draft) {
                        // A Send or Save pressed while the editor was being
                        // read got its token first: this composer owns it now.
                        if (root.sendInFlight || root.draftInFlight || root.awaitingPickupConfirmation) {
                            root.poppingOut = false
                            return
                        }
                        root.popOutRequested(draft, root.replyTo)
                    })
                }
            }
        }

        GridLayout {
            id: composeGrid
            readonly property bool sideBySide: root.width >= Breakpoints.splitMin
            Layout.fillWidth: true
            Layout.fillHeight: true
            columns: sideBySide ? 2 : 1
            columnSpacing: 32
            rowSpacing: 10

        ColumnLayout {
            Layout.fillWidth: !composeGrid.sideBySide
            Layout.preferredWidth: composeGrid.sideBySide ? Math.round(composeColumn.width * 0.4) : -1
            Layout.alignment: Qt.AlignTop
            spacing: 10

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                FieldLabel { text: i18n("To:") }
                TokenField {
                    id: toField
                    objectName: "toField"
                    Layout.fillWidth: true
                    dropdown: autocompleteDropdown
                    onQueryChanged: (query) => root.onFieldQueryChanged(toField, query)
                    onDuplicateRejected: (email) => toast.show(i18n("%1 is already added", email))
                }
                IconButton {
                    icon: "person"
                    tooltip: i18n("Address book")
                    onClicked: addressBookPicker.open()
                }
            }
            Hairline {}
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                FieldLabel { text: i18n("Cc:") }
                TokenField {
                    id: ccField
                    objectName: "ccField"
                    Layout.fillWidth: true
                    dropdown: autocompleteDropdown
                    onQueryChanged: (query) => root.onFieldQueryChanged(ccField, query)
                    onDuplicateRejected: (email) => toast.show(i18n("%1 is already added", email))
                }
            }
            Hairline {}
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                FieldLabel { text: i18n("Bcc:") }
                TokenField {
                    id: bccField
                    objectName: "bccField"
                    Layout.fillWidth: true
                    dropdown: autocompleteDropdown
                    onQueryChanged: (query) => root.onFieldQueryChanged(bccField, query)
                    onDuplicateRejected: (email) => toast.show(i18n("%1 is already added", email))
                }
            }
            Hairline {}
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                FieldLabel { text: i18n("Subject") }
                ThemedTextField {
                    id: subjectField
                    objectName: "subjectField"
                    Layout.fillWidth: true
                }
            }
            Hairline { visible: !composeGrid.sideBySide }

            Text {
                Layout.fillWidth: true
                visible: !!root.restoredDraft.token && !root.restoredDraft.forwarded
                textFormat: Text.PlainText
                // Mirrors MailController::settleDraftReplacement.
                text: root.restoredDraft.sourceHasAttachments
                    ? i18n("The saved draft's attachments are not reopened here, so the original stays in Drafts. Saving creates another draft.")
                    : root.restoredDraft.encrypted
                        ? i18n("The first save or send replaces the original draft; later saves add new copies. Inline images remain attached files; the editor keeps basic text formatting.")
                        : i18n("The first save or send replaces the original draft; later saves add new copies.")
                color: Theme.ink
                wrapMode: Text.WordWrap
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 10

            // Body -- rich HTML editor (see RichBodyEditor.qml); "Attach"
            // sits at the end of its format toolbar, as on Android.
            RichBodyEditor {
                id: bodyEditor
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 220

                GhostButton {
                    icon: "attach"
                    text: i18n("Attach")
                    radius: height / 2
                    onClicked: fileDialog.open()
                }
            }

            Flow {
                id: attachmentFlow
                Layout.fillWidth: true
                spacing: 8
                visible: root.attachmentPaths.length > 0

                Repeater {
                    model: root.attachmentPaths
                    delegate: Rectangle {
                        radius: height / 2
                        color: Theme.panel
                        border.width: 1
                        border.color: Theme.line
                        width: Math.min(implicitWidth, attachmentFlow.width)
                        implicitWidth: chipRow.implicitWidth + 20
                        implicitHeight: chipRow.implicitHeight + 12

                        Row {
                            id: chipRow
                            anchors.centerIn: parent
                            spacing: 6

                            Text {
                                width: Math.min(implicitWidth, attachmentFlow.width - 20 - chipRow.spacing - removeMark.width)
                                elide: Text.ElideMiddle
                                textFormat: Text.PlainText
                                text: root.fileNameOf(modelData)
                                color: Theme.inkStrong
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.fontDate
                            }
                            Text {
                                id: removeMark
                                text: "✕"
                                color: Theme.ink
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.fontDate

                                TapHandler {
                                    margin: 16
                                    onTapped: {
                                        const updated = root.attachmentPaths.slice()
                                        updated.splice(index, 1)
                                        root.attachmentPaths = updated
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        }

        // --- PGP controls -------------------------------------------------
        // Which of these exist at all comes from the account's key custody
        // (MailApp.refreshPgpComposeState above). Encrypt is offered even with
        // no PGP identity of the user's own, because encryption targets the
        // RECIPIENTS' public keys; only signing needs the account's own key.
        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            visible: MailApp.pgpCanEncrypt || MailApp.pgpCanSign

            CheckBox {
                id: encryptToggle
                objectName: "encryptToggle"
                // A save or send under way uses the choice it started with:
                // ticked meanwhile, a readable draft would look encrypted.
                enabled: !root.readingBody && !root.sendInFlight && !root.draftInFlight
                visible: MailApp.pgpCanEncrypt
                text: i18n("Encrypt")
                contentItem: Text {
                    textFormat: Text.PlainText
                    text: encryptToggle.text
                    color: Theme.inkStrong
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    verticalAlignment: Text.AlignVCenter
                    leftPadding: encryptToggle.indicator.width + encryptToggle.spacing
                }
                // Turning it on is the first moment the preflight has any
                // meaning, so ask then rather than waiting for the next
                // recipient edit. Turning it off cancels a pending debounce:
                // the warning it would produce is not shown while Encrypt is
                // off, so the request would be pure waste.
                onCheckedChanged: {
                    if (checked) {
                        preflightTimer.restart()
                    } else {
                        preflightTimer.stop()
                        root.draftEncryptionBlocked = false
                    }
                }
            }
            CheckBox {
                id: signToggle
                visible: MailApp.pgpCanSign
                text: i18n("Sign")
                contentItem: Text {
                    textFormat: Text.PlainText
                    text: signToggle.text
                    color: Theme.inkStrong
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    verticalAlignment: Text.AlignVCenter
                    leftPadding: signToggle.indicator.width + signToggle.spacing
                }
            }
            Item { Layout.fillWidth: true }
        }

        // Inline, non-blocking. Deliberately worded as "no key on file" rather
        // than "this will be sent as a plaintext link": the preflight reads only
        // the user's contacts, while the send path additionally runs WKD and
        // keyserver discovery, so this is a lower bound and must not be phrased
        // as a prediction. The server's 409 is what actually drives the
        // confirmation.
        Text {
            Layout.fillWidth: true
            visible: encryptToggle.checked && MailApp.pgpKeylessRecipients.length > 0
            textFormat: Text.PlainText
            text: i18np("We don't have a PGP key on file for %2.",
                        "We don't have PGP keys on file for %2.",
                        MailApp.pgpKeylessRecipients.length,
                        MailApp.pgpKeylessRecipients.join(", "))
            color: Theme.ink
            font.family: Theme.fontUi
            font.pixelSize: Theme.fontSender
            wrapMode: Text.WordWrap
        }

        // Client-custody accounts get this instead of the toggles: the private
        // key exists only in the user's browser, so no request from this app
        // can sign or encrypt on its behalf.
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 6
            // Only when this machine CANNOT do the work. When it can, the
            // ordinary Send button encrypts and signs here and there is
            // nothing to hand off.
            visible: MailApp.pgpHandoffToWebmail && !MailApp.pgpCanSendFromThisDevice

            Text {
                Layout.fillWidth: true
                text: i18n("This account's PGP key is stored only in your browser, so this app can't encrypt on its behalf.")
                color: Theme.ink
                font.family: Theme.fontUi
                font.pixelSize: Theme.fontSender
                wrapMode: Text.WordWrap
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                GhostButton {
                    text: i18n("Continue in webmail")
                    enabled: !root.sendInFlight && !root.draftInFlight
                    onClicked: root.tryWebmailHandoff()
                }
                Item { Layout.fillWidth: true }
            }
        }

        Text {
            objectName: "clientEncryptNotice"
            Layout.fillWidth: true
            textFormat: Text.PlainText
            visible: MailApp.pgpCanSendFromThisDevice
            text: root.attachmentPaths.length > 0
                  ? i18n("This message and its attachments will be encrypted and signed on this computer with your own key.")
                  : i18n("This message will be encrypted and signed on this computer with your own key.")
            color: Theme.ink
            font.family: Theme.fontUi
            font.pixelSize: Theme.fontSender
            wrapMode: Text.WordWrap
        }

        Text {
            objectName: "missingSentCopyNotice"
            Layout.fillWidth: true
            textFormat: Text.PlainText
            // The message went out; the outbox will not have it. Said plainly
            // rather than logged, because the user cannot discover it any
            // other way.
            visible: MailApp.lastSendMissingSentCopy
            text: i18n("Sent. A copy could not be saved to your Sent folder, because it can only be stored encrypted to your own key.")
            color: Theme.ink
            font.family: Theme.fontUi
            font.pixelSize: Theme.fontSender
            wrapMode: Text.WordWrap
        }

        RowLayout {
            objectName: "composeNotice"
            Layout.fillWidth: true
            visible: root.notice !== ""
            spacing: 8
            // Announced on open: something the user expects is not in the draft.
            Accessible.role: Accessible.AlertMessage
            Accessible.name: root.notice
            Text {
                Layout.fillWidth: true
                textFormat: Text.PlainText
                text: root.notice
                color: Theme.warning
                font.family: Theme.fontUi
                font.pixelSize: Theme.fontSender
                wrapMode: Text.WordWrap
            }
            IconButton {
                icon: "close"
                tooltip: i18n("Dismiss")
                onClicked: root.notice = ""
            }
        }

        ColumnLayout {
            objectName: "draftEncryptionBlocked"
            Layout.fillWidth: true
            visible: root.draftEncryptionBlocked
            spacing: 6
            Accessible.role: Accessible.AlertMessage
            Accessible.name: draftEncryptionText.text

            Text {
                id: draftEncryptionText
                Layout.fillWidth: true
                textFormat: Text.PlainText
                text: i18n("This draft can't be saved encrypted until you set up a key in webmail, so nothing was saved to Drafts. Your message is still here. To save it readable, turn off Encrypt.")
                color: Theme.danger
                font.family: Theme.fontUi
                font.pixelSize: Theme.fontSender
                wrapMode: Text.WordWrap
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                GhostButton {
                    objectName: "draftSetUpKey"
                    text: i18n("Set up a key")
                    // Empty when the pairing is not https: nothing to open.
                    visible: String(MailApp.keySetupUrl()) !== ""
                    onClicked: Qt.openUrlExternally(MailApp.keySetupUrl())
                }
                GhostButton {
                    objectName: "draftTurnOffEncrypt"
                    text: i18n("Turn off Encrypt")
                    onClicked: encryptToggle.checked = false
                }
                Item { Layout.fillWidth: true }
            }
        }

        ErrorLine {
            Layout.fillWidth: true
            visible: !root.sendInTopBar && root.errorText !== ""
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Text {
                // This instance's own send, NOT MailApp.isBusy. That property
                // is singleton-wide, and now that the inbox refresh is
                // asynchronous too it goes true for reasons that have nothing
                // to do with this composer -- which would both show "Sending…"
                // over a message nobody sent and disable Send below.
                visible: root.sendInFlight
                text: i18n("Sending…")
                color: Theme.ink
                font.family: Theme.fontUi
                font.pixelSize: Theme.fontPreview
            }
            Item { Layout.fillWidth: true }
            GhostButton {
                text: i18n("Save draft")
                enabled: !root.sendInFlight && !root.draftInFlight
                onClicked: root.trySaveDraft()
            }
            GhostButton {
                objectName: "sendLaterButton"
                text: i18n("Send later")
                // Not where Send itself would only hand off to webmail.
                visible: !MailApp.pgpHandoffToWebmail || MailApp.pgpCanSendFromThisDevice
                enabled: !root.sendInFlight && !root.draftInFlight
                onClicked: sendLaterDialog.open()
            }
            PrimaryButton {
                objectName: "sendButton"
                visible: !root.sendInTopBar
                text: i18n("Send")
                enabled: root.canSend
                onClicked: root.trySend()
            }
        }
    }
    }

    FileDialog {
        id: fileDialog
        title: i18n("Attach files")
        fileMode: FileDialog.OpenFiles
        onAccepted: {
            const paths = []
            for (let i = 0; i < selectedFiles.length; i++)
                paths.push(root.urlToLocalPath(selectedFiles[i]))
            root.attachmentPaths = root.attachmentPaths.concat(paths)
        }
    }

    // Compose autocomplete (ContactAutocomplete.md) -- one shared dropdown
    // repositioned under whichever TokenField is currently active (see
    // onFieldQueryChanged/repositionDropdown above), plus the address-book
    // picker and the duplicate-rejection toast. All three are top-level
    // overlay children of `root`, not the ColumnLayout, so they float above
    // the form instead of taking up layout space.
    AutocompleteDropdown {
        id: autocompleteDropdown
        objectName: "autocompleteDropdown"
        z: 10
        onItemChosen: (email) => {
            if (root.activeField)
                root.activeField.acceptSuggestion(email)
            autocompleteDropdown.close()
        }
    }

    AddressBookPickerDialog {
        id: addressBookPicker
        z: 20
        toTokens: toField.tokens
        ccTokens: ccField.tokens
        bccTokens: bccField.tokens
        onContactPicked: (email, target) => root.targetField(target).addToken(email)
    }

    // Debounces the recipient key preflight so typing an address doesn't fire
    // one request per keystroke. Restarted by recipientsSnapshot changes and by
    // switching Encrypt on.
    Timer {
        id: preflightTimer
        interval: 500
        onTriggered: MailApp.preflightRecipients(toField.joinedText, ccField.joinedText,
                                                  bccField.joinedText)
    }

    SendLaterDialog {
        id: sendLaterDialog
        z: 40
        onChosen: function (atMs) { root.trySend(atMs) }
    }

    // Android #178. Confirming runs trySend again, so the body and recipients
    // are read afresh and a scheduled send keeps its time.
    ConfirmDialog {
        id: emptySubjectDialog
        objectName: "emptySubjectDialog"
        z: 40
        property var sendAt: 0
        title: i18n("Send without a subject?")
        acceptText: i18n("Send")
        rejectText: i18n("Add subject")
        onAccepted: root.trySend(emptySubjectDialog.sendAt, true)
        // Not under the lock: focus behind the gate would take keystrokes.
        onRejected: if (!AppLock.locked) subjectField.forceActiveFocus()
    }

    PickupFallbackDialog {
        id: pickupFallbackDialog
        z: 40
        onConfirmed: function (token) {
            // Re-sends the exact payload the server refused, with the opt-in
            // set. Nothing is rebuilt here on purpose -- MailController holds
            // the original request so the confirmed send is byte-identical.
            // The token proves that request is still the one it refused, and
            // the confirmed re-send keeps it -- it is the same logical send,
            // so this instance stays the one waiting on it. A 0 back means
            // the pending send was already replaced or resolved and nothing
            // was dispatched.
            root.awaitingPickupConfirmation = false
            root.mySendToken = MailApp.confirmPickupFallbackSend(token)
        }
        onCancelled: {
            // Releases the token too. Without that this composer's Send would
            // stay disabled for the rest of its life, because sendCompleted
            // for the refusal deliberately left it set.
            root.awaitingPickupConfirmation = false
            MailApp.discardPendingSend(root.mySendToken)
            root.mySendToken = 0
        }
    }

    // A message id names a row in ONE account's mailbox; after a re-pair it
    // could name an unrelated message in the next one.
    Connections {
        target: Pairing
        function onPairingChanged() { root.replyTo = {} }
    }

    Connections {
        target: MailApp

        // The relay refused an encrypted send because at least one recipient has
        // no usable key. Nothing was delivered, so confirming is safe and cannot
        // duplicate the message.
        //
        // The guard is load-bearing, not defensive: without it every live
        // Compose opens this dialog naming the sending window's addresses, and
        // a confirmation given in the wrong window would send the OTHER
        // window's message while destroying this one's unsent draft.
        function onPickupFallbackRequired(token, recipients) {
            if (token !== root.mySendToken)
                return
            root.awaitingPickupConfirmation = true
            pickupFallbackDialog.open(token, recipients)
        }

        // Terminal outcome of this instance's send.
        //
        // This fires for the pickup-fallback refusal too, with ok false, and
        // immediately after pickupFallbackRequired. The token must NOT be
        // released in that case: the dialog is still waiting on it, and a
        // cleared token would make the user's confirmation arrive looking
        // like somebody else's send. Hence the explicit flag rather than
        // testing the popup's visibility, which depends on when Popup.open()
        // takes effect.
        function onSendCompleted(token, ok) {
            if (token !== root.mySendToken)
                return
            if (!root.awaitingPickupConfirmation)
                root.mySendToken = 0
            if (ok)
                root.sendSucceeded()
        }

        // Nothing was sent; lastError says so. The next Send goes unthreaded.
        function onReplyThreadingRefused(token) {
            if (token === root.mySendToken)
                root.replyTo = {}
        }

        // Precedes draftSaveCompleted(token, false), which releases the token.
        function onDraftEncryptionUnavailable(token) {
            if (token === root.myDraftToken)
                root.draftEncryptionBlocked = true
        }

        function onDraftSaveCompleted(token, ok) {
            if (token !== root.myDraftToken)
                return
            root.myDraftToken = 0
            const after = root.afterDraftSaved
            root.afterDraftSaved = null
            if (!ok) {
                if (after && after.failed)
                    after.failed()
                return // MailApp.lastError carries the reason
            }
            if (after) {
                // Edited while the save was out: leaving would lose that. A
                // typed address counts, and every field is read after the
                // body, so nothing changed during that read is missed either.
                const saved = root.savedSnapshot
                bodyEditor.requestSendableHtml(function (result) {
                    toField.commitInputAsToken()
                    ccField.commitInputAsToken()
                    bccField.commitInputAsToken()
                    if (saved.to === toField.joinedText && saved.cc === ccField.joinedText
                            && saved.bcc === bccField.joinedText && saved.subject === subjectField.text
                            && saved.paths === root.attachmentPaths.join("\n") && result.html === saved.html) {
                        after.done()
                        return
                    }
                    toast.show(i18n("Draft saved. You changed the message since, so it is still open."))
                    if (after.failed)
                        after.failed()
                })
                return
            }
            // Acknowledge in place: this component already owns a Toast for
            // its other inline feedback, and the composer stays open so there
            // is no navigation change to signal a save happened.
            toast.show(root.draftHandoffToWebmail
                ? i18n("Saved to Drafts — continue in your browser")
                : i18n("Draft saved"))
            if (!root.draftHandoffToWebmail)
                root.draftSaved()
        }

        // No onSendWarning here on purpose. A warning only ever accompanies a
        // SUCCESSFUL send, and the hosts answer sendSucceeded() by destroying
        // this component -- so a notice shown here would die in the same turn
        // it appeared. AppShell.qml own that sink.
    }

    Toast {
        id: toast
        z: 30
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 16
        anchors.horizontalCenter: parent.horizontalCenter
    }
}
