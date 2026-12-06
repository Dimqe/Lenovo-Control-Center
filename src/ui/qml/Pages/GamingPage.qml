pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components
import "Gaming"

/// Gaming Hub UI: Game Library, Per-Game Profile & HUD Editor, and Session Analytics (LCC-027).
Item {
    id: root

    property var gamingViewModel: null

    readonly property var vm: gamingViewModel
    readonly property alias libraryPanelView: libraryPanel
    readonly property alias profileEditorView: profileEditorPanel
    readonly property alias sessionHistoryView: sessionHistoryPanel

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.space4

        // Top Gaming Control Bar
        LccCard {
            Layout.fillWidth: true
            cardPadding: Theme.space3

            RowLayout {
                width: parent.width
                spacing: Theme.space2

                LccButton {
                    text: (root.vm && root.vm.detectorRunning) ? "Stop Watcher" : "Start Watcher"
                    size: "sm"
                    variant: (root.vm && root.vm.detectorRunning) ? "secondary" : "primary"
                    iconName: (root.vm && root.vm.detectorRunning) ? "square" : "play"
                    enabled: root.vm !== null
                    onClicked: {
                        if (!root.vm) return
                        if (root.vm.detectorRunning) {
                            root.vm.stopDetector()
                        } else {
                            root.vm.startDetector()
                        }
                    }
                }

                LccButton {
                    text: (root.vm && root.vm.hudPreviewVisible) ? "Hide HUD Preview" : "Preview HUD"
                    size: "sm"
                    variant: "secondary"
                    iconName: "activity"
                    enabled: root.vm !== null
                    onClicked: {
                        if (root.vm) {
                            root.vm.toggleHudPreview()
                        }
                    }
                }

                LccButton {
                    visible: root.vm !== null && root.vm.profileActive
                    text: "Deactivate Profile"
                    size: "sm"
                    variant: "ghost"
                    iconName: "rotate-ccw"
                    onClicked: {
                        if (root.vm) {
                            root.vm.deactivateActiveProfile()
                        }
                    }
                }

                Item { Layout.fillWidth: true }

                LccBadge {
                    text: (root.vm && root.vm.profileActive)
                        ? ("Active: " + root.vm.activeProfileName)
                        : "Idle"
                    variant: (root.vm && root.vm.profileActive) ? "ok" : "neutral"
                    showDot: root.vm !== null && root.vm.profileActive
                }

                LccBadge {
                    text: root.vm ? root.vm.presentMonStatusText : "Unavailable"
                    variant: (root.vm && root.vm.presentMonAvailable) ? "ok" : "neutral"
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

        // Main Scrollable Gaming Workspace
        Flickable {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: contentCol.implicitHeight
            boundsBehavior: Flickable.StopAtBounds

            ColumnLayout {
                id: contentCol
                width: parent.width
                spacing: Theme.space4

                // Split Row: Left (Game Library) | Right (Profile & HUD Editor)
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space4

                    GameLibraryPanel {
                        id: libraryPanel
                        Layout.preferredWidth: 360
                        Layout.minimumWidth: 280
                        Layout.alignment: Qt.AlignTop
                        gamingViewModel: root.vm
                    }

                    GameProfileEditorPanel {
                        id: profileEditorPanel
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignTop
                        gamingViewModel: root.vm
                    }
                }

                // Bottom Full-Width: Session Analytics & History
                SessionHistoryPanel {
                    id: sessionHistoryPanel
                    Layout.fillWidth: true
                    gamingViewModel: root.vm
                }
            }
        }
    }
}
