import QtQuick
import QtQuick.Templates as T
import LegionControlCenter.DesignSystem

Rectangle {
    id: root

    property string variant: "info" // "ok" | "warn" | "danger" | "info"
    property string title: ""
    property string detail: ""
    property bool dismissible: true
    property int durationMs: 4000
    property bool open: true
    property string accessibleName: ""
    property string accessibleDescription: ""

    signal dismissed()

    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)

    readonly property string resolvedIconName: {
        if (variant === "ok") {
            return "circle-check"
        }
        if (variant === "warn") {
            return "triangle-exclamation-point"
        }
        if (variant === "danger") {
            return "circle-exclamation-point"
        }
        return "info"
    }

    readonly property color resolvedAccent: {
        if (variant === "ok") {
            return Theme.statusOk
        }
        if (variant === "warn") {
            return Theme.statusWarn
        }
        if (variant === "danger") {
            return Theme.statusDanger
        }
        return Theme.statusInfo
    }

    readonly property color resolvedBorder: {
        if (variant === "ok") {
            return Theme.statusOkBorder
        }
        if (variant === "warn") {
            return Theme.statusWarnBorder
        }
        if (variant === "danger") {
            return Theme.statusDangerBorder
        }
        return Theme.statusInfoBorder
    }

    function dismiss() {
        if (!root.open) {
            return
        }
        root.open = false
        root.dismissed()
    }

    implicitWidth: 360
    implicitHeight: Math.max(44, contentRow.implicitHeight + Theme.space3 * 2)
    radius: Theme.radiusMd
    color: Theme.bgSurfaceElevated
    border.width: hairlineWidth
    border.color: resolvedBorder
    opacity: open ? 1.0 : 0.0
    visible: opacity > 0.0

    Behavior on opacity {
        NumberAnimation {
            duration: Theme.motionNormal
            easing.type: Easing.OutCubic
        }
    }

    Accessible.role: Accessible.AlertMessage
    Accessible.name: accessibleName.length > 0 ? accessibleName : title
    Accessible.description: accessibleDescription.length > 0 ? accessibleDescription : detail

    HoverHandler {
        id: hoverHandler
    }

    Timer {
        id: dismissTimer
        interval: Math.max(1, root.durationMs)
        running: root.open && root.durationMs > 0 && !hoverHandler.hovered
        repeat: false
        onTriggered: root.dismiss()
    }

    Item {
        id: contentRow
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: Theme.space3
        anchors.leftMargin: Theme.space4
        anchors.rightMargin: Theme.space3
        implicitHeight: Math.max(statusIcon.height, textColumn.implicitHeight, closeButton.visible ? closeButton.height : 0)

        LccIcon {
            id: statusIcon
            name: root.resolvedIconName
            iconSize: 16
            color: root.resolvedAccent
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.topMargin: 2
            Accessible.ignored: true
        }

        Column {
            id: textColumn
            anchors.left: statusIcon.right
            anchors.leftMargin: Theme.space3
            anchors.right: closeButton.visible ? closeButton.left : parent.right
            anchors.rightMargin: closeButton.visible ? Theme.space2 : 0
            anchors.top: parent.top
            spacing: Theme.space1

            Text {
                width: parent.width
                visible: root.title.length > 0
                text: root.title
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeBodyMedium
                font.weight: Theme.typeBodyMediumWeight
                lineHeightMode: Text.FixedHeight
                lineHeight: Theme.typeBodyMediumLineHeight
                wrapMode: Text.WordWrap
            }

            Text {
                width: parent.width
                visible: root.detail.length > 0
                text: root.detail
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeCaption
                font.weight: Theme.typeCaptionWeight
                lineHeightMode: Text.FixedHeight
                lineHeight: Theme.typeCaptionLineHeight
                wrapMode: Text.WordWrap
            }
        }

        T.Control {
            id: closeButton
            visible: root.dismissible
            width: 24
            height: 24
            anchors.right: parent.right
            anchors.top: parent.top
            hoverEnabled: true
            activeFocusOnTab: visible && root.open
            focusPolicy: Qt.TabFocus

            Accessible.role: Accessible.Button
            Accessible.name: "Dismiss"
            Accessible.onPressAction: root.dismiss()

            Keys.onPressed: function(event) {
                if (event.key === Qt.Key_Space || event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                    event.accepted = true
                    root.dismiss()
                }
            }

            background: Rectangle {
                radius: Theme.radiusXs
                color: (closeButton.hovered || closeMouse.containsMouse) ? Theme.bgSurfaceHover : "transparent"
                opacity: closeMouse.pressed && closeMouse.containsMouse ? 0.92 : 1.0

                Behavior on color {
                    ColorAnimation { duration: Theme.motionFast }
                }

                Rectangle {
                    anchors.fill: parent
                    radius: Theme.radiusXs
                    color: "transparent"
                    border.width: root.hairlineWidth
                    border.color: Theme.accentFocus
                    visible: closeButton.visualFocus
                }
            }

            contentItem: Item {
                LccIcon {
                    anchors.centerIn: parent
                    name: "x"
                    iconSize: 16
                    color: (closeButton.hovered || closeMouse.containsMouse) ? Theme.textPrimary : Theme.textMuted
                    Accessible.ignored: true
                }
            }

            MouseArea {
                id: closeMouse
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: root.dismiss()
            }
        }
    }
}
