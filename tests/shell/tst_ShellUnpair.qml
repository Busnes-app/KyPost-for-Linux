import QtQuick
import QtTest
import com.kysecurity.mail 1.0

// Owner decision 2026-12-22: unpair may also remove the account's mail key,
// off by default, and only where the app knows it added that key.
TestCase {
    name: "ShellUnpair"
    when: windowShown

    property var shell: null
    property var settings: null
    property var dialog: null

    function initTestCase() {
        const component = Qt.createComponent("qrc:/qml/AppShell.qml")
        compare(component.status, Component.Ready, component.errorString())
        shell = component.createObject(null, {width: 1024, height: 768})
        verify(shell)
        shell.show()
        shell.openSettingsPane(0)
        settings = findChild(shell.contentItem, "settingsPane")
        dialog = findChild(settings, "removePairingDialog")
        verify(dialog)
    }

    function cleanupTestCase() { shell.destroy() }

    function init() {
        Pairing.isPaired = true
        Pairing.removalRefused = false
        PgpEnrollment.accountKeyRemovable = false
        PgpEnrollment.unpairedCalls = []
        PgpEnrollment.keyRemovalStatus = ""
        PgpEnrollment.canRetryKeyRemoval = false
        PgpEnrollment.replacingCalls = []
        Pairing.pendingPairReplacesAccount = false
        Pairing.pairingState = "idle"
    }
    function cleanup() { if (dialog.isOpen) dialog.reject(); init() }

    function open() {
        findChild(settings, "removePairingButton").clicked()
        verify(dialog.isOpen)
        return findChild(dialog, "confirmDialogSecondCheck")
    }

    function test_the_key_is_kept_unless_ticked() {
        PgpEnrollment.accountKeyRemovable = true
        const check = open()
        verify(check.visible)
        verify(!check.checked)
        dialog.accept()
        compare(PgpEnrollment.unpairedCalls, [false])
    }

    function test_ticking_removes_it_and_the_tick_is_not_remembered() {
        PgpEnrollment.accountKeyRemovable = true
        let check = open()
        mouseClick(check)
        verify(dialog.secondChecked)
        dialog.reject()
        compare(PgpEnrollment.unpairedCalls, [])
        check = open()
        verify(!check.checked)
        mouseClick(check)
        dialog.accept()
        compare(PgpEnrollment.unpairedCalls, [true])
    }

    function test_the_users_own_key_is_not_offered() {
        const check = open()
        verify(!check.visible)
        const note = findChild(dialog, "confirmDialogSecondNote")
        verify(note.visible)
        verify(note.text.indexOf("your own key") >= 0)
    }

    function confirmPopup() {
        Pairing.pairingState = "confirm"
        tryVerify(() => shell.pairingConfirmOpen)
        return findChild(shell.pairingConfirmContent, "replacedKeyCheck")
    }

    function test_a_link_for_another_account_asks_the_same_question() {
        PgpEnrollment.accountKeyRemovable = true
        Pairing.pendingPairReplacesAccount = true
        let check = confirmPopup()
        verify(check.visible && !check.checked)
        verify(findChild(shell.pairingConfirmContent, "replacedKeyNote").text.indexOf("stays on this computer") >= 0)
        check.toggle()
        Pairing.pairingStateChanged() // the certificate check answering keeps the tick
        verify(check.checked)
        findChild(shell.pairingConfirmContent, "confirmPairButton").clicked()
        compare(PgpEnrollment.replacingCalls, [true])

        Pairing.pairingState = "idle"
        tryVerify(() => !shell.pairingConfirmOpen)
        check = confirmPopup()
        verify(!check.checked)
        findChild(shell.pairingConfirmContent, "confirmPairButton").clicked()
        compare(PgpEnrollment.replacingCalls, [true, false])
    }

    function test_a_link_for_the_same_account_does_not_ask() {
        PgpEnrollment.accountKeyRemovable = true
        verify(!confirmPopup().visible)
        findChild(shell.pairingConfirmContent, "confirmPairButton").clicked()
        compare(PgpEnrollment.replacingCalls, [false])
    }

    function test_nothing_is_removed_when_the_unpair_was_refused() {
        PgpEnrollment.accountKeyRemovable = true
        Pairing.removalRefused = true
        mouseClick(open())
        dialog.accept()
        compare(PgpEnrollment.unpairedCalls, [])
    }

    function test_a_failed_removal_shows_and_offers_a_retry() {
        const status = findChild(settings, "keyRemovalStatus")
        const retry = findChild(settings, "keyRemovalRetry")
        verify(!status.visible && !retry.visible)
        PgpEnrollment.keyRemovalStatus = "failed"
        PgpEnrollment.canRetryKeyRemoval = true
        verify(status.visible && retry.visible)
        const before = PgpEnrollment.retries
        retry.clicked()
        compare(PgpEnrollment.retries, before + 1)
    }
}
