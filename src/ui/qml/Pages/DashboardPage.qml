import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components
import LegionControlCenter.Charts

ColumnLayout {
    id: root

    property var dashboardViewModel: null

    readonly property var vm: dashboardViewModel
    readonly property int windowSec: vm ? vm.historyWindowSeconds : 60

    spacing: Theme.space4

    // Row 1: 4 KPI Cards (CPU, GPU, RAM, Disk)
    GridLayout {
        Layout.fillWidth: true
        columns: root.width >= 900 ? 4 : 2
        columnSpacing: Theme.space3
        rowSpacing: Theme.space3

        KpiMetricCard {
            Layout.fillWidth: true
            label: "CPU"
            iconName: "cpu"
            accentColor: Theme.chartCpu
            valueText: root.vm ? root.vm.cpuLoadText : "Unavailable"
            subText: root.vm ? root.vm.cpuSubText : "Unavailable"
            status: root.vm ? root.vm.cpuStatus : "unavailable"
            historyValues: root.vm ? root.vm.cpuHistory : []
        }

        KpiMetricCard {
            Layout.fillWidth: true
            label: "GPU"
            iconName: "monitor"
            accentColor: Theme.chartGpu
            valueText: root.vm ? root.vm.gpuLoadText : "Unavailable"
            subText: root.vm ? root.vm.gpuSubText : "Unavailable"
            status: root.vm ? root.vm.gpuStatus : "unavailable"
            historyValues: root.vm ? root.vm.gpuHistory : []
        }

        KpiMetricCard {
            Layout.fillWidth: true
            label: "Memory"
            iconName: "memory-stick"
            accentColor: Theme.chartRam
            valueText: root.vm ? root.vm.ramLoadText : "Unavailable"
            subText: root.vm ? root.vm.ramSubText : "Unavailable"
            status: root.vm ? root.vm.ramStatus : "unavailable"
            historyValues: root.vm ? root.vm.ramHistory : []
        }

        KpiMetricCard {
            Layout.fillWidth: true
            label: "Storage"
            iconName: "hard-drive"
            accentColor: Theme.chartAux
            valueText: root.vm ? root.vm.diskActiveText : "Unavailable"
            subText: root.vm ? root.vm.diskSubText : "Unavailable"
            status: root.vm ? root.vm.diskStatus : "unavailable"
            historyValues: root.vm ? root.vm.diskHistory : []
        }
    }

    // Row 2: Multi-series History Chart (LccLineChart — 1m / 5m / 10m)
    LccCard {
        Layout.fillWidth: true
        title: "Telemetry History"
        subtitle: "Coalesced 1 Hz utilization history across CPU, GPU, Memory, and Storage"

        ColumnLayout {
            width: parent.width
            spacing: Theme.space3

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.space2

                Row {
                    spacing: Theme.space2
                    Layout.fillWidth: true

                    LccBadge { text: "CPU"; variant: "info"; showDot: true }
                    LccBadge { text: "GPU"; variant: "ok"; showDot: true }
                    LccBadge { text: "RAM"; variant: "neutral"; showDot: true }
                    LccBadge { text: "Disk"; variant: "warn"; showDot: true }
                }

                Row {
                    spacing: Theme.space1

                    LccButton {
                        text: "1m"
                        variant: root.windowSec === 60 ? "primary" : "ghost"
                        onClicked: {
                            if (root.vm) {
                                root.vm.historyWindowSeconds = 60
                            }
                        }
                    }

                    LccButton {
                        text: "5m"
                        variant: root.windowSec === 300 ? "primary" : "ghost"
                        onClicked: {
                            if (root.vm) {
                                root.vm.historyWindowSeconds = 300
                            }
                        }
                    }

                    LccButton {
                        text: "10m"
                        variant: root.windowSec === 600 ? "primary" : "ghost"
                        onClicked: {
                            if (root.vm) {
                                root.vm.historyWindowSeconds = 600
                            }
                        }
                    }
                }
            }

            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: 190

                LccLineChart {
                    id: historyChart
                    anchors.fill: parent
                    minValue: 0
                    maxValue: 100
                    autoScale: false
                    gridLines: 4
                    gridColor: Theme.chartGrid
                    crosshairColor: Theme.borderStrong
                    reducedMotion: Theme.reducedMotion
                    crosshairVisible: chartHover.containsMouse
                    crosshairX: chartHover.mouseX
                    series: [
                        { values: root.vm ? root.vm.cpuHistory : [], color: Theme.chartCpu, visible: true },
                        { values: root.vm ? root.vm.gpuHistory : [], color: Theme.chartGpu, visible: true },
                        { values: root.vm ? root.vm.ramHistory : [], color: Theme.chartRam, visible: true },
                        { values: root.vm ? root.vm.diskHistory : [], color: Theme.chartAux, visible: true }
                    ]
                }

                MouseArea {
                    id: chartHover
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.NoButton
                }
            }
        }
    }

    // Row 3: Detailed GPU Telemetry (NVML) + System & Sensor Bridge Status
    GridLayout {
        Layout.fillWidth: true
        columns: root.width >= 960 ? 2 : 1
        columnSpacing: Theme.space4
        rowSpacing: Theme.space4

        // Detailed GPU Telemetry Card
        LccCard {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            title: root.vm && root.vm.gpuName !== "Unavailable" ? root.vm.gpuName : "GPU Telemetry"
            subtitle: root.vm && root.vm.nvmlAvailable
                ? ("NVIDIA NVML · Driver " + root.vm.gpuDriverVersion)
                : "NVIDIA NVML unavailable — showing Windows PDH fallback where supported"

            ColumnLayout {
                width: parent.width
                spacing: Theme.space2

                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: Theme.space4
                    rowSpacing: Theme.space2

                    // Helper row layout for each metric
                    Text { text: "Core Temperature"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? root.vm.gpuTempText : "Unavailable"
                        color: (root.vm && root.vm.gpuTempStatus === "available") ? Theme.textPrimary : Theme.textMuted
                        font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                    }

                    Text { text: "Hotspot Temperature"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? root.vm.gpuHotspotText : "Unavailable"
                        color: (root.vm && root.vm.gpuHotspotStatus === "available") ? Theme.textPrimary : Theme.textMuted
                        font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                    }

                    Text { text: "Memory Temperature"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? root.vm.gpuMemTempText : "Unavailable"
                        color: (root.vm && root.vm.gpuMemTempStatus === "available") ? Theme.textPrimary : Theme.textMuted
                        font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                    }

                    Text { text: "VRAM Used / Total"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? root.vm.gpuVramText : "Unavailable"
                        color: (root.vm && root.vm.gpuVramStatus === "available") ? Theme.textPrimary : Theme.textMuted
                        font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                    }

                    Text { text: "VRAM Free / Reserved"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? root.vm.gpuVramDetailText : "Unavailable"
                        color: Theme.textSecondary
                        font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                    }

                    Text { text: "Memory Controller Load"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? root.vm.gpuMemUtilText : "Unavailable"
                        color: Theme.textPrimary
                        font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                    }

                    Text { text: "Graphics Clock"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? root.vm.gpuClockGraphicsText : "Unavailable"
                        color: Theme.textPrimary
                        font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                    }

                    Text { text: "Memory Clock"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? root.vm.gpuClockMemoryText : "Unavailable"
                        color: Theme.textPrimary
                        font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                    }

                    Text { text: "SM / Video Clock"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? (root.vm.gpuClockSmText + " / " + root.vm.gpuClockVideoText) : "Unavailable"
                        color: Theme.textSecondary
                        font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                    }

                    Text { text: "Power Draw / Limit"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? root.vm.gpuPowerText : "Unavailable"
                        color: (root.vm && root.vm.gpuPowerStatus === "available") ? Theme.textPrimary : Theme.textMuted
                        font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                    }

                    Text { text: "Power Avg / Instant"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? root.vm.gpuPowerExtraText : "Unavailable"
                        color: Theme.textSecondary
                        font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                    }

                    Text { text: "Fan Speed"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? root.vm.gpuFanSpeedText : "Unavailable"
                        color: (root.vm && root.vm.gpuFanSpeedStatus === "available") ? Theme.textPrimary : Theme.textMuted
                        font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                    }

                    Text { text: "PCIe Link & Throughput"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? root.vm.gpuPcieText : "Unavailable"
                        color: Theme.textSecondary
                        font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                    }

                    Text { text: "Performance State"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? root.vm.gpuPstateText : "Unavailable"
                        color: Theme.textPrimary
                        font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                    }
                }
            }
        }

        // System & Sensor Bridge Status Card
        LccCard {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            title: "System & Sensor Status"
            subtitle: "Standard-user telemetry providers and optional sensor bridge state"

            ColumnLayout {
                width: parent.width
                spacing: Theme.space3

                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: Theme.space4
                    rowSpacing: Theme.space2

                    Text { text: "Network Throughput"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? root.vm.netThroughputText : "Unavailable"
                        color: Theme.textPrimary
                        font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                    }

                    Text { text: "Power Source"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? root.vm.powerSourceText : "Unavailable"
                        color: Theme.textPrimary
                        font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                    }

                    Text { text: "LegionSensorBridge (Tier 1)"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    LccBadge {
                        Layout.alignment: Qt.AlignRight
                        text: root.vm ? root.vm.sensorBridgeStatusText : "Not Installed (Opt-In)"
                        variant: "neutral"
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Theme.hairlineWidth
                    color: Theme.borderSubtle
                }

                Text {
                    text: "Telemetry Providers"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.typeCaption
                    font.weight: Theme.weightMedium
                }

                Repeater {
                    model: root.vm ? root.vm.providerHealthList : []

                    RowLayout {
                        id: providerRow
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: Theme.space2

                        Text {
                            Layout.fillWidth: true
                            text: providerRow.modelData.providerId
                            color: Theme.textPrimary
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.typeMonoData
                        }

                        LccBadge {
                            text: providerRow.modelData.circuitOpen
                                ? "Circuit Open"
                                : (providerRow.modelData.available ? "Active" : "Unavailable")
                            variant: providerRow.modelData.circuitOpen
                                ? "danger"
                                : (providerRow.modelData.available ? "ok" : "neutral")
                            showDot: true
                        }
                    }
                }

                LccBadge {
                    visible: root.vm !== null && root.vm.hasStaleSensors
                    text: "Some sensors are reporting stale data"
                    variant: "warn"
                }

                LccBadge {
                    visible: root.vm !== null && root.vm.lastErrorSummary.length > 0
                    text: root.vm ? root.vm.lastErrorSummary : ""
                    variant: "danger"
                }
            }
        }
    }
}
