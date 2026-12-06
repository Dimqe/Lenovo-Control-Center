pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

/// Game library list (Steam/Epic/Custom) + manual .exe registration form (LCC-027).
LccCard {
    id: root

    property var gamingViewModel: null

    readonly property var vm: gamingViewModel
    readonly property var gameList: vm ? vm.games : []
    readonly property string currentGameId: vm ? vm.selectedGameId : ""

    readonly property alias titleInputField: customTitleInput
    readonly property alias exeInputField: customExeInput
    readonly property alias addGameButton: addCustomBtn

    cardPadding: Theme.space4

    ColumnLayout {
        width: parent.width
        spacing: Theme.space3

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space2

            LccIcon {
                name: "gamepad-2"
                iconSize: 16
                color: Theme.textSecondary
            }

            Text {
                text: "Game Library (" + root.gameList.length + ")"
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeSectionTitle
                font.weight: Theme.typeSectionTitleWeight
                Layout.fillWidth: true
            }

            LccButton {
                text: "Refresh"
                size: "sm"
                variant: "ghost"
                iconName: "refresh-cw"
                enabled: root.vm !== null && !root.vm.busy
                onClicked: {
                    if (root.vm) {
                        root.vm.refreshLibrary()
                    }
                }
            }
        }

        // Manual custom game form
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.space2

            LccInput {
                id: customTitleInput
                Layout.fillWidth: true
                placeholderText: "Custom game title..."
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.space2

                LccInput {
                    id: customExeInput
                    Layout.fillWidth: true
                    placeholderText: "C:\\Games\\MyGame\\game.exe"
                }

                LccButton {
                    id: addCustomBtn
                    text: "Add"
                    size: "sm"
                    variant: "secondary"
                    iconName: "plus"
                    enabled: root.vm !== null
                        && customTitleInput.text.trim().length > 0
                        && customExeInput.text.trim().length > 0
                    onClicked: {
                        if (root.vm && root.vm.addCustomGame(customTitleInput.text, customExeInput.text)) {
                            customTitleInput.text = ""
                            customExeInput.text = ""
                        }
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: root.hairlineWidth
            color: Theme.borderSubtle
        }

        LccEmptyState {
            visible: root.gameList.length === 0
            Layout.fillWidth: true
            iconName: "gamepad-2"
            title: "No games detected"
            description: "Refresh to scan Steam/Epic libraries or add a custom .exe above."
        }

        ColumnLayout {
            visible: root.gameList.length > 0
            Layout.fillWidth: true
            spacing: Theme.space2

            Repeater {
                model: root.gameList

                delegate: Rectangle {
                    id: gameRow
                    required property var modelData
                    required property int index

                    readonly property bool isSelected: root.currentGameId === String(modelData.id)

                    Layout.fillWidth: true
                    implicitHeight: rowCol.implicitHeight + Theme.space3 * 2
                    radius: Theme.radiusMd
                    color: isSelected ? Theme.bgSurfaceHover : Theme.bgSurface
                    border.width: root.hairlineWidth
                    border.color: isSelected ? Theme.accentPrimaryBg : Theme.borderSubtle

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (root.vm) {
                                root.vm.selectGame(String(gameRow.modelData.id))
                            }
                        }
                    }

                    ColumnLayout {
                        id: rowCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: Theme.space3
                        spacing: Theme.space1

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space2

                            Text {
                                text: String(gameRow.modelData.title)
                                color: Theme.textPrimary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.typeBody
                                font.weight: Font.Medium
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }

                            LccBadge {
                                visible: Boolean(gameRow.modelData.isActive)
                                text: "Running"
                                variant: "ok"
                                showDot: true
                            }

                            LccBadge {
                                text: String(gameRow.modelData.source)
                                variant: gameRow.modelData.isManual ? "info" : "neutral"
                            }

                            LccButton {
                                visible: Boolean(gameRow.modelData.isManual)
                                text: ""
                                size: "sm"
                                variant: "ghost"
                                iconName: "trash"
                                onClicked: {
                                    if (root.vm) {
                                        root.vm.removeCustomGame(String(gameRow.modelData.id))
                                    }
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space3

                            Text {
                                text: "Playtime: " + String(gameRow.modelData.totalPlaytimeText)
                                color: Theme.textSecondary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeCaption
                                font.features: ({ "tnum": 1 })
                            }

                            Text {
                                text: "Avg FPS: " + String(gameRow.modelData.avgFpsText)
                                color: Theme.textSecondary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeCaption
                                font.features: ({ "tnum": 1 })
                            }

                            Item { Layout.fillWidth: true }

                            LccBadge {
                                visible: Boolean(gameRow.modelData.hasProfile)
                                text: "Profile"
                                variant: "info"
                            }
                        }
                    }
                }
            }
        }
    }
}
