import QtQuick
import QtTest
import com.kysecurity.mail 1.0
import "qrc:/qml/pages" as Pages

// A wipe deletes mail keys, so the app says so before (the unlock screen) and
// after (the pairing page, the first page of the restarted app).
TestCase {
    id: testCase
    name: "EraseTexts"
    when: windowShown
    visible: true
    width: 412
    height: 732

    Component {
        id: unlockComponent
        Pages.Unlock { width: testCase.width; height: testCase.height }
    }
    Component {
        id: pairingComponent
        Pages.Pairing { width: testCase.width; height: testCase.height }
    }

    function cleanup() {
        AppLock.failedAttempts = 0
        AppLock.wipeAfterAttempts = 10
        AppLock.wipeIncomplete = false
        Pairing.deviceErased = false
        Pairing.pairingState = "idle"
    }

    function find(item, name) {
        if (item.objectName === name)
            return item
        for (let i = 0; i < item.children.length; ++i) {
            const hit = find(item.children[i], name)
            if (hit)
                return hit
        }
        return null
    }

    function create(component) {
        const page = createTemporaryObject(component, testCase)
        verify(page !== null)
        verify(waitForRendering(page))
        return page
    }

    function test_the_warning_follows_the_chosen_threshold_data() {
        return [
            { tag: "early", threshold: 10, failed: 4, shown: false },
            { tag: "ten", threshold: 10, failed: 5, shown: true },
            { tag: "five", threshold: 5, failed: 3, shown: true },
            { tag: "twenty", threshold: 20, failed: 9, shown: false },
            { tag: "never", threshold: 0, failed: 30, shown: false },
        ]
    }
    function test_the_warning_follows_the_chosen_threshold(data) {
        AppLock.wipeAfterAttempts = data.threshold
        AppLock.failedAttempts = data.failed
        const warning = find(create(unlockComponent), "eraseWarning")
        compare(warning.visible, data.shown)
        if (data.shown) {
            verify(warning.text.indexOf(String(data.threshold)) >= 0, warning.text)
            verify(warning.text.indexOf("mail keys") >= 0, warning.text)
            verify(warning.text.indexOf("another copy") >= 0, warning.text)
        }
    }

    function test_the_lock_says_that_an_erase_is_unfinished() {
        const text = find(create(unlockComponent), "eraseUnfinished")
        verify(!text.visible)
        AppLock.wipeIncomplete = true
        verify(text.visible)
        verify(text.text.indexOf("start it again") >= 0, text.text)
    }

    function test_the_pairing_page_says_what_is_gone() {
        Pairing.pairingState = "idle"
        const notice = find(create(pairingComponent), "deviceErasedNotice")
        verify(!notice.visible, "nothing was erased")
        Pairing.deviceErased = true
        verify(notice.visible)
        for (const part of ["mail keys", "GnuPG keyring stay", "another copy"])
            verify(notice.text.indexOf(part) >= 0, notice.text)
        AppLock.wipeIncomplete = true
        verify(!notice.visible, "the banner says that not everything is gone")
    }
}
