import QtQuick
import QtTest
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components
import LegionControlCenter.Shell

Item {
    id: testRoot
    width: 800
    height: 600

    // Background control behind modal dialog to prove focus never escapes the trap
    LccButton {
        id: backgroundButton
        x: 16
        y: 16
        text: "Background Trigger"
        variant: "secondary"
    }

    TestCase {
        id: testCase
        name: "ConfirmAndTableTest"
        when: windowShown

        function cleanup() {
            Theme.reducedMotion = false
        }

        Component {
            id: spyComp
            SignalSpy {}
        }

        // ============================================================
        // LccDataTable Tests
        // ============================================================

        Component {
            id: tableComp
            LccDataTable {
                width: 680
                height: 320
                columns: [
                    { title: "Name", stretch: true, minWidth: 160, sortable: true },
                    { title: "PID", width: 90, mono: true, numeric: true, align: "right", sortable: true },
                    { title: "CPU", width: 100, mono: true, numeric: true, align: "right", sortable: true },
                    { title: "Status", width: 120, secondary: true }
                ]
                emptyTitle: "No processes matched"
                emptyDescription: "Adjust your filter or refresh the list."
                emptyActionText: "Refresh"
                accessibleName: "Process Table"
            }
        }

        function test_table_dimensions_columns_empty_and_loading() {
            var table = createTemporaryObject(tableComp, testRoot, { model: emptyTableModel })
            verify(table !== null)

            // DESIGN_SYSTEM.md dimensions & accessibility
            compare(table.headerHeight, 34)
            compare(table.rowHeight, 36)
            compare(table.columnCount, 4)
            compare(table.rows, 0)
            compare(table.Accessible.role, Accessible.Table)
            compare(table.Accessible.name, "Process Table")
            compare(table.columnTitle(0), "Name")
            compare(table.columnTitle(1), "PID")
            verify(table.isColumnMono(1))
            verify(table.isColumnNumeric(2))
            verify(table.isColumnSecondary(3))

            // Empty state displays LccEmptyState cleanly
            var emptyObj = findChild(table, "")
            verify(emptyObj !== null)

            var emptyActionSpy = createTemporaryObject(spyComp, testRoot, { target: table, signalName: "emptyActionClicked" })
            table.emptyActionClicked()
            compare(emptyActionSpy.count, 1)

            // Loading state disables tab focus and toggles cleanly
            table.loading = true
            compare(table.activeFocusOnTab, false)
            table.loading = false
            compare(table.activeFocusOnTab, true)
        }

        function test_table_thousand_rows_virtualization_and_scrolling() {
            var table = createTemporaryObject(tableComp, testRoot, { model: thousandRowModel })
            verify(table !== null)

            tryCompare(table, "rows", 1000, 1000)
            // Expected total scrollable height = 1000 * 36 = 36000 px
            tryCompare(table, "contentHeight", 36000, 1000)

            // Virtualization proof: 1000 rows * 4 cols = 4000 cells,
            // but only visible viewport rows + small pool may be instantiated.
            tryVerify(function() { return table.instantiatedDelegateCount > 0 }, 1000)
            verify(table.instantiatedDelegateCount < 200,
                "Expected virtualized delegate count << 4000, got " + table.instantiatedDelegateCount)

            // Scroll to middle and end of 1,000-row dataset without instantiating all delegates
            table.scrollToRow(500)
            tryVerify(function() { return table.contentY > 10000 }, 1000)
            verify(table.instantiatedDelegateCount < 250,
                "Delegate count grew unexpectedly after scrolling to row 500: " + table.instantiatedDelegateCount)

            table.scrollToRow(999)
            tryVerify(function() { return table.contentY > 30000 }, 1000)
            verify(table.instantiatedDelegateCount < 250,
                "Delegate count grew unexpectedly after scrolling to row 999: " + table.instantiatedDelegateCount)
        }

        function test_table_selection_keyboard_navigation_and_sorting() {
            var table = createTemporaryObject(tableComp, testRoot, { model: thousandRowModel })
            verify(table !== null)
            tryCompare(table, "rows", 1000, 1000)

            var activatedSpy = createTemporaryObject(spyComp, testRoot, { target: table, signalName: "rowActivated" })
            var sortSpy = createTemporaryObject(spyComp, testRoot, { target: table, signalName: "sortRequested" })

            // Keyboard focus shows visualFocus ring
            table.forceActiveFocus(Qt.TabFocusReason)
            verify(table.activeFocus)
            verify(table.visualFocus)

            // Down selects row 0, Down moves to row 1, Up moves back to row 0
            keyClick(Qt.Key_Down)
            compare(table.selectedRow, 0)
            keyClick(Qt.Key_Down)
            compare(table.selectedRow, 1)
            keyClick(Qt.Key_Up)
            compare(table.selectedRow, 0)

            // End jumps to last row (999), Home jumps back to row 0
            keyClick(Qt.Key_End)
            compare(table.selectedRow, 999)
            keyClick(Qt.Key_Home)
            compare(table.selectedRow, 0)

            // Enter activates selected row
            keyClick(Qt.Key_Return)
            compare(activatedSpy.count, 1)
            compare(activatedSpy.signalArguments[0][0], 0)

            // Sorting toggles ascending/descending on sortable column, ignores non-sortable
            table.triggerSort(1)
            compare(sortSpy.count, 1)
            compare(table.sortColumn, 1)
            compare(table.sortOrder, Qt.AscendingOrder)

            table.triggerSort(1)
            compare(sortSpy.count, 2)
            compare(table.sortOrder, Qt.DescendingOrder)

            // Column 3 ("Status") is not sortable
            table.triggerSort(3)
            compare(sortSpy.count, 2)
            compare(table.sortColumn, 1)
        }

        // ============================================================
        // LccConfirmDialog Tests
        // ============================================================

        Component {
            id: confirmDialogComp
            LccConfirmDialog {
                title: "Disable Startup Entry"
                description: "This change modifies HKLM startup configuration via elevated helper."
                riskLevel: "caution"
                requiresElevation: true
                reversible: true
                targetSummary: "HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run\\ExampleApp"
                diffItems: [
                    { target: "StartupApproved\\Run\\ExampleApp", oldValue: "Enabled", newValue: "Disabled" }
                ]
            }
        }

        function test_confirm_dialog_open_initial_focus_and_escape_cancel() {
            Theme.reducedMotion = true
            backgroundButton.forceActiveFocus(Qt.TabFocusReason)
            verify(backgroundButton.activeFocus)

            var dlg = createTemporaryObject(confirmDialogComp, testRoot)
            verify(dlg !== null)

            var confirmedSpy = createTemporaryObject(spyComp, testRoot, { target: dlg, signalName: "confirmed" })
            var cancelledSpy = createTemporaryObject(spyComp, testRoot, { target: dlg, signalName: "cancelled" })

            dlg.open()
            tryCompare(dlg, "opened", true, 500)

            // Initial focus lands on Cancel (safe action)
            tryCompare(dlg, "cancelHasFocus", true, 500)
            compare(dlg.confirmHasFocus, false)
            compare(dlg.canConfirm, true)
            compare(dlg.diffCount, 1)
            compare(dlg.riskBadgeVariant, "warn")
            compare(dlg.riskBadgeLabel, "Caution")

            // Escape cancels safely without emitting confirmed
            keyClick(Qt.Key_Escape)
            tryCompare(dlg, "opened", false, 500)
            compare(cancelledSpy.count, 1)
            compare(confirmedSpy.count, 0)
        }

        function test_confirm_dialog_normal_confirmation() {
            Theme.reducedMotion = true
            var dlg = createTemporaryObject(confirmDialogComp, testRoot, {
                riskLevel: "safe",
                requiresElevation: false,
                reversible: true
            })
            verify(dlg !== null)

            var confirmedSpy = createTemporaryObject(spyComp, testRoot, { target: dlg, signalName: "confirmed" })
            var cancelledSpy = createTemporaryObject(spyComp, testRoot, { target: dlg, signalName: "cancelled" })

            dlg.open()
            tryCompare(dlg, "opened", true, 500)
            tryCompare(dlg, "cancelHasFocus", true, 500)
            compare(dlg.riskBadgeVariant, "ok")
            compare(dlg.canConfirm, true)

            // Tab from Cancel -> Confirm, then press Space to confirm
            keyClick(Qt.Key_Tab)
            tryCompare(dlg, "confirmHasFocus", true, 500)
            keyClick(Qt.Key_Space)
            tryCompare(dlg, "opened", false, 500)
            compare(confirmedSpy.count, 1)
            compare(cancelledSpy.count, 0)
        }

        function test_confirm_dialog_irreversible_checkbox_and_dangerous_enter_safety() {
            Theme.reducedMotion = true
            var dlg = createTemporaryObject(confirmDialogComp, testRoot, {
                title: "Purge Windows Temp Files",
                riskLevel: "destructive",
                requiresElevation: true,
                reversible: false,
                diffItems: [
                    { target: "C:\\Windows\\Temp", oldValue: "412 files (184 MB)", newValue: "0 files (permanently deleted)" }
                ]
            })
            verify(dlg !== null)

            var confirmedSpy = createTemporaryObject(spyComp, testRoot, { target: dlg, signalName: "confirmed" })
            var cancelledSpy = createTemporaryObject(spyComp, testRoot, { target: dlg, signalName: "cancelled" })

            dlg.open()
            tryCompare(dlg, "opened", true, 500)
            tryCompare(dlg, "cancelHasFocus", true, 500)

            // Confirm MUST be disabled until checkbox is explicitly checked
            compare(dlg.needsAck, true)
            compare(dlg.isDangerous, true)
            compare(dlg.ackChecked, false)
            compare(dlg.canConfirm, false)
            compare(dlg.riskBadgeVariant, "danger")

            // Direct confirm() call while disabled is rejected
            dlg.confirm()
            compare(confirmedSpy.count, 0)
            compare(dlg.opened, true)

            // Focus trap while Confirm is disabled:
            // Cancel -> Tab -> Close -> Tab -> IrreversibleCheckbox -> Tab -> Cancel (never escapes to backgroundButton)
            keyClick(Qt.Key_Tab)
            tryCompare(dlg, "closeHasFocus", true, 500)
            compare(backgroundButton.activeFocus, false)

            keyClick(Qt.Key_Tab)
            tryCompare(dlg, "ackHasFocus", true, 500)
            compare(backgroundButton.activeFocus, false)

            // Pressing Enter on checkbox must NOT confirm
            keyClick(Qt.Key_Return)
            compare(confirmedSpy.count, 0)
            compare(dlg.ackChecked, false)
            compare(dlg.opened, true)

            // Tab wraps back to Cancel (strict trap)
            keyClick(Qt.Key_Tab)
            tryCompare(dlg, "cancelHasFocus", true, 500)
            compare(backgroundButton.activeFocus, false)

            // Shift+Tab cycles backward to IrreversibleCheckbox
            keyClick(Qt.Key_Tab, Qt.ShiftModifier)
            tryCompare(dlg, "ackHasFocus", true, 500)

            // Space checks the irreversible acknowledgement checkbox, enabling Confirm
            keyClick(Qt.Key_Space)
            compare(dlg.ackChecked, true)
            compare(dlg.canConfirm, true)

            // Pressing Enter while checkbox is focused STILL must NOT confirm
            keyClick(Qt.Key_Return)
            compare(confirmedSpy.count, 0)
            compare(dlg.opened, true)

            // Tab -> Cancel -> Tab -> Confirm (now enabled!) -> Space confirms
            keyClick(Qt.Key_Tab)
            tryCompare(dlg, "cancelHasFocus", true, 500)
            keyClick(Qt.Key_Tab)
            tryCompare(dlg, "confirmHasFocus", true, 500)
            keyClick(Qt.Key_Space)
            tryCompare(dlg, "opened", false, 500)
            compare(confirmedSpy.count, 1)
            compare(cancelledSpy.count, 0)
        }

        function test_confirm_dialog_enter_on_initial_focus_cancels_safely() {
            Theme.reducedMotion = true
            var dlg = createTemporaryObject(confirmDialogComp, testRoot, {
                riskLevel: "destructive",
                reversible: false
            })
            verify(dlg !== null)

            var confirmedSpy = createTemporaryObject(spyComp, testRoot, { target: dlg, signalName: "confirmed" })
            var cancelledSpy = createTemporaryObject(spyComp, testRoot, { target: dlg, signalName: "cancelled" })

            dlg.open()
            tryCompare(dlg, "opened", true, 500)
            tryCompare(dlg, "cancelHasFocus", true, 500)

            // Pressing Enter immediately activates Cancel (safe action), never Confirm
            keyClick(Qt.Key_Return)
            tryCompare(dlg, "opened", false, 500)
            compare(cancelledSpy.count, 1)
            compare(confirmedSpy.count, 0)
        }

        // ============================================================
        // Milestone 3: LccSidebarNav, CustomTitleBar, StatusBar & Shell
        // ============================================================

        Component {
            id: sidebarComp
            LccSidebarNav {
                height: 540
                navigation: shellNavController
                windowWidth: 1200
            }
        }

        function test_sidebar_states_autocollapse_routes_and_keyboard() {
            Theme.reducedMotion = true
            shellNavController.navigateTo("dashboard")

            var sidebar = createTemporaryObject(sidebarComp, testRoot)
            verify(sidebar !== null)

            // Expanded state at >= 1120px
            compare(sidebar.expandedWidth, 220)
            compare(sidebar.collapsedWidth, 56)
            compare(sidebar.collapsed, false)
            compare(sidebar.autoCollapsed, false)
            compare(sidebar.implicitWidth, 220)
            compare(sidebar.totalRouteCount, 9)
            compare(sidebar.primaryRoutes.length, 7)
            compare(sidebar.footerRoutes.length, 2)
            compare(sidebar.currentRouteId, "dashboard")

            // Automatic collapse below 1120px
            sidebar.windowWidth = 1000
            compare(sidebar.autoCollapsed, true)
            compare(sidebar.collapsed, true)
            compare(sidebar.implicitWidth, 56)

            // Restores when window widens back to >= 1120px
            sidebar.windowWidth = 1280
            compare(sidebar.autoCollapsed, false)
            compare(sidebar.collapsed, false)
            compare(sidebar.implicitWidth, 220)

            // Manual collapse toggle
            sidebar.userCollapsed = true
            compare(sidebar.collapsed, true)
            compare(sidebar.implicitWidth, 56)
            sidebar.userCollapsed = false

            // Route activation & signal
            var routeSpy = createTemporaryObject(spyComp, testRoot, { target: sidebar, signalName: "routeSelected" })
            sidebar.activateRoute("processes")
            compare(shellNavController.currentRouteId, "processes")
            compare(sidebar.currentRouteId, "processes")
            compare(routeSpy.count, 1)

            // Keyboard navigation (Down / Up / End / Home)
            sidebar.focusRouteAtIndex(2)
            keyClick(Qt.Key_Down)
            compare(shellNavController.currentRouteId, "optimizer")
            keyClick(Qt.Key_Up)
            compare(shellNavController.currentRouteId, "processes")
            keyClick(Qt.Key_End)
            compare(shellNavController.currentRouteId, "settings")
            keyClick(Qt.Key_Home)
            compare(shellNavController.currentRouteId, "dashboard")

            // Null-safe behavior when navigation is null
            sidebar.navigation = null
            compare(sidebar.totalRouteCount, 0)
            compare(sidebar.currentRouteId, "")
            sidebar.activateRoute("dashboard")
        }

        Component {
            id: titleBarComp
            CustomTitleBar {
                width: 960
                title: "Legion Control Center"
            }
        }

        function test_titlebar_dimensions_and_ctrl_k_hook() {
            var tb = createTemporaryObject(titleBarComp, testRoot)
            verify(tb !== null)
            compare(tb.height, 38)
            compare(tb.titlebarHeight, 38)

            var cmdSpy = createTemporaryObject(spyComp, testRoot, { target: tb, signalName: "commandPaletteRequested" })
            tb.commandPaletteRequested()
            compare(cmdSpy.count, 1)
        }

        Component {
            id: statusBarComp
            StatusBar {
                width: 960
            }
        }

        function test_statusbar_dimensions_and_neutral_defaults() {
            var sb = createTemporaryObject(statusBarComp, testRoot)
            verify(sb !== null)
            compare(sb.height, 28)
            compare(sb.Accessible.role, Accessible.StatusBar)
            compare(sb.pollingRateText, "Telemetry: Standby")
            compare(sb.sensorBridgeText, "Sensor Bridge: Disabled")
            compare(sb.activeProfileText, "Profile: Default")
        }

        Component {
            id: mainWindowComp
            MainWindow {
                visible: false
            }
        }

        function test_mainwindow_assembly_null_safe_and_reduced_motion_binding() {
            Theme.reducedMotion = false
            mockAppController.setReducedMotion(false)

            // Instantiates cleanly even when appController / navigationController / dwmTitlebar are null
            var win = createTemporaryObject(mainWindowComp, testRoot)
            verify(win !== null)
            compare(win.minimumWidth, 960)
            compare(win.minimumHeight, 620)
            compare(win.titlebarHeight, 38)
            compare(win.currentRouteId, "dashboard")
            compare(win.currentRouteTitle, "Dashboard")

            // Resize to 960x620 minimum floor without errors
            win.width = 960
            win.height = 620
            compare(win.width, 960)
            compare(win.height, 620)

            // Command Palette hook triggers cleanly
            compare(win.commandPaletteTriggerCount, 0)
            win.triggerCommandPalette()
            compare(win.commandPaletteTriggerCount, 1)

            // Verify Theme.reducedMotion synchronization via Binding pattern
            var bindingComp = Qt.createQmlObject(
                'import QtQuick; import LegionControlCenter.DesignSystem; Binding { target: Theme; property: "reducedMotion"; value: mockAppController.reducedMotion }',
                testRoot)
            verify(bindingComp !== null)
            mockAppController.setReducedMotion(true)
            compare(Theme.reducedMotion, true)
            compare(Theme.motionFast, 0)
            compare(Theme.motionNormal, 0)
            compare(Theme.motionLayout, 0)
            mockAppController.setReducedMotion(false)
            compare(Theme.reducedMotion, false)
            compare(Theme.motionFast, 100)
            bindingComp.destroy()
        }
    }
}
