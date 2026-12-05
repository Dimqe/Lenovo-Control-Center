import QtQuick
import LegionControlCenter.DesignSystem

/// 28px bottom application status strip (DESIGN_SYSTEM.md §4).
/// Displays neutral shell status states without fabricating unimplemented backend telemetry.
Rectangle {
    id: root

    property string pollingRateText: "Telemetry: Standby"
    property string sensorBridgeText: "Sensor Bridge: Disabled"
    property string sensorBridgeStatus: "neutral" // "neutral" | "ok" | "warn" | "danger"
    property string activeProfileText: "Profile: Default"
    property string lastAuditText: "Audit: Ready"
    property string accessibleName: "Application Status Bar"

    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)
    readonly property color sensorDotColor: {
        if (sensorBridgeStatus === "ok") {
            return Theme.statusOk
        }
        if (sensorBridgeStatus === "warn") {
            return Theme.statusWarn
        }
        if (sensorBridgeStatus === "danger") {
            return Theme.statusDanger
        }
        return Theme.textMuted
    }

    implicitHeight: 28
    height: 28
    color: Theme.bgSidebar

    Accessible.role: Accessible.StatusBar
    Accessible.name: accessibleName

    // Top hairline divider
    Rectangle {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: root.hairlineWidth
        color: Theme.borderSubtle
    }

    // Left status items: Polling Rate, Sensor Bridge, Active Profile
    Row {
        id: leftItems
        anchors.left: parent.left
        anchors.leftMargin: Theme.space3
        anchors.verticalCenter: parent.verticalCenter
        spacing: Theme.space3

        Text {
            text: root.pollingRateText
            color: Theme.textSecondary
            font.family: Theme.fontMono
            font.pixelSize: Theme.typeMicro
            font.weight: Theme.typeMicroWeight
            font.features: Theme.tnumFeatures
            anchors.verticalCenter: parent.verticalCenter
        }

        Rectangle {
            width: root.hairlineWidth
            height: 12
            color: Theme.borderSubtle
            anchors.verticalCenter: parent.verticalCenter
        }

        Row {
            spacing: Theme.space1 + 2
            anchors.verticalCenter: parent.verticalCenter

            Rectangle {
                width: 6
                height: 6
                radius: 3
                color: root.sensorDotColor
                anchors.verticalCenter: parent.verticalCenter
            }

            Text {
                text: root.sensorBridgeText
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeMicro
                font.weight: Theme.typeMicroWeight
                anchors.verticalCenter: parent.verticalCenter
            }
        }

        Rectangle {
            width: root.hairlineWidth
            height: 12
            color: Theme.borderSubtle
            anchors.verticalCenter: parent.verticalCenter
        }

        Text {
            text: root.activeProfileText
            color: Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.typeMicro
            font.weight: Theme.typeMicroWeight
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    // Right status item: Last Audit event summary
    Text {
        anchors.right: parent.right
        anchors.rightMargin: Theme.space3
        anchors.verticalCenter: parent.verticalCenter
        text: root.lastAuditText
        color: Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.typeMicro
        font.weight: Theme.typeMicroWeight
        elide: Text.ElideLeft
        width: Math.min(implicitWidth, Math.max(80, root.width - leftItems.implicitWidth - Theme.space6 * 2))
        horizontalAlignment: Text.AlignRight
    }
}
