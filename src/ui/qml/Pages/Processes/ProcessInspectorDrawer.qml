import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

LccCard {
    id: root

    property var processViewModel: null

    readonly property var vm: processViewModel
    readonly property bool hasSelection: vm ? vm.hasSelection : false
    readonly property bool isProtected: vm ? vm.selectedProtected : true

    title: hasSelection && vm ? vm.selectedName : "Process Inspector"
    subtitle: hasSelection && vm ? ("PID " + vm.selectedPid) : "Select a process row to inspect details and controls"
    cardPadding: Theme.space4

    ColumnLayout {
        width: parent.width
        spacing: Theme.space3

        LccEmptyState {
            visible: !root.hasSelection
            Layout.fillWidth: true
            iconName: "activity"
            title: "No Process Selected"
            description: "Click any row in the process list to inspect path, digital signature, resource usage, and safe controls."
        }

        ColumnLayout {
            visible: root.hasSelection
            Layout.fillWidth: true
            spacing: Theme.space3

            Flow {
                Layout.fillWidth: true
                spacing: Theme.space2

                LccBadge {
                    text: root.vm ? root.vm.selectedSignatureText : "Checking"
                    variant: (root.vm && root.vm.selectedSignatureText === "Trusted")
                        ? "ok"
                        : ((root.vm && root.vm.selectedSignatureText === "Unsigned") ? "warn" : "neutral")
                }

                LccBadge {
                    visible: root.vm !== null && root.vm.selectedElevated
                    text: "Elevated"
                    variant: "info"
                }

                LccBadge {
                    visible: root.isProtected
                    text: "Protected Critical"
                    variant: "danger"
                }
            }

            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: Theme.space3
                rowSpacing: Theme.space2

                Text { text: "CPU"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.selectedCpuText : "-"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }

                Text { text: "Memory"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.selectedMemoryText : "-"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }

                Text { text: "Disk I/O"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.selectedDiskText : "-"; color: Theme.textSecondary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }

                Text { text: "Publisher"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; Layout.fillWidth: true; horizontalAlignment: Text.AlignRight; elide: Text.ElideRight; text: root.vm ? root.vm.selectedPublisher : "Unknown"; color: Theme.textSecondary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData }

                Text { text: "Priority"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.selectedPriorityText : "Normal"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.space1

                Text {
                    text: "Executable Path"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.typeCaption
                }

                Text {
                    Layout.fillWidth: true
                    text: root.vm ? root.vm.selectedPath : ""
                    color: Theme.textSecondary
                    font.family: Theme.fontMono
                    font.pixelSize: Theme.typeMicro
                    wrapMode: Text.WrapAnywhere
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.hairlineWidth
                color: Theme.borderSubtle
            }

            // Priority controls — Realtime is intentionally excluded (SECURITY.md §5)
            Text {
                text: "Priority Class (Realtime Disabled)"
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeCaption
                font.weight: Theme.weightMedium
            }

            Flow {
                Layout.fillWidth: true
                spacing: Theme.space1

                LccButton {
                    text: "Idle"
                    size: "sm"
                    variant: (root.vm && root.vm.selectedPriority === 0) ? "primary" : "ghost"
                    enabled: !root.isProtected
                    onClicked: { if (root.vm) { root.vm.requestSetPrioritySelected(0) } }
                }
                LccButton {
                    text: "Below Normal"
                    size: "sm"
                    variant: (root.vm && root.vm.selectedPriority === 1) ? "primary" : "ghost"
                    enabled: !root.isProtected
                    onClicked: { if (root.vm) { root.vm.requestSetPrioritySelected(1) } }
                }
                LccButton {
                    text: "Normal"
                    size: "sm"
                    variant: (root.vm && root.vm.selectedPriority === 2) ? "primary" : "ghost"
                    enabled: !root.isProtected
                    onClicked: { if (root.vm) { root.vm.requestSetPrioritySelected(2) } }
                }
                LccButton {
                    text: "Above Normal"
                    size: "sm"
                    variant: (root.vm && root.vm.selectedPriority === 3) ? "primary" : "ghost"
                    enabled: !root.isProtected
                    onClicked: { if (root.vm) { root.vm.requestSetPrioritySelected(3) } }
                }
                LccButton {
                    text: "High"
                    size: "sm"
                    variant: (root.vm && root.vm.selectedPriority === 4) ? "primary" : "ghost"
                    enabled: !root.isProtected
                    onClicked: { if (root.vm) { root.vm.requestSetPrioritySelected(4) } }
                }
            }

            LccButton {
                Layout.fillWidth: true
                text: root.isProtected ? "Protected Process (Blocked)" : "End Process"
                variant: "danger"
                iconName: "x-circle"
                enabled: !root.isProtected
                onClicked: {
                    if (root.vm) {
                        root.vm.requestTerminateSelected(true)
                    }
                }
            }
        }
    }
}
