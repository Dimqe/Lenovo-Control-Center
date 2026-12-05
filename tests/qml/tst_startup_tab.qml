import QtQuick
import QtTest
import LegionControlCenter.DesignSystem
import LegionControlCenter.Pages

Item {
    id: root
    width: 1120
    height: 700

    StartupTab {
        id: tab
        anchors.fill: parent
        startupViewModel: testStartupVm
    }

    TestCase {
        name: "StartupTabTests"
        when: windowShown

        function test_01_renders_entries_and_filters_by_search() {
            waitForRendering(root, 2000)
            compare(testStartupVm.totalCount, 2)
            compare(testStartupVm.entries.length, 2)

            testStartupVm.searchQuery = "Discord"
            compare(testStartupVm.entries.length, 1)
            testStartupVm.searchQuery = ""
            compare(testStartupVm.entries.length, 2)
        }

        function test_02_toggle_uses_confirm_dialog_and_readonly_is_blocked() {
            // Read-only malformed entry must not open dialog
            testStartupVm.requestToggleEntry("hkcu_run:CorruptEntry", false)
            compare(testConfirmDialog.open, false)
            compare(testStartupVm.lastStatusIsError, true)

            // Valid HKCU entry opens ConfirmDialogBridge and toggles on accept
            testStartupVm.requestToggleEntry("hkcu_run:Discord", false)
            compare(testConfirmDialog.open, true)
            testConfirmDialog.accept()
            wait(50)
            compare(testStartupVm.lastStatusIsError, false)
            compare(testStartupVm.enabledCount, 1)
        }
    }
}
