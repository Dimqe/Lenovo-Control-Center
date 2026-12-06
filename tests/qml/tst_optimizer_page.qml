import QtQuick
import QtTest
import LegionControlCenter.DesignSystem
import LegionControlCenter.Pages

Item {
    id: root
    width: 1200
    height: 760

    OptimizerPage {
        id: page
        anchors.fill: parent
        optimizerViewModel: testOptimizerVm
        startupViewModel: testStartupVm
        cleanerViewModel: testCleanerVm
        storageViewModel: testStorageVm
    }

    TestCase {
        name: "OptimizerPageTests"
        when: windowShown

        function test_01_switches_all_five_tabs() {
            waitForRendering(root, 2000)
            compare(page.currentTab, "startup")
            compare(testStartupVm.totalCount, 1)

            page.selectTab("cleaner")
            compare(page.currentTab, "cleaner")
            compare(testCleanerVm.hasDryRun, true)
            compare(testCleanerVm.candidateCount, 1)

            page.selectTab("storage")
            compare(page.currentTab, "storage")
            compare(testStorageVm.hasResult, true)
            testStorageVm.drillDown("C:\\Demo\\Games")
            compare(testStorageVm.canNavigateUp, true)
            testStorageVm.navigateUp()
            compare(testStorageVm.canNavigateUp, false)

            page.selectTab("settings")
            compare(page.currentTab, "settings")
            verify(testOptimizerVm.settingsTotalCount >= 8)

            page.selectTab("bloatware")
            compare(page.currentTab, "bloatware")
            compare(testOptimizerVm.bloatwareCount, 1)
            compare(testOptimizerVm.protectedCount, 1)
        }

        function test_02_settings_and_bloatware_confirm_dialog_and_protection() {
            // Settings toggle routes through ConfirmDialogBridge Diff-Preview
            var beforeOpt = testOptimizerVm.settingsRecommendedCount
            testOptimizerVm.requestToggleSetting("privacy.advertising_id", true)
            compare(testConfirmDialog.open, true)
            compare(testConfirmDialog.reversible, true)
            testConfirmDialog.accept()
            tryCompare(testOptimizerVm, "settingsRecommendedCount", beforeOpt + 1, 2000)
            tryCompare(testOptimizerVm, "settingsBusy", false, 2000)
            compare(testOptimizerVm.settingsStatusIsError, false)

            // Protected Microsoft Store cannot open confirmation dialog
            testOptimizerVm.requestRemoveSoftware("appx:Microsoft.WindowsStore_22401_x64__8wekyb3d8bbwe")
            compare(testConfirmDialog.open, false)
            compare(testOptimizerVm.bloatwareStatusIsError, true)

            // Bloatware removal requires irreversible confirmation via ConfirmDialogBridge
            testOptimizerVm.requestRemoveSoftware("appx:Microsoft.BingNews_4.55_x64__8wekyb3d8bbwe")
            compare(testConfirmDialog.open, true)
            compare(testConfirmDialog.requireIrreversibleAck, true)
            testConfirmDialog.accept()
            tryCompare(testOptimizerVm, "bloatwareCount", 0, 2000)
            tryCompare(testOptimizerVm, "bloatwareBusy", false, 2000)
            compare(testOptimizerVm.bloatwareStatusIsError, false)
        }

        function test_03_cleaner_clean_routes_through_confirm_dialog() {
            compare(testCleanerVm.hasDryRun, true)
            testCleanerVm.requestClean()
            compare(testConfirmDialog.open, true)
            testConfirmDialog.accept()
            tryCompare(testCleanerVm, "hasDryRun", false, 2000)
            tryCompare(testCleanerVm, "busy", false, 2000)
            compare(testCleanerVm.statusIsError, false)
        }
    }
}
