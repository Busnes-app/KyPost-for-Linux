import QtQuick
import com.kysecurity.mail 1.0

// Every screen of AppShell.qml. Names that match an Android store shot are
// paired with it in scripts/screenshots-compare.py.
QtObject {
    function reset(root) {
        root.closeDetail() // drops a composer unasked, so its discard prompt never covers the next screen
        const prompt = findItem(root, function (it) { return it.objectName === "leaveComposeDialog" })
        if (prompt) prompt.reject()
        AppLock.locked = false; Mfa.open = false; MailApp.empty = false; MailApp.isBusy = false
        MailApp.lastError = ""; MailApp.clearSearch(); root.searchOpen = false
        ContactsApp.empty = false; ContactsApp.reload()
        Pairing.pairingState = "idle"; Pairing.isPaired = true; Pairing.pairingError = ""
        Invites.confirmation = ({}); MailApp.metadataRow = null
        Invites.states = ({"7": {answerable: true, sending: false, message: ""}})
        root.closeOverlays(); root.selectFolder("INBOX"); root.navigate("inbox")
    }
    function inviteCard() {
        return {token: 7, eyebrow: "Calendar invite · REQUEST", title: "Saturday hike: Eagle Peak loop",
                details: ["Sat 31/10/2026 07:30 – 13:00", "Where: Eagle Peak trailhead", "Organizer: maya.chen@example.com"],
                notices: [], offersRsvp: true}
    }
    function findItem(item, match) {
        if (match(item))
            return item
        const kids = item.contentItem ? [item.contentItem] : (item.children || [])
        for (let i = 0; i < kids.length; ++i) {
            const found = findItem(kids[i], match)
            if (found) return found
        }
        return null
    }
    function findReader(item, id) {
        return findItem(item, function (it) { return it.replyQuote !== undefined && it.messageId === id })
    }
    // The Krotri build's second choice, with an address opened. Popups hang off
    // the window's root item, above the shell's own content.
    function typeServer(root, address) {
        Pairing.isPaired = false
        root.openPairing()
        if (brandPairingPage === "")
            return
        let top = root.contentItem
        while (top.parent)
            top = top.parent
        const named = function (name) { return findItem(top, function (it) { return it.objectName === name }) }
        if (!named("serverField").visible)
            named("toggleSelfHosted").clicked()
        named("serverField").text = address
        named("openServer").clicked()
    }
    property var screens: [
        {name: "inbox-all", setup: function (root) {}},
        {name: "inbox-primary", setup: function (root) { MailApp.selectKeyword("Primary") }},
        {name: "inbox-selected", wait: 1800, setup: function (root) { root.selectEmail("<playshot-0@kypost-demo.local>", "INBOX") }},
        {name: "folders", setup: function (root) { root.openFolders() }},
        {name: "folder-sent", setup: function (root) { root.selectFolder("Sent") }},
        {name: "email-detail", wait: 1800, setup: function (root) { root.selectEmail("<playshot-1@kypost-demo.local>", "INBOX") }},
        // A calendar invite, as Invites.inviteLoaded hands it to the reader.
        {name: "email-invite", wait: 1800, setup: function (root) {
            const id = "<playshot-1@kypost-demo.local>"
            root.selectEmail(id, "INBOX")
            findReader(root, id).invite = inviteCard()
        }},
        {name: "rsvp-confirm", wait: 1800, setup: function (root) {
            const id = "<playshot-1@kypost-demo.local>"
            root.selectEmail(id, "INBOX")
            findReader(root, id).invite = inviteCard()
            Invites.confirmation = {token: 7, title: "Send RSVP unencrypted?", sendLabel: "Send unencrypted",
                text: "Krotri Calendar is not in use for this mailbox, so your answer goes to maya.chen@example.com as an "
                    + "unencrypted, unsigned email.\n\nReply \"Accepted\" as sam@kypost-demo.local. The organizer's "
                    + "calendar can't read an encrypted reply. The reply carries your answer, your address and the "
                    + "event's ID."}
        }},
        // KyPost-Server #606's card states: answered through KyCalendar, an
        // update to an answered invite with a meeting link, a cancellation.
        {name: "invite-answered", wait: 1800, setup: function (root) {
            const id = "<playshot-1@kypost-demo.local>"
            root.selectEmail(id, "INBOX")
            findReader(root, id).invite = inviteCard()
            Invites.states = {"7": {answerable: false, sending: false, message: "Answered through Krotri Calendar."}}
        }},
        {name: "invite-update", wait: 1800, setup: function (root) {
            const id = "<playshot-1@kypost-demo.local>"
            root.selectEmail(id, "INBOX")
            findReader(root, id).invite = Object.assign(inviteCard(), {
                notices: ["Changed since you answered: time and place. You had accepted; answer again."],
                joinUrl: "https://meet.example.com/j/eagle-peak", joinHost: "meet.example.com"})
        }},
        {name: "invite-cancelled", wait: 1800, setup: function (root) {
            const id = "<playshot-1@kypost-demo.local>"
            root.selectEmail(id, "INBOX")
            findReader(root, id).invite = Object.assign(inviteCard(), {
                eyebrow: "Calendar invite · CANCEL", cancelled: true, offersRsvp: false})
        }},
        {name: "compose", setup: function (root) { root.openCompose("Maya Chen <maya.chen@example.com>", "Re: Saturday hike", "Count me in! I will bring the trail mix and an extra headlamp.<br><br>See you at 7:30.<br><br>Sam", ({})) }},
        // The reader's own Reply: the composer opens on the quoted body.
        {name: "reply", wait: 1800, setup: function (root) {
            const id = "<playshot-1@kypost-demo.local>"
            root.selectEmail(id, "INBOX")
            const detail = findReader(root, id)
            root.openCompose(detail.extractAddress(detail.email.sender), detail.withPrefix(detail.email.subject, "Re:"),
                             detail.replyQuote(), detail.replyReference())
        }},
        // Reply on client-protected mail is refused in the reader, not composed.
        // A body longer than the pane: the reason shows by the buttons anyway.
        {name: "reply-protected", wait: 1800, setup: function (root) {
            const id = "<protected-long@kypost-demo.local>"
            const para = "Thanks for pulling this together. Let's move the self-hosted backup work up to October; "
                + "it unblocks the migration, and the mobile release can slip a week if QA needs it."
            MailApp.metadataRow = {messageId: id, folder: "INBOX", subject: "Q4 roadmap (encrypted)",
                sender: "Jordan Ellis <jordan@northwind.example>", sentTo: "Sam Rivera <sam@kypost-demo.local>", cc: "",
                body: Array(40).fill(para).join("\n\n"), bodyMode: "plain", status: "read", searchOnly: false,
                bodyPending: false, pgpState: 1, canDecryptHere: true, atUtc: new Date().toISOString(),
                pgpBannerTitle: "Encrypted message", pgpBannerBody: "Decrypt it with your key to read it."}
            root.selectEmail(id, "INBOX")
            const detail = findReader(root, id)
            findItem(detail, function (item) { return item.objectName === "replyButton" }).clicked()
            if (root.detailMode === "compose")
                throw new Error("a protected Reply opened the composer")
            if (!detail.replyRefused)
                throw new Error("the refusal was not shown")
        }},
        // A forward that could not carry everything says so until dismissed.
        {name: "forward-notice", setup: function (root) {
            root.openRestoredDraft({ token: "fwd", subject: "Fwd: Q4 roadmap draft", forwarded: true,
                body: "<br><br><div>---------- Forwarded message ----------</div><div>From: Jordan Ellis</div><div>Subject: Q4 roadmap draft</div><br>Thanks for pulling this together.",
                paths: ["kypost-draft:0"], names: { "kypost-draft:0": "roadmap.pdf" },
                notice: "1 attachment is too large to forward and is not included." })
        }},
        {name: "compose-empty", setup: function (root) { root.navigate("compose") }},
        {name: "contacts-list", setup: function (root) { root.navigate("contacts") }},
        {name: "contact-detail", setup: function (root) { root.navigate("contacts"); root.selectContact("c4") }},
        {name: "contact-new", setup: function (root) { root.navigate("contacts"); root.selectContact("") }},
        {name: "contacts-empty", setup: function (root) { ContactsApp.empty = true; ContactsApp.reload(); root.navigate("contacts") }},
        {name: "settings", setup: function (root) { root.navigate("settings") }},
        {name: "settings-connection", setup: function (root) { root.openSettingsPane(0) }},
        {name: "settings-appearance", setup: function (root) { root.openSettingsPane(1) }},
        {name: "settings-keywords", setup: function (root) { root.openSettingsPane(2) }},
        {name: "settings-contacts", setup: function (root) { root.openSettingsPane(3) }},
        {name: "settings-notifications", setup: function (root) { root.openSettingsPane(4) }},
        {name: "settings-general", setup: function (root) { root.openSettingsPane(5) }},
        {name: "settings-security", setup: function (root) { root.openSettingsPane(6) }},
        {name: "scheduled", setup: function (root) { root.openScheduled() }},
        {name: "search", setup: function (root) { root.searchOpen = true; MailApp.setSearchQuery("roadmap") }},
        {name: "mfa-approval", setup: function (root) { Mfa.open = true }},
        {name: "pgp-my-qr", setup: function (root) { root.openPgpMyQrCode() }},
        {name: "pgp-scan", setup: function (root) { root.openPgpScan() }},
        {name: "pairing", setup: function (root) { Pairing.isPaired = false; root.openPairing() }},
        {name: "pairing-confirm", setup: function (root) { Pairing.pairingState = "confirm" }},
        {name: "pairing-approval", setup: function (root) {
            Pairing.isPaired = false; root.openPairing(); Pairing.pairingState = "approval" }},
        {name: "pairing-not-approved", setup: function (root) {
            Pairing.isPaired = false; root.openPairing()
            Pairing.pairingError = "Not approved: denied or timed out. Scan a new code." }},
        // Last of the pairing screens: the page stays on its self-hosted form.
        {name: "pairing-self-hosted", setup: function (root) { typeServer(root, "mail.example.com") }},
        {name: "pairing-hosted-refused", setup: function (root) { typeServer(root, "mail.krotri.app") }},
        {name: "discard-draft", setup: function (root) {
            root.openCompose("Maya Chen <maya.chen@example.com>", "Re: Saturday hike", "Count me in!", ({}))
            root.navigate("inbox") }},
        {name: "pin-prompt", setup: function (root) {
            root.openSettingsPane(6)
            findItem(root, function (it) { return typeof it.promptPin === "function" }).promptPin("changePin", "Change PIN") }},
        {name: "unlock", setup: function (root) { AppLock.locked = true }},
        {name: "inbox-empty", setup: function (root) { MailApp.empty = true; MailApp.reload() }},
        {name: "inbox-loading", setup: function (root) { MailApp.isBusy = true }},
        {name: "inbox-error", setup: function (root) { MailApp.lastError = "Could not reach relay.kypost-demo.local" }},
    ]
}
