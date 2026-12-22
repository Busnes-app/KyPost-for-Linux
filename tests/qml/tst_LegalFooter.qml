import QtQuick
import QtTest
import com.kysecurity.mail 1.0
import "qrc:/qml/components" as Components
import "qrc:/qml/pages" as Pages

// The legal footer and the hosted entry point, per brand: the Krotri build
// links its EULA and privacy policy and opens its own pairing page; the
// self-hosted build has neither.
TestCase {
    id: testCase
    name: "LegalFooter"
    when: windowShown
    visible: true
    width: 720
    height: 720

    readonly property bool krotri: brandName === "Krotri Mail"

    Component { id: footerComponent; Components.LegalFooter {} }
    Component { id: pairingComponent; Pages.Pairing {} }
    Component { id: chipComponent; Item { width: 200; height: 80
        property alias chip: inner
        Components.Chip { id: inner; anchors.centerIn: parent; text: "All" } } }

    SignalSpy { id: clicked; signalName: "clicked" }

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

    function footer(width) {
        const item = createTemporaryObject(footerComponent, testCase, { width: width })
        verify(waitForRendering(item))
        return item
    }

    function test_links_sit_above_the_line() {
        const item = footer(360)
        const eula = find(item, "legalEula")
        const privacy = find(item, "legalPrivacy")
        const line = find(item, "legalLine")
        compare(eula.visible, krotri)
        compare(privacy.visible, krotri)
        compare(line.text, krotri ? "Krotri, built on Ky\u00a0Technologies." : "Built on Ky\u00a0Technologies.")
        if (!krotri)
            return
        compare(eula.url, "https://krotri.com/eula.html")
        compare(privacy.url, "https://krotri.com/privacy.html")
        verify(eula.height >= 44 && privacy.height >= 44)
        verify(eula.mapToItem(item, 0, eula.height).y <= line.y)
        verify(eula.mapToItem(item, 0, 0).x >= 0)
        verify(privacy.mapToItem(item, privacy.width, 0).x <= item.width)
    }

    function test_line_wraps_only_when_it_must() {
        compare(find(footer(328), "legalLine").lineCount, 1)
        const narrow = find(footer(110), "legalLine")
        verify(narrow.lineCount > 1)
        verify(narrow.contentWidth <= 110)
    }

    function pairing(width, height) {
        Pairing.pairingState = "idle"
        const page = createTemporaryObject(pairingComponent, testCase, { width: width, height: height })
        verify(waitForRendering(page))
        return page
    }

    function test_pairing_offers_the_built_in_host_only_when_there_is_one() {
        const page = pairing(360, 720)
        compare(find(page, "openPairingPage").visible, krotri)
        compare(brandPairingPage !== "", krotri)
        if (krotri)
            compare(brandPairingPage, "https://mail.krotri.app/settings/account")
        verify(find(page, "pasteField").visible)
        verify(find(page, "legalLine").visible)
    }

    // Hosted first; a self-hosted server is the second choice, and the hosted
    // name is refused there. The Ky build has no such choice to make.
    function test_self_hosted_is_the_second_choice() {
        const page = pairing(360, 720)
        const toggle = find(page, "toggleSelfHosted")
        compare(toggle.visible, krotri)
        compare(find(page, "serverField").visible, false)
        compare(find(page, "openServer").visible, false)
        if (!krotri)
            return
        verify(find(page, "openPairingPage").mapToItem(page, 0, 0).y < toggle.mapToItem(page, 0, 0).y)

        toggle.clicked()
        const field = find(page, "serverField"), open = find(page, "openServer")
        const error = find(page, "serverError"), opened = find(page, "openedServer")
        compare(field.visible, true)
        compare(find(page, "openPairingPage").visible, false)
        verify(find(page, "pasteField").visible)
        verify(!open.enabled)

        field.text = "https://Mail.Krotri.app./"
        open.clicked()
        compare(error.visible, true)
        compare(opened.visible, false)

        field.text = "Mail.Example.com"
        compare(error.visible, false) // editing clears the refusal
        open.clicked()
        compare(error.visible, false)
        verify(opened.text.indexOf("https://mail.example.com") !== -1) // the checked name, not the typed one

        toggle.clicked()
        compare(find(page, "openPairingPage").visible, true)
        compare(field.visible, false)
        compare(opened.visible, false)
    }

    // With the keyboard and the bottom bar taking their share, the answer to
    // "Open server" is still on screen.
    function test_the_answer_is_visible_in_a_short_window() {
        if (!krotri)
            skip("Krotri build only")
        const page = pairing(360, 340)
        find(page, "toggleSelfHosted").clicked()
        find(page, "serverField").text = "mail.krotri.app"
        find(page, "openServer").clicked()
        const error = find(page, "serverError")
        tryVerify(() => error.mapToItem(page, 0, error.height).y <= 340 && error.mapToItem(page, 0, 0).y >= 0)
    }

    // Portrait, on its side, and with an on-screen keyboard up: everything can
    // be scrolled to and nothing is wider than the page.
    function test_pairing_fits_phones_data() {
        return [{ tag: "portrait", w: 360, h: 720 }, { tag: "landscape", w: 720, h: 360 },
                { tag: "keyboard", w: 360, h: 420 }]
    }
    function test_pairing_fits_phones(data) {
        const page = pairing(data.w, data.h)
        page.selfHosted = krotri // the taller of the two forms
        const flick = find(page, "pairingFlick")
        compare(flick.contentWidth, data.w)
        const line = find(page, "legalLine")
        const bottom = line.mapToItem(flick.contentItem, 0, line.height).y
        verify(bottom <= flick.contentHeight, bottom + " > " + flick.contentHeight)
        const field = find(page, "pasteField")
        verify(field.mapToItem(page, 0, 0).x >= 0)
        verify(field.mapToItem(page, field.width, 0).x <= data.w)
    }

    // Drawn 32px tall, tapped as 44.
    function test_chip_takes_a_44px_tap() {
        const host = createTemporaryObject(chipComponent, testCase)
        verify(waitForRendering(host))
        verify(host.chip.height < 44)
        clicked.target = host.chip
        clicked.clear()
        mouseClick(host, host.width / 2, host.chip.y - (44 - host.chip.height) / 2 + 1)
        compare(clicked.count, 1)
        mouseClick(host, host.width / 2, host.chip.y - (44 - host.chip.height) / 2 - 3)
        compare(clicked.count, 1)
    }
}
