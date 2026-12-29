import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The body of a dialog panel: a ColumnLayout that scrolls when the panel is
// shorter than its rows (a phone on its side, or with the keyboard open), so
// the buttons at the bottom stay reachable. The panel sets
//   height: Math.min(content.implicitHeight + 2 * margin, root.height - 32)
Flickable {
    id: root

    default property alias rows: column.data
    property alias spacing: column.spacing

    anchors.fill: parent
    implicitHeight: column.implicitHeight
    contentWidth: width
    contentHeight: column.implicitHeight
    boundsBehavior: Flickable.StopAtBounds
    interactive: contentHeight > height
    clip: interactive
    ScrollBar.vertical: ThemedScrollBar {}

    ColumnLayout {
        id: column
        width: root.width
    }
}
