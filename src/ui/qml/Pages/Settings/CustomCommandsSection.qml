pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Dialogs
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

/// Settings section for App Launcher global hotkey and custom commands CRUD (LCC-022).
ColumnLayout {
    id: root

    property var launcherViewModel: null

    readonly property var vm: launcherViewModel
    readonly property var commandList: vm ? vm.customCommands : []
    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)

    readonly property alias hotkeyField: hotkeyInput
    readonly property alias applyHotkeyButton: bindHotkeyBtn
    readonly property alias commandTitleField: cmdTitleInput
    readonly property alias commandExeField: cmdExeInput
    readonly property alias commandArgsField: cmdArgsInput
    readonly property alias commandUacToggle: cmdUacToggle
    readonly property alias addCommandButton: addCommandBtn

    spacing: Theme.space4

    // Global Hotkey configuration card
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
                        text: "App Launcher Hotkey"
                        color: Theme.textPrimary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeSectionTitle
                        font.weight: Theme.typeSectionTitleWeight
                    }

                    Text {
                        width: parent.width
                        text: "Global shortcut to summon the Command Palette from any Windows application. In-window shortcut is always Ctrl+K."
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                        wrapMode: Text.WordWrap
                    }
                }

                LccBadge {
                    text: root.vm ? root.vm.activeGlobalHotkey : "Ctrl+Shift+Space"
                    variant: "info"
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.space2

                LccInput {
                    id: hotkeyInput
                    Layout.fillWidth: true
                    Layout.maximumWidth: 260
                    placeholderText: "e.g. Ctrl+Shift+Space or Alt+Space"
                    text: root.vm ? root.vm.activeGlobalHotkey : "Ctrl+Shift+Space"
                }

                LccButton {
                    id: bindHotkeyBtn
                    text: "Apply Hotkey"
                    size: "sm"
                    variant: "primary"
                    enabled: root.vm !== null && hotkeyInput.text.length > 0
                    onClicked: {
                        if (root.vm) {
                            root.vm.bindGlobalHotkey(hotkeyInput.text)
                        }
                    }
                }

                LccButton {
                    text: "Ctrl+Shift+Space"
                    size: "sm"
                    variant: "ghost"
                    onClicked: {
                        hotkeyInput.text = "Ctrl+Shift+Space"
                        if (root.vm) {
                            root.vm.bindGlobalHotkey("Ctrl+Shift+Space")
                        }
                    }
                }

                LccButton {
                    text: "Alt+Space"
                    size: "sm"
                    variant: "ghost"
                    onClicked: {
                        hotkeyInput.text = "Alt+Space"
                        if (root.vm) {
                            root.vm.bindGlobalHotkey("Alt+Space")
                        }
                    }
                }

                Item { Layout.fillWidth: true }

                LccButton {
                    text: "Refresh Index"
                    size: "sm"
                    variant: "secondary"
                    iconName: "refresh-cw"
                    enabled: root.vm !== null && !root.vm.indexing
                    onClicked: {
                        if (root.vm) {
                            root.vm.refreshIndex()
                        }
                    }
                }
            }
        }
    }

    // Status message feedback bar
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

    // Custom Commands CRUD card
    LccCard {
        Layout.fillWidth: true
        cardPadding: Theme.space4

        ColumnLayout {
            width: parent.width
            spacing: Theme.space3

            Column {
                Layout.fillWidth: true
                spacing: 2

                Text {
                    text: "Custom Launcher Commands"
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.typeSectionTitle
                    font.weight: Theme.typeSectionTitleWeight
                }

                Text {
                    width: parent.width
                    text: "Add direct executable shortcuts to the Command Palette. Shell interpreters (cmd.exe, powershell.exe) and traversal paths are blocked by security policy."
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.typeCaption
                    wrapMode: Text.WordWrap
                }
            }

            // Add custom command form
            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: Theme.space3
                rowSpacing: Theme.space2

                LccInput {
                    id: cmdTitleInput
                    Layout.fillWidth: true
                    placeholderText: "Title (e.g. GPU-Z Benchmark)"
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space2

                    LccInput {
                        id: cmdExeInput
                        Layout.fillWidth: true
                        placeholderText: "Executable path (e.g. C:\\Tools\\app.exe)"
                    }

                    LccButton {
                        id: browseExeBtn
                        text: "Browse..."
                        size: "sm"
                        variant: "secondary"
                        iconName: "folder-open"
                        onClicked: exeFileDialog.open()
                    }
                }

                FileDialog {
                    id: exeFileDialog
                    title: "Select Executable"
                    nameFilters: ["Executables (*.exe)", "All files (*)"]
                    onAccepted: {
                        const urlStr = selectedFile.toString()
                        let nativePath = urlStr.replace(/^file:\/\/\//, "")
                        nativePath = decodeURIComponent(nativePath).replace(/\//g, "\\")
                        cmdExeInput.text = nativePath
                        if (cmdTitleInput.text.trim().length === 0) {
                            const parts = nativePath.split("\\")
                            const base = parts.length > 0 ? parts[parts.length - 1] : ""
                            cmdTitleInput.text = base.replace(/\.exe$/i, "")
                        }
                    }
                }

                LccInput {
                    id: cmdArgsInput
                    Layout.fillWidth: true
                    placeholderText: "Optional arguments (no & | < >)"
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space3

                    LccToggle {
                        id: cmdUacToggle
                        text: "Allow Ctrl+Enter UAC"
                        checked: false
                    }

                    Item { Layout.fillWidth: true }

                    LccButton {
                        id: addCommandBtn
                        text: "Add Command"
                        size: "sm"
                        variant: "primary"
                        iconName: "plus"
                        enabled: root.vm !== null && cmdTitleInput.text.length > 0 && cmdExeInput.text.length > 0
                        onClicked: {
                            if (root.vm && root.vm.saveCustomCommand(
                                    "",
                                    cmdTitleInput.text,
                                    "",
                                    cmdExeInput.text,
                                    cmdArgsInput.text,
                                    cmdUacToggle.checked)) {
                                cmdTitleInput.text = ""
                                cmdExeInput.text = ""
                                cmdArgsInput.text = ""
                                cmdUacToggle.checked = false
                            }
                        }
                    }
                }
            }

            // Saved custom commands list
            LccEmptyState {
                visible: root.commandList.length === 0
                Layout.fillWidth: true
                implicitHeight: 110
                iconName: "terminal"
                title: "No Custom Commands"
                description: "Add an executable above to launch it directly from the Command Palette."
            }

            Column {
                id: cmdListColumn
                visible: root.commandList.length > 0
                Layout.fillWidth: true
                spacing: Theme.space2

                Repeater {
                    model: root.commandList

                    delegate: Rectangle {
                        id: cmdRow
                        required property var modelData

                        width: cmdListColumn.width
                        height: 52
                        radius: Theme.radiusSm
                        color: Theme.bgSidebar
                        border.width: root.hairlineWidth
                        border.color: Theme.borderSubtle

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
                                        text: cmdRow.modelData.title
                                        color: Theme.textPrimary
                                        font.family: Theme.fontUi
                                        font.pixelSize: Theme.typeBody
                                        font.weight: Theme.typeBodyMediumWeight
                                    }

                                    LccBadge {
                                        visible: cmdRow.modelData.supportsElevation
                                        text: "UAC"
                                        variant: "info"
                                    }
                                }

                                Text {
                                    width: parent.width
                                    text: cmdRow.modelData.executablePath +
                                          (cmdRow.modelData.arguments.length > 0 ? (" " + cmdRow.modelData.arguments) : "")
                                    color: Theme.textSecondary
                                    font.family: Theme.fontMono
                                    font.pixelSize: Theme.typeMonoData
                                    elide: Text.ElideMiddle
                                }
                            }

                            LccButton {
                                text: "Launch"
                                size: "sm"
                                variant: "secondary"
                                iconName: "play"
                                enabled: root.vm !== null
                                onClicked: {
                                    if (root.vm) {
                                        root.vm.executeCustomCommand(cmdRow.modelData.id, false)
                                    }
                                }
                            }

                            LccButton {
                                text: "Remove"
                                size: "sm"
                                variant: "ghost"
                                iconName: "trash"
                                onClicked: {
                                    if (root.vm) {
                                        root.vm.deleteCustomCommand(cmdRow.modelData.id)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
