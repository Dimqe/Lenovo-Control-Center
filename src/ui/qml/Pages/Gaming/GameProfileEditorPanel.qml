pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

/// Per-game profile editor (PowerPlan, RS-09 WASAPI volume/mute, priority) & HUD config (LCC-027).
LccCard {
    id: root

    property var gamingViewModel: null

    readonly property var vm: gamingViewModel
    readonly property bool hasSelection: vm !== null && vm.selectedGameId.length > 0

    property string selectedPowerPlanGuid: ""
    property bool applyAudioVolume: false
    property int audioVolumePercent: 80
    property bool applyAudioMute: false
    property bool audioMuted: false
    property string processPriorityKey: "unchanged"
    property bool hudEnabled: false
    property string hudPositionKey: "top_left"
    property real hudOpacityValue: 0.85
    property bool hudShowCpu: true
    property bool hudShowGpu: true
    property bool hudShowRam: true
    property bool hudShowFps: false
    property bool hudShowTimer: true

    readonly property var priorityOptions: [
        { "key": "unchanged", "label": "Keep Default" },
        { "key": "normal", "label": "Normal" },
        { "key": "above_normal", "label": "Above Normal" },
        { "key": "high", "label": "High" }
    ]

    readonly property var hudPositionOptions: [
        { "key": "top_left", "label": "Top Left" },
        { "key": "top_right", "label": "Top Right" },
        { "key": "bottom_left", "label": "Bottom Left" },
        { "key": "bottom_right", "label": "Bottom Right" }
    ]

    readonly property alias saveProfileButton: saveBtn
    readonly property alias activateProfileButton: activateBtn
    readonly property alias borderlessNoticeBanner: borderlessWarningCard

    function syncFromViewModel() {
        if (!root.vm) {
            return
        }
        root.selectedPowerPlanGuid = root.vm.editPowerPlanGuid
        root.applyAudioVolume = root.vm.editApplyAudioVolume
        root.audioVolumePercent = root.vm.editAudioVolumePercent
        root.applyAudioMute = root.vm.editApplyAudioMute
        root.audioMuted = root.vm.editAudioMuted
        root.processPriorityKey = root.vm.editProcessPriority
        root.hudEnabled = root.vm.editHudEnabled
        root.hudPositionKey = root.vm.editHudPosition
        root.hudOpacityValue = root.vm.editHudOpacity
        root.hudShowCpu = root.vm.editHudShowCpu
        root.hudShowGpu = root.vm.editHudShowGpu
        root.hudShowRam = root.vm.editHudShowRam
        root.hudShowFps = root.vm.editHudShowFps
        root.hudShowTimer = root.vm.editHudShowSessionTimer
    }

    function indexOfOption(options, field, value) {
        for (let i = 0; i < options.length; ++i) {
            if (String(options[i][field]) === String(value)) {
                return i
            }
        }
        return 0
    }

    Component.onCompleted: syncFromViewModel()

    Connections {
        target: root.vm
        enabled: root.vm !== null

        function onProfileEditorChanged() {
            root.syncFromViewModel()
        }
    }

    cardPadding: Theme.space4

    ColumnLayout {
        width: parent.width
        spacing: Theme.space4

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space2

            LccIcon {
                name: "sliders-horizontal"
                iconSize: 16
                color: Theme.textSecondary
            }

            Text {
                text: root.hasSelection
                    ? ("Profile: " + root.vm.selectedGameTitle)
                    : "Game Profile & HUD Editor"
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeSectionTitle
                font.weight: Theme.typeSectionTitleWeight
                elide: Text.ElideRight
                Layout.fillWidth: true
            }

            LccButton {
                id: activateBtn
                text: "Activate Now"
                size: "sm"
                variant: "secondary"
                iconName: "play"
                enabled: root.hasSelection
                onClicked: {
                    if (root.vm) {
                        root.vm.activateProfileForSelectedGame()
                    }
                }
            }

            LccButton {
                id: saveBtn
                text: "Save Profile"
                size: "sm"
                variant: "primary"
                iconName: "check"
                enabled: root.hasSelection
                onClicked: {
                    if (root.vm) {
                        root.vm.saveSelectedGameProfile(
                            root.selectedPowerPlanGuid,
                            root.applyAudioVolume,
                            root.audioVolumePercent,
                            root.applyAudioMute,
                            root.audioMuted,
                            root.processPriorityKey,
                            root.hudEnabled,
                            root.hudPositionKey,
                            root.hudOpacityValue,
                            root.hudShowCpu,
                            root.hudShowGpu,
                            root.hudShowRam,
                            root.hudShowFps,
                            root.hudShowTimer)
                    }
                }
            }
        }

        LccEmptyState {
            visible: !root.hasSelection
            Layout.fillWidth: true
            iconName: "sliders-horizontal"
            title: "Select a game"
            description: "Choose a game from the library to configure its power plan, WASAPI audio volume/mute, process priority, and borderless HUD."
        }

        ColumnLayout {
            visible: root.hasSelection
            Layout.fillWidth: true
            spacing: Theme.space3

            Text {
                Layout.fillWidth: true
                text: root.vm ? ("Executable: " + root.vm.selectedGameExecutables) : ""
                color: Theme.textSecondary
                font.family: Theme.fontMono
                font.pixelSize: Theme.typeCaption
                elide: Text.ElideMiddle
            }

            // Power Plan & Process Priority Row
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.space3

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space1

                    Text {
                        text: "Windows Power Plan"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                    }

                    LccSelect {
                        Layout.fillWidth: true
                        model: root.vm ? root.vm.powerPlans : []
                        currentIndex: root.vm
                            ? root.indexOfOption(root.vm.powerPlans, "guid", root.selectedPowerPlanGuid)
                            : 0
                        accessibleName: "Power Plan"
                        onActivated: function(idx) {
                            if (root.vm && idx >= 0 && idx < root.vm.powerPlans.length) {
                                root.selectedPowerPlanGuid = String(root.vm.powerPlans[idx].guid)
                            }
                        }
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space1

                    Text {
                        text: "Game Process Priority (Safe)"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                    }

                    LccSelect {
                        Layout.fillWidth: true
                        model: root.priorityOptions
                        currentIndex: root.indexOfOption(root.priorityOptions, "key", root.processPriorityKey)
                        accessibleName: "Process Priority"
                        onActivated: function(idx) {
                            if (idx >= 0 && idx < root.priorityOptions.length) {
                                root.processPriorityKey = String(root.priorityOptions[idx].key)
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: root.hairlineWidth
                color: Theme.borderSubtle
            }

            // Public WASAPI Audio Volume & Mute (RS-09 VERIFIED DECIDED)
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.space2

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space2

                    Text {
                        text: "Audio Controls (Public WASAPI)"
                        color: Theme.textPrimary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeBody
                        font.weight: Font.Medium
                        Layout.fillWidth: true
                    }

                    LccBadge {
                        text: "Volume & Mute Only (RS-09)"
                        variant: "info"
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space3

                    LccToggle {
                        text: "Set Master Volume"
                        checked: root.applyAudioVolume
                        onToggled: function(val) { root.applyAudioVolume = val }
                    }

                    LccInput {
                        Layout.preferredWidth: 88
                        enabled: root.applyAudioVolume
                        text: String(root.audioVolumePercent)
                        placeholderText: "0-100"
                        onTextChanged: {
                            const parsed = parseInt(text, 10)
                            if (!isNaN(parsed)) {
                                root.audioVolumePercent = Math.max(0, Math.min(100, parsed))
                            }
                        }
                    }

                    Text {
                        text: root.audioVolumePercent + "%"
                        color: Theme.textSecondary
                        font.family: Theme.fontMono
                        font.pixelSize: Theme.typeCaption
                        font.features: ({ "tnum": 1 })
                    }

                    Item { Layout.fillWidth: true }

                    LccToggle {
                        text: "Override Mute"
                        checked: root.applyAudioMute
                        onToggled: function(val) { root.applyAudioMute = val }
                    }

                    LccToggle {
                        text: "Muted"
                        enabled: root.applyAudioMute
                        checked: root.audioMuted
                        onToggled: function(val) { root.audioMuted = val }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: root.hairlineWidth
                color: Theme.borderSubtle
            }

            // Anti-Cheat-Safe Borderless Click-Through HUD Settings
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.space2

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space2

                    Text {
                        text: "In-Game HUD Overlay (2 Hz, Zero Injection)"
                        color: Theme.textPrimary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeBody
                        font.weight: Font.Medium
                        Layout.fillWidth: true
                    }

                    LccToggle {
                        text: "Enable HUD"
                        checked: root.hudEnabled
                        onToggled: function(val) { root.hudEnabled = val }
                    }
                }

                // Honest Borderless Windowed requirement notice (TASKS.md LCC-027)
                Rectangle {
                    id: borderlessWarningCard
                    Layout.fillWidth: true
                    implicitHeight: noticeRow.implicitHeight + Theme.space2 * 2
                    radius: Theme.radiusMd
                    color: Theme.bgSurface
                    border.width: root.hairlineWidth
                    border.color: Theme.statusWarn

                    RowLayout {
                        id: noticeRow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: Theme.space2
                        spacing: Theme.space2

                        LccIcon {
                            name: "triangle-exclamation-point"
                            iconSize: 15
                            color: Theme.statusWarn
                        }

                        Text {
                            Layout.fillWidth: true
                            text: "Borderless Windowed Notice: To remain 100% anti-cheat safe without DLL injection, the click-through HUD renders over Borderless Windowed or Windowed games only (not Exclusive Fullscreen)."
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeCaption
                            wrapMode: Text.WordWrap
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space3

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space1

                        Text {
                            text: "HUD Corner"
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeCaption
                        }

                        LccSelect {
                            Layout.fillWidth: true
                            model: root.hudPositionOptions
                            currentIndex: root.indexOfOption(root.hudPositionOptions, "key", root.hudPositionKey)
                            accessibleName: "HUD Position"
                            onActivated: function(idx) {
                                if (idx >= 0 && idx < root.hudPositionOptions.length) {
                                    root.hudPositionKey = String(root.hudPositionOptions[idx].key)
                                }
                            }
                        }
                    }

                    ColumnLayout {
                        Layout.preferredWidth: 150
                        spacing: Theme.space1

                        Text {
                            text: "Opacity (" + Math.round(root.hudOpacityValue * 100) + "%)"
                            color: Theme.textSecondary
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.typeCaption
                            font.features: ({ "tnum": 1 })
                        }

                        RowLayout {
                            spacing: Theme.space1

                            LccButton {
                                text: "-"
                                size: "sm"
                                variant: "ghost"
                                onClicked: root.hudOpacityValue = Math.max(0.2, Math.round((root.hudOpacityValue - 0.1) * 10) / 10)
                            }

                            LccButton {
                                text: "+"
                                size: "sm"
                                variant: "ghost"
                                onClicked: root.hudOpacityValue = Math.min(1.0, Math.round((root.hudOpacityValue + 0.1) * 10) / 10)
                            }
                        }
                    }
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: Theme.space3

                    LccToggle {
                        text: "CPU"
                        checked: root.hudShowCpu
                        onToggled: function(val) { root.hudShowCpu = val }
                    }

                    LccToggle {
                        text: "GPU"
                        checked: root.hudShowGpu
                        onToggled: function(val) { root.hudShowGpu = val }
                    }

                    LccToggle {
                        text: "RAM"
                        checked: root.hudShowRam
                        onToggled: function(val) { root.hudShowRam = val }
                    }

                    LccToggle {
                        text: "FPS (PresentMon)"
                        checked: root.hudShowFps
                        onToggled: function(val) { root.hudShowFps = val }
                    }

                    LccToggle {
                        text: "Session Timer"
                        checked: root.hudShowTimer
                        onToggled: function(val) { root.hudShowTimer = val }
                    }
                }
            }
        }
    }
}
