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

        function test_01_renders_virtualized_list_and_selection_inspector() {
            waitForRendering(root, 2000)
            compare(testProcessVm.totalProcessCount, 2)
            compare(testProcessVm.hasSelection, false)

            testProcessVm.selectProcess(4200, 42000)
            waitForRendering(root, 2000)
            compare(testProcessVm.hasSelection, true)
            compare(testProcessVm.selectedName, "game_launcher.exe")
            compare(testProcessVm.selectedSignatureText, "Unsigned")
            compare(testProcessVm.selectedProtected, false)
        }

        function test_02_protected_process_blocks_terminate_and_filters_work() {
            testProcessVm.selectProcess(4, 100)
            waitForRendering(root, 2000)
            compare(testProcessVm.selectedProtected, true)

            testProcessVm.requestTerminateSelected(true)
            compare(testConfirmDialog.open, false)
            compare(testProcessVm.lastStatusIsError, true)

            testProcessVm.model.unsignedOnly = true
            compare(testProcessVm.model.rowCount(), 1)
            testProcessVm.model.unsignedOnly = false
            compare(testProcessVm.model.rowCount(), 2)
        }
    }
}
