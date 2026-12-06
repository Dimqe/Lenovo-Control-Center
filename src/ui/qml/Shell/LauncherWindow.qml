pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

/// Pre-warmed floating Command Palette window (LCC-022 / DESIGN_SYSTEM.md §4).
/// Dimensions: 640px wide, #18181C surface, 1px #27272F border, 10px radius, DPI-adaptive.
Window {
    id: root

    property var launcherViewModel: null
    property var anchorWindow: null
    property bool closeOnFocusLoss: true
    property bool ignoreFocusLoss: false

    readonly property var vm: launcherViewModel
    readonly property var resultList: vm ? vm.results : []
    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)
    readonly property int maxVisibleRows: 8
    readonly property int rowHeight: 46
    readonly property int contentListHeight: resultList.length > 0
        ? Math.min(maxVisibleRows, resultList.length) * rowHeight
        : 92

    readonly property alias searchField: queryInput
    readonly property alias resultsListView: resultsView

    width: Math.min(640, Math.max(460, Screen.desktopAvailableWidth > 0 ? Math.round(Screen.desktopAvailableWidth * 0.85) : 640))
    height: Math.min(540, 52 + contentListHeight + 36)
    minimumWidth: 460
    maximumWidth: 640
    visible: vm !== null && vm.open
    color: Theme.bgSurfaceElevated
    flags: Qt.FramelessWindowHint | Qt.Tool | Qt.WindowStaysOnTopHint
    title: "Legion Command Palette"

    Timer {
        id: focusGraceTimer
        interval: 220
        repeat: false
        onTriggered: root.ignoreFocusLoss = false
    }

    function positionCentered() {
        if (anchorWindow && anchorWindow.visible && anchorWindow.width > 0 && anchorWindow.height > 0) {
            x = Math.round(anchorWindow.x + (anchorWindow.width - width) / 2)
            y = Math.round(anchorWindow.y + Math.max(48, Math.min(120, anchorWindow.height * 0.14)))
            return
        }
        const availW = Screen.desktopAvailableWidth > 0 ? Screen.desktopAvailableWidth : 1280
        const availH = Screen.desktopAvailableHeight > 0 ? Screen.desktopAvailableHeight : 720
        x = Math.round((availW - width) / 2)
        y = Math.round(Math.max(48, Math.min(140, availH * 0.16)))
    }

    onVisibleChanged: {
        if (visible) {
            ignoreFocusLoss = true
            focusGraceTimer.restart()
            positionCentered()
            raise()
            requestActivate()
            queryInput.forceActiveFocus()
            queryInput.selectAll()
        } else {
            focusGraceTimer.stop()
            ignoreFocusLoss = false
        }
    }

    onActiveChanged: {
        if (closeOnFocusLoss && !ignoreFocusLoss && !active && visible && vm) {
            vm.closeLauncher()
        }
    }

    Connections {
        target: root.vm
        enabled: root.vm !== null

        function onLauncherActivated() {
            root.ignoreFocusLoss = true
            focusGraceTimer.restart()
            root.positionCentered()
            root.raise()
            root.requestActivate()
            queryInput.forceActiveFocus()
        }
    }

    Rectangle {
        id: paletteFrame
        anchors.fill: parent
        radius: Theme.radiusLg
        color: Theme.bgSurfaceElevated
        border.width: root.hairlineWidth
        border.color: Theme.borderDefault
        clip: true

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Top search input bar (52px)
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: 52

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.space4
                    anchors.rightMargin: Theme.space4
                    spacing: Theme.space3

                    LccIcon {
                        name: "search"
                        iconSize: 16
                        color: Theme.textSecondary
                    }

                    TextInput {
                        id: queryInput
                        Layout.fillWidth: true
                        color: Theme.textPrimary
                        selectionColor: Theme.accentFocusTint
                        selectedTextColor: Theme.textPrimary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeSectionTitle
                        font.weight: Theme.typeBodyWeight
                        clip: true
                        focus: true
                        text: root.vm ? root.vm.query : ""

                        Accessible.role: Accessible.EditableText
                        Accessible.name: "Command Palette Search"
                        Accessible.description: "Search apps, files, and Legion Control Center commands"

                        Text {
                            visible: queryInput.text.length === 0
                            anchors.verticalCenter: parent.verticalCenter
                            text: "Search apps, files, or Legion commands..."
                            color: Theme.textMuted
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeSectionTitle
                        }

                        onTextEdited: {
                            if (root.vm && root.vm.query !== queryInput.text) {
                                root.vm.query = queryInput.text
                            }
                        }

                        Keys.onUpPressed: function(event) {
                            if (root.vm) {
                                root.vm.moveSelectionUp()
                            }
                            event.accepted = true
                        }

                        Keys.onDownPressed: function(event) {
                            if (root.vm) {
                                root.vm.moveSelectionDown()
                            }
                            event.accepted = true
                        }

                        Keys.onTabPressed: function(event) {
                            if (root.vm) {
                                root.vm.cycleNext()
                            }
                            event.accepted = true
                        }

                        Keys.onReturnPressed: function(event) {
                            if (root.vm) {
                                const runAdmin = (event.modifiers & Qt.ControlModifier) !== 0
                                root.vm.executeSelected(runAdmin)
                            }
                            event.accepted = true
                        }

                        Keys.onEnterPressed: function(event) {
                            if (root.vm) {
                                const runAdmin = (event.modifiers & Qt.ControlModifier) !== 0
                                root.vm.executeSelected(runAdmin)
                            }
                            event.accepted = true
                        }

                        Keys.onEscapePressed: function(event) {
                            if (root.vm) {
                                root.vm.closeLauncher()
                            }
                            event.accepted = true
                        }
                    }

                    LccBadge {
                        text: "ESC"
                        variant: "neutral"
                    }
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: root.hairlineWidth
                    color: Theme.borderSubtle
                }
            }

            // Empty search result state
            Item {
                visible: root.resultList.length === 0
                Layout.fillWidth: true
                Layout.fillHeight: true

                Column {
                    anchors.centerIn: parent
                    spacing: Theme.space1

                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: "No matching items"
                        color: Theme.textPrimary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeBody
                        font.weight: Theme.typeBodyMediumWeight
                    }

                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: "Try a different app, file, or Legion command name."
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                    }
                }
            }

            // Virtualized ranked results list
            ListView {
                id: resultsView
                visible: root.resultList.length > 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: root.resultList
                currentIndex: root.vm ? root.vm.selectedIndex : 0

                onCurrentIndexChanged: {
                    positionViewAtIndex(currentIndex, ListView.Contain)
                }

                delegate: Rectangle {
                    id: rowItem
                    required property var modelData
                    required property int index

                    readonly property bool isSelected: root.vm !== null && root.vm.selectedIndex === rowItem.index

                    width: resultsView.width
                    height: root.rowHeight
                    color: isSelected
                        ? Theme.accentFocusTint
                        : (rowMouse.containsMouse ? Theme.bgSurfaceHover : "transparent")

                    // 2px active left indicator (DESIGN_SYSTEM.md §8)
                    Rectangle {
                        visible: rowItem.isSelected
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: 2
                        color: Theme.accentFocus
                    }

                    MouseArea {
                        id: rowMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onEntered: {
                            if (root.vm) {
                                root.vm.selectedIndex = rowItem.index
                            }
                        }
                        onClicked: function(mouse) {
                            if (root.vm) {
                                const runAdmin = (mouse.modifiers & Qt.ControlModifier) !== 0
                                root.vm.executeByIndex(rowItem.index, runAdmin)
                            }
                        }
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.space4
                        anchors.rightMargin: Theme.space4
                        spacing: Theme.space3

                        // App/File native shell icon or Lucide vector icon
                        Item {
                            Layout.preferredWidth: 24
                            Layout.preferredHeight: 24

                            Image {
                                id: shellImg
                                visible: rowItem.modelData.useShellIcon && status === Image.Ready
                                anchors.fill: parent
                                asynchronous: true
                                cache: true
                                fillMode: Image.PreserveAspectFit
                                source: rowItem.modelData.useShellIcon
                                    ? (rowItem.modelData.shellIconUrl + "&dpr=" + root.effectiveDpr.toFixed(2))
                                    : ""
                            }

                            LccIcon {
                                visible: !shellImg.visible
                                anchors.centerIn: parent
                                name: rowItem.modelData.lucideIcon
                                iconSize: 16
                                color: rowItem.isSelected ? Theme.textPrimary : Theme.textSecondary
                            }
                        }

                        Column {
                            Layout.fillWidth: true
                            spacing: 1

                            Text {
                                width: parent.width
                                text: rowItem.modelData.title
                                color: Theme.textPrimary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.typeBody
                                font.weight: Theme.typeBodyMediumWeight
                                elide: Text.ElideRight
                            }

                            Text {
                                width: parent.width
                                text: rowItem.modelData.subtitle
                                color: Theme.textSecondary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeMonoData
                                elide: Text.ElideMiddle
                            }
                        }

                        LccBadge {
                            visible: rowItem.modelData.supportsElevation
                            text: "Ctrl+Enter UAC"
                            variant: "info"
                        }

                        LccBadge {
                            text: rowItem.modelData.kindLabel
                            variant: "neutral"
                        }
                    }
                }
            }

            // Bottom keyboard legend bar (36px)
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 36
                color: Theme.bgSidebar

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: root.hairlineWidth
                    color: Theme.borderSubtle
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.space4
                    anchors.rightMargin: Theme.space4
                    spacing: Theme.space3

                    Text {
                        text: "↑↓ Navigate   Enter Launch   Ctrl+Enter Admin   Tab Next   Esc Close"
                        color: Theme.textSecondary
                        font.family: Theme.fontMono
                        font.pixelSize: Theme.typeMicro
                    }

                    Item { Layout.fillWidth: true }

                    Text {
                        text: root.vm
                            ? (String(root.vm.indexedCount) + " indexed")
                            : "0 indexed"
                        color: Theme.textMuted
                        font.family: Theme.fontMono
                        font.pixelSize: Theme.typeMicro
                        font.features: Theme.tnumFeatures
                    }
                }
            }
        }
    }
}
