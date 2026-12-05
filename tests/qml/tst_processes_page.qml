import QtQuick
import QtTest
import LegionControlCenter.DesignSystem
import LegionControlCenter.Pages

Item {
    id: root
    width: 1120
    height: 700

    ProcessesPage {
        id: page
        anchors.fill: parent
        processViewModel: testProcessVm
    }

    TestCase {
        name: "ProcessesPageTests"
        when: windowShown

        function test_01_click_selects_all_signature_states_with_64bit_filetime() {
            waitForRendering(root, 2000)
            compare(testProcessVm.totalProcessCount, 4)
            compare(testProcessVm.hasSelection, false)

            var listView = findChild(page, "processListView")
            var inspector = findChild(page, "inspectorDrawer")
            verify(listView !== null)
            verify(inspector !== null)
            compare(listView.count, 4)

            // Default sort is CPU descending:
            // row 0: game_launcher.exe (Unsigned, 57-bit FILETIME)
            // row 1: legion_app.exe (Trusted, Admin badge, 57-bit FILETIME)
            // row 2: untrusted_tool.exe (Invalid, 57-bit FILETIME)
            // row 3: csrss.exe (Checking/Unknown, System+Admin badges, FILETIME 0)
            var expected = [
                { pid: 4200, name: "game_launcher.exe", sig: "Unsigned", key: "134150987654321987" },
                { pid: 5100, name: "legion_app.exe", sig: "Trusted", key: "134150123456789123" },
                { pid: 6200, name: "untrusted_tool.exe", sig: "Untrusted", key: "134150555555555557" },
                { pid: 4,    name: "csrss.exe", sig: "Checking", key: "0" }
            ]

            for (var i = 0; i < expected.length; ++i) {
                var rowItem = listView.itemAtIndex(i)
                verify(rowItem !== null)
                // Click directly over the right-hand Signature text/badge region
                mouseClick(rowItem, rowItem.width - 32, rowItem.height / 2)
                waitForRendering(root, 2000)

                compare(testProcessVm.hasSelection, true)
                compare(testProcessVm.selectedPid, expected[i].pid)
                compare(testProcessVm.selectedName, expected[i].name)
                compare(testProcessVm.selectedSignatureText, expected[i].sig)
                compare(testProcessVm.selectedCreationTimeKey, expected[i].key)
                compare(inspector.title, expected[i].name)
            }
        }

        function test_02_protected_process_blocks_terminate_and_filters_work() {
            testProcessVm.selectProcessByKey(4, "0")
            waitForRendering(root, 2000)
            compare(testProcessVm.selectedProtected, true)

            testProcessVm.requestTerminateSelected(true)
            compare(testConfirmDialog.open, false)
            compare(testProcessVm.lastStatusIsError, true)

            testProcessVm.model.unsignedOnly = true
            compare(testProcessVm.model.rowCount(), 2)
            testProcessVm.model.unsignedOnly = false
            compare(testProcessVm.model.rowCount(), 4)
        }
    }
}
