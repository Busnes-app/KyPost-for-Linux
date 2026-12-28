import QtQuick
import com.kysecurity.mail 1.0

// Compose autocomplete (ContactAutocomplete.md): a wrapping row of address
// "pill" tokens with a trailing plain-text sub-field, replacing Compose.qml's
// old bare ThemedTextField for To/Cc/Bcc. Pill visual shape is lifted
// verbatim from Compose.qml's own pre-existing attachment-chip block
// (Rectangle + Row + Text + "✕" + TapHandler) -- there's nothing
// conceptually new about the chip itself, just what triggers adding one.
//
// Judgment call: doesn't own its own AutocompleteDropdown instance -- Compose.qml
// owns one shared dropdown positioned under whichever TokenField last raised
// queryChanged, and hands it back here via the `dropdown` property so
// Up/Down/Enter/Tab can be forwarded to it. This is a small duck-typed
// contract (dropdown.moveSelectionUp()/moveSelectionDown()/currentSelection()/
// close()/visible/owner), not a hard type dependency -- keeps this component usable
// without necessarily reaching back into a specific dropdown implementation.
Item {
    id: root

    // Public API.
    property var tokens: [] // [{email, valid}]
    property string placeholderText: ""
    property var dropdown: null // duck-typed: visible, owner, moveSelectionUp()/moveSelectionDown()/currentSelection()/close()

    // The dropdown is shared: only the list opened for this field answers its keys.
    readonly property bool listOpen: !!root.dropdown && root.dropdown.visible && root.dropdown.owner === root

    readonly property string joinedText: {
        const emails = []
        for (let i = 0; i < tokens.length; i++)
            emails.push(tokens[i].email)
        return emails.join(", ")
    }

    // "Good enough" RFC 5322 substitute (local@domain.tld shape), not a full
    // RFC 5322 grammar -- matches the source doc's "standard email regex"
    // wording, not a formal-grammar requirement.
    readonly property var emailPattern: /^[^\s@]+@[^\s@]+\.[^\s@]+$/

    signal duplicateRejected(string email)
    // Emitted on every keystroke with the current trimmed input text
    // (possibly empty) -- Compose.qml treats an empty query as "close the
    // dropdown", a non-empty one as "open/reposition it under this field".
    signal queryChanged(string query)

    function addToken(email) {
        const trimmed = email.trim()
        if (trimmed === "")
            return
        for (let i = 0; i < root.tokens.length; i++) {
            if (root.tokens[i].email.toLowerCase() === trimmed.toLowerCase()) {
                root.duplicateRejected(trimmed)
                return
            }
        }
        root.tokens = root.tokens.concat([{ email: trimmed, valid: root.emailPattern.test(trimmed) }])
    }

    function removeTokenAt(index) {
        const updated = root.tokens.slice()
        updated.splice(index, 1)
        root.tokens = updated
    }

    // Enter/Tab/comma with no dropdown selection active -- commits whatever
    // is currently typed, flagging it (not dropping it) if it fails the
    // email pattern.
    function commitInputAsToken() {
        const text = inputField.text.trim()
        if (text === "")
            return
        inputField.text = ""
        root.addToken(text)
    }

    // The person chosen replaces what was typed to find them.
    function acceptSuggestion(email) {
        inputField.text = ""
        root.addToken(email)
    }

    // The first token without an "@" between two parts, or "". No server can
    // deliver to it, so Compose refuses to send. A pasted "Name <address>" or
    // list passes; the relay reads those.
    function unusableToken() {
        for (let i = 0; i < root.tokens.length; i++) {
            if (!/[^\s@]@[^\s@]/.test(root.tokens[i].email))
                return root.tokens[i].email
        }
        return ""
    }

    implicitWidth: 260
    implicitHeight: Math.max(flow.implicitHeight + 4, 48)

    Rectangle {
        anchors.fill: parent
        radius: Theme.shapeField
        color: Theme.panel
        border.width: Theme.fieldStroke
        border.color: inputField.activeFocus ? Theme.accent : Theme.line

        Behavior on border.color {
            ColorAnimation { duration: 120 }
        }
    }

    Flow {
        id: flow
        anchors.fill: parent
        anchors.margins: 8
        spacing: 6

        Repeater {
            model: root.tokens
            delegate: Rectangle {
                radius: 16
                color: Theme.panel
                border.width: 1
                border.color: modelData.valid ? Theme.line : Theme.dangerBorder
                width: Math.min(chipRow.implicitWidth + 24, flow.width)
                implicitWidth: chipRow.implicitWidth + 24
                implicitHeight: Math.max(32, chipRow.implicitHeight + 12)

                Row {
                    id: chipRow
                    anchors.centerIn: parent
                    spacing: 6

                    Text {
                        width: Math.min(implicitWidth, flow.width - 24 - chipRow.spacing - removeMark.width)
                        wrapMode: Text.WrapAnywhere // the whole address stays readable
                        textFormat: Text.PlainText
                        text: modelData.email
                        color: modelData.valid ? Theme.inkStrong : Theme.danger
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.fontPreview
                    }
                    Text {
                        id: removeMark
                        text: "✕"
                        color: Theme.ink
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.fontDate

                        TapHandler {
                            margin: 16
                            onTapped: root.removeTokenAt(index)
                        }
                    }
                }
            }
        }

        TextInput {
            id: inputField
            objectName: "recipientInput"
            width: Math.max(80, flow.width - 20)
            height: 32
            verticalAlignment: TextInput.AlignVCenter
            leftPadding: 4
            color: Theme.inkStrong
            font.family: Theme.fontUi
            font.pixelSize: Theme.fontBody
            selectByMouse: true
            clip: true

            Text {
                anchors.verticalCenter: parent.verticalCenter
                x: inputField.leftPadding
                textFormat: Text.PlainText
                text: root.placeholderText
                visible: inputField.text === "" && !inputField.activeFocus
                color: Theme.ink
                font.family: Theme.fontUi
                font.pixelSize: Theme.fontBody
            }

            onTextChanged: root.queryChanged(text.trim())

            // Leaving the field adds a complete address; unfinished text stays.
            // `focus`, not `activeFocus`: switching windows is not leaving.
            onFocusChanged: {
                if (focus) {
                    if (text.trim() !== "")
                        root.queryChanged(text.trim()) // its list again, not another field's
                    return
                }
                if (root.emailPattern.test(text.trim()))
                    root.commitInputAsToken()
                if (root.dropdown && root.dropdown.owner === root)
                    root.dropdown.close()
            }

            Keys.onPressed: (event) => {
                if (event.key === Qt.Key_Up) {
                    if (root.listOpen)
                        root.dropdown.moveSelectionUp()
                    event.accepted = true
                } else if (event.key === Qt.Key_Down) {
                    if (root.listOpen)
                        root.dropdown.moveSelectionDown()
                    event.accepted = true
                } else if (event.key === Qt.Key_Escape) {
                    if (root.listOpen) {
                        root.dropdown.close()
                        event.accepted = true
                    }
                } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter
                           || event.key === Qt.Key_Tab || event.key === Qt.Key_Comma) {
                    const hadText = inputField.text !== ""
                    const selection = root.listOpen ? root.dropdown.currentSelection() : null
                    if (selection) {
                        root.acceptSuggestion(selection.email)
                    } else {
                        root.commitInputAsToken()
                    }
                    if (root.dropdown)
                        root.dropdown.close()
                    // Tab's default focus-chain advance is only swallowed
                    // when there was actually something to commit/select --
                    // an empty field lets Tab move focus normally.
                    if (event.key === Qt.Key_Tab && (selection || hadText))
                        event.accepted = true
                    else if (event.key !== Qt.Key_Tab)
                        event.accepted = true
                }
            }
        }
    }
}
