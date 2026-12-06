pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

ColumnLayout {
    id: root

    property var optimizerViewModel: null

    readonly property var vm: optimizerViewModel
    readonly property var itemList: vm ? vm.bloatwareList : []

    spacing: Theme.space3

    // Filter & scan toolbar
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
                placeholderText: "Filter installed apps or packages..."
                onTextChanged: {
                    if (root.vm) {
                        root.vm.bloatwareSearchQuery = searchInput.text
                    }
                }
            }

            Row {
                spacing: Theme.space1

                LccButton {
                    text: "All"
                    size: "sm"
                    variant: (root.vm && root.vm.bloatwareFilter === "all") ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.bloatwareFilter = "all" } }
                }
                LccButton {
                    text: "Bloatware"
                    size: "sm"
                    variant: (root.vm && root.vm.bloatwareFilter === "bloatware") ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.bloatwareFilter = "bloatware" } }
                }
                LccButton {
                    text: "Optional"
                    size: "sm"
                    variant: (root.vm && root.vm.bloatwareFilter === "optional") ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.bloatwareFilter = "optional" } }
                }
                LccButton {
                    text: "Protected"
                    size: "sm"
                    variant: (root.vm && root.vm.bloatwareFilter === "protected") ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.bloatwareFilter = "protected" } }
                }
            }

            Item { Layout.fillWidth: true }

            LccBadge {
                text: root.vm ? (String(root.vm.bloatwareCount) + " bloatware") : "0 bloatware"
                variant: (root.vm && root.vm.bloatwareCount > 0) ? "warn" : "neutral"
            }

            LccBadge {
                text: root.vm ? (String(root.vm.protectedCount) + " protected") : "0 protected"
                variant: "ok"
            }

            LccButton {
                id: scanBloatwareBtn
                text: "Scan Installed"
                size: "sm"
                variant: "secondary"
                iconName: "refresh-cw"
                enabled: root.vm !== null && !root.vm.bloatwareBusy
                onClicked: {
                    if (root.vm) {
                        root.vm.refreshBloatware()
                    }
                }
            }
        }
    }

    // Status message feedback bar
    LccCard {
        visible: root.vm !== null && root.vm.bloatwareStatusMessage.length > 0
        Layout.fillWidth: true
        cardPadding: Theme.space3

        Text {
            width: parent.width
            text: root.vm ? root.vm.bloatwareStatusMessage : ""
            color: (root.vm && root.vm.bloatwareStatusIsError) ? Theme.statusDanger : Theme.statusOk
            font.family: Theme.fontUi
            font.pixelSize: Theme.typeCaption
            wrapMode: Text.WordWrap
        }
    }

    // Installed software list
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
                        Layout.preferredWidth: 240
                        text: "Application / Package"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                        font.weight: Theme.typeBodyMediumWeight
                    }
                    Text {
                        Layout.preferredWidth: 110
                        text: "Classification"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                        font.weight: Theme.typeBodyMediumWeight
                    }
                    Text {
                        Layout.fillWidth: true
                        text: "Rule / Safety Note"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                        font.weight: Theme.typeBodyMediumWeight
                    }
                    Text {
                        Layout.preferredWidth: 110
                        horizontalAlignment: Text.AlignRight
                        text: "Action"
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
                iconName: "shield-check"
                title: (root.vm && root.vm.softwareTotalCount > 0) ? "No Matching Applications" : "Bloatware Detector"
                description: (root.vm && root.vm.softwareTotalCount > 0)
                    ? "No installed packages match the active classification or search filter."
                    : "Click Scan Installed to classify AppX and Win32 applications using curated local rules. Store, WebView2, .NET, VC++, and drivers are strictly protected."
            }

            ListView {
                id: bloatwareListView
                visible: root.itemList.length > 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: root.itemList

                delegate: Rectangle {
                    id: rowItem
                    required property var modelData

                    width: bloatwareListView.width
                    height: 58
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
                            Layout.preferredWidth: 240
                            spacing: 2

                            Text {
                                width: parent.width
                                text: rowItem.modelData.displayName
                                color: Theme.textPrimary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.typeBody
                                font.weight: Theme.typeBodyMediumWeight
                                elide: Text.ElideRight
                            }

                            Row {
                                spacing: Theme.space1

                                LccBadge {
                                    text: rowItem.modelData.kind
                                    variant: "neutral"
                                }

                                LccBadge {
                                    visible: rowItem.modelData.requiresElevation
                                    text: "UAC"
                                    variant: "info"
                                }
                            }
                        }

                        Item {
                            Layout.preferredWidth: 110
                            Layout.fillHeight: true

                            LccBadge {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: {
                                    if (rowItem.modelData.classification === "bloatware") return "Bloatware"
                                    if (rowItem.modelData.classification === "optional") return "Optional"
                                    if (rowItem.modelData.classification === "protected") return "Protected"
                                    return "Standard"
                                }
                                variant: {
                                    if (rowItem.modelData.classification === "bloatware") return "warn"
                                    if (rowItem.modelData.classification === "optional") return "info"
                                    if (rowItem.modelData.classification === "protected") return "ok"
                                    return "neutral"
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            text: rowItem.modelData.canRemove
                                ? rowItem.modelData.reason
                                : (rowItem.modelData.blockReason.length > 0 ? rowItem.modelData.blockReason : rowItem.modelData.reason)
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeCaption
                            elide: Text.ElideRight
                        }

                        Item {
                            Layout.preferredWidth: 110
                            Layout.fillHeight: true

                            LccButton {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: rowItem.modelData.classification === "protected" ? "Locked" : "Remove"
                                size: "sm"
                                variant: rowItem.modelData.classification === "protected" ? "ghost" : "danger"
                                iconName: rowItem.modelData.classification === "protected" ? "lock" : "trash"
                                enabled: rowItem.modelData.canRemove && root.vm !== null && !root.vm.bloatwareBusy
                                onClicked: {
                                    if (root.vm) {
                                        root.vm.requestRemoveSoftware(rowItem.modelData.id)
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
