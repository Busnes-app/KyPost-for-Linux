import QtQuick
import QtTest
import com.kysecurity.mail 1.0
import "qrc:/qml" as Shell

// Phosh and Plasma Mobile shorten the window when the on-screen keyboard
// opens. The field being typed in must still be on screen.
TestCase {
    id: testCase
    name: "ShellKeyboard"
    when: windowShown
    width: 100
    height: 100

    property var shell: null

    Component { id: shellComponent; Shell.AppShell {} }

    function initTestCase() {
        shell = shellComponent.createObject(null, { width: 360, height: 720 })
        verify(shell !== null)
        shell.width = 360
        shell.height = 720
        tryCompare(shell, "active", true)
    }
    function cleanupTestCase() { shell.destroy() }

    // The last text field of the new-contact form, i.e. the furthest down.
    function lastField(item, best) {
        if (item.visible === false)
            return best
        if (item.cursorRectangle !== undefined && item.enabled && !item.readOnly)
            best = item
        for (let i = 0; i < item.children.length; ++i)
            best = lastField(item.children[i], best)
        return best
    }

    function test_focused_field_stays_above_the_keyboard() {
        shell.navigate("contacts")
        shell.selectContact("")
        const pane = findChild(shell, "detailPane")
        tryCompare(pane, "visible", true)
        wait(50)
        const field = lastField(pane, null)
        verify(field !== null)
        field.forceActiveFocus()
        tryVerify(() => bottomOf(field) <= 720)
        shell.height = 420
        tryCompare(shell, "height", 420)
        tryVerify(() => bottomOf(field) <= 420, 2000, "cursor at " + bottomOf(field))
        verify(field.mapToItem(null, field.cursorRectangle).y >= 0)
        shell.height = 720
    }

    function bottomOf(field) {
        const r = field.mapToItem(null, field.cursorRectangle)
        return r.y + r.height
    }
}
