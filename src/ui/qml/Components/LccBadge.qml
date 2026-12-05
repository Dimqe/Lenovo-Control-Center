import QtQuick
import LegionControlCenter.DesignSystem

Rectangle {
    id: root

    property string text: ""
    property string variant: "neutral" // "neutral" | "ok" | "warn" | "danger" | "info"
    property bool showDot: false
    property string accessibleName: ""
    property string accessibleDescription: ""

    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)

    readonly property color resolvedFg: {
        if (variant === "ok") {
            return Theme.statusOk
        }
        if (variant === "warn") {
            return Theme.statusWarn
        }
        if (variant === "danger") {
            return Theme.statusDanger
        }
        if (variant === "info") {
            return Theme.statusInfo
        }
        return Theme.textSecondary
    }

    readonly property color resolvedBg: {
        if (variant === "ok") {
            return Theme.statusOkBg
        }
        if (variant === "warn") {
            return Theme.statusWarnBg
        }
        if (variant === "danger") {
            return Theme.statusDangerBg
        }
        if (variant === "info") {
            return Theme.statusInfoBg
        }
        return Qt.rgba(Theme.textSecondary.r, Theme.textSecondary.g, Theme.textSecondary.b, 0.10)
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
        if (variant === "info") {
            return Theme.statusInfoBorder
        }
        return Qt.rgba(Theme.textSecondary.r, Theme.textSecondary.g, Theme.textSecondary.b, 0.25)
    }

    implicitWidth: contentRow.implicitWidth + Theme.space2 * 2
    implicitHeight: Math.max(20, contentRow.implicitHeight + Theme.space1 * 2)
    radius: Theme.radiusXs
    color: resolvedBg
    border.width: hairlineWidth
    border.color: resolvedBorder

    Accessible.role: Accessible.StaticText
    Accessible.name: accessibleName.length > 0 ? accessibleName : text
    Accessible.description: accessibleDescription.length > 0 ? accessibleDescription : variant

    Row {
        id: contentRow
        anchors.centerIn: parent
        spacing: Theme.space1 + 2

        Rectangle {
            id: dot
            visible: root.showDot
            width: 6
            height: 6
            radius: 3
            color: root.resolvedFg
            anchors.verticalCenter: parent.verticalCenter
        }

        Text {
            id: labelText
            text: root.text
            color: root.resolvedFg
            font.family: Theme.fontUi
            font.pixelSize: Theme.typeMicro
            font.weight: Theme.typeMicroWeight
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
