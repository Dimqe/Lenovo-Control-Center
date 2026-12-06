pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

ColumnLayout {
    id: root

    property var storageViewModel: null

    readonly property var vm: storageViewModel
    readonly property var volumeList: vm ? vm.volumes : []
    readonly property var breadcrumbList: vm ? vm.breadcrumbs : []
    readonly property var itemList: vm ? vm.currentItems : []

    spacing: Theme.space3

    // Scan controls toolbar
    LccCard {
        Layout.fillWidth: true
        cardPadding: Theme.space3

        ColumnLayout {
            width: parent.width
            spacing: Theme.space2

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.space2

                LccInput {
                    id: pathInput
                    Layout.fillWidth: true
                    placeholderText: "Enter folder or drive path (e.g. C:\\)..."
                    text: root.vm ? root.vm.selectedRootPath : ""
                    enabled: root.vm !== null && !root.vm.scanning
                    onTextChanged: {
                        if (root.vm && root.vm.selectedRootPath !== pathInput.text) {
                            root.vm.selectedRootPath = pathInput.text
                        }
                    }
                }

                LccButton {
                    id: scanButton
                    visible: root.vm === null || !root.vm.scanning
                    text: "Analyze"
                    size: "sm"
                    variant: "primary"
                    iconName: "search"
                    enabled: root.vm !== null && pathInput.text.length > 0
                    onClicked: {
                        if (root.vm) {
                            root.vm.startScan(pathInput.text)
                        }
                    }
                }

                LccButton {
                    id: cancelButton
                    visible: root.vm !== null && root.vm.scanning
                    text: "Cancel"
                    size: "sm"
                    variant: "danger"
                    iconName: "x"
                    onClicked: {
                        if (root.vm) {
                            root.vm.cancelScan()
                        }
                    }
                }

                LccButton {
                    text: "Drives"
                    size: "sm"
                    variant: "secondary"
                    iconName: "refresh-cw"
                    enabled: root.vm !== null && !root.vm.scanning
                    onClicked: {
                        if (root.vm) {
                            root.vm.refreshVolumes()
                        }
                    }
                }
            }

            // Quick drive selector row
            Flow {
                visible: root.volumeList.length > 0
                Layout.fillWidth: true
                spacing: Theme.space2

                Repeater {
                    model: root.volumeList

                    delegate: LccButton {
                        id: driveButton
                        required property var modelData

                        text: driveButton.modelData.displayLabel + " · " + driveButton.modelData.freeFormatted + " free"
                        size: "sm"
                        iconName: "hard-drive"
                        variant: (root.vm && root.vm.selectedRootPath === driveButton.modelData.rootPath) ? "primary" : "ghost"
                        enabled: root.vm !== null && !root.vm.scanning
                        onClicked: {
                            if (root.vm) {
                                root.vm.selectedRootPath = driveButton.modelData.rootPath
                                root.vm.startScan(driveButton.modelData.rootPath)
                            }
                        }
                    }
                }
            }
        }
    }

    // Live progress or summary & NTFS safety bar
    LccCard {
        visible: root.vm !== null && (root.vm.scanning || root.vm.hasResult || root.vm.statusMessage.length > 0)
        Layout.fillWidth: true
        cardPadding: Theme.space3

        ColumnLayout {
            width: parent.width
            spacing: Theme.space2

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.space3

                Text {
                    Layout.fillWidth: true
                    text: {
                        if (!root.vm) {
                            return ""
                        }
                        if (root.vm.scanning) {
                            return "Scanning: " + root.vm.progressFormattedBytes + " (" +
                                   String(root.vm.progressFiles) + " files, " +
                                   String(root.vm.progressDirectories) + " folders)"
                        }
                        return root.vm.statusMessage
                    }
                    color: (root.vm && root.vm.statusIsError && !root.vm.scanning) ? Theme.statusDanger : Theme.textPrimary
                    font.family: root.vm && root.vm.scanning ? Theme.fontMono : Theme.fontUi
                    font.pixelSize: Theme.typeCaption
                    font.features: Theme.tnumFeatures
                    elide: Text.ElideMiddle
                }

                LccBadge {
                    visible: root.vm !== null && root.vm.hasResult && !root.vm.scanning
                    text: root.vm ? root.vm.totalSizeFormatted : "0 B"
                    variant: "info"
                }

                LccBadge {
                    visible: root.vm !== null && root.vm.hasResult && !root.vm.scanning && root.vm.skippedReparseCount > 0
                    text: root.vm ? (String(root.vm.skippedReparseCount) + " junctions skipped") : ""
                    variant: "neutral"
                }

                LccBadge {
                    visible: root.vm !== null && root.vm.hasResult && !root.vm.scanning && root.vm.skippedPlaceholderCount > 0
                    text: root.vm ? (String(root.vm.skippedPlaceholderCount) + " cloud placeholders skipped") : ""
                    variant: "neutral"
                }

                LccBadge {
                    visible: root.vm !== null && root.vm.hasResult && !root.vm.scanning && root.vm.accessDeniedCount > 0
                    text: root.vm ? (String(root.vm.accessDeniedCount) + " access denied") : ""
                    variant: "warn"
                }
            }

            Text {
                visible: root.vm !== null && root.vm.scanning && root.vm.progressCurrentPath.length > 0
                Layout.fillWidth: true
                text: root.vm ? root.vm.progressCurrentPath : ""
                color: Theme.textSecondary
                font.family: Theme.fontMono
                font.pixelSize: Theme.typeMonoData
                elide: Text.ElideMiddle
            }
        }
    }

    // Drill-Down Breadcrumbs bar
    LccCard {
        visible: root.vm !== null && root.vm.hasResult
        Layout.fillWidth: true
        cardPadding: Theme.space2

        RowLayout {
            width: parent.width
            spacing: Theme.space2

            LccButton {
                id: upButton
                text: "Up"
                size: "sm"
                variant: "secondary"
                iconName: "chevron-left"
                enabled: root.vm !== null && root.vm.canNavigateUp
                onClicked: {
                    if (root.vm) {
                        root.vm.navigateUp()
                    }
                }
            }

            Flickable {
                Layout.fillWidth: true
                Layout.preferredHeight: 28
                contentWidth: crumbRow.implicitWidth
                contentHeight: 28
                clip: true
                boundsBehavior: Flickable.StopAtBounds

                Row {
                    id: crumbRow
                    height: 28
                    spacing: Theme.space1

                    Repeater {
                        model: root.breadcrumbList

                        delegate: Row {
                            id: crumbDelegate
                            required property var modelData
                            required property int index

                            height: 28
                            spacing: Theme.space1

                            LccIcon {
                                visible: crumbDelegate.index > 0
                                anchors.verticalCenter: parent.verticalCenter
                                name: "chevron-right"
                                iconSize: 14
                                color: Theme.textMuted
                            }

                            LccButton {
                                anchors.verticalCenter: parent.verticalCenter
                                text: crumbDelegate.modelData.name
                                size: "sm"
                                variant: (crumbDelegate.index === root.breadcrumbList.length - 1) ? "secondary" : "ghost"
                                onClicked: {
                                    if (root.vm) {
                                        root.vm.drillDown(crumbDelegate.modelData.fullPath)
                                    }
                                }
                            }
                        }
                    }
                }
            }

            LccButton {
                id: openCurrentButton
                text: "Open in Explorer"
                size: "sm"
                variant: "ghost"
                iconName: "external-link"
                enabled: root.vm !== null && root.vm.currentPath.length > 0
                onClicked: {
                    if (root.vm) {
                        root.vm.openInExplorer(root.vm.currentPath)
                    }
                }
            }
        }
    }

    // Drill-Down Storage Table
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
                        Layout.fillWidth: true
                        text: "Name"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                        font.weight: Theme.typeBodyMediumWeight
                    }
                    Text {
                        Layout.preferredWidth: 160
                        text: "Share"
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
                    Text {
                        Layout.preferredWidth: 90
                        horizontalAlignment: Text.AlignRight
                        text: "Items"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                        font.weight: Theme.typeBodyMediumWeight
                    }
                    Text {
                        Layout.preferredWidth: 88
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
                iconName: "hard-drive"
                title: (root.vm && root.vm.hasResult) ? "Folder Is Empty" : "NTFS Storage Analyzer"
                description: (root.vm && root.vm.hasResult)
                    ? "No local files or folders found in this directory (junctions and cloud placeholders are skipped safely)."
                    : "Select a drive or enter a path above to analyze disk usage with full NTFS reparse-point and OneDrive placeholder protection."
            }

            ListView {
                id: storageListView
                visible: root.itemList.length > 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: root.itemList
                keyNavigationEnabled: true

                delegate: Rectangle {
                    id: rowItem
                    required property var modelData
                    required property int index

                    width: storageListView.width
                    height: 40
                    color: rowMouse.containsMouse ? Theme.bgSurfaceHover : "transparent"

                    MouseArea {
                        id: rowMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: rowItem.modelData.isDirectory ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: {
                            if (rowItem.modelData.isDirectory && root.vm) {
                                root.vm.drillDown(rowItem.modelData.fullPath)
                            }
                        }
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.space4
                        anchors.rightMargin: Theme.space4
                        spacing: Theme.space3

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space2

                            LccIcon {
                                name: rowItem.modelData.isDirectory ? "folder-open" : "scroll-text"
                                iconSize: 16
                                color: rowItem.modelData.isDirectory ? Theme.statusInfo : Theme.textSecondary
                            }

                            Text {
                                Layout.fillWidth: true
                                text: rowItem.modelData.name
                                color: Theme.textPrimary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.typeBody
                                font.weight: rowItem.modelData.isDirectory ? Theme.typeBodyMediumWeight : Theme.typeBodyWeight
                                elide: Text.ElideRight
                            }
                        }

                        // Usage share bar + numeric percentage (tnum)
                        RowLayout {
                            Layout.preferredWidth: 160
                            spacing: Theme.space2

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 6
                                radius: Theme.radiusXs
                                color: Theme.borderSubtle

                                Rectangle {
                                    width: Math.max(2, parent.width * Math.min(1.0, Math.max(0.0, rowItem.modelData.percentOfParent / 100.0)))
                                    height: parent.height
                                    radius: Theme.radiusXs
                                    color: rowItem.modelData.isDirectory ? Theme.accentFocus : Theme.textSecondary
                                }
                            }

                            Text {
                                Layout.preferredWidth: 46
                                horizontalAlignment: Text.AlignRight
                                text: Number(rowItem.modelData.percentOfParent).toFixed(1) + "%"
                                color: Theme.textSecondary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeMonoData
                                font.features: Theme.tnumFeatures
                            }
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

                        Text {
                            Layout.preferredWidth: 90
                            horizontalAlignment: Text.AlignRight
                            text: rowItem.modelData.isDirectory
                                ? String(rowItem.modelData.fileCount)
                                : "—"
                            color: Theme.textSecondary
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.typeMonoData
                            font.features: Theme.tnumFeatures
                        }

                        Item {
                            Layout.preferredWidth: 88
                            Layout.fillHeight: true

                            LccButton {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: "Open"
                                size: "sm"
                                variant: "ghost"
                                iconName: "external-link"
                                onClicked: {
                                    if (root.vm) {
                                        root.vm.openInExplorer(rowItem.modelData.fullPath)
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
