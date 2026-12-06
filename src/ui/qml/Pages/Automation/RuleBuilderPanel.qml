pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

/// Visual Rule Builder panel for creating and editing Automation rules (LCC-024).
LccCard {
    id: root

    property var automationViewModel: null
    property string editingRuleId: ""

    readonly property var vm: automationViewModel

    readonly property var triggerOptions: [
        { label: "Manual", value: "manual" },
        { label: "Global Hotkey", value: "hotkey" },
        { label: "Process Start/Exit", value: "process" },
        { label: "Power AC/Battery", value: "power" },
        { label: "Sensor Threshold", value: "sensor_threshold" }
    ]

    readonly property var actionOptions: [
        { label: "WASAPI Volume / Mute (RS-09)", value: "audio_volume" },
        { label: "Windows Power Plan", value: "power_plan" },
        { label: "Launch Application", value: "launch_app" },
        { label: "Close Application", value: "close_app" },
        { label: "Notification Toast", value: "toast" },
        { label: "Keyboard Macro (Opt-In)", value: "macro" },
        { label: "PowerShell Script (Job Sandbox)", value: "powershell" }
    ]

    readonly property string selectedTriggerType: triggerSelect.currentIndex >= 0 && triggerSelect.currentIndex < triggerOptions.length
        ? triggerOptions[triggerSelect.currentIndex].value : "manual"
    readonly property string selectedActionType: actionSelect.currentIndex >= 0 && actionSelect.currentIndex < actionOptions.length
        ? actionOptions[actionSelect.currentIndex].value : "audio_volume"

    readonly property string hotkeyValidationError: (selectedTriggerType === "hotkey" && vm && hotkeyInput.text.length > 0)
        ? vm.validateRuleHotkey(hotkeyInput.text, editingRuleId)
        : ""

    readonly property alias nameInputField: ruleNameInput
    readonly property alias hotkeyInputField: hotkeyInput
    readonly property alias scriptInputField: scriptTextArea

    signal ruleSaved()

    function resetForm() {
        editingRuleId = ""
        ruleNameInput.text = ""
        triggerSelect.currentIndex = 0
        actionSelect.currentIndex = 0
        hotkeyInput.text = "Ctrl+Alt+F9"
        processTriggerInput.text = ""
        powerStateSelect.currentIndex = 0
        sensorIdInput.text = "gpu.nvml.0.temp"
        sensorTriggerInput.text = "85"
        sensorResetInput.text = "75"
        volumeInput.text = "70"
        muteToggle.checked = false
        powerPlanGuidInput.text = "{381b4222-f694-41f0-9685-ff5bb260df2e}"
        exePathInput.text = ""
        exeArgsInput.text = ""
        closeProcInput.text = ""
        toastTitleInput.text = "Legion Automation"
        toastMsgInput.text = ""
        macroVkInput.text = "65"
        scriptTextArea.text = "Write-Output 'Hello from Legion Control Center'"
        timeoutInput.text = "15000"
    }

    function loadRuleForEdit(ruleObj) {
        if (!ruleObj) {
            return
        }
        resetForm()
        editingRuleId = ruleObj.id || ""
        ruleNameInput.text = ruleObj.name || ""

        for (let i = 0; i < triggerOptions.length; ++i) {
            if (triggerOptions[i].value === ruleObj.triggerType) {
                triggerSelect.currentIndex = i
                break
            }
        }
        for (let j = 0; j < actionOptions.length; ++j) {
            if (actionOptions[j].value === ruleObj.actionType) {
                actionSelect.currentIndex = j
                break
            }
        }

        timeoutInput.text = String(ruleObj.timeoutMs || 15000)

        try {
            const tp = JSON.parse(ruleObj.triggerParamsJson || "{}")
            if (tp.hotkey) hotkeyInput.text = String(tp.hotkey)
            if (tp.processName) processTriggerInput.text = String(tp.processName)
            if (tp.targetState) powerStateSelect.currentIndex = (tp.targetState === "battery") ? 1 : 0
            if (tp.sensorId) sensorIdInput.text = String(tp.sensorId)
            if (tp.triggerThreshold !== undefined) sensorTriggerInput.text = String(tp.triggerThreshold)
            if (tp.resetThreshold !== undefined) sensorResetInput.text = String(tp.resetThreshold)
        } catch (e) {}

        try {
            const ap = JSON.parse(ruleObj.actionParamsJson || "{}")
            if (ap.volumePercent !== undefined) volumeInput.text = String(ap.volumePercent)
            if (ap.muted !== undefined) muteToggle.checked = Boolean(ap.muted)
            if (ap.schemeGuid) powerPlanGuidInput.text = String(ap.schemeGuid)
            if (ap.executablePath) exePathInput.text = String(ap.executablePath)
            if (ap.arguments) exeArgsInput.text = String(ap.arguments)
            if (ap.processName) closeProcInput.text = String(ap.processName)
            if (ap.title) toastTitleInput.text = String(ap.title)
            if (ap.message) toastMsgInput.text = String(ap.message)
            if (ap.script) scriptTextArea.text = String(ap.script)
        } catch (e2) {}
    }

    function buildTriggerParamsJson() {
        if (selectedTriggerType === "hotkey") {
            return JSON.stringify({ hotkey: hotkeyInput.text.trim() })
        }
        if (selectedTriggerType === "process") {
            return JSON.stringify({ processName: processTriggerInput.text.trim(), mode: "start" })
        }
        if (selectedTriggerType === "power") {
            return JSON.stringify({ targetState: powerStateSelect.currentIndex === 1 ? "battery" : "ac" })
        }
        if (selectedTriggerType === "sensor_threshold") {
            return JSON.stringify({
                sensorId: sensorIdInput.text.trim(),
                direction: "above",
                triggerThreshold: Number(sensorTriggerInput.text) || 85,
                resetThreshold: Number(sensorResetInput.text) || 75,
                debounceMs: 2000
            })
        }
        return "{}"
    }

    function buildActionParamsJson() {
        if (selectedActionType === "audio_volume") {
            const pct = Math.max(0, Math.min(100, Number(volumeInput.text) || 0))
            return JSON.stringify({ volumePercent: pct, muted: muteToggle.checked })
        }
        if (selectedActionType === "power_plan") {
            return JSON.stringify({ schemeGuid: powerPlanGuidInput.text.trim() })
        }
        if (selectedActionType === "launch_app") {
            return JSON.stringify({ executablePath: exePathInput.text.trim(), arguments: exeArgsInput.text.trim() })
        }
        if (selectedActionType === "close_app") {
            return JSON.stringify({ processName: closeProcInput.text.trim(), gracefulFirst: true })
        }
        if (selectedActionType === "toast") {
            return JSON.stringify({ title: toastTitleInput.text.trim(), message: toastMsgInput.text.trim() })
        }
        if (selectedActionType === "macro") {
            const vk = Math.max(1, Math.min(254, parseInt(macroVkInput.text, 10) || 65))
            return JSON.stringify({ steps: [{ kind: "tap", vk: vk }] })
        }
        if (selectedActionType === "powershell") {
            return JSON.stringify({ script: scriptTextArea.text, preferPwsh: false })
        }
        return "{}"
    }

    cardPadding: Theme.space4

    ColumnLayout {
        width: parent.width
        spacing: Theme.space3

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space2

            Text {
                Layout.fillWidth: true
                text: root.editingRuleId.length > 0 ? "Edit Automation Rule" : "Rule Builder"
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeSectionTitle
                font.weight: Theme.typeSectionTitleWeight
            }

            LccButton {
                visible: root.editingRuleId.length > 0
                text: "New Rule"
                size: "sm"
                variant: "ghost"
                onClicked: root.resetForm()
            }
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: Theme.space3
            rowSpacing: Theme.space2

            LccInput {
                id: ruleNameInput
                Layout.fillWidth: true
                Layout.columnSpan: 2
                placeholderText: "Rule name (e.g. Night Quiet Audio)"
            }

            LccSelect {
                id: triggerSelect
                Layout.fillWidth: true
                model: root.triggerOptions
                currentIndex: 0
                accessibleName: "Trigger Type"
            }

            LccSelect {
                id: actionSelect
                Layout.fillWidth: true
                model: root.actionOptions
                currentIndex: 0
                accessibleName: "Action Type"
            }
        }

        // Dynamic Trigger parameters
        LccInput {
            id: hotkeyInput
            visible: root.selectedTriggerType === "hotkey"
            Layout.fillWidth: true
            placeholderText: "Hotkey chord (e.g. Ctrl+Alt+F9)"
            text: "Ctrl+Alt+F9"
            errorText: root.hotkeyValidationError
        }

        LccInput {
            id: processTriggerInput
            visible: root.selectedTriggerType === "process"
            Layout.fillWidth: true
            placeholderText: "Executable name (e.g. game.exe)"
        }

        LccSelect {
            id: powerStateSelect
            visible: root.selectedTriggerType === "power"
            Layout.fillWidth: true
            model: [
                { label: "AC Power Plugged In", value: "ac" },
                { label: "Switched to Battery", value: "battery" }
            ]
            currentIndex: 0
        }

        RowLayout {
            visible: root.selectedTriggerType === "sensor_threshold"
            Layout.fillWidth: true
            spacing: Theme.space2

            LccInput {
                id: sensorIdInput
                Layout.fillWidth: true
                placeholderText: "Sensor ID (e.g. gpu.nvml.0.temp)"
                text: "gpu.nvml.0.temp"
            }
            LccInput {
                id: sensorTriggerInput
                Layout.preferredWidth: 90
                placeholderText: "Trigger >="
                text: "85"
            }
            LccInput {
                id: sensorResetInput
                Layout.preferredWidth: 90
                placeholderText: "Reset <="
                text: "75"
            }
        }

        // Dynamic Action parameters
        RowLayout {
            visible: root.selectedActionType === "audio_volume"
            Layout.fillWidth: true
            spacing: Theme.space3

            LccInput {
                id: volumeInput
                Layout.preferredWidth: 140
                placeholderText: "Volume % (0-100)"
                text: "70"
            }

            LccToggle {
                id: muteToggle
                text: "Mute default output"
                checked: false
            }

            Item { Layout.fillWidth: true }
        }

        LccInput {
            id: powerPlanGuidInput
            visible: root.selectedActionType === "power_plan"
            Layout.fillWidth: true
            placeholderText: "Power scheme GUID ({xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx})"
            text: "{381b4222-f694-41f0-9685-ff5bb260df2e}"
        }

        RowLayout {
            visible: root.selectedActionType === "launch_app"
            Layout.fillWidth: true
            spacing: Theme.space2

            LccInput {
                id: exePathInput
                Layout.fillWidth: true
                placeholderText: "Executable path (e.g. C:\\Tools\\app.exe)"
            }
            LccInput {
                id: exeArgsInput
                Layout.preferredWidth: 180
                placeholderText: "Arguments (optional)"
            }
        }

        LccInput {
            id: closeProcInput
            visible: root.selectedActionType === "close_app"
            Layout.fillWidth: true
            placeholderText: "Process name to close (non-critical user apps only)"
        }

        RowLayout {
            visible: root.selectedActionType === "toast"
            Layout.fillWidth: true
            spacing: Theme.space2

            LccInput {
                id: toastTitleInput
                Layout.preferredWidth: 180
                placeholderText: "Toast title"
                text: "Legion Automation"
            }
            LccInput {
                id: toastMsgInput
                Layout.fillWidth: true
                placeholderText: "Toast message"
            }
        }

        LccInput {
            id: macroVkInput
            visible: root.selectedActionType === "macro"
            Layout.fillWidth: true
            placeholderText: "Virtual-Key code (decimal, e.g. 65 for 'A')"
            text: "65"
        }

        // PowerShell script editor with mandatory preview approval notice
        ColumnLayout {
            visible: root.selectedActionType === "powershell"
            Layout.fillWidth: true
            spacing: Theme.space2

            Text {
                Layout.fillWidth: true
                text: "PowerShell runs with -NoProfile -NonInteractive inside a Win32 Job Object. Creating or editing a script resets SHA-256 approval and marks the rule 'Needs Review'."
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeCaption
                wrapMode: Text.WordWrap
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 96
                radius: Theme.radiusSm
                color: Theme.bgInput
                border.width: root.hairlineWidth
                border.color: scriptTextArea.activeFocus ? Theme.accentFocus : Theme.borderDefault
                clip: true

                Flickable {
                    anchors.fill: parent
                    anchors.margins: Theme.space2
                    contentWidth: width
                    contentHeight: Math.max(height, scriptTextArea.paintedHeight)
                    clip: true

                    TextEdit {
                        id: scriptTextArea
                        width: parent.width
                        color: Theme.textPrimary
                        selectionColor: Theme.accentFocusTint
                        selectedTextColor: Theme.textPrimary
                        font.family: Theme.fontMono
                        font.pixelSize: Theme.typeMonoData
                        wrapMode: TextEdit.Wrap
                        text: "Write-Output 'Hello from Legion Control Center'"
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space2

            Text {
                text: "Timeout (ms):"
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeCaption
            }

            LccInput {
                id: timeoutInput
                Layout.preferredWidth: 110
                text: "15000"
            }

            Item { Layout.fillWidth: true }

            LccButton {
                id: saveRuleBtn
                text: root.editingRuleId.length > 0 ? "Update Rule" : "Add Rule"
                size: "sm"
                variant: "primary"
                iconName: "plus"
                enabled: root.vm !== null
                    && ruleNameInput.text.trim().length > 0
                    && root.hotkeyValidationError.length === 0
                onClicked: {
                    if (!root.vm) {
                        return
                    }
                    const ok = root.vm.saveRule(
                        root.editingRuleId,
                        ruleNameInput.text,
                        root.selectedTriggerType,
                        root.buildTriggerParamsJson(),
                        root.selectedActionType,
                        root.buildActionParamsJson(),
                        500,
                        parseInt(timeoutInput.text, 10) || 15000,
                        true)
                    if (ok) {
                        root.resetForm()
                        root.ruleSaved()
                    }
                }
            }
        }
    }
}
