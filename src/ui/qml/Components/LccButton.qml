import QtQuick
import QtQuick.Templates as T
import LegionControlCenter.DesignSystem

T.Control {
    id: root

    property string text: ""
    property string variant: "secondary" // "primary" | "secondary" | "ghost" | "danger"
    property string size: "md"           // "sm" (28) | "md" (32) | "lg" (36)
    property string iconName: ""
    property string trailingIconName: ""
    property bool loading: false
    property string accessibleDescription: ""

    signal clicked()

    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)
    readonly property bool isPressed: root.enabled && !root.loading && ((mouseArea.pressed && mouseArea.containsMouse) || _keyPressed)
    readonly property bool isHovered: root.enabled && !root.loading && (root.hovered || mouseArea.containsMouse)
    readonly property int buttonHeight: size === "sm" ? 28 : (size === "lg" ? 36 : 32)
    readonly property int horizontalPad: size === "sm" ? Theme.space2 : (size === "lg" ? Theme.space4 : Theme.space3)
    readonly property int resolvedIconSize: 16

    readonly property color resolvedFg: {
        if (!root.enabled) {
            return Theme.textDisabled
        }
        if (variant === "primary") {
            return Theme.accentPrimaryFg
        }
        if (variant === "danger") {
            return Theme.statusDanger
        }
        if (variant === "ghost") {
            return (isHovered || isPressed) ? Theme.textPrimary : Theme.textSecondary
        }
        return Theme.textPrimary
    }

    readonly property color resolvedBg: {
        if (!root.enabled) {
            if (variant === "ghost") {
                return "transparent"
            }
            return variant === "primary" ? Theme.bgSurface : Theme.bgInput
        }
        if (variant === "primary") {
            if (isPressed) {
                return Qt.darker(Theme.accentPrimaryBg, 1.15)
            }
            if (isHovered) {
                return Qt.darker(Theme.accentPrimaryBg, 1.08)
            }
            return Theme.accentPrimaryBg
        }
        if (variant === "danger") {
            if (isHovered && !isPressed) {
                return Qt.rgba(Theme.statusDanger.r, Theme.statusDanger.g, Theme.statusDanger.b, 0.18)
            }
            return Theme.statusDangerBg
        }
        if (variant === "ghost") {
            if (isPressed) {
                return Theme.bgSurface
            }
            if (isHovered) {
                return Theme.bgSurfaceHover
            }
            return "transparent"
        }
        // "secondary"
        if (isPressed) {
            return Theme.bgSurface
        }
        if (isHovered) {
            return Theme.bgSurfaceHover
        }
        return Theme.bgSurface
    }

    readonly property color resolvedBorder: {
        if (!root.enabled) {
            return variant === "ghost" ? "transparent" : Theme.borderSubtle
        }
        if (variant === "primary") {
            return "transparent"
        }
        if (variant === "danger") {
            return isHovered ? Theme.statusDanger : Theme.statusDangerBorder
        }
        if (variant === "ghost") {
            return isHovered ? Theme.borderSubtle : "transparent"
        }
        // "secondary"
        return isHovered ? Theme.borderStrong : Theme.borderDefault
    }

    property bool _keyPressed: false

    implicitWidth: Math.max(buttonHeight, contentRow.implicitWidth + horizontalPad * 2)
    implicitHeight: buttonHeight
    hoverEnabled: true
    activeFocusOnTab: enabled
    focusPolicy: Qt.TabFocus

    Accessible.role: Accessible.Button
    Accessible.name: text.length > 0 ? text : (iconName.length > 0 ? iconName : "Button")
    Accessible.description: accessibleDescription
    Accessible.onPressAction: {
        if (root.enabled && !root.loading) {
            root.clicked()
        }
    }

    Keys.onPressed: function(event) {
        if (event.isAutoRepeat || !root.enabled || root.loading) {
            return
        }
        if (event.key === Qt.Key_Space || event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
            root._keyPressed = true
            event.accepted = true
        }
    }

    Keys.onReleased: function(event) {
        if (event.isAutoRepeat) {
            return
        }
        if (root._keyPressed && (event.key === Qt.Key_Space || event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
            root._keyPressed = false
            event.accepted = true
            if (root.enabled && !root.loading) {
                root.clicked()
            }
        }
    }

    onEnabledChanged: {
        if (!enabled) {
            _keyPressed = false
        }
    }

    onLoadingChanged: {
        if (loading) {
            _keyPressed = false
        }
    }

    background: Rectangle {
        id: bgRect
        radius: Theme.radiusSm
        color: root.resolvedBg
        border.width: root.hairlineWidth
        border.color: root.resolvedBorder
        opacity: root.isPressed ? 0.92 : 1.0
        scale: (root.isPressed && !Theme.reducedMotion) ? 0.99 : 1.0

        Behavior on color {
            ColorAnimation { duration: Theme.motionFast }
        }
        Behavior on border.color {
            ColorAnimation { duration: Theme.motionFast }
        }
        Behavior on opacity {
            NumberAnimation { duration: Theme.motionFast }
        }

        // Keyboard-only focus ring (1px solid Theme.accentFocus)
        Rectangle {
            anchors.fill: parent
            radius: bgRect.radius
            color: "transparent"
            border.width: root.hairlineWidth
            border.color: Theme.accentFocus
            visible: root.visualFocus
        }
    }

    contentItem: Item {
        implicitWidth: contentRow.implicitWidth
        implicitHeight: contentRow.implicitHeight

        Row {
            id: contentRow
            anchors.centerIn: parent
            spacing: Theme.space2

            Item {
                id: leadingSlot
                width: root.resolvedIconSize
                height: root.resolvedIconSize
                anchors.verticalCenter: parent.verticalCenter
                visible: root.loading || root.iconName.length > 0

                LccIcon {
                    id: leadingIcon
                    anchors.centerIn: parent
                    iconSize: root.resolvedIconSize
                    name: root.loading ? "loader-circle" : root.iconName
                    color: root.resolvedFg
                    Accessible.ignored: true

                    RotationAnimator on rotation {
                        running: root.loading && root.visible && !Theme.reducedMotion
                        from: 0
                        to: 360
                        duration: 900
                        loops: Animation.Infinite
                    }

                    onNameChanged: {
                        if (name !== "loader-circle") {
                            rotation = 0
                        }
                    }

                    Connections {
                        target: Theme
                        function onReducedMotionChanged() {
                            if (Theme.reducedMotion) {
                                leadingIcon.rotation = 0
                            }
                        }
                    }

                    Connections {
                        target: root
                        function onLoadingChanged() {
                            if (!root.loading) {
                                leadingIcon.rotation = 0
                            }
                        }
                    }
                }
            }

            Text {
                id: labelText
                visible: root.text.length > 0
                anchors.verticalCenter: parent.verticalCenter
                text: root.text
                color: root.resolvedFg
                font.family: Theme.fontUi
                font.pixelSize: root.size === "sm" ? Theme.typeCaption : Theme.typeBodyMedium
                font.weight: Theme.typeBodyMediumWeight
                elide: Text.ElideRight
            }

            LccIcon {
                id: trailingIcon
                visible: !root.loading && root.trailingIconName.length > 0
                anchors.verticalCenter: parent.verticalCenter
                iconSize: root.resolvedIconSize
                name: root.trailingIconName
                color: root.resolvedFg
                Accessible.ignored: true
            }
        }
    }

    MouseArea {
        id: mouseArea
        anchors.fill: parent
        enabled: root.enabled && !root.loading
        hoverEnabled: false
        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: {
            if (root.enabled && !root.loading) {
                root.clicked()
            }
        }
    }
}
