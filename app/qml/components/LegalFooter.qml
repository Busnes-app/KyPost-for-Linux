import QtQuick
import com.kysecurity.mail 1.0

// The suite's legal footer (ky-ui legal-footer): "EULA · Privacy Policy" above
// the operator line. The Ky build has no legal pages, so it shows the line only.
// The line keeps to one row where it fits and wraps where it does not.
Column {
    id: root

    component LegalLink: Item {
        id: link
        property string text: ""
        property string url: ""
        implicitWidth: label.implicitWidth + 16
        implicitHeight: Math.max(44, label.implicitHeight + 16)

        Accessible.role: Accessible.Link
        Accessible.name: link.text
        Accessible.onPressAction: link.open()
        activeFocusOnTab: true
        Keys.onReturnPressed: link.open()
        Keys.onSpacePressed: link.open()
        FocusRing { cornerRadius: 8 }

        function open() { if (!AppLock.locked) Qt.openUrlExternally(link.url) }

        Text {
            id: label
            anchors.centerIn: parent
            textFormat: Text.PlainText
            text: link.text
            color: Theme.accent
            font.family: Theme.fontUi
            font.pixelSize: Theme.fontDate
            font.underline: true
        }
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        TapHandler { onTapped: link.open() }
    }

    Row {
        anchors.horizontalCenter: parent.horizontalCenter
        visible: brandEulaUrl !== ""

        LegalLink { objectName: "legalEula"; text: i18n("EULA"); url: brandEulaUrl }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: "·"
            color: Theme.ink
            font.pixelSize: Theme.fontDate
            Accessible.ignored: true
        }
        LegalLink { objectName: "legalPrivacy"; text: i18n("Privacy Policy"); url: brandPrivacyUrl }
    }
    Text {
        objectName: "legalLine"
        width: root.width
        textFormat: Text.PlainText
        // "Ky Technologies" stays together, as in ky-ui. From the brand config, not translated.
        text: brandOperatorLine.replace("Ky Technologies", "Ky\u00a0Technologies")
        color: Theme.ink
        font.family: Theme.fontUi
        font.pixelSize: Theme.fontDate
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
    }
}
