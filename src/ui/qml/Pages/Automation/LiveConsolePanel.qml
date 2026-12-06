pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

/// Real-time Automation Live Console displaying engine events, PowerShell stdout/stderr,
/// and an immediate Stop button terminating the active Win32 Job Object tree (LCC-024).
LccCard {
    id: root

    property var automationViewModel: null

    readonly property var vm: automationViewModel
    readonly property var entries: vm ? vm.logEntries : []

    readonly property alias stopButton: stopActionBtn
    readonly property alias clearButton: clearLogsBtn

    cardPadding: Theme.space4

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.space3

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space2

            LccIcon {
                name: "terminal"
                iconSize: 16
                color: Theme.textSecondary
            }

            Text {
                text: "Live Console"
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeSectionTitle
                font.weight: Theme.typeSectionTitleWeight
            }

            LccBadge {
                text: (root.vm && root.vm.actionExecuting)
                    ? "Executing"
                    : ((root.vm && root.vm.engineRunning) ? "Engine Running" : "Idle")
                variant: (root.vm && root.vm.actionExecuting)
                    ? "warn"
                    : ((root.vm && root.vm.engineRunning) ? "ok" : "neutral")
                showDot: root.vm !== null && (root.vm.actionExecuting || root.vm.engineRunning)
            }

            Item { Layout.fillWidth: true }

            LccButton {
                id: stopActionBtn
                text: "Stop"
                size: "sm"
                variant: "danger"
                iconName: "square"
                enabled: root.vm !== null
                onClicked: {
                    if (root.vm) {
                        root.vm.stopRunningActions()
                    }
                }
            }

            LccButton {
                id: clearLogsBtn
                text: "Clear"
                size: "sm"
                variant: "ghost"
                enabled: root.entries.length > 0
                onClicked: {
                    if (root.vm) {
                        root.vm.clearLogs()
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 160
            radius: Theme.radiusSm
            color: Theme.bgInput
            border.width: root.hairlineWidth
            border.color: Theme.borderSubtle
            clip: true

            LccEmptyState {
                visible: root.entries.length === 0
                anchors.centerIn: parent
                iconName: "terminal"
                title: "Console Ready"
                description: "Trigger events, rule status, and UTF-8 PowerShell stdout/stderr stream here in real time."
            }

            ListView {
                id: consoleList
                visible: root.entries.length > 0
                anchors.fill: parent
                anchors.margins: Theme.space2
                clip: true
                spacing: 2
                boundsBehavior: Flickable.StopAtBounds
                model: root.entries

                onCountChanged: {
                    if (count > 0) {
                        positionViewAtEnd()
                    }
                }

                delegate: RowLayout {
                    id: logRow
                    required property var modelData

                    width: consoleList.width
                    spacing: Theme.space2

                    Text {
                        text: logRow.modelData.time
                        color: Theme.textMuted
                        font.family: Theme.fontMono
                        font.pixelSize: Theme.typeMonoData
                        font.features: Theme.tnumFeatures
                    }

                    Text {
                        text: "[" + logRow.modelData.source + "]"
                        color: Theme.statusInfo
                        font.family: Theme.fontMono
                        font.pixelSize: Theme.typeMonoData
                    }

                    Text {
                        Layout.fillWidth: true
                        text: logRow.modelData.message
                        color: {
                            if (logRow.modelData.level === "error") return Theme.statusDanger
                            if (logRow.modelData.level === "warn") return Theme.statusWarn
                            if (logRow.modelData.level === "stdout") return Theme.textPrimary
                            return Theme.textSecondary
                        }
                        font.family: Theme.fontMono
                        font.pixelSize: Theme.typeMonoData
                        wrapMode: Text.WrapAnywhere
                    }
                }
            }
        }
    }
}
