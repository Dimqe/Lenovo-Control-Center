import QtQuick
import QtTest
import LegionControlCenter.DesignSystem
import LegionControlCenter.Pages

Item {
    id: root
    width: 1200
    height: 760

    readonly property var injectedVm: gamingViewModel

    GamingPage {
        id: page
        anchors.fill: parent
        gamingViewModel: root.injectedVm
    }

    TestCase {
        name: "GamingPageTests"
        when: windowShown

        function test_01_custom_game_crud_and_validation() {
            // Non-.exe path must be rejected
            compare(gamingViewModel.addCustomGame("Invalid Tool", "C:\\Tools\\script.bat"), false)
            compare(gamingViewModel.statusIsError, true)

            // Valid custom game added and selected
            compare(gamingViewModel.addCustomGame("Hades II", "C:\\Games\\Hades2\\Hades2.exe"), true)
            compare(gamingViewModel.statusIsError, false)
            verify(gamingViewModel.games.length >= 1)
            compare(gamingViewModel.selectedGameTitle, "Hades II")
            compare(gamingViewModel.selectedGameIsManual, true)

            const addedId = gamingViewModel.selectedGameId
            verify(addedId.length > 0)

            // Add a second game then remove the first
            compare(gamingViewModel.addCustomGame("Balatro", "C:\\Games\\Balatro\\Balatro.exe"), true)
            compare(gamingViewModel.removeCustomGame(addedId), true)
            compare(gamingViewModel.selectedGameTitle, "Balatro")
        }

        function test_02_profile_editor_rs09_and_manual_activation() {
            // Reject Realtime process priority
            compare(
                gamingViewModel.saveSelectedGameProfile(
                    "{8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c}",
                    true, 85,
                    true, false,
                    "realtime",
                    true, "top_right", 0.85,
                    true, true, true, false, true),
                false)
            compare(gamingViewModel.statusIsError, true)

            // Save valid RS-09 compliant profile (PowerPlan + WASAPI volume/mute + AboveNormal + HUD)
            compare(
                gamingViewModel.saveSelectedGameProfile(
                    "{8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c}",
                    true, 85,
                    true, false,
                    "above_normal",
                    true, "top_right", 0.85,
                    true, true, true, false, true),
                true)
            compare(gamingViewModel.statusIsError, false)
            compare(gamingViewModel.editAudioVolumePercent, 85)
            compare(gamingViewModel.editProcessPriority, "above_normal")
            compare(gamingViewModel.editHudEnabled, true)

            // Manual activation applies PowerPlan and WASAPI volume
            compare(gamingViewModel.activateProfileForSelectedGame(), true)
            compare(gamingViewModel.profileActive, true)
            compare(gamingProbe.activePowerPlan, "{8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c}")
            verify(Math.abs(gamingProbe.audioVolume - 0.85) < 0.01)

            // Manual deactivation restores original desktop PowerPlan and WASAPI volume
            compare(gamingViewModel.deactivateActiveProfile(), true)
            compare(gamingViewModel.profileActive, false)
            compare(gamingProbe.activePowerPlan, "{381b4222-f694-41f0-9685-ff5bb260df2e}")
            verify(Math.abs(gamingProbe.audioVolume - 0.45) < 0.01)
        }

        function test_03_hud_preview_and_borderless_windowed_notice() {
            // Honest Borderless Windowed notice must be present in profile editor
            verify(page.profileEditorView.borderlessNoticeBanner.visible)

            const showsBefore = gamingProbe.hudShowCount
            const hidesBefore = gamingProbe.hudHideCount

            gamingViewModel.toggleHudPreview()
            compare(gamingViewModel.hudPreviewVisible, true)
            compare(gamingProbe.hudVisible, true)
            compare(gamingProbe.hudShowCount, showsBefore + 1)

            gamingViewModel.toggleHudPreview()
            compare(gamingViewModel.hudPreviewVisible, false)
            compare(gamingProbe.hudVisible, false)
            compare(gamingProbe.hudHideCount, hidesBefore + 1)
        }

        function test_04_session_analytics_honest_unavailable_presentmon_and_interrupted() {
            gamingViewModel.refreshAnalytics()

            // PresentMon is AccessDenied -> must honestly report unavailable & "--" for FPS/frametime
            compare(gamingViewModel.presentMonAvailable, false)
            verify(gamingViewModel.presentMonStatusText.indexOf("Unavailable") !== -1)

            const summary = gamingViewModel.globalSummary
            verify(summary.totalSessions >= 2)
            compare(summary.avgFpsText, "--")
            compare(summary.onePercentLowText, "--")
            compare(summary.p99FrametimeText, "--")
            verify(summary.avgGpuTempText.indexOf("°C") !== -1)

            // Seeded interrupted session + thermal chart series are exposed cleanly
            verify(gamingViewModel.recentSessions.length >= 2)
            let foundInterrupted = false
            for (let i = 0; i < gamingViewModel.recentSessions.length; ++i) {
                const row = gamingViewModel.recentSessions[i]
                if (row.interrupted === true) {
                    foundInterrupted = true
                }
                compare(row.avgFpsText, "--")
            }
            verify(foundInterrupted)
            verify(gamingViewModel.sessionChartSeries.length >= 1)
        }
    }
}
