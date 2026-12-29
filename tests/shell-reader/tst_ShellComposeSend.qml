import QtQuick
import QtTest
import com.kysecurity.mail 1.0

// Phones have Send in the top bar, on screen with the keyboard open; the
// desktop has it under the message. Here, not in tests/shell: the composer's
// editor starts WebEngine.
TestCase {
    name: "ShellComposeSend"
    when: windowShown

    property var shell: null

    function open(mobile, width, height) {
        General.isDesktopMode = !mobile
        const component = Qt.createComponent("qrc:/qml/AppShell.qml")
        compare(component.status, Component.Ready, component.errorString())
        shell = component.createObject(null, {width: width, height: height})
        shell.width = width
        shell.height = height
        shell.show()
        waitForRendering(shell.contentItem)
        shell.openCompose("", "Hello", "")
        compare(shell.detailMode, "compose")
        const loader = findChild(shell.contentItem, "sendButton")
        verify(loader !== null)
    }

    function cleanup() {
        shell.destroy()
        shell = null
        General.isDesktopMode = true
        MailApp.lastError = ""
        ContactsApp.people = null
    }

    // 360x420 is a 360x720 phone with its keyboard open.
    function test_phone_send_stays_above_the_keyboard_data() {
        return [{tag: "portrait", w: 360, h: 720}, {tag: "keyboard", w: 360, h: 420},
                {tag: "landscape keyboard", w: 720, h: 200}]
    }
    function test_phone_send_stays_above_the_keyboard(data) {
        open(true, data.w, data.h)
        compare(findChild(shell.contentItem, "sendButton").visible, false)
        const send = findChild(shell.contentItem, "composeSend")
        compare(send.visible, true)
        verify(send.height >= 44)
        const corner = send.mapToItem(null, send.width, send.height)
        verify(corner.x <= data.w && corner.y <= data.h, corner)

        // No recipient: refused, and the reason is on screen as well.
        const before = MailApp.sends
        send.clicked()
        const error = findChild(shell.contentItem, "composeTopError")
        tryCompare(error, "visible", true)
        verify(error.mapToItem(null, 0, error.height).y <= data.h)
        compare(MailApp.sends, before)
    }

    function test_phone_send_sends_once() {
        open(true, 360, 720)
        shell.detailMode = "empty"
        shell.openCompose("someone@example.com", "Hello", "Hi")
        const send = findChild(shell.contentItem, "composeSend")
        const before = MailApp.sends
        // The editor loads by itself: until it has the text, Send is refused.
        tryVerify(() => {
            if (MailApp.sends === before)
                send.clicked()
            return MailApp.sends > before
        })
        tryCompare(send, "enabled", false) // while it is going out
        wait(100)
        compare(MailApp.sends, before + 1)
        MailApp.sendCompleted(MailApp.sends, false)
        tryCompare(send, "enabled", true)
    }

    // The top bar's Send follows the recipient rules too: unfinished text is
    // named and stays, a complete address goes out as typed although the open
    // list suggests a longer one.
    function test_phone_send_adds_the_typed_recipient() {
        open(true, 360, 420)
        ContactsApp.people = [{name: "Joann", email: "joann@x.test"}]
        shell.detailMode = "empty"
        tryVerify(() => !findChild(shell.contentItem, "composePage")) // the first one is deleted later
        shell.openCompose("", "Hello", "Hi")
        const send = findChild(shell.contentItem, "composeSend")
        const to = findChild(shell.contentItem, "toField")
        const input = findChild(to, "recipientInput")
        input.forceActiveFocus()
        // Clicked by position: wait for the bar to lay the button out at its right end.
        tryVerify(() => send.mapToItem(null, send.width, 0).x > shell.width - 40)

        let before = MailApp.sends
        input.text = "ann"
        mouseClick(send)
        const error = findChild(shell.contentItem, "composeTopError")
        tryCompare(error, "visible", true)
        verify(error.text.indexOf("\"ann\"") >= 0, error.text)
        compare(MailApp.sends, before)

        to.removeTokenAt(0)
        input.text = "ann@x.test"
        verify(findChild(shell.contentItem, "autocompleteDropdown").visible)
        tryVerify(() => { // refused until the editor has the text
            if (MailApp.sends === before)
                mouseClick(send)
            return MailApp.sends > before
        })
        compare(to.joinedText, "ann@x.test")
        verify(MailApp.lastSend.indexOf("ann@x.test") >= 0, MailApp.lastSend)
        MailApp.sendCompleted(MailApp.sends, false)
    }

    function test_desktop_keeps_send_under_the_message() {
        open(false, 1280, 800)
        compare(findChild(shell.contentItem, "sendButton").visible, true)
        compare(findChild(shell.contentItem, "composeSend").visible, false)
        compare(findChild(shell.contentItem, "composeSendWide").visible, false)
    }

    // The drawer says which server the folders are on.
    function test_drawer_names_the_server() {
        open(false, 1280, 800)
        shell.openFolders()
        const server = findChild(shell, "drawerServer")
        tryCompare(server, "visible", true)
        compare(server.text, Pairing.pairedServerHost)
    }
}
