import QtQuick
import QtQuick.Layouts
import com.kysecurity.mail 1.0

// The five destinations, as Android: a bottom bar on narrow windows, a left
// rail from 600px (see utils/layout.js). Lock is an action, not a place.
// The suite shell: on the page surface with a hairline edge, outline icons,
// and an accent-soft pill behind the active item.
Rectangle {
    id: root

    property bool rail: false
    property string current: "inbox"
    signal activated(string destination)

    readonly property var destinations: [
        {key: "inbox", label: i18n("Inbox"), icon: "nav-inbox"},
        {key: "compose", label: i18n("Compose"), icon: "nav-compose"},
        {key: "lock", label: i18n("Lock"), icon: "nav-lock"},
        {key: "contacts", label: i18n("Contacts"), icon: "nav-contacts"},
        {key: "settings", label: i18n("Settings"), icon: "nav-settings"},
    ]

    implicitWidth: rail ? 88 : 360
    implicitHeight: rail ? 400 : 80
    color: Theme.bg

    Rectangle {
        // hairline toward the content
        color: Theme.line
        width: root.rail ? 1 : parent.width
        height: root.rail ? parent.height : 1
        anchors.right: root.rail ? parent.right : undefined
        anchors.top: parent.top
    }

    // The rail stacks from the top, under the header; the bar shares its width.
    // On a phone on its side (360px high) the rail moves up and closes its
    // gaps, so all five places fit. ponytail: below 336px, i.e. only with the
    // on-screen keyboard open, the last ones are cut off; a Flickable if that
    // ever matters.
    readonly property int railItems: destinations.length * 64
    GridLayout {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.topMargin: root.rail ? Math.max(8, Math.min(104, root.height - root.railItems - 4 * rowSpacing - 8)) : 0
        height: root.rail ? implicitHeight : parent.height
        flow: root.rail ? GridLayout.TopToBottom : GridLayout.LeftToRight
        rows: root.rail ? root.destinations.length : 1
        columns: root.rail ? 1 : root.destinations.length
        rowSpacing: Math.max(0, Math.min(12, (root.height - root.railItems - 16) / 4))
        columnSpacing: 0

        Repeater {
            model: root.destinations

            delegate: Item {
                id: cell
                required property var modelData
                readonly property bool active: root.current === modelData.key
                readonly property bool available: modelData.key !== "lock" || AppLock.lockEnabled
                objectName: "nav-" + modelData.key

                Layout.fillWidth: true
                Layout.fillHeight: !root.rail
                Layout.preferredHeight: root.rail ? 64 : -1
                Layout.alignment: Qt.AlignTop
                opacity: available ? 1 : 0.4

                Accessible.role: Accessible.PageTab
                Accessible.name: modelData.label
                Accessible.checked: active
                Accessible.onPressAction: if (available && !AppLock.locked) root.activated(modelData.key)

                Column {
                    anchors.centerIn: parent
                    spacing: 4

                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: 56
                        height: 32
                        radius: 16
                        color: cell.active ? Theme.accentSoft : "transparent"

                        MaterialIcon {
                            anchors.centerIn: parent
                            name: cell.modelData.icon
                            tint: cell.active ? Theme.inkStrong : Theme.ink
                        }
                    }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        textFormat: Text.PlainText
                        text: cell.modelData.label
                        color: cell.active ? Theme.inkStrong : Theme.ink
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.fontSender
                        font.weight: cell.active ? Font.Medium : Font.Normal
                    }
                }

                activeFocusOnTab: cell.available
                Keys.onReturnPressed: if (cell.available && !AppLock.locked) root.activated(cell.modelData.key)
                Keys.onSpacePressed: if (cell.available && !AppLock.locked) root.activated(cell.modelData.key)
                FocusRing { cornerRadius: 12 }

                TapHandler {
                    enabled: cell.available
                    onTapped: root.activated(cell.modelData.key)
                }
            }
        }
    }
}
