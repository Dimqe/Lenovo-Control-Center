import QtQuick
import QtQuick.Templates as T
import LegionControlCenter.DesignSystem

T.Control {
    id: root

    property bool checked: false
    property string text: ""
    property string accessibleName: ""
    property string accessibleDescription: ""

    signal toggled(bool checked)

    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)
    readonly property bool isHovered: root.enabled && (root.hovered || mouseArea.containsMouse)
    readonly property bool isPressed: root.enabled && ((mouseArea.pressed && mouseArea.containsMouse) || _keyPressed)

    property bool _keyPressed: false

    function toggle() {
        if (!root.enabled) {
            return
        }
        root.checked = !root.checked
        root.toggled(root.checked)
    }

    implicitWidth: contentRow.implicitWidth
    implicitHeight: Math.max(18, contentRow.implicitHeight)
    hoverEnabled: true
    activeFocusOnTab: enabled
    focusPolicy: Qt.TabFocus

    Accessible.role: Accessible.CheckBox
    Accessible.checked: root.checked
    Accessible.name: accessibleName.length > 0 ? accessibleName : (text.length > 0 ? text : "Toggle")
    Accessible.description: accessibleDescription
    Accessible.onToggleAction: root.toggle()
    Accessible.onPressAction: root.toggle()

    Keys.onPressed: function(event) {
        if (!root.enabled || event.isAutoRepeat) {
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
            root.toggle()
        }
    }

    onEnabledChanged: {
        if (!enabled) {
            _keyPressed = false
        }
    }

    contentItem: Row {
        id: contentRow
        spacing: Theme.space2

        Item {
            width: 34
            height: 18
            anchors.verticalCenter: parent.verticalCenter

            Rectangle {
                id: track
                anchors.fill: parent
                radius: 9
                opacity: root.isPressed ? 0.92 : 1.0
                color: {
                    if (!root.enabled) {
                        return root.checked ? Theme.borderDefault : Theme.bgInput
                    }
                    if (root.checked) {
                        return root.isHovered ? Qt.darker(Theme.accentFocus, 1.1) : Theme.accentFocus
                    }
                    return root.isHovered ? Theme.bgSurfaceHover : Theme.bgInput
                }
                border.width: root.hairlineWidth
                border.color: {
                    if (!root.enabled) {
                        return Theme.borderSubtle
                    }
                    if (root.checked) {
                        return Theme.accentFocus
                    }
                    return root.isHovered ? Theme.borderStrong : Theme.borderDefault
                }

                Behavior on color {
                    ColorAnimation { duration: Theme.motionFast }
                }
                Behavior on border.color {
                    ColorAnimation { duration: Theme.motionFast }
                }

                Rectangle {
                    id: thumb
                    width: 14
                    height: 14
                    radius: 7
                    y: 2
                    x: root.checked ? 18 : 2
                    color: {
                        if (!root.enabled) {
                            return Theme.textDisabled
                        }
                        if (root.checked || root.isHovered) {
                            return Theme.textPrimary
                        }
                        return Theme.textSecondary
                    }

                    Behavior on x {
                        NumberAnimation {
                            duration: Theme.motionNormal
                            easing.type: Easing.OutCubic
                        }
                    }
                    Behavior on color {
                        ColorAnimation { duration: Theme.motionFast }
                    }
                }
            }

            // Keyboard-only focus ring (1px solid Theme.accentFocus, radius capped <= 10px)
            Rectangle {
                anchors.fill: track
                anchors.margins: -2
                radius: 10
                color: "transparent"
                border.width: root.hairlineWidth
                border.color: Theme.accentFocus
                visible: root.visualFocus
            }
        }

        Text {
            visible: root.text.length > 0
            text: root.text
            color: root.enabled ? Theme.textPrimary : Theme.textDisabled
            font.family: Theme.fontUi
            font.pixelSize: Theme.typeBody
            font.weight: Theme.typeBodyWeight
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    MouseArea {
        id: mouseArea
        anchors.fill: parent
        enabled: root.enabled
        hoverEnabled: false
        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: root.toggle()
    }
}
