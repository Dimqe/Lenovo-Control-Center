pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

ColumnLayout {
    id: root

    property var startupViewModel: null

    readonly property var vm: startupViewModel
    readonly property var entryList: vm ? vm.entries : []

    spacing: Theme.space3

    // Filter & action toolbar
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
                placeholderText: "Filter startup entries by name or command..."
                onTextChanged: {
                    if (root.vm) {
                        root.vm.searchQuery = searchInput.text
                    }
                }
            }

            Row {
                spacing: Theme.space1

                LccButton {
                    text: "All"
                    size: "sm"
                    variant: (root.vm && root.vm.locationFilter === "all") ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.locationFilter = "all" } }
                }
                LccButton {
                    text: "HKCU"
                    size: "sm"
                    variant: (root.vm && root.vm.locationFilter === "hkcu") ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.locationFilter = "hkcu" } }
                }
                LccButton {
                    text: "HKLM"
                    size: "sm"
                    variant: (root.vm && root.vm.locationFilter === "hklm") ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.locationFilter = "hklm" } }
                }
                LccButton {
                    text: "Folders"
                    size: "sm"
                    variant: (root.vm && root.vm.locationFilter === "folder") ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.locationFilter = "folder" } }
                }
                LccButton {
                    text: "Tasks"
                    size: "sm"
                    variant: (root.vm && root.vm.locationFilter === "task") ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.locationFilter = "task" } }
                }
            }

            Item { Layout.fillWidth: true }

            LccBadge {
                text: root.vm
                    ? (String(root.vm.enabledCount) + " / " + String(root.vm.totalCount) + " active")
                    : "0 / 0 active"
                variant: "neutral"
            }

            LccButton {
                text: "Refresh"
                size: "sm"
                variant: "secondary"
                enabled: root.vm !== null && !root.vm.busy
                onClicked: {
                    if (root.vm) {
                        root.vm.refresh()
                    }
                }
            }
        }
    }

    // Status message feedback bar
    LccCard {
        visible: root.vm !== null && root.vm.lastStatusMessage.length > 0
        Layout.fillWidth: true
        cardPadding: Theme.space3

        Text {
            width: parent.width
            text: root.vm ? root.vm.lastStatusMessage : ""
            color: (root.vm && root.vm.lastStatusIsError) ? Theme.statusDanger : Theme.statusOk
            font.family: Theme.fontUi
            font.pixelSize: Theme.typeCaption
            wrapMode: Text.WordWrap
        }
    }

    // Virtualized startup list
    LccCard {
        Layout.fillWidth: true
        Layout.fillHeight: true
        cardPadding: 0

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Column headers
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 34
                color: Theme.bgSidebar

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.space4
                    anchors.rightMargin: Theme.space4
                    spacing: Theme.space3

                    Text {
                        Layout.preferredWidth: 220
                        text: "Entry"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                        font.weight: Theme.typeBodyMediumWeight
                    }
                    Text {
                        Layout.preferredWidth: 130
                        text: "Location"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                        font.weight: Theme.typeBodyMediumWeight
                    }
                    Text {
                        Layout.fillWidth: true
                        text: "Command / Target"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                        font.weight: Theme.typeBodyMediumWeight
                    }
                    Text {
                        Layout.preferredWidth: 110
                        horizontalAlignment: Text.AlignRight
                        text: "Status"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                        font.weight: Theme.typeBodyMediumWeight
                    }
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: Theme.hairlineWidth
                    color: Theme.borderDefault
                }
            }

            LccEmptyState {
                visible: root.entryList.length === 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                iconName: "sliders-horizontal"
                title: "No Startup Entries Found"
                description: "No startup entries match the current filter, or click Refresh to scan Windows startup locations."
            }

            ListView {
                id: startupListView
                visible: root.entryList.length > 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: root.entryList

                delegate: Rectangle {
                    id: rowItem
                    required property var modelData
                    required property int index

                    width: startupListView.width
                    height: 52
                    color: rowHover.containsMouse ? Theme.bgSurfaceHover : "transparent"

                    MouseArea {
                        id: rowHover
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.NoButton
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.space4
                        anchors.rightMargin: Theme.space4
                        spacing: Theme.space3

                        Column {
                            Layout.preferredWidth: 220
                            spacing: 2

                            Text {
                                width: parent.width
                                text: rowItem.modelData.entryName
                                color: Theme.textPrimary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.typeBody
                                font.weight: Theme.typeBodyMediumWeight
                                elide: Text.ElideRight
                            }

                            Row {
                                spacing: Theme.space1

                                LccBadge {
                                    visible: rowItem.modelData.requiresElevation
                                    text: "UAC"
                                    variant: "info"
                                }

                                LccBadge {
                                    visible: !rowItem.modelData.canToggle
                                    text: "Read-Only"
                                    variant: "warn"
                                }
                            }
                        }

                        Text {
                            Layout.preferredWidth: 130
                            text: rowItem.modelData.locationLabel
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeCaption
                            elide: Text.ElideRight
                        }

                        Column {
                            Layout.fillWidth: true
                            spacing: 2

                            Text {
                                width: parent.width
                                text: rowItem.modelData.command
                                color: Theme.textSecondary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeMonoData
                                elide: Text.ElideMiddle
                            }

                            Text {
                                visible: !rowItem.modelData.canToggle && rowItem.modelData.readOnlyReason.length > 0
                                width: parent.width
                                text: rowItem.modelData.readOnlyReason
                                color: Theme.textMuted
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.typeMicro
                                elide: Text.ElideRight
                            }
                        }

                        Item {
                            Layout.preferredWidth: 110
                            Layout.fillHeight: true

                            LccToggle {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: rowItem.modelData.enabled ? "On" : "Off"
                                checked: rowItem.modelData.enabled
                                enabled: rowItem.modelData.canToggle && root.vm !== null && !root.vm.busy
                                onToggled: function(isChecked) {
                                    if (root.vm) {
                                        root.vm.requestToggleEntry(rowItem.modelData.id, isChecked)
                                    }
                                }
                            }
                        }
                    }

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: Theme.hairlineWidth
                        color: Theme.borderSubtle
                    }
                }
            }
        }
    }
}
