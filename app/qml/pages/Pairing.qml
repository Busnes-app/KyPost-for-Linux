import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import com.kysecurity.mail 1.0
import "../components"

// Task 37 -- plain reusable Item, deliberately NOT a Kirigami.Page (see
// Phase 6 global constraint 4): the old MobileRoot wraps this in a thin
// Kirigami.Page shell when it pushes it (Task 38); AppShell hosts it as
// a modal/overlay (Task 39). State-driven off Pairing.pairingState -- this
// file never calls pairFromParsedParams/the network directly, it only
// forwards user input to the Pairing singleton (Task 34) and renders
// whatever state that singleton reports.
//
// A pairing link names its server. The Krotri build first offers its own web
// page (brandPairingPage, app/Brand.h), where "Pair this device" hands the link
// back; "Use a self-hosted server" asks for an address and opens the same page
// on that server. The Ky build, whose web address only the user knows, says to
// open it.
//
// Paste-link only, no camera/QR scanning -- global constraint 6: desktop
// pairing is explicitly out of scope, and neither reference client's QR
// path has a Qt/QML equivalent available in this phase. Deep-link arrival
// (kypost://native-pair) is routed straight to
// Pairing.pairFromDeepLink() from main.cpp's routeDeepLink(), independent
// of whether this page happens to be on screen -- this file only needs to
// reflect pairingState once that call lands, which the state machine below
// already does regardless of which entry point (paste or deep link)
// triggered it.
Item {
    id: root

    // Emitted from the "paired" state's Done button -- same "don't assume
    // push-navigation vs. a pane" shape as EmailDetail/Compose/ContactDetail
    // (Tasks 35/36): whichever root hosts this decides what "close" means.
    signal closed()

    // "Use a self-hosted server" (Krotri build only).
    property bool selfHosted: false
    property string serverError: ""
    property string openedServer: ""

    // Only the checked address goes to the browser, never the typed text.
    function openServer() {
        const server = Pairing.selfHostedServer(serverField.text)
        root.serverError = server.error
        root.openedServer = server.origin
        if (server.page !== "")
            Qt.openUrlExternally(server.page)
        Qt.callLater(root.showServerAnswer)
    }
    // The answer sits below the field, where a short window would hide it.
    function showServerAnswer() {
        const bottom = openServerButton.mapToItem(flick.contentItem, 0, openServerButton.height).y + 8
        flick.contentY = Math.max(flick.contentY, Math.min(bottom - flick.height, flick.contentHeight - flick.height))
    }
    onSelfHostedChanged: {
        root.serverError = ""
        root.openedServer = ""
        flick.contentY = 0
    }

    implicitWidth: 360
    implicitHeight: 640

    // Never log the pasted text itself -- it carries the same sub/hash/
    // pairing-token credential material PairingController's own doc
    // comment already treats as sensitive (see PairingController.h). This
    // file must not add a qDebug()/console.log of `pasteField.text`
    // anywhere.

    // Scrolls when the window is short: a phone on its side, or with the
    // on-screen keyboard up.
    Flickable {
        id: flick
        objectName: "pairingFlick"
        anchors.fill: parent
        contentWidth: width
        contentHeight: Math.max(height, column.implicitHeight + 48)
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ThemedScrollBar {}

        ColumnLayout {
            id: column
            x: 24
            y: 24
            width: flick.width - 48
            height: flick.contentHeight - 48
            spacing: 16

            Item { Layout.fillHeight: true; Layout.preferredHeight: 1 }

            // ---- idle --------------------------------------------------
            ColumnLayout {
                Layout.fillWidth: true
                visible: Pairing.pairingState === "idle"
                spacing: 16

                Image {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 64
                    Layout.preferredHeight: 64
                    source: "qrc:/appicon/256.png"
                    sourceSize: Qt.size(Math.ceil(64 * Math.max(2, Screen.devicePixelRatio)),
                                        Math.ceil(64 * Math.max(2, Screen.devicePixelRatio)))
                    mipmap: true
                    Accessible.ignored: true
                }
                Text {
                    Layout.fillWidth: true
                    text: i18n("Pair device")
                    color: Theme.inkStrong
                    font.family: Theme.fontUi
                    font.pixelSize: Math.round(22 * Theme.fontScale)
                    font.weight: Font.Bold
                    horizontalAlignment: Text.AlignHCenter
                }
                // Why the last approval wait returned here (#516): denied, timed out.
                Text {
                    Layout.fillWidth: true
                    visible: text !== ""
                    textFormat: Text.PlainText
                    text: Pairing.pairingError
                    color: Theme.danger
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    font.weight: Font.DemiBold
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }
                Text {
                    Layout.fillWidth: true
                    objectName: "pairingIntro"
                    textFormat: Text.PlainText
                    text: brandPairingPage !== ""
                          ? (root.selfHosted
                             ? i18n("Enter your server's address. Sign in on its page in your browser and choose Pair this device.")
                             : i18n("Sign in with %1 in your browser and choose Pair this device.", brandAccountName))
                          : i18n("Open a pairing link from the web app, or paste it below.")
                    color: Theme.ink
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }

                PrimaryButton {
                    objectName: "openPairingPage"
                    Layout.alignment: Qt.AlignHCenter
                    visible: brandPairingPage !== "" && !root.selfHosted
                    text: i18n("Continue with %1", brandAccountName)
                    onClicked: Qt.openUrlExternally(brandPairingPage)
                }
                ThemedTextField {
                    id: serverField
                    objectName: "serverField"
                    Layout.alignment: Qt.AlignHCenter
                    Layout.maximumWidth: 480
                    Layout.fillWidth: true
                    visible: root.selfHosted
                    placeholderText: "https://mail.example.com"
                    inputField.font.family: Theme.fontMono
                    inputField.inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                    onTextChanged: { root.serverError = ""; root.openedServer = "" }
                    Connections {
                        target: serverField.inputField
                        function onAccepted() { root.openServer() }
                    }
                }
                Text {
                    Layout.fillWidth: true
                    objectName: "serverError"
                    visible: root.serverError !== ""
                    textFormat: Text.PlainText
                    text: root.serverError
                    color: Theme.danger
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    font.weight: Font.DemiBold
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }
                Text {
                    Layout.fillWidth: true
                    objectName: "openedServer"
                    visible: root.openedServer !== ""
                    textFormat: Text.PlainText
                    text: i18n("Opened in your browser: %1", root.openedServer)
                    color: Theme.inkStrong
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }
                PrimaryButton {
                    id: openServerButton
                    objectName: "openServer"
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.selfHosted
                    text: i18n("Open server")
                    enabled: serverField.text.trim() !== ""
                    onClicked: root.openServer()
                }
                Text {
                    Layout.fillWidth: true
                    Layout.topMargin: 8
                    visible: brandPairingPage !== ""
                    text: i18n("If the app does not open by itself, paste the pairing link here.")
                    color: Theme.ink
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }

                ThemedTextField {
                    id: pasteField
                    objectName: "pasteField"
                    Layout.alignment: Qt.AlignHCenter
                    Layout.maximumWidth: 480
                    Layout.fillWidth: true
                    // Not wrapped in i18n() -- this is an example of the
                    // kypost:// URL scheme itself (a technical wire format,
                    // not natural-language prose), same reasoning as leaving
                    // StandardFolder wire names untranslated.
                    placeholderText: "kypost://native-pair?…"
                    inputField.font.family: Theme.fontMono
                }

                PrimaryButton {
                    Layout.alignment: Qt.AlignHCenter
                    text: i18n("Pair")
                    enabled: pasteField.text.trim() !== ""
                    onClicked: Pairing.pairFromPastedLink(pasteField.text)
                }

                // The quieter second choice.
                GhostButton {
                    objectName: "toggleSelfHosted"
                    Layout.alignment: Qt.AlignHCenter
                    Layout.topMargin: 8
                    visible: brandPairingPage !== ""
                    text: root.selfHosted ? i18n("Use %1 instead", brandAccountName) : i18n("Use a self-hosted server")
                    onClicked: root.selfHosted = !root.selfHosted
                }
            }

            // ---- confirm ---------------------------------------------------
            // VibeSec fix: a kypost://native-pair link (deep link or
            // pasted) no longer pairs immediately on arrival -- see
            // PairingController::pairFromDeepLink's doc comment. This step
            // shows which server is asking before Pairing.confirmPendingPair()
            // makes any network call, so a link clicked outside this app (this
            // app is the OS-wide handler for the kypost:// scheme) can't
            // silently re-pair the device.
            ColumnLayout {
                Layout.fillWidth: true
                visible: Pairing.pairingState === "confirm"
                spacing: 16

                Text {
                    Layout.fillWidth: true
                    text: "⚠" // warning glyph -- this is a security-sensitive confirmation, not routine chrome
                    color: Theme.accent
                    font.pixelSize: Math.round(40 * Theme.fontScale)
                    horizontalAlignment: Text.AlignHCenter
                }
                Text {
                    Layout.fillWidth: true
                    text: i18n("Pair with this server?")
                    color: Theme.inkStrong
                    font.family: Theme.fontUi
                    font.pixelSize: Math.round(22 * Theme.fontScale)
                    font.weight: Font.Bold
                    horizontalAlignment: Text.AlignHCenter
                }
                Text {
                    Layout.fillWidth: true
                    text: i18n("A pairing request wants to connect this device to:")
                    color: Theme.ink
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }
                Text {
                    Layout.fillWidth: true
                    textFormat: Text.PlainText
                    text: Pairing.pendingPairOrigin
                    color: Theme.inkStrong
                    font.family: Theme.fontMono
                    font.pixelSize: Math.round(16 * Theme.fontScale)
                    font.weight: Font.Bold
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }
                // Only reachable for loopback, but cleartext must never look the
                // same as TLS in the one confirmation the user gets -- the pairing
                // token and the real push device token both travel over this.
                Text {
                    Layout.fillWidth: true
                    visible: Pairing.pendingPairInsecure
                    text: i18n("This connection is not encrypted (http).")
                    color: Theme.danger
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontDate
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }
                Text {
                    Layout.fillWidth: true
                    text: i18n("Only confirm this if you expected it. Once paired, this server can deliver mail notifications to this device.")
                    color: Theme.ink
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontDate
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    spacing: 12
                    GhostButton {
                        text: i18n("Cancel")
                        onClicked: Pairing.cancelPendingPair()
                    }
                    PrimaryButton {
                        text: i18n("Pair")
                        onClicked: Pairing.confirmPendingPair()
                    }
                }
            }

            // ---- working -------------------------------------------------
            ColumnLayout {
                Layout.fillWidth: true
                visible: Pairing.pairingState === "working"
                spacing: 16

                BusyIndicator {
                    Layout.alignment: Qt.AlignHCenter
                    running: Pairing.pairingState === "working"
                }
                Text {
                    Layout.fillWidth: true
                    text: i18n("Pairing…")
                    color: Theme.ink
                    font.family: Theme.fontUi
                    font.pixelSize: Math.round(15 * Theme.fontScale)
                    horizontalAlignment: Text.AlignHCenter
                }
            }

            // ---- approval --------------------------------------------------
            // #516: register answered 202. The server holds this device until the
            // user approves it on the web page that showed the pairing code, and
            // shows the same six digits there, so the user can tell their own
            // device from another app that redeemed the same link. Polling runs
            // in PairingController only while this state lasts; Cancel (or the
            // host closing this page) ends it and wipes the pending credential.
            ColumnLayout {
                Layout.fillWidth: true
                visible: Pairing.pairingState === "approval"
                spacing: 16

                Text {
                    Layout.fillWidth: true
                    text: i18n("Waiting for approval")
                    color: Theme.inkStrong
                    font.family: Theme.fontUi
                    font.pixelSize: Math.round(22 * Theme.fontScale)
                    font.weight: Font.Bold
                    horizontalAlignment: Text.AlignHCenter
                }
                Card {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: codeText.implicitWidth + 48
                    Layout.preferredHeight: codeText.implicitHeight + 28
                    Text {
                        id: codeText
                        objectName: "approvalCode"
                        anchors.centerIn: parent
                        textFormat: Text.PlainText
                        // "048 213": two groups of three, as the web page shows it.
                        text: Pairing.approvalCode.length === 6
                              ? Pairing.approvalCode.slice(0, 3) + " " + Pairing.approvalCode.slice(3)
                              : Pairing.approvalCode
                        color: Theme.inkStrong
                        font.family: Theme.fontMono
                        font.pixelSize: Math.round(40 * Theme.fontScale)
                        font.weight: Font.Bold
                        font.letterSpacing: Math.round(2 * Theme.fontScale)
                        Accessible.name: i18n("Approval code %1", Pairing.approvalCode.split("").join(" "))
                    }
                }
                Text {
                    Layout.fillWidth: true
                    objectName: "approvalInstructions"
                    textFormat: Text.PlainText
                    text: i18n("Approve this device on the %1 web page that showed the code. Check the code matches.", brandName)
                    color: Theme.ink
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    spacing: 12
                    SectionLabel { id: serverLabel; text: i18n("Server") }
                    Text {
                        // Centred with the rest; wraps only when it cannot fit.
                        Layout.maximumWidth: root.width - 48 - serverLabel.implicitWidth - 12
                        objectName: "approvalServer"
                        textFormat: Text.PlainText
                        text: Pairing.approvalServer
                        color: Theme.inkStrong
                        font.family: Theme.fontMono
                        font.pixelSize: Theme.fontSender
                        wrapMode: Text.WrapAnywhere
                    }
                }
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    spacing: 8
                    BusyIndicator {
                        Layout.preferredWidth: 24
                        Layout.preferredHeight: 24
                        running: Pairing.pairingState === "approval"
                    }
                    Text {
                        text: i18n("Waiting…")
                        color: Theme.ink
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.fontDate
                    }
                }
                GhostButton {
                    objectName: "approvalCancel"
                    Layout.alignment: Qt.AlignHCenter
                    text: i18n("Cancel")
                    onClicked: Pairing.cancelApproval()
                }
            }

            // ---- paired ----------------------------------------------------
            ColumnLayout {
                Layout.fillWidth: true
                visible: Pairing.pairingState === "paired"
                spacing: 16

                Text {
                    Layout.fillWidth: true
                    text: "✓" // check mark -- success glyph, no image asset needed
                    color: Theme.success
                    font.pixelSize: Math.round(40 * Theme.fontScale)
                    horizontalAlignment: Text.AlignHCenter
                }
                Text {
                    Layout.fillWidth: true
                    text: i18n("Device paired")
                    color: Theme.inkStrong
                    font.family: Theme.fontUi
                    font.pixelSize: Math.round(22 * Theme.fontScale)
                    font.weight: Font.Bold
                    horizontalAlignment: Text.AlignHCenter
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 6

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        SectionLabel { Layout.preferredWidth: 70; text: i18n("Server") }
                        Text {
                            Layout.fillWidth: true
                            textFormat: Text.PlainText
                            text: Pairing.pairedServerHost
                            color: Theme.inkStrong
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.fontSender
                            wrapMode: Text.WordWrap
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        SectionLabel { Layout.preferredWidth: 70; text: i18n("Device") }
                        Text {
                            Layout.fillWidth: true
                            textFormat: Text.PlainText
                            text: Pairing.deviceId
                            color: Theme.inkStrong
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.fontSender
                            wrapMode: Text.WordWrap
                        }
                    }
                }
                PrimaryButton {
                    Layout.alignment: Qt.AlignHCenter
                    text: i18n("Done")
                    onClicked: root.closed()
                }
            }

            // ---- failed ----------------------------------------------------
            ColumnLayout {
                Layout.fillWidth: true
                visible: Pairing.pairingState === "failed"
                spacing: 16

                Text {
                    Layout.fillWidth: true
                    text: "⚠" // warning glyph
                    color: Theme.danger
                    font.pixelSize: Math.round(40 * Theme.fontScale)
                    horizontalAlignment: Text.AlignHCenter
                }
                Text {
                    Layout.fillWidth: true
                    text: i18n("Pairing failed")
                    color: Theme.danger
                    font.family: Theme.fontUi
                    font.pixelSize: Math.round(22 * Theme.fontScale)
                    font.weight: Font.Bold
                    horizontalAlignment: Text.AlignHCenter
                }
                Text {
                    Layout.fillWidth: true
                    // Pairing.pairingError is set by PairingController from a
                    // fixed set of i18n()-wrapped chrome messages (see
                    // PairingController.cpp) or, on RegistrationOutcome::Failure,
                    // from the relay's own free-text detail -- either way the
                    // string arriving here is already final display text, not a
                    // literal to wrap a second time.
                    textFormat: Text.PlainText
                    text: Pairing.pairingError
                    color: Theme.danger
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.fontSender
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }
                GhostButton {
                    Layout.alignment: Qt.AlignHCenter
                    text: i18n("Try again")
                    onClicked: Pairing.reset()
                }
            }

            Item { Layout.fillHeight: true; Layout.preferredHeight: 1 }

            LegalFooter { Layout.fillWidth: true }
        }
    }
}
