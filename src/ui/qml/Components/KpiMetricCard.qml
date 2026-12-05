import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Charts

LccCard {
    id: root

    property string label: ""
    property string valueText: "Unavailable"
    property string subText: "Unavailable"
    property string status: "unavailable" // "available" | "stale" | "unavailable" | "error"
    property string iconName: "activity"
    property color accentColor: Theme.chartCpu
    property var historyValues: []
    property real minValue: 0
    property real maxValue: 100

    readonly property bool isUnavailable: status === "unavailable" || status === "error"
    readonly property string badgeText: {
        if (status === "stale") {
            return "Stale"
        }
        if (status === "error") {
            return "Error"
        }
        if (status === "unavailable") {
            return "Unavailable"
        }
        return ""
    }
    readonly property string badgeVariant: {
        if (status === "stale") {
            return "warn"
        }
        if (status === "error") {
            return "danger"
        }
        return "neutral"
    }

    cardPadding: Theme.space4
    accessibleName: label + ": " + valueText
    accessibleDescription: subText

    ColumnLayout {
        width: parent.width
        spacing: Theme.space2

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space2

            LccIcon {
                name: root.iconName
                iconSize: 16
                color: root.isUnavailable ? Theme.textMuted : root.accentColor
            }

            Text {
                Layout.fillWidth: true
                text: root.label
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeCaption
                font.weight: Theme.weightMedium
                elide: Text.ElideRight
            }

            LccBadge {
                visible: root.badgeText.length > 0
                text: root.badgeText
                variant: root.badgeVariant
            }
        }

        Text {
            Layout.fillWidth: true
            text: root.valueText
            color: root.isUnavailable ? Theme.textMuted : Theme.textPrimary
            font.family: Theme.fontMono
            font.pixelSize: Theme.typeKpiHero
            font.weight: Theme.typeKpiHeroWeight
            font.features: Theme.tnumFeatures
            lineHeightMode: Text.FixedHeight
            lineHeight: Theme.typeKpiHeroLineHeight
            elide: Text.ElideRight
        }

        Text {
            Layout.fillWidth: true
            text: root.subText
            color: Theme.textSecondary
            font.family: Theme.fontMono
            font.pixelSize: Theme.typeCaption
            font.weight: Theme.typeCaptionWeight
            font.features: Theme.tnumFeatures
            lineHeightMode: Text.FixedHeight
            lineHeight: Theme.typeCaptionLineHeight
            elide: Text.ElideRight
        }

        LccSparklineChart {
            Layout.fillWidth: true
            Layout.preferredHeight: 34
            Layout.topMargin: Theme.space1
            values: root.historyValues
            lineColor: root.isUnavailable ? Theme.textDisabled : root.accentColor
            fillColor: root.isUnavailable
                ? Qt.rgba(Theme.textDisabled.r, Theme.textDisabled.g, Theme.textDisabled.b, 0.08)
                : Qt.rgba(root.accentColor.r, root.accentColor.g, root.accentColor.b, 0.12)
            showFill: true
            minValue: root.minValue
            maxValue: root.maxValue
            autoScale: false
            reducedMotion: Theme.reducedMotion
        }
    }
}
