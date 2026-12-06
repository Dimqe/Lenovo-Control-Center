import QtQuick
import QtTest
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components
import LegionControlCenter.Shell
import LegionControlCenter.Pages

Item {
    id: testRoot
    width: 900
    height: 700

    // Pre-warmed LauncherWindow instance (mirrors MainWindow shell lifecycle)
    LauncherWindow {
        id: prewarmedLauncher
        launcherViewModel: testLauncherVm
        closeOnFocusLoss: false
    }

    CustomCommandsSection {
        id: customCommandsSection
        anchors.fill: parent
        anchors.margins: Theme.space4
        launcherViewModel: testLauncherVm
    }

    TestCase {
        id: testCase
        name: "LauncherWindowTest"
        when: windowShown

        function init() {
            testLauncherVm.closeLauncher()
            testProbe.reset()
            testProbe.setHotkeyConflict(false)
            testLauncherVm.bindGlobalHotkey("Ctrl+Shift+Space")
        }

        function test_01_prewarmed_open_latency_and_dimensions() {
            compare(prewarmedLauncher.visible, false)
            verify(prewarmedLauncher.width <= 640)
            verify(prewarmedLauncher.width >= 460)
            verify(testLauncherVm.indexedCount >= 10)

            var t0 = Date.now()
            testLauncherVm.openLauncher()
            var elapsedMs = Date.now() - t0

            compare(testLauncherVm.open, true)
            compare(prewarmedLauncher.visible, true)
            verify(testLauncherVm.lastOpenLatencyMs < 50.0,
                "Expected ViewModel open latency < 50 ms, got " + testLauncherVm.lastOpenLatencyMs)
            verify(elapsedMs < 50,
                "Expected wall-clock palette open < 50 ms, got " + elapsedMs + " ms")
            verify(testLauncherVm.results.length > 0)
            compare(testLauncherVm.selectedIndex, 0)
        }

        function test_02_realtime_search_and_auto_reset() {
            testLauncherVm.openLauncher()
            compare(testLauncherVm.query, "")

            testLauncherVm.query = "opt"
            verify(testLauncherVm.results.length > 0)
            compare(testLauncherVm.results[0].title, "Open Optimizer Hub")
            compare(testLauncherVm.selectedIndex, 0)

            testLauncherVm.query = "zzz-nonexistent-query-999"
            compare(testLauncherVm.results.length, 0)

            // Closing auto-resets query and selection
            testLauncherVm.closeLauncher()
            compare(testLauncherVm.open, false)
            compare(prewarmedLauncher.visible, false)
            compare(testLauncherVm.query, "")

            // Reopening starts clean with full ranked results
            testLauncherVm.openLauncher()
            compare(testLauncherVm.query, "")
            compare(testLauncherVm.selectedIndex, 0)
            verify(testLauncherVm.results.length > 0)
        }

        function test_03_full_keyboard_navigation_enter_ctrl_enter_and_esc() {
            testLauncherVm.openLauncher()
            tryCompare(prewarmedLauncher, "visible", true, 500)
            compare(testLauncherVm.selectedIndex, 0)

            // Down / Up / Tab navigation on the launcher search field
            prewarmedLauncher.searchField.forceActiveFocus()
            testProbe.sendKeyToWindow(prewarmedLauncher, Qt.Key_Down, Qt.NoModifier)
            compare(testLauncherVm.selectedIndex, 1)

            testProbe.sendKeyToWindow(prewarmedLauncher, Qt.Key_Up, Qt.NoModifier)
            compare(testLauncherVm.selectedIndex, 0)

            testProbe.sendKeyToWindow(prewarmedLauncher, Qt.Key_Tab, Qt.NoModifier)
            compare(testLauncherVm.selectedIndex, 1)

            // Filter to built-in command and execute via Enter
            testLauncherVm.query = "Open Optimizer"
            verify(testLauncherVm.results.length > 0)
            compare(testLauncherVm.results[0].id, "cmd:lcc.nav.optimizer")

            prewarmedLauncher.searchField.forceActiveFocus()
            testProbe.sendKeyToWindow(prewarmedLauncher, Qt.Key_Return, Qt.NoModifier)
            compare(testLauncherVm.open, false)
            compare(prewarmedLauncher.visible, false)
            compare(testProbe.lastBuiltInCommand, "lcc.nav.optimizer")

            // Reopen, filter to elevated-capable app and execute via Ctrl+Enter
            testLauncherVm.openLauncher()
            testLauncherVm.query = "Windows Terminal"
            verify(testLauncherVm.results.length > 0)
            compare(testLauncherVm.results[0].id, "app:wt")
            compare(testLauncherVm.results[0].supportsElevation, true)

            prewarmedLauncher.searchField.forceActiveFocus()
            testProbe.sendKeyToWindow(prewarmedLauncher, Qt.Key_Return, Qt.ControlModifier)
            compare(testLauncherVm.open, false)
            tryCompare(testProbe, "lastExecutedAppId", "app:wt", 1000)
            compare(testProbe.lastExecutedElevated, true)

            // Reopen and close via Escape
            testLauncherVm.openLauncher()
            compare(testLauncherVm.open, true)
            prewarmedLauncher.searchField.forceActiveFocus()
            testProbe.sendKeyToWindow(prewarmedLauncher, Qt.Key_Escape, Qt.NoModifier)
            compare(testLauncherVm.open, false)
            compare(prewarmedLauncher.visible, false)
        }

        function test_04_global_hotkey_marshaling_conflict_and_custom_commands_crud() {
            // Cross-thread global hotkey trigger marshals cleanly to open pre-warmed palette
            compare(testLauncherVm.open, false)
            testProbe.simulateGlobalHotkey()
            tryCompare(testLauncherVm, "open", true, 1000)
            compare(prewarmedLauncher.visible, true)
            testLauncherVm.closeLauncher()

            // Hotkey conflict detection preserves active hotkey and surfaces error
            testProbe.setHotkeyConflict(true)
            var conflictOk = testLauncherVm.bindGlobalHotkey("Alt+Space")
            compare(conflictOk, false)
            compare(testLauncherVm.statusIsError, true)
            compare(testLauncherVm.activeGlobalHotkey, "Ctrl+Shift+Space")

            // Rebinding succeeds once conflict clears
            testProbe.setHotkeyConflict(false)
            var rebindOk = testLauncherVm.bindGlobalHotkey("Alt+Space")
            compare(rebindOk, true)
            compare(testLauncherVm.statusIsError, false)
            compare(testLauncherVm.activeGlobalHotkey, "Alt+Space")

            // Security policy rejects shell interpreters in Custom Commands
            var blocked = testLauncherVm.saveCustomCommand(
                "", "Bad Shell", "", "C:\\Windows\\System32\\cmd.exe", "/c whoami", false)
            compare(blocked, false)
            compare(testLauncherVm.statusIsError, true)
            compare(testLauncherVm.customCommands.length, 0)

            // Valid custom command CRUD succeeds and updates CustomCommandsSection model
            var added = testLauncherVm.saveCustomCommand(
                "gpu-bench", "GPU Bench", "Run benchmark", "C:\\Tools\\gpu_bench.exe", "--quiet", true)
            compare(added, true)
            compare(testLauncherVm.statusIsError, false)
            compare(testLauncherVm.customCommands.length, 1)
            compare(customCommandsSection.commandList.length, 1)
            compare(customCommandsSection.commandList[0].title, "GPU Bench")
            compare(customCommandsSection.commandList[0].supportsElevation, true)

            var removed = testLauncherVm.deleteCustomCommand("gpu-bench")
            compare(removed, true)
            compare(testLauncherVm.customCommands.length, 0)
            compare(customCommandsSection.commandList.length, 0)
        }
    }
}
