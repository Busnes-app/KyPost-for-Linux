import QtQuick
import com.kysecurity.mail 1.0
import "../utils/format.js" as Format

// Compose autocomplete (ContactAutocomplete.md): a floating result list below
// the currently-active TokenField, driven by ContactsApp.searchContacts().
// One shared instance lives in Compose.qml, repositioned under whichever
// TokenField last raised queryChanged -- see TokenField.qml's `dropdown`
// duck-typed contract (visible, owner, moveSelectionUp()/moveSelectionDown()/
// currentSelection()/close()) for how keyboard nav reaches this component.
//
// Judgment call: plain Item/Rectangle, not QtQuick.Controls' Popup -- every
// other component in this directory (EmptyState/StatusBadge/PillTab) is a
// plain themed Rectangle, and Popup's modal/overlay/focus-stealing semantics
// are more than a lightweight inline dropdown needs.
//
// Judgment call: doesn't reuse EmptyState.qml for the "no contacts found"
// row -- that component is a large (240x160, dashed-border) full-page
// placeholder per its own doc comment, the wrong weight class for a 1-line
// dropdown affordance.
Item {
    id: root

    property string query: ""
    property bool isOpen: false
    property int currentIndex: -1
    // The TokenField this list was opened for.
    property var owner: null
    // Set by search() alone, so the list stays as it is until the text changes.
    property var results: []

    readonly property string trimmedQuery: query.trim()
    readonly property var emailPattern: /^[^\s@]+@[^\s@]+\.[^\s@]+$/ // TokenField's

    visible: root.isOpen && root.trimmedQuery.length > 0
    implicitWidth: 280
    implicitHeight: panel.implicitHeight

    signal itemChosen(string email)

    onVisibleChanged: if (!visible) currentIndex = -1

    // A complete address means itself: its own contact is the only suggestion.
    // Without one, longer addresses that contain it are listed, but none is
    // highlighted until an arrow key or a click picks it. Unfinished text
    // highlights the first match.
    function search(query, field) {
        root.owner = field
        root.query = query
        const typed = root.trimmedQuery.toLowerCase()
        const complete = root.emailPattern.test(typed)
        const found = typed === "" ? [] : ContactsApp.searchContacts(typed, complete ? 0 : 5)
        const own = found.filter((c) => c.email.trim().toLowerCase() === typed)
        root.results = own.length > 0 ? own : found.slice(0, 5)
        root.isOpen = typed !== ""
        root.currentIndex = root.results.length > 0 && (own.length > 0 || !complete) ? 0 : -1
    }
    function close() { root.isOpen = false }

    function moveSelectionUp() {
        if (root.results.length === 0)
            return
        root.currentIndex = root.currentIndex <= 0 ? root.results.length - 1 : root.currentIndex - 1
    }

    function moveSelectionDown() {
        if (root.results.length === 0)
            return
        root.currentIndex = (root.currentIndex + 1) % root.results.length
    }

    function currentSelection() {
        if (root.currentIndex < 0 || root.currentIndex >= root.results.length)
            return null
        return root.results[root.currentIndex]
    }

    // Wraps the first case-insensitive occurrence of needle in `text` with
    // <b>...</b> for a rich-text Text item -- a "good enough" highlight, not
    // a multi-occurrence highlighter. `text` is escaped first (Format.
    // escapeHtml(), same set EmailDetail.qml/Compose.qml use) so the markup
    // this function adds is the only markup that ever reaches Text.RichText.
    function highlighted(text, needle) {
        const escaped = Format.escapeHtml(text)
        if (needle.length === 0)
            return escaped
        const idx = escaped.toLowerCase().indexOf(needle.toLowerCase())
        if (idx < 0)
            return escaped
        return escaped.substring(0, idx) + "<b>" + escaped.substring(idx, idx + needle.length) + "</b>"
            + escaped.substring(idx + needle.length)
    }

    Rectangle {
        id: panel
        width: root.width
        implicitHeight: column.implicitHeight + 8
        radius: Theme.shapeField
        color: Theme.panel
        border.width: 1
        border.color: Theme.line

        Column {
            id: column
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 4

            Repeater {
                model: root.results
                delegate: Rectangle {
                    objectName: "suggestion" + index
                    width: column.width
                    height: rowContent.implicitHeight + 12
                    radius: Theme.shapeButton
                    color: index === root.currentIndex ? Theme.accent : "transparent"

                    Column {
                        id: rowContent
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.margins: 8
                        spacing: 1

                        Text {
                            width: parent.width
                            text: root.highlighted(modelData.name !== "" ? modelData.name : modelData.email,
                                                     root.trimmedQuery)
                            textFormat: Text.RichText
                            color: index === root.currentIndex ? Theme.readableOnAccent : Theme.inkStrong
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.fontPreview
                            elide: Text.ElideRight
                        }
                        Text {
                            width: parent.width
                            visible: modelData.name !== ""
                            text: root.highlighted(modelData.email, root.trimmedQuery)
                            textFormat: Text.RichText
                            color: index === root.currentIndex ? Theme.readableOnAccent : Theme.ink
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.fontDate
                            elide: Text.ElideRight
                        }
                    }

                    TapHandler {
                        // Takes the press. The list lies over the fields below,
                        // and one of them would get the focus.
                        gesturePolicy: TapHandler.ReleaseWithinBounds
                        onTapped: root.itemChosen(modelData.email)
                    }
                }
            }

            Text {
                width: column.width
                visible: root.results.length === 0
                text: i18n("No contacts found")
                color: Theme.ink
                font.family: Theme.fontUi
                font.pixelSize: Theme.fontDate
                horizontalAlignment: Text.AlignHCenter
                topPadding: 8
                bottomPadding: 8
            }
        }
    }
}
