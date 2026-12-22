import QtQuick
import QtTest
import com.kysecurity.mail 1.0
import "qrc:/qml" as Shell

// A phone on its side: 720x360.
TestCase {
    id: testCase
    name: "ShellLandscape"
    when: windowShown
    width: 100
    height: 100

    Component { id: shellComponent; Shell.AppShell {} }

    function test_every_destination_is_on_screen() {
        const shell = shellComponent.createObject(null, { width: 720, height: 360 })
        verify(shell !== null)
        shell.width = 720
        shell.height = 360
        tryCompare(shell, "active", true)
        const rail = findChild(shell, "navRail")
        tryCompare(rail, "visible", true)
        tryCompare(rail, "height", 360)
        for (const name of ["inbox", "compose", "lock", "contacts", "settings"]) {
            const cell = findChild(rail, "nav-" + name)
            tryVerify(() => cell.height >= 44 && cell.mapToItem(rail, 0, cell.height).y <= rail.height, 2000,
                      name + " ends at " + cell.mapToItem(rail, 0, cell.height).y)
        }
        shell.destroy()
    }
}
