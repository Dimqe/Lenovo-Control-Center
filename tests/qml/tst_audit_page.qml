import QtQuick
import QtTest
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components
import LegionControlCenter.Pages
import LegionControlCenter.Shell

Item {
    id: testRoot
    width: 1120
    height: 680

    TestCase {
        id: testCase
        name: "AuditPageTest"
        when: windowShown

        function init() {
            Theme.reducedMotion = true
            auditHarness.resetFixture()
            tryCompare(auditViewModel, "loading", false, 2000)
            tryCompare(auditViewModel, "totalCount", 5, 2000)
        }

        function cleanup() {
            confirmDialogBridge.cancelActive()
            Theme.reducedMotion = false
        }

        Component {
            id: spyComp
            SignalSpy {}
        }

        Component {
            id: auditPageComp
            AuditPage {
                width: 1080
                height: 640
            }
        }

        Component {
            id: mainWindowComp
            MainWindow {
                visible: true
                width: 1120
                height: 680
            }
        }

        function findRowById(targetId) {
            for (let r = 0; r < auditViewModel.filteredCount; ++r) {
                auditViewModel.setSelectedRow(r)
                if (auditViewModel.selectedEntryId === targetId) {
                    return r
                }
            }
            return -1
        }

        function test_filtering_by_module_status_and_search() {
            var page = createTemporaryObject(auditPageComp, testRoot, { auditViewModel: auditViewModel })
            verify(page !== null)
            tryCompare(page, "tableRowCount", 5, 1000)

            // Filter by module: optimizer -> 3 entries (#1, #2, #5)
            auditViewModel.setModuleFilter("optimizer")
            compare(auditViewModel.filteredCount, 3)
            tryCompare(page, "tableRowCount", 3, 1000)

            // Filter by module: processes -> 1 entry (#3)
            auditViewModel.setModuleFilter("processes")
            compare(auditViewModel.filteredCount, 1)
            auditViewModel.setSelectedRow(0)
            compare(auditViewModel.selectedEntryId, 3)

            // Reset module, filter by partial_success -> entry #3
            auditViewModel.setModuleFilter("all")
            auditViewModel.setStatusFilter("partial_success")
            compare(auditViewModel.filteredCount, 1)
            auditViewModel.setSelectedRow(0)
            compare(auditViewModel.selectedEntryId, 3)
            compare(auditViewModel.selectedEntry.status, "partial_success")
            compare(auditViewModel.selectedEntry.statusLabel, "Partial Success")

            // Filter by system_reboot -> entry #4
            auditViewModel.setStatusFilter("system_reboot")
            compare(auditViewModel.filteredCount, 1)
            auditViewModel.setSelectedRow(0)
            compare(auditViewModel.selectedEntryId, 4)
            compare(auditViewModel.selectedEntry.status, "system_reboot")
            compare(auditViewModel.selectedEntry.statusLabel, "System Reboot")

            // Clear filters restores all 5
            auditViewModel.clearFilters()
            compare(auditViewModel.filteredCount, 5)

            // Search query filters by target/action
            auditViewModel.setSearchQuery("GameBar")
            compare(auditViewModel.filteredCount, 1)
            auditViewModel.setSelectedRow(0)
            compare(auditViewModel.selectedEntryId, 2)
        }

        function test_diff_drawer_and_rollback_button_enablement() {
            var page = createTemporaryObject(auditPageComp, testRoot, { auditViewModel: auditViewModel })
            verify(page !== null)
            compare(page.drawerOpen, false)
            compare(page.rollbackButtonEnabled, false)

            // Entry #1: reversible=true, rolledBack=false -> Rollback MUST be enabled
            var row1 = findRowById(1)
            verify(row1 >= 0)
            page.openDrawerForRow(row1)
            compare(page.drawerOpen, true)
            compare(page.selectedEntry.reversible, true)
            compare(page.selectedEntry.rolledBack, false)
            compare(page.rollbackButtonEnabled, true)
            verify(page.selectedEntry.previousStatePretty.indexOf("\"enabled\": true") >= 0)
            verify(page.selectedEntry.newStatePretty.indexOf("\"enabled\": false") >= 0)
            verify(page.selectedEntry.diffItems.length >= 1)

            // Entry #3: reversible=false -> Rollback MUST be disabled
            var row3 = findRowById(3)
            verify(row3 >= 0)
            page.openDrawerForRow(row3)
            compare(page.selectedEntry.reversible, false)
            compare(page.selectedEntry.rolledBack, false)
            compare(page.rollbackButtonEnabled, false)

            // Entry #5: reversible=true, rolledBack=true -> Rollback MUST be disabled
            var row5 = findRowById(5)
            verify(row5 >= 0)
            page.openDrawerForRow(row5)
            compare(page.selectedEntry.reversible, true)
            compare(page.selectedEntry.rolledBack, true)
            compare(page.rollbackButtonEnabled, false)

            // Closing drawer clears selection
            page.closeDrawer()
            compare(page.drawerOpen, false)
            compare(auditViewModel.hasSelection, false)
        }

        function test_normal_rollback_through_mainwindow_confirm_bridge() {
            var win = createTemporaryObject(mainWindowComp, testRoot)
            verify(win !== null)

            // Navigate to Audit Log route in MainWindow
            navigationController.navigateTo("audit")
            compare(win.currentRouteId, "audit")

            var succeededSpy = createTemporaryObject(spyComp, testRoot, {
                target: auditViewModel,
                signalName: "rollbackSucceeded"
            })

            var row1 = findRowById(1)
            verify(row1 >= 0)
            win.auditPageView.openDrawerForRow(row1)
            compare(win.auditPageView.rollbackButtonEnabled, true)

            // Click Rollback -> opens global LccConfirmDialog via ConfirmDialogBridge
            win.auditPageView.rollbackButton.clicked()
            tryCompare(confirmDialogBridge, "open", true, 1000)
            tryCompare(win.confirmDialog, "opened", true, 1000)
            compare(win.confirmDialog.requiresElevation, true)
            compare(win.confirmDialog.reversible, true)
            compare(win.confirmDialog.riskLevel, "caution")

            // Confirm in global dialog -> executes VerifyFirst rollback
            win.confirmDialog.confirm()
            tryCompare(succeededSpy, "count", 1, 2000)
            compare(succeededSpy.signalArguments[0][0], 1)
            compare(auditHarness.startupVerifyFirstCalls(), 1)

            // Entry #1 is now rolledBack=true -> Rollback button becomes disabled
            tryCompare(win.auditPageView, "rollbackButtonEnabled", false, 2000)
            compare(auditViewModel.selectedEntry.rolledBack, true)
        }

        function test_rollback_conflict_triggers_overwrite_confirmation_and_executes_overwrite_confirmed() {
            var win = createTemporaryObject(mainWindowComp, testRoot)
            verify(win !== null)
            navigationController.navigateTo("audit")

            var conflictSpy = createTemporaryObject(spyComp, testRoot, {
                target: auditViewModel,
                signalName: "rollbackConflictDetected"
            })
            var succeededSpy = createTemporaryObject(spyComp, testRoot, {
                target: auditViewModel,
                signalName: "rollbackSucceeded"
            })

            // Entry #2 is configured to return ErrorCode::RollbackConflict on VerifyFirst
            var row2 = findRowById(2)
            verify(row2 >= 0)
            win.auditPageView.openDrawerForRow(row2)
            compare(win.auditPageView.rollbackButtonEnabled, true)

            // Step 1: Request rollback -> initial confirmation dialog opens
            win.auditPageView.rollbackButton.clicked()
            tryCompare(confirmDialogBridge, "open", true, 1000)
            tryCompare(win.confirmDialog, "opened", true, 1000)
            win.confirmDialog.confirm()

            // Step 2: VerifyFirst returns RollbackConflict -> destructive overwrite confirmation opens
            tryCompare(conflictSpy, "count", 1, 2000)
            compare(conflictSpy.signalArguments[0][0], 2)
            compare(auditViewModel.hasPendingConflict, true)
            compare(auditViewModel.conflictEntryId, 2)

            tryCompare(confirmDialogBridge, "open", true, 1000)
            tryCompare(win.confirmDialog, "opened", true, 1000)
            compare(win.confirmDialog.riskLevel, "destructive")
            compare(win.confirmDialog.needsAck, true)
            compare(win.confirmDialog.canConfirm, false)

            // Confirming without ack checkbox is blocked
            win.confirmDialog.confirm()
            compare(win.confirmDialog.opened, true)
            compare(succeededSpy.count, 0)

            // Check mandatory acknowledgement via keyboard (Shift+Tab from Cancel -> Ack checkbox -> Space)
            tryCompare(win.confirmDialog, "cancelHasFocus", true, 1000)
            keyClick(Qt.Key_Tab, Qt.ShiftModifier)
            tryCompare(win.confirmDialog, "ackHasFocus", true, 1000)
            keyClick(Qt.Key_Space)
            compare(win.confirmDialog.ackChecked, true)
            compare(win.confirmDialog.canConfirm, true)

            // Confirm overwrite -> executes RollbackMode::OverwriteConfirmed
            win.confirmDialog.confirm()
            tryCompare(succeededSpy, "count", 1, 2000)
            compare(succeededSpy.signalArguments[0][0], 2)
            compare(auditHarness.settingOverwriteCalls(), 1)
            compare(auditViewModel.hasPendingConflict, false)
            tryCompare(win.auditPageView, "rollbackButtonEnabled", false, 2000)
        }

        function test_rollback_conflict_cancel_preserves_external_state() {
            var win = createTemporaryObject(mainWindowComp, testRoot)
            verify(win !== null)
            navigationController.navigateTo("audit")

            var conflictSpy = createTemporaryObject(spyComp, testRoot, {
                target: auditViewModel,
                signalName: "rollbackConflictDetected"
            })

            var row2 = findRowById(2)
            verify(row2 >= 0)
            win.auditPageView.openDrawerForRow(row2)

            win.auditPageView.rollbackButton.clicked()
            tryCompare(win.confirmDialog, "opened", true, 1000)
            win.confirmDialog.confirm()

            // Wait for conflict overwrite dialog
            tryCompare(conflictSpy, "count", 1, 2000)
            tryCompare(win.confirmDialog, "opened", true, 1000)
            compare(win.confirmDialog.riskLevel, "destructive")

            // Cancel overwrite dialog -> must NOT call OverwriteConfirmed
            win.confirmDialog.cancel()
            tryCompare(win.confirmDialog, "opened", false, 1000)
            tryCompare(auditViewModel, "hasPendingConflict", false, 1000)
            compare(auditHarness.settingOverwriteCalls(), 0)
            compare(auditViewModel.selectedEntry.rolledBack, false)
            compare(win.auditPageView.rollbackButtonEnabled, true)
        }

        function test_toolbar_mouse_click_tab_navigation_and_popup_z_order() {
            var page = createTemporaryObject(auditPageComp, testRoot, { auditViewModel: auditViewModel })
            verify(page !== null)
            tryCompare(page, "tableRowCount", 5, 1000)

            // Toolbar controls must be enabled, tab-focusable, and stacked above splitArea / LccDataTable
            compare(page.moduleSelect.enabled, true)
            compare(page.statusSelect.enabled, true)
            compare(page.searchInput.enabled, true)
            compare(page.reloadButton.enabled, true)
            compare(page.moduleSelect.activeFocusOnTab, true)
            compare(page.statusSelect.activeFocusOnTab, true)
            compare(page.searchInput.activeFocusOnTab, true)
            compare(page.reloadButton.activeFocusOnTab, true)
            verify(page.toolbarContainer.z > page.contentSplitArea.z)

            // 1. Mouse click on All Modules opens dropdown and allows selecting a filter
            mouseClick(page.moduleSelect)
            tryCompare(page.moduleSelect, "popupOpen", true, 1000)
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)
            tryCompare(page.moduleSelect, "popupOpen", false, 1000)
            verify(auditViewModel.moduleFilter !== "all")

            // Reset filters before testing status select
            auditViewModel.clearFilters()
            tryCompare(page, "tableRowCount", 5, 1000)

            // 2. Mouse click on All Statuses opens dropdown and Escape closes it
            mouseClick(page.statusSelect)
            tryCompare(page.statusSelect, "popupOpen", true, 1000)
            keyClick(Qt.Key_Escape)
            tryCompare(page.statusSelect, "popupOpen", false, 1000)

            // 3. Mouse click on Search input focuses field and typing filters entries
            mouseClick(page.searchInput)
            tryCompare(page.searchInput, "inputActiveFocus", true, 1000)
            keyClick(Qt.Key_G)
            keyClick(Qt.Key_A)
            keyClick(Qt.Key_M)
            keyClick(Qt.Key_E)
            keyClick(Qt.Key_B)
            keyClick(Qt.Key_A)
            keyClick(Qt.Key_R)
            tryCompare(auditViewModel, "searchQuery", "gamebar", 1000)
            tryCompare(page, "tableRowCount", 1, 1000)

            // Clear search so Reset button hides and Tab sequence is Module -> Status -> Search -> Refresh
            auditViewModel.clearFilters()
            tryCompare(page, "tableRowCount", 5, 1000)

            // 4. Mouse click on Refresh button fires clicked() and reloads cleanly
            var refreshSpy = createTemporaryObject(spyComp, testRoot, {
                target: page.reloadButton,
                signalName: "clicked"
            })
            mouseClick(page.reloadButton)
            compare(refreshSpy.count, 1)
            tryCompare(auditViewModel, "loading", false, 2000)

            // 5. Logical Tab navigation across all 4 toolbar controls + Space activation
            page.moduleSelect.forceActiveFocus(Qt.TabFocusReason)
            tryCompare(page.moduleSelect, "activeFocus", true, 1000)

            keyClick(Qt.Key_Space)
            tryCompare(page.moduleSelect, "popupOpen", true, 1000)
            keyClick(Qt.Key_Escape)
            tryCompare(page.moduleSelect, "popupOpen", false, 1000)

            keyClick(Qt.Key_Tab)
            tryCompare(page.statusSelect, "activeFocus", true, 1000)

            keyClick(Qt.Key_Tab)
            tryCompare(page.searchInput, "activeFocus", true, 1000)
            compare(page.searchInput.inputActiveFocus, true)

            keyClick(Qt.Key_Tab)
            tryCompare(page.reloadButton, "activeFocus", true, 1000)

            keyClick(Qt.Key_Space)
            compare(refreshSpy.count, 2)
            tryCompare(auditViewModel, "loading", false, 2000)
        }
    }
}
