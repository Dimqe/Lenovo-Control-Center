pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components
import "Processes"

ColumnLayout {
    id: root

    property var processViewModel: null

    readonly property var vm: processViewModel
    readonly property var proxyModel: vm ? vm.model : null

    spacing: Theme.space3

    // Filter & sort bar
    LccCard {
        Layout.fillWidth: true
        cardPadding: Theme.space3

        RowLayout {
            width: parent.width
            spacing: Theme.space3

            LccInput {
                id: searchInput
                Layout.fillWidth: true
                Layout.maximumWidth: 320
                placeholderText: "Filter by name, PID, publisher..."
                onTextChanged: {
                    if (root.proxyModel) {
                        root.proxyModel.searchQuery = searchInput.text
                    }
                }
            }

            LccToggle {
                text: "Elevated"
                checked: root.proxyModel ? root.proxyModel.elevatedOnly : false
                onToggled: function(isChecked) {
                    if (root.proxyModel) {
                        root.proxyModel.elevatedOnly = isChecked
                    }
                }
            }

            LccToggle {
                text: "Unsigned"
                checked: root.proxyModel ? root.proxyModel.unsignedOnly : false
                onToggled: function(isChecked) {
                    if (root.proxyModel) {
                        root.proxyModel.unsignedOnly = isChecked
                    }
                }
            }

            Row {
                spacing: Theme.space1

                LccButton {
                    text: "CPU"
                    size: "sm"
                    variant: (root.proxyModel && root.proxyModel.sortField === "cpu") ? "primary" : "ghost"
                    onClicked: { if (root.proxyModel) { root.proxyModel.sortField = "cpu" } }
                }
                LccButton {
                    text: "RAM"
                    size: "sm"
                    variant: (root.proxyModel && root.proxyModel.sortField === "memory") ? "primary" : "ghost"
                    onClicked: { if (root.proxyModel) { root.proxyModel.sortField = "memory" } }
                }
                LccButton {
                    text: "Name"
                    size: "sm"
                    variant: (root.proxyModel && root.proxyModel.sortField === "name") ? "primary" : "ghost"
                    onClicked: { if (root.proxyModel) { root.proxyModel.sortField = "name" } }
                }
            }

            LccBadge {
                text: (root.vm ? root.vm.totalProcessCount : 0) + " processes"
                variant: "neutral"
            }

            LccButton {
                text: "Refresh"
                size: "sm"
                variant: "secondary"
                iconName: "refresh-cw"
                onClicked: {
                    if (root.vm) {
                        root.vm.refreshNow()
                    }
                }
            }
        }
    }

    LccBadge {
        visible: root.vm !== null && root.vm.lastStatusMessage.length > 0
        text: root.vm ? root.vm.lastStatusMessage : ""
        variant: (root.vm && root.vm.lastStatusIsError) ? "danger" : "ok"
    }

    // Main split view: Virtualized Process List + Inspector Drawer
    RowLayout {
        Layout.fillWidth: true
        Layout.fillHeight: true
        spacing: Theme.space4

        // Virtualized table container
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: Theme.radiusMd
            color: Theme.bgSurface
            border.width: Theme.hairlineWidth
            border.color: Theme.borderDefault
            clip: true

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                // 34px Table Header
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 34
                    color: Theme.bgSurfaceElevated

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.space3
                        anchors.rightMargin: Theme.space3
                        spacing: Theme.space2

                        Text { Layout.fillWidth: true; text: "Process"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption; font.weight: Theme.weightMedium }
                        Text { Layout.preferredWidth: 72; horizontalAlignment: Text.AlignRight; text: "PID"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption; font.weight: Theme.weightMedium }
                        Text { Layout.preferredWidth: 70; horizontalAlignment: Text.AlignRight; text: "CPU"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption; font.weight: Theme.weightMedium }
                        Text { Layout.preferredWidth: 92; horizontalAlignment: Text.AlignRight; text: "Memory"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption; font.weight: Theme.weightMedium }
                        Text { Layout.preferredWidth: 96; horizontalAlignment: Text.AlignRight; text: "Signature"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption; font.weight: Theme.weightMedium }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Theme.hairlineWidth
                    color: Theme.borderSubtle
                }

                // Virtualized 36px rows (preserves scroll & selection on differential 1 Hz updates)
                ListView {
                    id: processListView
                    objectName: "processListView"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    model: root.proxyModel

                    delegate: Rectangle {
                        id: procRow
                        required property int pid
                        required property string creationTimeKey
                        required property string name
                        required property string cpuText
                        required property string memoryText
                        required property string signatureText
                        required property bool elevated
                        required property bool protectedCritical

                        readonly property bool isSelected: root.vm !== null
                            && root.vm.hasSelection
                            && root.vm.selectedPid === procRow.pid
                            && root.vm.selectedCreationTimeKey === procRow.creationTimeKey

                        width: processListView.width
                        height: 36
                        color: isSelected
                            ? Theme.accentFocusTint
                            : (rowMouse.containsMouse ? Theme.bgSurfaceHover : "transparent")

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Theme.space3
                            anchors.rightMargin: Theme.space3
                            spacing: Theme.space2

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Theme.space2

                                Text {
                                    Layout.fillWidth: true
                                    text: procRow.name
                                    color: procRow.protectedCritical ? Theme.textSecondary : Theme.textPrimary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.typeBody
                                    elide: Text.ElideRight
                                }

                                LccBadge {
                                    visible: procRow.elevated
                                    text: "Admin"
                                    variant: "info"
                                }

                                LccBadge {
                                    visible: procRow.protectedCritical
                                    text: "System"
                                    variant: "neutral"
                                }
                            }

                            Text {
                                Layout.preferredWidth: 72
                                horizontalAlignment: Text.AlignRight
                                text: String(procRow.pid)
                                color: Theme.textSecondary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeMonoData
                                font.features: Theme.tnumFeatures
                            }

                            Text {
                                Layout.preferredWidth: 70
                                horizontalAlignment: Text.AlignRight
                                text: procRow.cpuText
                                color: Theme.textPrimary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeMonoData
                                font.features: Theme.tnumFeatures
                            }

                            Text {
                                Layout.preferredWidth: 92
                                horizontalAlignment: Text.AlignRight
                                text: procRow.memoryText
                                color: Theme.textPrimary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeMonoData
                                font.features: Theme.tnumFeatures
                            }

                            Text {
                                Layout.preferredWidth: 96
                                horizontalAlignment: Text.AlignRight
                                text: procRow.signatureText
                                color: procRow.signatureText === "Trusted"
                                    ? Theme.statusOk
                                    : (procRow.signatureText === "Unsigned" ? Theme.statusWarn : Theme.textMuted)
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeMicro
                            }
                        }

                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: Theme.hairlineWidth
                            color: Theme.borderSubtle
                        }

                        MouseArea {
                            id: rowMouse
                            anchors.fill: parent
                            z: 2
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                if (root.vm) {
                                    root.vm.selectProcessByKey(procRow.pid, procRow.creationTimeKey)
                                }
                            }
                        }
                    }
                }
            }
        }

        // Right-side Process Inspector Drawer
        ProcessInspectorDrawer {
            id: inspectorDrawer
            objectName: "inspectorDrawer"
            Layout.preferredWidth: 320
            Layout.fillHeight: true
            processViewModel: root.vm
        }
    }
}
