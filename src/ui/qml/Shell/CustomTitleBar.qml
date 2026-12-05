pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Templates as T
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

/// 38px Windows 11 DWM-integrated application titlebar (DESIGN_SYSTEM.md §4).
/// Preserves native Win11 drag, Aero Snap, and Snap Layouts by reporting interactive
/// button rects and HTMAXBUTTON geometry directly to Layer 4 DwmTitlebar.
Rectangle {
    id: root

    property var dwmTitlebar: null
    property Window targetWindow: null
    property Item hitTestRoot: null
    property string title: "Legion Control Center"
    property string commandHint: "Ctrl+K"

    signal commandPaletteRequested()

    readonly property int titlebarHeight: dwmTitlebar ? dwmTitlebar.titlebarHeight : 38
    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)
    readonly property bool isMaximized: dwmTitlebar
        ? dwmTitlebar.maximized
        : (targetWindow ? targetWindow.visibility === Window.Maximized : false)

    implicitHeight: titlebarHeight
    height: titlebarHeight
    color: Theme.bgSidebar

    function syncHitRegions() {
        if (!dwmTitlebar || !hitTestRoot) {
            return
        }
        const maxPos = maxButton.mapToItem(hitTestRoot, 0, 0)
        dwmTitlebar.setMaximizeButtonRect(maxPos.x, maxPos.y, maxButton.width, maxButton.height)

        const cmdPos = commandPaletteButton.mapToItem(hitTestRoot, 0, 0)
        dwmTitlebar.setInteractiveRect(
            "commandPaletteButton",
            cmdPos.x, cmdPos.y, commandPaletteButton.width, commandPaletteButton.height)

        const minPos = minButton.mapToItem(hitTestRoot, 0, 0)
        dwmTitlebar.setInteractiveRect(
            "minButton",
            minPos.x, minPos.y, minButton.width, minButton.height)

        const closePos = closeButton.mapToItem(hitTestRoot, 0, 0)
        dwmTitlebar.setInteractiveRect(
            "closeButton",
            closePos.x, closePos.y, closeButton.width, closeButton.height)
    }

    onWidthChanged: syncHitRegions()
    onHeightChanged: syncHitRegions()
    Component.onCompleted: syncHitRegions()

    // Left: Brand icon & application title
    Row {
        id: brandRow
        anchors.left: parent.left
        anchors.leftMargin: Theme.space4
        anchors.verticalCenter: parent.verticalCenter
        spacing: Theme.space2

        LccIcon {
            name: "cpu"
            iconSize: 16
            color: Theme.textPrimary
            anchors.verticalCenter: parent.verticalCenter
            Accessible.ignored: true
        }

        Text {
            text: root.title
            color: Theme.textPrimary
            font.family: Theme.fontUi
            font.pixelSize: Theme.typeBodyMedium
            font.weight: Theme.weightSemiBold
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    // Center: Quick Command Palette trigger (Ctrl+K hook; full Launcher arrives in LCC-022)
    T.Control {
        id: commandPaletteButton
        anchors.centerIn: parent
        width: Math.min(280, Math.max(168, Math.round(root.width * 0.28)))
        height: 26
        hoverEnabled: true
        activeFocusOnTab: true
        focusPolicy: Qt.TabFocus

        onXChanged: root.syncHitRegions()
        onWidthChanged: root.syncHitRegions()

        Accessible.role: Accessible.Button
        Accessible.name: "Open Command Palette"
        Accessible.description: "Keyboard shortcut " + root.commandHint
        Accessible.onPressAction: root.commandPaletteRequested()

        Keys.onPressed: function(event) {
            if (event.isAutoRepeat) {
                return
            }
            if (event.key === Qt.Key_Space || event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                event.accepted = true
                root.commandPaletteRequested()
            }
        }

        background: Rectangle {
            radius: Theme.radiusSm
            color: commandPaletteButton.hovered ? Theme.bgSurfaceHover : Theme.bgInput
            border.width: root.hairlineWidth
            border.color: {
                if (commandPaletteButton.visualFocus) {
                    return Theme.accentFocus
                }
                return commandPaletteButton.hovered ? Theme.borderStrong : Theme.borderDefault
            }

            Behavior on color {
                ColorAnimation { duration: Theme.motionFast }
            }
            Behavior on border.color {
                ColorAnimation { duration: Theme.motionFast }
            }
        }

        contentItem: Item {
            LccIcon {
                id: cmdIcon
                name: "search"
                iconSize: 14
                color: commandPaletteButton.hovered ? Theme.textSecondary : Theme.textMuted
                anchors.left: parent.left
                anchors.leftMargin: Theme.space2
                anchors.verticalCenter: parent.verticalCenter
                Accessible.ignored: true
            }

            Text {
                anchors.left: cmdIcon.right
                anchors.leftMargin: Theme.space2
                anchors.right: shortcutChip.left
                anchors.rightMargin: Theme.space2
                anchors.verticalCenter: parent.verticalCenter
                text: "Quick actions..."
                color: commandPaletteButton.hovered ? Theme.textSecondary : Theme.textMuted
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeCaption
                font.weight: Theme.typeCaptionWeight
                elide: Text.ElideRight
            }

            Rectangle {
                id: shortcutChip
                anchors.right: parent.right
                anchors.rightMargin: Theme.space1 + 2
                anchors.verticalCenter: parent.verticalCenter
                implicitWidth: shortcutLabel.implicitWidth + Theme.space2
                height: 18
                radius: Theme.radiusXs
                color: Theme.bgSurface
                border.width: root.hairlineWidth
                border.color: Theme.borderSubtle

                Text {
                    id: shortcutLabel
                    anchors.centerIn: parent
                    text: root.commandHint
                    color: Theme.textSecondary
                    font.family: Theme.fontMono
                    font.pixelSize: Theme.typeMicro
                    font.weight: Theme.typeMicroWeight
                }
            }
        }

        TapHandler {
            onTapped: root.commandPaletteRequested()
        }
    }

    // Right: Native-styled Windows 11 window controls (Minimize, Maximize/Snap, Close)
    Row {
        id: windowControls
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        spacing: 0

        onXChanged: root.syncHitRegions()

        // Minimize button
        T.Control {
            id: minButton
            width: 46
            height: parent.height
            hoverEnabled: true
            activeFocusOnTab: true
            focusPolicy: Qt.TabFocus

            Accessible.role: Accessible.Button
            Accessible.name: "Minimize window"
            Accessible.onPressAction: minButton.triggerMinimize()

            function triggerMinimize() {
                if (root.dwmTitlebar) {
                    root.dwmTitlebar.minimizeWindow()
                } else if (root.targetWindow) {
                    root.targetWindow.showMinimized()
                }
            }

            Keys.onPressed: function(event) {
                if (!event.isAutoRepeat
                    && (event.key === Qt.Key_Space || event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                    event.accepted = true
                    minButton.triggerMinimize()
                }
            }

            background: Rectangle {
                color: minButton.hovered ? Theme.bgSurfaceHover : "transparent"
                border.width: minButton.visualFocus ? root.hairlineWidth : 0
                border.color: minButton.visualFocus ? Theme.accentFocus : "transparent"

                Behavior on color {
                    ColorAnimation { duration: Theme.motionFast }
                }
            }

            contentItem: Item {
                Rectangle {
                    width: 10
                    height: root.hairlineWidth
                    anchors.centerIn: parent
                    color: minButton.hovered ? Theme.textPrimary : Theme.textSecondary
                }
            }

            TapHandler {
                onTapped: minButton.triggerMinimize()
            }
        }

        // Maximize / Restore button (hit-tested as Win32 HTMAXBUTTON for Windows 11 Snap Layouts)
        T.Control {
            id: maxButton
            width: 46
            height: parent.height
            hoverEnabled: true
            activeFocusOnTab: true
            focusPolicy: Qt.TabFocus

            readonly property bool dwmHovered: root.dwmTitlebar
                ? root.dwmTitlebar.maximizeButtonHovered
                : maxButton.hovered
            readonly property bool dwmPressed: root.dwmTitlebar
                ? root.dwmTitlebar.maximizeButtonPressed
                : false

            Accessible.role: Accessible.Button
            Accessible.name: root.isMaximized ? "Restore window" : "Maximize window"
            Accessible.onPressAction: maxButton.triggerToggleMax()

            function triggerToggleMax() {
                if (root.dwmTitlebar) {
                    root.dwmTitlebar.toggleMaximizeRestore()
                } else if (root.targetWindow) {
                    if (root.isMaximized) {
                        root.targetWindow.showNormal()
                    } else {
                        root.targetWindow.showMaximized()
                    }
                }
            }

            Keys.onPressed: function(event) {
                if (!event.isAutoRepeat
                    && (event.key === Qt.Key_Space || event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                    event.accepted = true
                    maxButton.triggerToggleMax()
                }
            }

            background: Rectangle {
                color: maxButton.dwmPressed
                    ? Theme.borderSubtle
                    : (maxButton.dwmHovered ? Theme.bgSurfaceHover : "transparent")
                border.width: maxButton.visualFocus ? root.hairlineWidth : 0
                border.color: maxButton.visualFocus ? Theme.accentFocus : "transparent"

                Behavior on color {
                    ColorAnimation { duration: Theme.motionFast }
                }
            }

            contentItem: Item {
                Item {
                    width: 10
                    height: 10
                    anchors.centerIn: parent

                    Rectangle {
                        visible: !root.isMaximized
                        anchors.fill: parent
                        color: "transparent"
                        border.width: root.hairlineWidth
                        border.color: maxButton.dwmHovered ? Theme.textPrimary : Theme.textSecondary
                    }

                    Rectangle {
                        visible: root.isMaximized
                        x: 2
                        y: 0
                        width: 8
                        height: 8
                        color: "transparent"
                        border.width: root.hairlineWidth
                        border.color: maxButton.dwmHovered ? Theme.textPrimary : Theme.textSecondary
                    }

                    Rectangle {
                        visible: root.isMaximized
                        x: 0
                        y: 2
                        width: 8
                        height: 8
                        color: Theme.bgSidebar
                        border.width: root.hairlineWidth
                        border.color: maxButton.dwmHovered ? Theme.textPrimary : Theme.textSecondary
                    }
                }
            }
        }

        // Close button
        T.Control {
            id: closeButton
            width: 46
            height: parent.height
            hoverEnabled: true
            activeFocusOnTab: true
            focusPolicy: Qt.TabFocus

            Accessible.role: Accessible.Button
            Accessible.name: "Close window"
            Accessible.onPressAction: closeButton.triggerClose()

            function triggerClose() {
                if (root.dwmTitlebar) {
                    root.dwmTitlebar.closeWindow()
                } else if (root.targetWindow) {
                    root.targetWindow.close()
                }
            }

            Keys.onPressed: function(event) {
                if (!event.isAutoRepeat
                    && (event.key === Qt.Key_Space || event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                    event.accepted = true
                    closeButton.triggerClose()
                }
            }

            background: Rectangle {
                color: closeButton.hovered ? Theme.statusDanger : "transparent"
                border.width: closeButton.visualFocus ? root.hairlineWidth : 0
                border.color: closeButton.visualFocus ? Theme.accentFocus : "transparent"

                Behavior on color {
                    ColorAnimation { duration: Theme.motionFast }
                }
            }

            contentItem: Item {
                LccIcon {
                    anchors.centerIn: parent
                    name: "x"
                    iconSize: 14
                    color: closeButton.hovered ? Theme.textPrimary : Theme.textSecondary
                    Accessible.ignored: true
                }
            }

            TapHandler {
                onTapped: closeButton.triggerClose()
            }
        }
    }

    // Bottom hairline divider
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: root.hairlineWidth
        color: Theme.borderSubtle
    }
}
