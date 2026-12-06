pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components
import LegionControlCenter.Charts

/// Gaming session analytics KPIs, temperature trend chart & recent session history (LCC-027).
LccCard {
    id: root

    property var gamingViewModel: null

    readonly property var vm: gamingViewModel
    readonly property var summary: vm ? vm.globalSummary : ({})
    readonly property var sessions: vm ? vm.recentSessions : []
    readonly property var chartSeries: vm ? vm.sessionChartSeries : []

    cardPadding: Theme.space4

    ColumnLayout {
        width: parent.width
        spacing: Theme.space4

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space2

            LccIcon {
                name: "activity"
                iconSize: 16
                color: Theme.textSecondary
            }

            Text {
                text: "Session Analytics & History"
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeSectionTitle
                font.weight: Theme.typeSectionTitleWeight
                Layout.fillWidth: true
            }

            LccBadge {
                text: root.vm ? root.vm.presentMonStatusText : "Unavailable"
                variant: (root.vm && root.vm.presentMonAvailable) ? "ok" : "neutral"
            }

            LccButton {
                text: "Reload"
                size: "sm"
                variant: "ghost"
                iconName: "refresh-cw"
                enabled: root.vm !== null
                onClicked: {
                    if (root.vm) {
                        root.vm.refreshAnalytics()
                    }
                }
            }
        }

        // Global KPI Summary Strip (tabular monospace numbers)
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space3

            Repeater {
                model: [
                    { "label": "Total Playtime", "value": String(root.summary.totalPlaytimeText || "0m") },
                    { "label": "Sessions", "value": String(root.summary.totalSessions !== undefined ? root.summary.totalSessions : 0) },
                    { "label": "Avg FPS", "value": String(root.summary.avgFpsText || "--") },
                    { "label": "1% Low FPS", "value": String(root.summary.onePercentLowText || "--") },
                    { "label": "Avg GPU Temp", "value": String(root.summary.avgGpuTempText || "--") },
                    { "label": "Avg CPU Temp", "value": String(root.summary.avgCpuTempText || "--") }
                ]

                delegate: Rectangle {
                    id: kpiCard
                    required property var modelData
                    required property int index

                    Layout.fillWidth: true
                    implicitHeight: kpiCol.implicitHeight + Theme.space3 * 2
                    radius: Theme.radiusMd
                    color: Theme.bgSurface
                    border.width: root.hairlineWidth
                    border.color: Theme.borderSubtle

                    ColumnLayout {
                        id: kpiCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: Theme.space3
                        spacing: Theme.space1

                        Text {
                            text: String(kpiCard.modelData.label)
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeCaption
                        }

                        Text {
                            text: String(kpiCard.modelData.value)
                            color: Theme.textPrimary
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.typeSectionTitle
                            font.weight: Font.DemiBold
                            font.features: ({ "tnum": 1 })
                        }
                    }
                }
            }
        }

        // Hardware-accelerated QSGGeometryNode trend chart (zero QtCharts/QtGraphs)
        Rectangle {
            visible: root.chartSeries.length > 0
            Layout.fillWidth: true
            implicitHeight: 150
            radius: Theme.radiusMd
            color: Theme.bgSurface
            border.width: root.hairlineWidth
            border.color: Theme.borderSubtle

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.space3
                spacing: Theme.space2

                Text {
                    text: "Recent Sessions Thermal Trend (GPU / CPU °C)"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.typeCaption
                }

                LccLineChart {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    series: root.chartSeries
                    autoScale: true
                    gridColor: Theme.borderSubtle
                    reducedMotion: Theme.reducedMotion
                }
            }
        }

        LccEmptyState {
            visible: root.sessions.length === 0
            Layout.fillWidth: true
            iconName: "activity"
            title: "No recorded gaming sessions yet"
            description: "Start the detector or activate a game profile to record session duration, thermals, and optional PresentMon frame telemetry."
        }

        // Session History Table
        ColumnLayout {
            visible: root.sessions.length > 0
            Layout.fillWidth: true
            spacing: Theme.space2

            Repeater {
                model: root.sessions

                delegate: Rectangle {
                    id: sessionRow
                    required property var modelData
                    required property int index

                    Layout.fillWidth: true
                    implicitHeight: sessCol.implicitHeight + Theme.space2 * 2
                    radius: Theme.radiusMd
                    color: Theme.bgSurface
                    border.width: root.hairlineWidth
                    border.color: Theme.borderSubtle

                    ColumnLayout {
                        id: sessCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: Theme.space2
                        spacing: Theme.space1

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space2

                            Text {
                                text: String(sessionRow.modelData.gameTitle)
                                color: Theme.textPrimary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.typeBody
                                font.weight: Font.Medium
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                            }

                            LccBadge {
                                visible: Boolean(sessionRow.modelData.interrupted)
                                text: "Interrupted"
                                variant: "warn"
                            }

                            Text {
                                text: String(sessionRow.modelData.startedText)
                                color: Theme.textSecondary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeCaption
                                font.features: ({ "tnum": 1 })
                            }

                            Text {
                                text: String(sessionRow.modelData.durationText)
                                color: Theme.textPrimary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeCaption
                                font.weight: Font.Medium
                                font.features: ({ "tnum": 1 })
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space4

                            Text {
                                text: "FPS: " + String(sessionRow.modelData.avgFpsText)
                                    + " (1% low: " + String(sessionRow.modelData.onePercentLowText) + ")"
                                color: Theme.textSecondary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeCaption
                                font.features: ({ "tnum": 1 })
                            }

                            Text {
                                text: "Frametime p99: " + String(sessionRow.modelData.p99FrametimeText)
                                color: Theme.textSecondary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeCaption
                                font.features: ({ "tnum": 1 })
                            }

                            Text {
                                text: "GPU: " + String(sessionRow.modelData.avgGpuTempText)
                                    + " / " + String(sessionRow.modelData.avgGpuLoadText)
                                color: Theme.textSecondary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeCaption
                                font.features: ({ "tnum": 1 })
                            }

                            Text {
                                text: "CPU: " + String(sessionRow.modelData.avgCpuTempText)
                                    + " / " + String(sessionRow.modelData.avgCpuLoadText)
                                color: Theme.textSecondary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeCaption
                                font.features: ({ "tnum": 1 })
                            }

                            Item { Layout.fillWidth: true }
                        }
                    }
                }
            }
        }
    }
}
