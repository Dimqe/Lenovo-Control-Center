import QtQuick
import QtTest
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components
import LegionControlCenter.Pages

Item {
    id: testRoot
    width: 1120
    height: 720

    AutomationPage {
        id: automationPage
        anchors.fill: parent
        anchors.margins: Theme.space4
        automationViewModel: testAutomationVm
    }

    TestCase {
        id: testCase
        name: "AutomationPageTest"
        when: windowShown

        function init() {
            testProbe.reset()
            testAutomationVm.cancelScriptPreview()
            testAutomationVm.clearLogs()
        }

        function test_01_profiles_crud_and_persistence() {
            compare(testAutomationVm.profiles.length, 1)
            compare(testAutomationVm.activeProfileId, "default")

            // Cannot delete the last remaining profile
            compare(testAutomationVm.deleteProfile("default"), false)
            compare(testAutomationVm.statusIsError, true)

            // Create a new profile and switch between profiles
            compare(testAutomationVm.createProfile("Night Work"), true)
            compare(testAutomationVm.profiles.length, 2)
            compare(testAutomationVm.activeProfileName, "Night Work")

            compare(testAutomationVm.renameActiveProfile("Night Focus"), true)
            compare(testAutomationVm.activeProfileName, "Night Focus")

            const createdId = testAutomationVm.activeProfileId
            compare(testAutomationVm.selectProfile("default"), true)
            compare(testAutomationVm.activeProfileId, "default")

            // Reload from disk preserves both profiles
            compare(testAutomationVm.loadProfiles(), true)
            compare(testAutomationVm.profiles.length, 2)

            compare(testAutomationVm.deleteProfile(createdId), true)
            compare(testAutomationVm.profiles.length, 1)
        }

        function test_02_rule_builder_crud_hotkey_conflict_and_rs09_guard() {
            // Save a valid hotkey -> WASAPI audio volume rule
            const ok1 = testAutomationVm.saveRule(
                "",
                "Quiet Mode",
                "hotkey",
                JSON.stringify({ hotkey: "Ctrl+Alt+F9" }),
                "audio_volume",
                JSON.stringify({ volumePercent: 65, muted: false }),
                500,
                15000,
                true)
            compare(ok1, true)
            compare(testAutomationVm.rules.length, 1)
            const firstId = testAutomationVm.rules[0].id

            // Duplicate hotkey conflict detection across rules
            const conflictMsg = testAutomationVm.validateRuleHotkey("Ctrl+Alt+F9", "")
            verify(conflictMsg.length > 0, "Expected duplicate hotkey conflict error")

            // OS-reserved combo (Win+L) rejected
            const reservedMsg = testAutomationVm.validateRuleHotkey("Win+L", "")
            verify(reservedMsg.length > 0, "Expected OS-reserved hotkey error")

            // Saving duplicate hotkey fails cleanly
            const dupSave = testAutomationVm.saveRule(
                "",
                "Conflict Rule",
                "hotkey",
                JSON.stringify({ hotkey: "Ctrl+Alt+F9" }),
                "toast",
                JSON.stringify({ title: "Hi", message: "Test" }),
                500,
                15000,
                true)
            compare(dupSave, false)
            compare(testAutomationVm.statusIsError, true)

            // RS-09 enforcement: setDefaultDevice rejected in Rule Builder
            const badAudio = testAutomationVm.saveRule(
                "",
                "Bad Audio Switch",
                "manual",
                "{}",
                "audio_volume",
                JSON.stringify({ setDefaultDevice: "{0.0.0.00000000}.{other}" }),
                500,
                15000,
                true)
            compare(badAudio, false)
            compare(testAutomationVm.statusIsError, true)

            // Clean up
            compare(testAutomationVm.deleteRule(firstId), true)
            compare(testAutomationVm.rules.length, 0)
        }

        function test_03_imported_profile_resets_approval_and_requires_preview() {
            const importedJson = JSON.stringify({
                schemaVersion: 1,
                id: "ext-prof",
                name: "Shared Script Profile",
                enabled: true,
                rules: [
                    {
                        id: "imported-ps-rule",
                        name: "Shared Diagnostics",
                        enabled: true,
                        requiresReview: false,
                        triggerType: "manual",
                        triggerParamsJson: "{}",
                        cooldownMs: 500,
                        actions: [
                            {
                                actionId: "act-1",
                                actionType: "powershell",
                                paramsJson: JSON.stringify({ script: "Write-Output 'Hello'" }),
                                timeoutMs: 15000,
                                approvedContentSha256: "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
                            }
                        ]
                    }
                ]
            })

            compare(testAutomationVm.importProfileJson(importedJson), true)
            compare(testAutomationVm.rules.length, 1)

            // Imported script rule MUST clear approval and be flagged 'Needs Review' & disabled
            const importedRule = testAutomationVm.rules[0]
            compare(importedRule.requiresReview, true)
            compare(importedRule.enabled, false)
            compare(importedRule.approved, false)
            compare(importedRule.approvedSha256, "")

            // Enabling or running before manual preview confirmation MUST be blocked
            compare(testAutomationVm.setRuleEnabled(importedRule.id, true), false)
            compare(testAutomationVm.runRuleNow(importedRule.id), false)
            compare(testProbe.scriptRuns, 0)

            // Open Script Preview Dialog -> shows exact script and 64-char SHA-256
            compare(testAutomationVm.requestScriptPreview(importedRule.id), true)
            compare(testAutomationVm.scriptPreviewOpen, true)
            tryCompare(automationPage.scriptPreviewModal, "opened", true, 500)
            compare(testAutomationVm.scriptPreviewCode, "Write-Output 'Hello'")
            compare(testAutomationVm.scriptPreviewSha256.length, 64)

            // Confirm approval -> clears requiresReview, stamps SHA-256, enables rule
            compare(testAutomationVm.confirmScriptApproval(), true)
            compare(testAutomationVm.scriptPreviewOpen, false)
            compare(testAutomationVm.rules[0].requiresReview, false)
            compare(testAutomationVm.rules[0].enabled, true)
            compare(testAutomationVm.rules[0].approved, true)
            compare(testAutomationVm.rules[0].approvedSha256.length, 64)

            // Now running succeeds and streams stdout to Live Console
            compare(testAutomationVm.runRuleNow(importedRule.id), true)
            tryCompare(testProbe, "scriptRuns", 1, 2000)
            tryCompare(testAutomationVm, "actionExecuting", false, 2000)
            verify(testAutomationVm.logEntries.length > 0)
        }

        function test_04_editing_script_invalidates_approval_and_stop_button_works() {
            // Edit the previously approved PowerShell rule's script -> MUST invalidate approval!
            const ruleId = testAutomationVm.rules[0].id
            const editedOk = testAutomationVm.saveRule(
                ruleId,
                "Shared Diagnostics",
                "manual",
                "{}",
                "powershell",
                JSON.stringify({ script: "LONG_SLEEP" }),
                500,
                15000,
                true)
            compare(editedOk, true)
            compare(testAutomationVm.rules[0].requiresReview, true)
            compare(testAutomationVm.rules[0].enabled, false)
            compare(testAutomationVm.rules[0].approved, false)
            compare(testAutomationVm.rules[0].approvedSha256, "")
            compare(testAutomationVm.runRuleNow(ruleId), false)

            // Re-approve the edited LONG_SLEEP script via preview
            compare(testAutomationVm.requestScriptPreview(ruleId), true)
            compare(testAutomationVm.confirmScriptApproval(), true)
            compare(testAutomationVm.rules[0].approved, true)

            // Run LONG_SLEEP, wait for live stdout streaming to confirm in-flight execution,
            // then press Live Console Stop -> cancels promptly!
            compare(testAutomationVm.runRuleNow(ruleId), true)
            tryCompare(testAutomationVm, "actionExecuting", true, 500)
            tryVerify(function() {
                for (let i = 0; i < testAutomationVm.logEntries.length; ++i) {
                    if (testAutomationVm.logEntries[i].message.indexOf("LONG_SLEEP_STARTED") >= 0) {
                        return true
                    }
                }
                return false
            }, 2000)
            testAutomationVm.stopRunningActions()
            tryCompare(testAutomationVm, "actionExecuting", false, 2000)
            tryCompare(testProbe, "scriptRuns", 1, 2000)
            compare(testProbe.lastScriptCancelled, true)
        }
    }
}
