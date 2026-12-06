pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

ColumnLayout {
    id: root

    property var optimizerViewModel: null

    readonly property var vm: optimizerViewModel
    readonly property var itemList: vm ? vm.settingsList : []

    spacing: Theme.space3

    // Filter & batch action bar
    LccCard {
        Layout.fillWidth: true
        cardPadding: Theme.space3

        RowLayout {
            width: parent.width
            spacing: Theme.space3

            LccInput {
                id: searchInput
                Layout.fillWidth: true
                Layout.maximumWidth: 280
                placeholderText: "Filter curated Windows 11 settings..."
                onTextChanged: {
                    if (root.vm) {
                        root.vm.settingsSearchQuery = searchInput.text
                    }
                }
            }

            Row {
                spacing: Theme.space1

                LccButton {
                    text: "All"
                    size: "sm"
                    variant: (root.vm && root.vm.settingsCategoryFilter === "all") ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.settingsCategoryFilter = "all" } }
                }
                LccButton {
                    text: "Privacy"
                    size: "sm"
                    variant: (root.vm && root.vm.settingsCategoryFilter === "privacy") ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.settingsCategoryFilter = "privacy" } }
                }
                LccButton {
                    text: "Gaming"
                    size: "sm"
                    variant: (root.vm && root.vm.settingsCategoryFilter === "gaming") ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.settingsCategoryFilter = "gaming" } }
                }
                LccButton {
                    text: "Performance"
                    size: "sm"
                    variant: (root.vm && root.vm.settingsCategoryFilter === "performance") ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.settingsCategoryFilter = "performance" } }
                }
                LccButton {
                    text: "Interface"
                    size: "sm"
                    variant: (root.vm && root.vm.settingsCategoryFilter === "interface") ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.settingsCategoryFilter = "interface" } }
                }
            }

            Item { Layout.fillWidth: true }

            LccBadge {
                text: root.vm
                    ? (String(root.vm.settingsRecommendedCount) + " / " + String(root.vm.settingsTotalCount) + " optimized")
                    : "0 / 0 optimized"
                variant: "neutral"
            }

            LccButton {
                id: applyRecommendedBtn
                text: "Apply Recommended"
                size: "sm"
                variant: "primary"
                enabled: root.vm !== null && !root.vm.settingsBusy
                onClicked: {
                    if (root.vm) {
                        root.vm.requestApplyAllRecommended()
                    }
                }
            }

            LccButton {
                text: "Refresh"
                size: "sm"
                variant: "secondary"
                enabled: root.vm !== null && !root.vm.settingsBusy
                onClicked: {
                    if (root.vm) {
                        root.vm.refreshSettings()
                    }
                }
            }
        }
    }

    // Status message feedback bar
    LccCard {
        visible: root.vm !== null && root.vm.settingsStatusMessage.length > 0
        Layout.fillWidth: true
        cardPadding: Theme.space3

        Text {
            width: parent.width
            text: root.vm ? root.vm.settingsStatusMessage : ""
            color: (root.vm && root.vm.settingsStatusIsError) ? Theme.statusDanger : Theme.statusOk
            font.family: Theme.fontUi
            font.pixelSize: Theme.typeCaption
            wrapMode: Text.WordWrap
        }
    }

    // Curated Settings list
    LccCard {
        Layout.fillWidth: true
        Layout.fillHeight: true
        cardPadding: 0

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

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
                        Layout.fillWidth: true
                        text: "Curated Setting (Windows Security features are never modified)"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                        font.weight: Theme.typeBodyMediumWeight
                    }
                    Text {
                        Layout.preferredWidth: 160
                        text: "Current Value"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                        font.weight: Theme.typeBodyMediumWeight
                    }
                    Text {
                        Layout.preferredWidth: 140
                        horizontalAlignment: Text.AlignRight
                        text: "Recommended"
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
                visible: root.itemList.length === 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                iconName: "settings"
                title: "No Matching Settings"
                description: "Adjust your search or category filter, or click Refresh to inspect Windows 11 settings."
            }

            ListView {
                id: settingsListView
                visible: root.itemList.length > 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: root.itemList

                delegate: Rectangle {
                    id: rowItem
                    required property var modelData

                    width: settingsListView.width
                    height: 62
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
                            Layout.fillWidth: true
                            spacing: 2

                            Row {
                                spacing: Theme.space2

                                Text {
                                    text: rowItem.modelData.title
                                    color: Theme.textPrimary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.typeBody
                                    font.weight: Theme.typeBodyMediumWeight
                                }

                                LccBadge {
                                    text: rowItem.modelData.scope
                                    variant: rowItem.modelData.requiresElevation ? "info" : "neutral"
                                }

                                LccBadge {
                                    visible: rowItem.modelData.requiresReboot
                                    text: "Reboot"
                                    variant: "warn"
                                }
                            }

                            Text {
                                width: parent.width
                                text: rowItem.modelData.description
                                color: Theme.textSecondary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.typeCaption
                                elide: Text.ElideRight
                            }
                        }

                        Text {
                            Layout.preferredWidth: 160
                            text: rowItem.modelData.currentLabel
                            color: rowItem.modelData.isRecommended ? Theme.statusOk : Theme.textSecondary
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.typeMonoData
                            font.features: Theme.tnumFeatures
                            elide: Text.ElideRight
                        }

                        Item {
                            Layout.preferredWidth: 140
                            Layout.fillHeight: true

                            LccToggle {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: rowItem.modelData.isRecommended ? "Applied" : "Default"
                                checked: rowItem.modelData.isRecommended
                                enabled: rowItem.modelData.readable && root.vm !== null && !root.vm.settingsBusy
                                onToggled: function(isChecked) {
                                    if (root.vm) {
                                        root.vm.requestToggleSetting(rowItem.modelData.id, isChecked)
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
