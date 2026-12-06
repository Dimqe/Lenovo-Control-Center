pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components
import "Automation"

/// Automation Profiles CRUD, Rule Builder UI, Script Preview Approval & Live Console (LCC-024).
Item {
    id: root

    property var automationViewModel: null

    readonly property var vm: automationViewModel
    readonly property var profileList: vm ? vm.profiles : []
    readonly property var ruleList: vm ? vm.rules : []
    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)

    readonly property alias ruleBuilderView: ruleBuilder
    readonly property alias liveConsoleView: liveConsole
    readonly property alias scriptPreviewModal: scriptPreviewDialog

    Connections {
        target: root.vm
        enabled: root.vm !== null

        function onScriptPreviewChanged() {
            if (!root.vm) {
                return
            }
            if (root.vm.scriptPreviewOpen) {
                if (!scriptPreviewDialog.opened) {
                    scriptPreviewDialog.open()
                }
            } else if (scriptPreviewDialog.opened) {
                scriptPreviewDialog.close()
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.space4

        // Top Profile & Engine Control Bar
        LccCard {
            Layout.fillWidth: true
            cardPadding: Theme.space3

            RowLayout {
                width: parent.width
                spacing: Theme.space2

                LccSelect {
                    id: profileSelect
                    Layout.preferredWidth: 210
                    model: root.profileList
                    currentIndex: root.vm ? root.vm.activeProfileIndex : 0
                    accessibleName: "Active Automation Profile"
                    onActivated: function(idx) {
                        if (root.vm) {
                            root.vm.selectProfileByIndex(idx)
                        }
                    }
                }

                LccInput {
                    id: newProfileInput
                    Layout.preferredWidth: 165
                    placeholderText: "New profile name..."
                }

                LccButton {
                    text: "Create"
                    size: "sm"
                    variant: "secondary"
                    iconName: "plus"
                    enabled: root.vm !== null && newProfileInput.text.trim().length > 0
                    onClicked: {
                        if (root.vm && root.vm.createProfile(newProfileInput.text)) {
                            newProfileInput.text = ""
                        }
                    }
                }

                LccButton {
                    text: "Delete"
                    size: "sm"
                    variant: "ghost"
                    iconName: "trash"
                    enabled: root.vm !== null && root.profileList.length > 1
                    onClicked: {
                        if (root.vm) {
                            root.vm.deleteProfile(root.vm.activeProfileId)
                        }
                    }
                }

                Item { Layout.fillWidth: true }

                LccToggle {
                    text: "Opt-In Macros"
                    checked: root.vm ? root.vm.macrosOptInEnabled : false
                    onToggled: function(val) {
                        if (root.vm) {
                            root.vm.macrosOptInEnabled = val
                        }
                    }
                }

                LccButton {
                    text: (root.vm && root.vm.engineRunning) ? "Stop Engine" : "Start Engine"
                    size: "sm"
                    variant: (root.vm && root.vm.engineRunning) ? "secondary" : "primary"
                    iconName: (root.vm && root.vm.engineRunning) ? "square" : "play"
                    enabled: root.vm !== null
                    onClicked: {
                        if (!root.vm) return
                        if (root.vm.engineRunning) {
                            root.vm.stopEngine()
                        } else {
                            root.vm.startEngine()
                        }
                    }
                }
            }
        }

        // Status Feedback Banner
        LccCard {
            visible: root.vm !== null && root.vm.statusMessage.length > 0
            Layout.fillWidth: true
            cardPadding: Theme.space3

            Text {
                width: parent.width
                text: root.vm ? root.vm.statusMessage : ""
                color: (root.vm && root.vm.statusIsError) ? Theme.statusDanger : Theme.statusOk
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeCaption
                wrapMode: Text.WordWrap
            }
        }

        // Main Split Workspace: Left (Rules List + Rule Builder) | Right (Live Console)
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.space4

            // Left column: Rules List + Rule Builder
            Flickable {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 560
                clip: true
                contentWidth: width
                contentHeight: leftCol.implicitHeight
                boundsBehavior: Flickable.StopAtBounds

                ColumnLayout {
                    id: leftCol
                    width: parent.width
                    spacing: Theme.space4

                    // Active Profile Rules List
                    LccCard {
                        Layout.fillWidth: true
                        cardPadding: Theme.space4

                        ColumnLayout {
                            width: parent.width
                            spacing: Theme.space3

                            RowLayout {
                                Layout.fillWidth: true

                                Text {
                                    Layout.fillWidth: true
                                    text: "Rules (" + String(root.ruleList.length) + ")"
                                    color: Theme.textPrimary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.typeSectionTitle
                                    font.weight: Theme.typeSectionTitleWeight
                                }

                                LccBadge {
                                    text: root.vm ? root.vm.activeProfileName : "No Profile"
                                    variant: "neutral"
                                }
                            }

                            LccEmptyState {
                                visible: root.ruleList.length === 0
                                Layout.fillWidth: true
                                implicitHeight: 110
                                iconName: "workflow"
                                title: "No Automation Rules"
                                description: "Use the Rule Builder below to bind a trigger to a typed action or PowerShell job."
                            }

                            Column {
                                id: rulesCol
                                visible: root.ruleList.length > 0
                                Layout.fillWidth: true
                                spacing: Theme.space2

                                Repeater {
                                    model: root.ruleList

                                    delegate: Rectangle {
                                        id: ruleRow
                                        required property var modelData

                                        width: rulesCol.width
                                        implicitHeight: ruleInner.implicitHeight + Theme.space3 * 2
                                        radius: Theme.radiusSm
                                        color: Theme.bgSidebar
                                        border.width: root.hairlineWidth
                                        border.color: ruleRow.modelData.requiresReview ? Theme.statusWarnBorder : Theme.borderSubtle

                                        RowLayout {
                                            id: ruleInner
                                            anchors.fill: parent
                                            anchors.margins: Theme.space3
                                            spacing: Theme.space3

                                            Column {
                                                Layout.fillWidth: true
                                                spacing: 3

                                                Row {
                                                    spacing: Theme.space2

                                                    Text {
                                                        text: ruleRow.modelData.name
                                                        color: Theme.textPrimary
                                                        font.family: Theme.fontUi
                                                        font.pixelSize: Theme.typeBody
                                                        font.weight: Theme.typeBodyMediumWeight
                                                    }

                                                    LccBadge {
                                                        visible: ruleRow.modelData.requiresReview
                                                        text: "Needs Review"
                                                        variant: "warn"
                                                    }

                                                    LccBadge {
                                                        visible: !ruleRow.modelData.requiresReview
                                                        text: ruleRow.modelData.enabled ? "Active" : "Disabled"
                                                        variant: ruleRow.modelData.enabled ? "ok" : "neutral"
                                                    }
                                                }

                                                Text {
                                                    width: parent.width
                                                    text: ruleRow.modelData.triggerSummary + "  ->  " + ruleRow.modelData.actionSummary
                                                    color: Theme.textSecondary
                                                    font.family: Theme.fontMono
                                                    font.pixelSize: Theme.typeMonoData
                                                    elide: Text.ElideRight
                                                }
                                            }

                                            LccButton {
                                                visible: ruleRow.modelData.requiresReview
                                                text: "Review"
                                                size: "sm"
                                                variant: "primary"
                                                iconName: "shield-check"
                                                onClicked: {
                                                    if (root.vm) {
                                                        root.vm.requestScriptPreview(ruleRow.modelData.id)
                                                    }
                                                }
                                            }

                                            LccButton {
                                                visible: !ruleRow.modelData.requiresReview
                                                text: "Run"
                                                size: "sm"
                                                variant: "secondary"
                                                iconName: "play"
                                                enabled: root.vm !== null && !root.vm.actionExecuting
                                                onClicked: {
                                                    if (root.vm) {
                                                        root.vm.runRuleNow(ruleRow.modelData.id)
                                                    }
                                                }
                                            }

                                            LccButton {
                                                text: "Edit"
                                                size: "sm"
                                                variant: "ghost"
                                                onClicked: ruleBuilder.loadRuleForEdit(ruleRow.modelData)
                                            }

                                            LccButton {
                                                text: "Delete"
                                                size: "sm"
                                                variant: "ghost"
                                                iconName: "trash"
                                                onClicked: {
                                                    if (root.vm) {
                                                        root.vm.deleteRule(ruleRow.modelData.id)
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Visual Rule Builder
                    RuleBuilderPanel {
                        id: ruleBuilder
                        Layout.fillWidth: true
                        automationViewModel: root.vm
                    }
                }
            }

            // Right column: Live Console
            LiveConsolePanel {
                id: liveConsole
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 420
                automationViewModel: root.vm
            }
        }
    }

    // Modal PowerShell Script Preview & SHA-256 Approval Dialog
    ScriptPreviewDialog {
        id: scriptPreviewDialog
        parent: root
        automationViewModel: root.vm
    }
}
