import QtQuick
import QtTest
import org.kde.kirigami as Kirigami
import "qrc:/qml/components" as Components

// Phone-width layout and theming of the mobile root's building blocks.
TestCase {
    name: "MobileFit"
    when: windowShown
    visible: true
    width: 360
    height: 200

    Components.IconButton { id: iconButton; icon: "view-refresh"; tooltip: "Refresh" }
    Components.GhostButton { id: ghost; width: 120; text: "Folder: A very long archive subfolder name" }
    Components.ThemedPage { id: page; width: 200; height: 100 }

    Item {
        id: phone
        width: 360
        height: 720
        Components.ConfirmDialog {
            id: threeButtons
            title: "Discard this message?"
            message: "It has not been sent. Save it to Drafts to finish it later."
            acceptText: "Save draft"
            alternateText: "Discard"
            rejectText: "Keep writing"
        }
        Components.ConfirmDialog {
            id: twoButtons
            title: "Delete?"
            message: "This cannot be undone. ".repeat(20)
            acceptText: "Delete"
        }
        Components.TokenField { id: recipients; width: 190 }
    }

    // Every button sits inside its panel, whole, with room to spare.
    function verifyInside(dialog, name) {
        const button = findChild(dialog, name)
        let panel = button
        while (panel.parent !== dialog)
            panel = panel.parent
        // Layouts settle on the next frame.
        tryVerify(() => button.mapToItem(panel, button.width, 0).x <= panel.width)
        const box = button.mapToItem(panel, 0, 0, button.width, button.height)
        verify(box.x >= 0 && box.x + box.width <= panel.width, name + " spans " + box.x + " to " + (box.x + box.width) + " of " + panel.width)
        verify(button.width >= button.implicitWidth, name + " is squeezed")
        verify(panel.height <= dialog.height)
    }

    function test_three_button_dialog_fits_a_phone() {
        threeButtons.open()
        for (const name of ["confirmDialogReject", "confirmDialogAlternate", "confirmDialogAccept"])
            verifyInside(threeButtons, name)
        threeButtons.reject()
    }

    // A phone on its side: the text is taller than the screen, so the dialog
    // scrolls and its buttons can still be reached.
    function test_long_dialog_scrolls_on_a_short_screen() {
        phone.height = 200
        twoButtons.open()
        const accept = findChild(twoButtons, "confirmDialogAccept")
        verifyInside(twoButtons, "confirmDialogAccept")
        let flick = accept
        while (flick && flick.contentY === undefined)
            flick = flick.parent
        verify(flick !== null)
        tryVerify(() => flick.contentHeight > flick.height)
        flick.contentY = flick.contentHeight - flick.height
        const bottom = accept.mapToItem(twoButtons, 0, accept.height).y
        verify(bottom <= twoButtons.height, "bottom at " + bottom)
        twoButtons.reject()
        phone.height = 720
    }

    function test_long_recipient_stays_inside_its_field() {
        recipients.addToken("a.very.long.mailbox.name@subdomain.example.com")
        let chip = null
        tryVerify(() => {
            const flow = recipients.children[1]
            chip = flow.children[0]
            return chip && chip.width > 0
        })
        verify(chip.mapToItem(recipients, chip.width, 0).x <= recipients.width)
    }

    function read(path) {
        var source = new XMLHttpRequest()
        source.open("GET", path, false)
        source.send()
        compare(source.status, 200, path)
        return source.responseText
    }

    function test_icon_button_is_named_for_screen_readers() {
        compare(iconButton.Accessible.role, Accessible.Button)
        compare(iconButton.Accessible.name, "Refresh")
    }

    function test_ghost_button_label_elides_inside_its_width() {
        var label = null
        for (var i = 0; i < ghost.children.length; ++i)
            if (ghost.children[i].elide !== undefined)
                label = ghost.children[i]
        verify(label !== null)
        verify(ghost.implicitWidth > ghost.width)
        compare(label.width, ghost.width - ghost.horizontalPadding * 2)
        verify(label.truncated)
    }

    // FakeTheme paints every role #202020, which no platform palette uses.
    function test_themed_page_paints_the_app_theme() {
        compare(page.background.color, Qt.color("#202020"))
        compare(page.Kirigami.Theme.backgroundColor, Qt.color("#202020"))
        compare(page.Kirigami.Theme.textColor, Qt.color("#202020"))
    }

    function test_shell_draws_its_own_header_and_icon_actions() {
        var text = read("qrc:/qml/AppShell.qml")
        compare(text.indexOf("Kirigami.Page {"), -1)
        verify(text.indexOf("pageStack.globalToolBar.style: Kirigami.ApplicationHeaderStyle.None") !== -1)
        verify(text.indexOf('text: i18n("Refresh")') === -1)
        verify(text.indexOf('tooltip: i18n("Refresh")') !== -1)
    }
}
