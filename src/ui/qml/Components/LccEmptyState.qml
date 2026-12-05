import QtQuick
import LegionControlCenter.DesignSystem

Item {
    id: root

    property string iconName: "inbox"
    property string title: ""
    property string description: ""
    property string actionText: ""
    property string actionVariant: "primary"
    property string actionIconName: ""
    property string accessibleName: ""
    property string accessibleDescription: ""

    signal actionClicked()

    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)

    implicitWidth: Math.max(240, layoutColumn.implicitWidth + Theme.space6 * 2)
    implicitHeight: layoutColumn.implicitHeight + Theme.space6 * 2

    Accessible.role: Accessible.Grouping
    Accessible.name: accessibleName.length > 0 ? accessibleName : title
    Accessible.description: accessibleDescription.length > 0 ? accessibleDescription : description

    Column {
        id: layoutColumn
        anchors.centerIn: parent
        width: Math.min(360, root.width > 0 ? Math.max(180, root.width - Theme.space6 * 2) : 320)
        spacing: Theme.space3

        Rectangle {
            id: iconBox
            width: 40
            height: 40
            radius: Theme.radiusMd
            color: Theme.bgSurfaceElevated
            border.width: root.hairlineWidth
            border.color: Theme.borderDefault
            anchors.horizontalCenter: parent.horizontalCenter

            LccIcon {
                anchors.centerIn: parent
                name: root.iconName
                iconSize: 20
                color: Theme.textSecondary
                Accessible.ignored: true
            }
        }

        Column {
            width: parent.width
            spacing: Theme.space1

            Text {
                visible: root.title.length > 0
                width: parent.width
                text: root.title
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeSectionTitle
                font.weight: Theme.typeSectionTitleWeight
                lineHeightMode: Text.FixedHeight
                lineHeight: Theme.typeSectionTitleLineHeight
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
            }

            Text {
                visible: root.description.length > 0
                width: parent.width
                text: root.description
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeBody
                font.weight: Theme.typeBodyWeight
                lineHeightMode: Text.FixedHeight
                lineHeight: Theme.typeBodyLineHeight
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
            }
        }

        LccButton {
            id: actionButton
            visible: root.actionText.length > 0
            text: root.actionText
            variant: root.actionVariant
            iconName: root.actionIconName
            anchors.horizontalCenter: parent.horizontalCenter
            onClicked: root.actionClicked()
        }
    }
}
