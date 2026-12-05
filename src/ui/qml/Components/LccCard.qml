import QtQuick
import QtQuick.Templates as T
import LegionControlCenter.DesignSystem

T.Control {
    id: root

    property string title: ""
    property string subtitle: ""
    property bool interactive: false
    property bool selected: false
    property int cardPadding: Theme.space4
    property string accessibleName: ""
    property string accessibleDescription: ""

    default property alias contentData: bodyContainer.data

    signal clicked()

    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)
    readonly property bool hasHeader: title.length > 0 || subtitle.length > 0
    readonly property bool isHovered: interactive && enabled && (root.hovered || mouseArea.containsMouse)
    readonly property bool isPressed: interactive && enabled && ((mouseArea.pressed && mouseArea.containsMouse) || _keyPressed)

    property bool _keyPressed: false

    readonly property real bodyImplicitWidth: {
        let maxW = 0
        for (let i = 0; i < bodyContainer.children.length; ++i) {
            const ch = bodyContainer.children[i]
            if (ch && ch.visible) {
                const cw = (ch.implicitWidth > 0 ? ch.implicitWidth : ch.width) + ch.x
                if (cw > maxW) {
                    maxW = cw
                }
            }
        }
        return maxW
    }

    readonly property real bodyImplicitHeight: {
        let maxH = 0
        for (let i = 0; i < bodyContainer.children.length; ++i) {
            const ch = bodyContainer.children[i]
            if (ch && ch.visible) {
                const chH = (ch.implicitHeight > 0 ? ch.implicitHeight : ch.height) + ch.y
                if (chH > maxH) {
                    maxH = chH
                }
            }
        }
        return maxH
    }

    readonly property real headerHeight: hasHeader ? headerColumn.implicitHeight : 0
    readonly property real headerGap: (hasHeader && bodyContainer.children.length > 0) ? Theme.space3 : 0

    implicitWidth: Math.max(hasHeader ? headerColumn.implicitWidth : 0, bodyImplicitWidth) + cardPadding * 2
    implicitHeight: headerHeight + headerGap + bodyImplicitHeight + cardPadding * 2
    hoverEnabled: interactive
    activeFocusOnTab: interactive && enabled
    focusPolicy: interactive ? Qt.TabFocus : Qt.NoFocus

    Accessible.role: interactive ? Accessible.Button : Accessible.Grouping
    Accessible.name: accessibleName.length > 0 ? accessibleName : title
    Accessible.description: accessibleDescription.length > 0 ? accessibleDescription : subtitle
    Accessible.onPressAction: {
        if (root.interactive && root.enabled) {
            root.clicked()
        }
    }

    Keys.onPressed: function(event) {
        if (!root.interactive || !root.enabled || event.isAutoRepeat) {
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
            if (root.interactive && root.enabled) {
                root.clicked()
            }
        }
    }

    onInteractiveChanged: {
        if (!interactive) {
            _keyPressed = false
        }
    }

    background: Rectangle {
        id: cardBg
        radius: Theme.radiusMd
        color: root.isHovered ? Theme.bgSurfaceHover : Theme.bgSurface
        border.width: root.hairlineWidth
        border.color: {
            if (root.selected) {
                return Theme.accentFocus
            }
            if (root.isHovered) {
                return Theme.borderStrong
            }
            return Theme.borderDefault
        }
        opacity: root.isPressed ? 0.92 : 1.0

        Behavior on color {
            ColorAnimation { duration: Theme.motionFast }
        }
        Behavior on border.color {
            ColorAnimation { duration: Theme.motionFast }
        }
        Behavior on opacity {
            NumberAnimation { duration: Theme.motionFast }
        }

        // Selected tint layered over opaque bgSurface
        Rectangle {
            anchors.fill: parent
            radius: cardBg.radius
            color: Theme.accentFocusTint
            visible: root.selected
        }

        // Keyboard-only focus ring
        Rectangle {
            anchors.fill: parent
            radius: cardBg.radius
            color: "transparent"
            border.width: root.hairlineWidth
            border.color: Theme.accentFocus
            visible: root.interactive && root.visualFocus
        }
    }

    contentItem: Item {
        id: innerRoot

        Item {
            anchors.fill: parent
            anchors.margins: root.cardPadding

            Column {
                id: headerColumn
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                spacing: Theme.space1
                visible: root.hasHeader

                Text {
                    id: titleText
                    visible: root.title.length > 0
                    width: parent.width
                    text: root.title
                    color: root.enabled ? Theme.textPrimary : Theme.textDisabled
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.typeSectionTitle
                    font.weight: Theme.typeSectionTitleWeight
                    lineHeightMode: Text.FixedHeight
                    lineHeight: Theme.typeSectionTitleLineHeight
                    elide: Text.ElideRight
                }

                Text {
                    id: subtitleText
                    visible: root.subtitle.length > 0
                    width: parent.width
                    text: root.subtitle
                    color: root.enabled ? Theme.textSecondary : Theme.textDisabled
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.typeCaption
                    font.weight: Theme.typeCaptionWeight
                    lineHeightMode: Text.FixedHeight
                    lineHeight: Theme.typeCaptionLineHeight
                    wrapMode: Text.WordWrap
                }
            }

            Item {
                id: bodyContainer
                anchors.top: root.hasHeader ? headerColumn.bottom : parent.top
                anchors.topMargin: root.headerGap
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
            }
        }
    }

    MouseArea {
        id: mouseArea
        anchors.fill: parent
        enabled: root.interactive && root.enabled
        visible: root.interactive
        hoverEnabled: false
        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: {
            if (root.interactive && root.enabled) {
                root.clicked()
            }
        }
    }
}
