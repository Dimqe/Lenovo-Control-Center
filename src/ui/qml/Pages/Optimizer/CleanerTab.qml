pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

ColumnLayout {
    id: root

    property var cleanerViewModel: null

    readonly property var vm: cleanerViewModel
    readonly property var categoryList: vm ? vm.categories : []
    readonly property var previewList: vm ? vm.previewItems : []

    spacing: Theme.space3

    // Category selection & actions card
    LccCard {
        Layout.fillWidth: true
        cardPadding: Theme.space4

        ColumnLayout {
            width: parent.width
            spacing: Theme.space3

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.space3

                Column {
                    Layout.fillWidth: true
                    spacing: 2

                    Text {
                        text: "Safe Temp Cleaner"
                        color: Theme.textPrimary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeSectionTitle
                        font.weight: Theme.typeSectionTitleWeight
                    }

                    Text {
                        text: "Allowlisted Windows temporary caches older than 24 hours. Reparse points and cloud placeholders are always skipped."
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                    }
                }

                LccToggle {
                    id: recycleToggle
                    text: "Recycle Bin"
                    checked: root.vm ? root.vm.useRecycleBin : true
                    enabled: root.vm !== null && !root.vm.busy
                    onToggled: function(isChecked) {
                        if (root.vm) {
                            root.vm.useRecycleBin = isChecked
                        }
                    }
                }

                LccButton {
                    id: dryRunButton
                    text: "Dry-Run Preview"
                    size: "sm"
                    variant: "secondary"
                    iconName: "search"
                    enabled: root.vm !== null && !root.vm.busy
                    onClicked: {
                        if (root.vm) {
                            root.vm.runDryRun()
                        }
                    }
                }

                LccButton {
                    id: cleanButton
                    text: "Clean..."
                    size: "sm"
                    variant: "primary"
                    iconName: "trash"
                    enabled: root.vm !== null && !root.vm.busy && root.vm.hasDryRun
                    onClicked: {
                        if (root.vm) {
                            root.vm.requestClean()
                        }
                    }
                }
            }

            // Category rows
            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: Theme.space3
                rowSpacing: Theme.space2

                Repeater {
                    model: root.categoryList

                    delegate: Rectangle {
                        id: catCard
                        required property var modelData

                        Layout.fillWidth: true
                        implicitHeight: 54
                        radius: Theme.radiusSm
                        color: Theme.bgSidebar
                        border.width: Theme.hairlineWidth
                        border.color: catCard.modelData.selected ? Theme.borderStrong : Theme.borderSubtle

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Theme.space3
                            anchors.rightMargin: Theme.space3
                            spacing: Theme.space3

                            Column {
                                Layout.fillWidth: true
                                spacing: 2

                                Row {
                                    spacing: Theme.space2

                                    Text {
                                        text: catCard.modelData.label
                                        color: Theme.textPrimary
                                        font.family: Theme.fontUi
                                        font.pixelSize: Theme.typeBody
                                        font.weight: Theme.typeBodyMediumWeight
                                    }

                                    LccBadge {
                                        visible: catCard.modelData.requiresElevation
                                        text: "UAC"
                                        variant: "info"
                                    }
                                }

                                Text {
                                    width: parent.width
                                    text: catCard.modelData.description
                                    color: Theme.textSecondary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.typeCaption
                                    elide: Text.ElideRight
                                }
                            }

                            LccToggle {
                                checked: catCard.modelData.selected
                                enabled: root.vm !== null && !root.vm.busy
                                onToggled: function(isChecked) {
                                    if (root.vm) {
                                        root.vm.setCategorySelected(catCard.modelData.id, isChecked)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Dry-run summary & status bar
    LccCard {
        visible: root.vm !== null && (root.vm.hasDryRun || root.vm.statusMessage.length > 0)
        Layout.fillWidth: true
        cardPadding: Theme.space3

        RowLayout {
            width: parent.width
            spacing: Theme.space3

            Text {
                Layout.fillWidth: true
                text: root.vm ? root.vm.statusMessage : ""
                color: (root.vm && root.vm.statusIsError) ? Theme.statusDanger : Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeCaption
                wrapMode: Text.WordWrap
            }

            LccBadge {
                visible: root.vm !== null && root.vm.hasDryRun
                text: root.vm ? (String(root.vm.candidateCount) + " files · " + root.vm.totalFormattedSize) : ""
                variant: "info"
            }

            LccBadge {
                visible: root.vm !== null && root.vm.hasDryRun && root.vm.skippedRecentCount > 0
                text: root.vm ? (String(root.vm.skippedRecentCount) + " <24h kept") : ""
                variant: "neutral"
            }

            LccBadge {
                visible: root.vm !== null && root.vm.hasDryRun && root.vm.skippedReparseCount > 0
                text: root.vm ? (String(root.vm.skippedReparseCount) + " links skipped") : ""
                variant: "neutral"
            }
        }
    }

    // Candidate preview list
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
                        Layout.preferredWidth: 160
                        text: "Category"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                        font.weight: Theme.typeBodyMediumWeight
                    }
                    Text {
                        Layout.fillWidth: true
                        text: "Canonical File Path"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                        font.weight: Theme.typeBodyMediumWeight
                    }
                    Text {
                        Layout.preferredWidth: 100
                        horizontalAlignment: Text.AlignRight
                        text: "Size"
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
                visible: root.previewList.length === 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                iconName: "trash"
                title: (root.vm && root.vm.hasDryRun) ? "No Eligible Temp Files" : "Dry-Run Required"
                description: (root.vm && root.vm.hasDryRun)
                    ? "All scanned folders are clean or contain only files newer than 24 hours."
                    : "Click Dry-Run Preview above to inspect eligible temporary files before cleaning."
            }

            ListView {
                id: cleanerListView
                visible: root.previewList.length > 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: root.previewList

                delegate: Rectangle {
                    id: rowItem
                    required property var modelData

                    width: cleanerListView.width
                    height: 36
                    color: "transparent"

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.space4
                        anchors.rightMargin: Theme.space4
                        spacing: Theme.space3

                        Text {
                            Layout.preferredWidth: 160
                            text: rowItem.modelData.category
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeCaption
                            elide: Text.ElideRight
                        }

                        Text {
                            Layout.fillWidth: true
                            text: rowItem.modelData.canonicalPath
                            color: Theme.textPrimary
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.typeMonoData
                            elide: Text.ElideMiddle
                        }

                        Text {
                            Layout.preferredWidth: 100
                            horizontalAlignment: Text.AlignRight
                            text: rowItem.modelData.formattedSize
                            color: Theme.textPrimary
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.typeMonoData
                            font.features: Theme.tnumFeatures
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
