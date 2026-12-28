import QtQuick
import QtTest
import com.kysecurity.mail 1.0

// To, Cc and Bcc in the real composer: Tab, Enter and comma add the address
// that was typed, and each field has its own suggestions. Here, not in
// tests/shell: the composer's editor starts WebEngine.
TestCase {
    id: testCase
    name: "RecipientFields"
    when: windowShown

    property var shell: null
    property var list: null
    readonly property var fields: ["toField", "ccField", "bccField"]
    readonly property var keys: [{key: Qt.Key_Return, name: "Return"}, {key: Qt.Key_Enter, name: "Enter"},
                                 {key: Qt.Key_Tab, name: "Tab"}, {key: Qt.Key_Comma, name: "comma"}]

    function initTestCase() {
        const component = Qt.createComponent("qrc:/qml/AppShell.qml")
        compare(component.status, Component.Ready, component.errorString())
        shell = component.createObject(null, {width: 1000, height: 1000})
        shell.show()
        waitForRendering(shell.contentItem)
    }

    function cleanupTestCase() {
        ContactsApp.people = null
        shell.destroy()
    }

    function init() {
        AppLock.locked = false
        ContactsApp.people = [{name: "Joann", email: "joann@x.test"}, {name: "Ann Lee", email: "ann.lee@work.test"},
                              {name: "Ann Lee", email: "Second@Home.test"}, {name: "Joe", email: "joe@y.test"},
                              {name: "Beside", email: "besecond@home.test"}]
        openComposer("", "", "")
    }

    function openComposer(to, subject, body) {
        shell.detailMode = "empty"
        tryVerify(() => !findChild(shell.contentItem, "composePage")) // the last test's is deleted later
        shell.openCompose(to, subject, body)
        list = findChild(shell.contentItem, "autocompleteDropdown")
        verify(list)
    }

    // A message that may be sent: the editor has loaded, and there is an attachment instead of a text.
    function openSendable(to) {
        openComposer(to, "Hi", "")
        page().attachmentPaths = ["/tmp/a.txt"]
        const editor = webView(page())
        verify(editor)
        tryVerify(() => editor.loadProgress === 100 && !editor.loading, 10000)
    }
    function webView(item) {
        if (item.loadProgress !== undefined)
            return item
        for (const child of item.children) {
            const found = webView(child)
            if (found)
                return found
        }
        return null
    }

    function page() { return findChild(shell.contentItem, "composePage") }
    function field(name) { return findChild(shell.contentItem, name) }
    function input(name) { return findChild(field(name), "recipientInput") }
    function type(name, text) {
        input(name).forceActiveFocus()
        input(name).text = ""
        for (let i = 0; i < text.length; i++)
            keyClick(text[i])
        compare(input(name).text, text)
    }
    function names(name) { return field(name).joinedText }
    function row(index) { return findChild(list, "suggestion" + index) }

    function everyFieldAndKey() {
        const rows = []
        for (const f of fields)
            for (const k of keys)
                rows.push({tag: f + " " + k.name, field: f, key: k.key})
        return rows
    }

    function test_a_typed_address_means_itself_data() { return everyFieldAndKey() }
    function test_a_typed_address_means_itself(data) {
        type(data.field, "ann@x.test")
        keyClick(data.key)
        compare(names(data.field), "ann@x.test")
        compare(input(data.field).text, "")
        verify(!list.visible)
    }

    function test_a_longer_address_is_offered_but_not_highlighted() {
        type("toField", "ann@x.test")
        verify(list.visible)
        compare(list.results.length, 1)
        compare(list.results[0].email, "joann@x.test")
        compare(list.currentIndex, -1)
    }

    function test_leaving_the_field_adds_a_typed_address_data() {
        return fields.map((f) => ({tag: f, field: f}))
    }
    function test_leaving_the_field_adds_a_typed_address(data) {
        type(data.field, "ann@x.test")
        findChild(shell.contentItem, "subjectField").inputField.forceActiveFocus()
        compare(names(data.field), "ann@x.test")
        verify(!list.visible)
    }

    // Case doesn't matter, and any address of the contact counts.
    function test_its_own_contact_is_the_only_suggestion_data() { return everyFieldAndKey() }
    function test_its_own_contact_is_the_only_suggestion(data) {
        type(data.field, "SECOND@home.test")
        compare(list.results.length, 1)
        compare(list.results[0].name, "Ann Lee")
        compare(list.currentIndex, 0)
        keyClick(data.key)
        compare(names(data.field), "Second@Home.test")
    }

    function test_an_arrow_key_picks_a_longer_address_data() { return everyFieldAndKey() }
    function test_an_arrow_key_picks_a_longer_address(data) {
        type(data.field, "ann@x.test")
        keyClick(Qt.Key_Down)
        compare(list.currentIndex, 0)
        keyClick(data.key)
        compare(names(data.field), "joann@x.test")
        compare(input(data.field).text, "")
    }

    // Also a complete address: the person clicked replaces it, and the press
    // doesn't reach the fields under the list.
    function test_a_click_replaces_the_typed_text_data() {
        const rows = []
        for (const f of fields)
            for (const t of ["ann@x.test", "joa"])
                rows.push({tag: f + " " + t, field: f, text: t})
        return rows
    }
    function test_a_click_replaces_the_typed_text(data) {
        type(data.field, data.text)
        waitForRendering(shell.contentItem)
        verify(row(0))
        mouseClick(row(0))
        compare(names(data.field), "joann@x.test")
        compare(input(data.field).text, "")
        verify(input(data.field).activeFocus)
        verify(!list.visible)
        for (const other of fields.filter((f) => f !== data.field))
            compare(names(other), "")
    }

    // The list lies over the Cc field: a press there is for the list alone.
    function test_a_press_over_another_field_is_for_the_list_data() { return [{tag: "mouse"}, {tag: "touch"}] }
    function test_a_press_over_another_field_is_for_the_list(data) {
        ContactsApp.people = [1, 2, 3, 4, 5].map((n) => ({name: "", email: "jo" + n + "@x.test"}))
        type("toField", "jo")
        waitForRendering(shell.contentItem)
        const cc = input("ccField")
        const at = cc.mapToItem(list, cc.width / 2, cc.height / 2)
        verify(list.contains(at))
        if (data.tag === "mouse")
            mouseClick(list, at.x, at.y)
        else
            touchEvent(list).press(0, list, at.x, at.y).commit().release(0, list, at.x, at.y).commit()
        verify(/^jo[1-5]@x\.test$/.test(names("toField")), names("toField"))
        verify(!cc.activeFocus)
        verify(input("toField").activeFocus)
        compare(names("ccField"), "")
    }

    function test_a_resting_pointer_highlights_nothing() {
        type("toField", "ann@x.test")
        waitForRendering(shell.contentItem)
        mouseMove(row(0))
        keyClick(Qt.Key_Return)
        compare(names("toField"), "ann@x.test")
    }

    function test_unfinished_text_takes_the_first_match_data() { return everyFieldAndKey() }
    function test_unfinished_text_takes_the_first_match(data) {
        type(data.field, "jo")
        compare(list.currentIndex, 0)
        keyClick(data.key)
        compare(names(data.field), "joann@x.test")
    }

    function test_escape_closes_the_list_and_keeps_the_text() {
        type("toField", "jo")
        keyClick(Qt.Key_Escape)
        verify(!list.visible)
        compare(input("toField").text, "jo")
    }

    // The list belongs to its field.
    function test_other_empty_fields_stay_empty() {
        for (const text of ["jo", "ann@x.test"]) {
            for (const k of keys) {
                type("toField", text)
                for (const other of ["ccField", "bccField"]) {
                    input(other).forceActiveFocus()
                    verify(!list.visible, "left To")
                    keyClick(k.key)
                    if (k.key !== Qt.Key_Tab)
                        verify(input(other).activeFocus)
                    compare(names(other), "", other + " " + k.name)
                }
            }
        }
        compare(names("toField"), "ann@x.test")
    }

    // Even if something kept another field's list open.
    function test_keys_never_reach_another_fields_list() {
        type("toField", "jo")
        input("ccField").forceActiveFocus()
        list.search("jo", field("toField"))
        verify(list.visible)
        keyClick(Qt.Key_Down)
        compare(list.currentIndex, 0)
        keyClick(Qt.Key_Return)
        compare(names("ccField"), "")
    }

    function test_unfinished_text_stays_and_gets_its_own_list_back() {
        type("toField", "jo")
        type("ccField", "ann")
        compare(input("toField").text, "jo")
        compare(names("toField"), "")
        input("toField").forceActiveFocus()
        verify(list.visible)
        compare(input("ccField").text, "ann")
        keyClick(Qt.Key_Return)
        compare(names("toField"), "joann@x.test")
    }

    function test_contacts_that_change_late_do_not_move_the_highlight_data() {
        return [{tag: "unfinished", text: "jo", down: 1, picked: "joe@y.test"},
                {tag: "complete", text: "ann@x.test", down: 1, picked: "joann@x.test"}]
    }
    function test_contacts_that_change_late_do_not_move_the_highlight(data) {
        type("toField", data.text)
        for (let i = 0; i < data.down; i++)
            keyClick(Qt.Key_Down)
        ContactsApp.people = [{name: "Jo Other", email: "jo.ann@x.test"}]
        wait(0)
        keyClick(Qt.Key_Return)
        compare(names("toField"), data.picked)
    }

    function test_the_next_letter_ends_a_pick() {
        type("toField", "ann@x.tes")
        keyClick(Qt.Key_Down)
        keyClick("t")
        compare(list.currentIndex, -1)
        keyClick(Qt.Key_Return)
        compare(names("toField"), "ann@x.test")
    }

    // Send adds what is typed, never a suggestion, and refuses what can't be one.
    function test_send_adds_the_typed_address_data() { return fields.map((f) => ({tag: f, field: f})) }
    function test_send_adds_the_typed_address(data) {
        openSendable("someone@example.com")
        type(data.field, "ann@x.test")
        const before = MailApp.sends
        findChild(shell.contentItem, "sendButton").clicked()
        tryVerify(() => MailApp.sends === before + 1)
        compare(MailApp.lastSend[fields.indexOf(data.field)],
                data.field === "toField" ? "someone@example.com, ann@x.test" : "ann@x.test")
    }

    function test_send_refuses_unfinished_text_data() { return fields.map((f) => ({tag: f, field: f})) }
    function test_send_refuses_unfinished_text(data) {
        openSendable("someone@example.com")
        type(data.field, "jo")
        const before = MailApp.sends
        findChild(shell.contentItem, "sendButton").clicked()
        verify(page().validationError.indexOf("\"jo\"") !== -1)
        wait(300) // the editor's text is read asynchronously
        compare(MailApp.sends, before)
        verify(names(data.field).indexOf("joann") === -1)
    }

    // Pasted as one entry; the relay reads these.
    function test_send_takes_a_pasted_name_or_list() {
        for (const text of ["Ann Lee <ann@x.test>", "ann@x.test, joe@y.test", "ann@localhost"]) {
            openSendable("")
            input("toField").forceActiveFocus()
            input("toField").text = text
            const before = MailApp.sends
            findChild(shell.contentItem, "sendButton").clicked()
            tryVerify(() => MailApp.sends === before + 1, 5000, text)
            compare(MailApp.lastSend[0], text)
        }
    }

    // Another window in front is not leaving the field.
    function test_switching_windows_adds_nothing() {
        type("toField", "ann@x.te")
        const other = Qt.createQmlObject("import QtQuick; Window { width: 50; height: 50; visible: true }", testCase)
        other.requestActivate()
        tryVerify(() => !shell.active)
        compare(names("toField"), "")
        compare(input("toField").text, "ann@x.te")
        other.destroy()
        shell.requestActivate()
        tryVerify(() => shell.active)
    }
}
