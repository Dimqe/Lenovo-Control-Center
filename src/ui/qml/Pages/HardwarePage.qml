import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

ColumnLayout {
    id: root

    property var hardwareViewModel: null

    readonly property var vm: hardwareViewModel
    readonly property int currentTab: vm ? vm.activeTab : 0
    readonly property string pageState: vm ? vm.state : "unavailable"

    spacing: Theme.space4

    // Toolbar: 6 tabs + serial masking toggle + Refresh + Export JSON / Markdown
    LccCard {
        Layout.fillWidth: true
        cardPadding: Theme.space3

        ColumnLayout {
            width: parent.width
            spacing: Theme.space3

            Flow {
                Layout.fillWidth: true
                spacing: Theme.space2

                LccButton {
                    text: "System"
                    size: "sm"
                    variant: root.currentTab === 0 ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.activeTab = 0 } }
                }
                LccButton {
                    text: "CPU"
                    size: "sm"
                    variant: root.currentTab === 1 ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.activeTab = 1 } }
                }
                LccButton {
                    text: "Memory"
                    size: "sm"
                    variant: root.currentTab === 2 ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.activeTab = 2 } }
                }
                LccButton {
                    text: "Storage"
                    size: "sm"
                    variant: root.currentTab === 3 ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.activeTab = 3 } }
                }
                LccButton {
                    text: "Platform & OEM"
                    size: "sm"
                    variant: root.currentTab === 4 ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.activeTab = 4 } }
                }
                LccButton {
                    text: "Fans & Sensors"
                    size: "sm"
                    variant: root.currentTab === 5 ? "primary" : "ghost"
                    onClicked: { if (root.vm) { root.vm.activeTab = 5 } }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.hairlineWidth
                color: Theme.borderSubtle
            }

            Flow {
                Layout.fillWidth: true
                spacing: Theme.space3

                LccToggle {
                    id: maskSerialsToggle
                    text: "Mask serial numbers"
                    checked: root.vm ? root.vm.maskSerialNumbers : true
                    onToggled: function(isChecked) {
                        if (root.vm) {
                            root.vm.maskSerialNumbers = isChecked
                        }
                    }
                }

                LccButton {
                    text: "Refresh"
                    size: "sm"
                    variant: "secondary"
                    iconName: "refresh-cw"
                    loading: root.vm ? root.vm.loading : false
                    onClicked: {
                        if (root.vm) {
                            root.vm.refresh()
                        }
                    }
                }

                LccButton {
                    text: "Export JSON"
                    size: "sm"
                    variant: "secondary"
                    iconName: "download"
                    enabled: root.pageState === "available"
                    onClicked: {
                        if (root.vm) {
                            root.vm.exportToFile("json")
                        }
                    }
                }

                LccButton {
                    text: "Export Markdown"
                    size: "sm"
                    variant: "secondary"
                    iconName: "file-text"
                    enabled: root.pageState === "available"
                    onClicked: {
                        if (root.vm) {
                            root.vm.exportToFile("markdown")
                        }
                    }
                }

                LccBadge {
                    visible: root.vm !== null && root.vm.lastExportStatus.length > 0
                    text: root.vm ? root.vm.lastExportStatus : ""
                    variant: "ok"
                }
            }
        }
    }

    // Loading / Error / Unavailable banner
    LccCard {
        visible: root.pageState === "loading" || root.pageState === "error" || root.pageState === "unavailable"
        Layout.fillWidth: true

        LccEmptyState {
            width: parent.width
            iconName: root.pageState === "error" ? "alert-triangle" : "cpu"
            title: {
                if (root.pageState === "loading") {
                    return "Scanning Hardware Inventory"
                }
                if (root.pageState === "error") {
                    return "Hardware Inventory Error"
                }
                return "Hardware Inventory Unavailable"
            }
            description: {
                if (root.pageState === "loading") {
                    return "Reading SMBIOS firmware tables, CPU topology, and logical storage volumes under Standard User."
                }
                if (root.pageState === "error" && root.vm && root.vm.errorMessage.length > 0) {
                    return root.vm.errorMessage
                }
                return "No hardware inventory snapshot is available yet. Click Refresh to scan."
            }
        }
    }

    // Tab 0: System, Baseboard & BIOS
    GridLayout {
        visible: root.currentTab === 0 && root.pageState === "available"
        Layout.fillWidth: true
        columns: root.width >= 960 ? 2 : 1
        columnSpacing: Theme.space4
        rowSpacing: Theme.space4

        LccCard {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            title: "System Information"
            subtitle: root.vm && root.vm.smbiosAvailable
                ? ("Source: SMBIOS " + root.vm.smbiosVersion + " (Type 1)")
                : "Source: SMBIOS Unavailable"

            GridLayout {
                width: parent.width
                columns: 2
                columnSpacing: Theme.space4
                rowSpacing: Theme.space2

                Text { text: "Manufacturer"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.systemManufacturer : "Unavailable"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData }

                Text { text: "Product / Model"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.systemProduct : "Unavailable"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData }

                Text { text: "Version"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.systemVersion : "Unavailable"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData }

                Text { text: "Family"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.systemFamily : "Unavailable"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData }

                Text { text: "SKU Number"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.systemSku : "Unavailable"; color: Theme.textSecondary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData }

                Text { text: "Serial Number"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.systemSerial : "Unavailable"; color: Theme.textSecondary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }
            }
        }

        LccCard {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            title: "Baseboard & BIOS"
            subtitle: "Source: SMBIOS Type 0 & Type 2 (Standard User)"

            GridLayout {
                width: parent.width
                columns: 2
                columnSpacing: Theme.space4
                rowSpacing: Theme.space2

                Text { text: "Baseboard Manufacturer"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.baseboardManufacturer : "Unavailable"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData }

                Text { text: "Baseboard Product"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.baseboardProduct : "Unavailable"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData }

                Text { text: "Baseboard Version"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.baseboardVersion : "Unavailable"; color: Theme.textSecondary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData }

                Text { text: "Baseboard Serial"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.baseboardSerial : "Unavailable"; color: Theme.textSecondary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }

                Text { text: "BIOS Vendor"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.biosVendor : "Unavailable"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData }

                Text { text: "BIOS Version"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.biosVersion : "Unavailable"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }

                Text { text: "BIOS Release Date"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.biosReleaseDate : "Unavailable"; color: Theme.textSecondary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }
            }
        }
    }

    // Tab 1: CPU Topology & Caches
    GridLayout {
        visible: root.currentTab === 1 && root.pageState === "available"
        Layout.fillWidth: true
        columns: root.width >= 960 ? 2 : 1
        columnSpacing: Theme.space4
        rowSpacing: Theme.space4

        LccCard {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            title: root.vm ? root.vm.cpuBrand : "CPU"
            subtitle: "Source: GetLogicalProcessorInformationEx (Standard User)"

            GridLayout {
                width: parent.width
                columns: 2
                columnSpacing: Theme.space4
                rowSpacing: Theme.space2

                Text { text: "Architecture / Identifier"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.cpuIdentifier : "Unavailable"; color: Theme.textSecondary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData }

                Text { text: "Nominal Clock"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.cpuNominalClockText : "Unavailable"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }

                Text { text: "Physical Cores"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm && root.vm.cpuAvailable ? String(root.vm.cpuPhysicalCores) : "Unavailable"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }

                Text { text: "Logical Processors"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm && root.vm.cpuAvailable ? String(root.vm.cpuLogicalProcessors) : "Unavailable"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }

                Text { text: "P-Cores / E-Cores"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text {
                    Layout.alignment: Qt.AlignRight
                    text: root.vm && root.vm.cpuAvailable
                        ? (root.vm.cpuEfficiencyCores > 0
                            ? (root.vm.cpuPerformanceCores + " P / " + root.vm.cpuEfficiencyCores + " E")
                            : (root.vm.cpuPerformanceCores + " Uniform"))
                        : "Unavailable"
                    color: Theme.textPrimary
                    font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                }

                Text { text: "Packages / NUMA Nodes"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text {
                    Layout.alignment: Qt.AlignRight
                    text: root.vm && root.vm.cpuAvailable ? (root.vm.cpuPackages + " / " + root.vm.cpuNumaNodes) : "Unavailable"
                    color: Theme.textSecondary
                    font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures
                }
            }
        }

        LccCard {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            title: "Cache Hierarchy"
            subtitle: "Per-level processor cache topology"

            ColumnLayout {
                width: parent.width
                spacing: Theme.space2

                Repeater {
                    model: root.vm ? root.vm.cpuCaches : []

                    RowLayout {
                        id: cacheRow
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: Theme.space2

                        LccBadge {
                            text: cacheRow.modelData.level + " " + cacheRow.modelData.type
                            variant: "info"
                        }

                        Text {
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignRight
                            text: cacheRow.modelData.instanceCount + " x " + cacheRow.modelData.sizeText
                            color: Theme.textPrimary
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.typeMonoData
                            font.features: Theme.tnumFeatures
                        }
                    }
                }

                Text {
                    visible: !root.vm || root.vm.cpuCaches.length === 0
                    text: "Unavailable"
                    color: Theme.textMuted
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.typeCaption
                }
            }
        }
    }

    // Tab 2: Memory (SMBIOS Type 17 — static firmware data)
    ColumnLayout {
        visible: root.currentTab === 2 && root.pageState === "available"
        Layout.fillWidth: true
        spacing: Theme.space4

        LccCard {
            Layout.fillWidth: true
            title: "Memory Summary"
            subtitle: "Static BIOS firmware data (SMBIOS Type 16 & Type 17 — not a live DRAM frequency sensor)"

            GridLayout {
                width: parent.width
                columns: root.width >= 900 ? 4 : 2
                columnSpacing: Theme.space4
                rowSpacing: Theme.space2

                Column {
                    spacing: Theme.space1
                    Text { text: "Installed RAM"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text { text: root.vm ? root.vm.memoryTotalText : "Unavailable"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeSectionTitle; font.weight: Theme.weightSemiBold; font.features: Theme.tnumFeatures }
                }

                Column {
                    spacing: Theme.space1
                    Text { text: "Max Supported"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text { text: root.vm ? root.vm.memoryMaxCapacityText : "Unavailable"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeSectionTitle; font.weight: Theme.weightSemiBold; font.features: Theme.tnumFeatures }
                }

                Column {
                    spacing: Theme.space1
                    Text { text: "Populated Slots"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    Text { text: root.vm ? (root.vm.memoryPopulatedSlots + " / " + root.vm.memoryTotalSlots) : "Unavailable"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeSectionTitle; font.weight: Theme.weightSemiBold; font.features: Theme.tnumFeatures }
                }

                Column {
                    spacing: Theme.space1
                    Text { text: "Data Source"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    LccBadge { text: "BIOS Firmware"; variant: "neutral" }
                }
            }
        }

        GridLayout {
            Layout.fillWidth: true
            columns: root.width >= 960 ? 2 : 1
            columnSpacing: Theme.space4
            rowSpacing: Theme.space4

            Repeater {
                model: root.vm ? root.vm.memoryModules : []

                LccCard {
                    id: memCard
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignTop
                    title: memCard.modelData.deviceLocator + " — " + memCard.modelData.sizeText
                    subtitle: memCard.modelData.populated
                        ? (memCard.modelData.memoryType + " · " + memCard.modelData.formFactor + " · " + memCard.modelData.bankLocator)
                        : "Unpopulated slot"

                    GridLayout {
                        visible: memCard.modelData.populated
                        width: parent.width
                        columns: 2
                        columnSpacing: Theme.space4
                        rowSpacing: Theme.space2

                        Text { text: "Rated Speed"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                        Text { Layout.alignment: Qt.AlignRight; text: memCard.modelData.speedText; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }

                        Text { text: "Configured Speed (BIOS)"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                        Text { Layout.alignment: Qt.AlignRight; text: memCard.modelData.configuredSpeedText; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }

                        Text { text: "Configured Voltage"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                        Text { Layout.alignment: Qt.AlignRight; text: memCard.modelData.voltageText; color: Theme.textSecondary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }

                        Text { text: "Manufacturer"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                        Text { Layout.alignment: Qt.AlignRight; text: memCard.modelData.manufacturer; color: Theme.textSecondary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData }

                        Text { text: "Part Number"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                        Text { Layout.alignment: Qt.AlignRight; text: memCard.modelData.partNumber; color: Theme.textSecondary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData }

                        Text { text: "Serial Number"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                        Text { Layout.alignment: Qt.AlignRight; text: memCard.modelData.serialNumber; color: Theme.textSecondary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }
                    }
                }
            }
        }
    }

    // Tab 3: Storage Volumes & SMART status (RS-03 honest deferral)
    ColumnLayout {
        visible: root.currentTab === 3 && root.pageState === "available"
        Layout.fillWidth: true
        spacing: Theme.space4

        LccCard {
            Layout.fillWidth: true
            title: "Logical Storage Volumes"
            subtitle: "Standard-user Win32 volume inventory (no elevation required)"

            ColumnLayout {
                width: parent.width
                spacing: Theme.space3

                Repeater {
                    model: root.vm ? root.vm.storageVolumes : []

                    RowLayout {
                        id: volRow
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: Theme.space3

                        Column {
                            Layout.fillWidth: true
                            spacing: Theme.space1

                            Text {
                                text: volRow.modelData.rootPath + "  " + volRow.modelData.volumeName
                                color: Theme.textPrimary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeBodyMedium
                                font.weight: Theme.weightMedium
                            }

                            Text {
                                text: volRow.modelData.driveType + " · " + volRow.modelData.fileSystem
                                color: Theme.textSecondary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.typeCaption
                            }
                        }

                        Text {
                            visible: volRow.modelData.accessible
                            text: volRow.modelData.freeText + " free / " + volRow.modelData.totalText + " (" + volRow.modelData.usedPercent + "% used)"
                            color: Theme.textPrimary
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.typeMonoData
                            font.features: Theme.tnumFeatures
                        }

                        LccBadge {
                            text: volRow.modelData.statusText
                            variant: volRow.modelData.accessible ? "ok" : "warn"
                        }
                    }
                }

                Text {
                    visible: !root.vm || root.vm.storageVolumes.length === 0
                    text: "No accessible logical volumes detected."
                    color: Theme.textMuted
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.typeCaption
                }
            }
        }

        LccCard {
            Layout.fillWidth: true
            title: "NVMe / SATA SMART & Temperatures"
            subtitle: "Deferred pending Research Spike RS-03 verification"

            RowLayout {
                width: parent.width
                spacing: Theme.space3

                Text {
                    Layout.fillWidth: true
                    text: root.vm ? root.vm.storageSmartReason : "Unavailable"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.typeCaption
                    wrapMode: Text.WordWrap
                }

                LccBadge {
                    text: "Unavailable"
                    variant: "neutral"
                }
            }
        }
    }

    // Tab 4: Platform, Lenovo OEM & SMBIOS Diagnostics
    GridLayout {
        visible: root.currentTab === 4 && root.pageState === "available"
        Layout.fillWidth: true
        columns: root.width >= 960 ? 2 : 1
        columnSpacing: Theme.space4
        rowSpacing: Theme.space4

        LccCard {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            title: "Lenovo OEM WMI"
            subtitle: "Optional read-only OEM adapter (RS-06)"

            ColumnLayout {
                width: parent.width
                spacing: Theme.space2

                RowLayout {
                    Layout.fillWidth: true
                    Text { Layout.fillWidth: true; text: "Detected Lenovo Hardware"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    LccBadge {
                        text: (root.vm && root.vm.isLenovoHardware) ? "Yes" : "No"
                        variant: (root.vm && root.vm.isLenovoHardware) ? "info" : "neutral"
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Text { Layout.fillWidth: true; text: "WMI Status"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                    LccBadge { text: "Unavailable"; variant: "neutral" }
                }

                Text {
                    Layout.fillWidth: true
                    text: root.vm ? root.vm.lenovoWmiReason : "Unavailable"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.typeCaption
                    wrapMode: Text.WordWrap
                }
            }
        }

        LccCard {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            title: "SMBIOS Parser Diagnostics"
            subtitle: "Bounds-checked raw firmware table summary"

            GridLayout {
                width: parent.width
                columns: 2
                columnSpacing: Theme.space4
                rowSpacing: Theme.space2

                Text { text: "SMBIOS Specification"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? root.vm.smbiosVersion : "Unavailable"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }

                Text { text: "Parsed Structures"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? String(root.vm.smbiosParsedCount) : "0"; color: Theme.textPrimary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }

                Text { text: "Malformed / Skipped"; color: Theme.textSecondary; font.family: Theme.fontUi; font.pixelSize: Theme.typeCaption }
                Text { Layout.alignment: Qt.AlignRight; text: root.vm ? String(root.vm.smbiosMalformedCount) : "0"; color: Theme.textSecondary; font.family: Theme.fontMono; font.pixelSize: Theme.typeMonoData; font.features: Theme.tnumFeatures }
            }
        }
    }

    // Tab 5: Fans & Extended Sensors (Opt-In Tier 1 Bridge explanation & RS-01 lock)
    LccCard {
        visible: root.currentTab === 5 && root.pageState === "available"
        Layout.fillWidth: true
        title: "Fans & Extended Motherboard Sensors"
        subtitle: "Source: SensorBridge (Tier 1 Optional Windows Service — MPL-2.0)"

        ColumnLayout {
            width: parent.width
            spacing: Theme.space3

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.space2

                Text {
                    Layout.fillWidth: true
                    text: "LegionSensorBridge Status"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.typeBody
                }

                LccBadge {
                    text: root.vm ? root.vm.sensorBridgeStatus : "Not Installed (Opt-In)"
                    variant: "neutral"
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.hairlineWidth
                color: Theme.borderSubtle
            }

            Text {
                Layout.fillWidth: true
                text: "Opt-In Kernel Driver Warning (RS-01): Enabling LegionSensorBridge (LibreHardwareMonitorLib, MPL-2.0) requires a kernel-mode hardware driver (PawnIO/WinRing0) which may trigger Windows 11 HVCI (Memory Integrity), Windows Defender, or kernel-level anti-cheat conflicts. Installation and service activation are strictly locked until Research Spike RS-01 verifies a safe driver configuration."
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeCaption
                lineHeightMode: Text.FixedHeight
                lineHeight: Theme.typeCaptionLineHeight
                wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.space3

                LccButton {
                    text: "Enable Sensor Bridge (Locked by RS-01)"
                    size: "sm"
                    variant: "secondary"
                    enabled: false
                }

                LccBadge {
                    text: "RS-01 Unverified"
                    variant: "warn"
                }
            }
        }
    }
}
