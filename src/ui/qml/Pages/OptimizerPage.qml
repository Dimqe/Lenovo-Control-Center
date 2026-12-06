pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components
import "Optimizer"

ColumnLayout {
    id: root

    property var optimizerViewModel: null
    property var startupViewModel: null
    property var cleanerViewModel: null
    property var storageViewModel: null

    readonly property string currentTab: optimizerViewModel ? optimizerViewModel.activeTab : localActiveTab
    property string localActiveTab: "startup"

    function selectTab(tabId) {
        if (optimizerViewModel) {
            optimizerViewModel.activeTab = tabId
        } else {
            localActiveTab = tabId
        }
        if (tabId === "bloatware" && optimizerViewModel && optimizerViewModel.softwareTotalCount === 0 && !optimizerViewModel.bloatwareBusy) {
            optimizerViewModel.refreshBloatware()
        }
    }

    spacing: Theme.space3

    // 5-Tab Optimizer Hub Bar (Linear/Vercel segmented strip)
    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: 42
        radius: Theme.radiusMd
        color: Theme.bgSurface
        border.width: Theme.hairlineWidth
        border.color: Theme.borderDefault

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.space2
            anchors.rightMargin: Theme.space2
            spacing: Theme.space1

            LccButton {
                id: tabStartupBtn
                text: "Startup"
                size: "sm"
                iconName: "play"
                variant: root.currentTab === "startup" ? "primary" : "ghost"
                onClicked: root.selectTab("startup")
            }

            LccButton {
                id: tabCleanerBtn
                text: "Cleaner"
                size: "sm"
                iconName: "trash"
                variant: root.currentTab === "cleaner" ? "primary" : "ghost"
                onClicked: root.selectTab("cleaner")
            }

            LccButton {
                id: tabStorageBtn
                text: "Storage"
                size: "sm"
                iconName: "hard-drive"
                variant: root.currentTab === "storage" ? "primary" : "ghost"
                onClicked: root.selectTab("storage")
            }

            LccButton {
                id: tabSettingsBtn
                text: "Settings"
                size: "sm"
                iconName: "settings"
                variant: root.currentTab === "settings" ? "primary" : "ghost"
                onClicked: root.selectTab("settings")
            }

            LccButton {
                id: tabBloatwareBtn
                text: "Bloatware"
                size: "sm"
                iconName: "shield-check"
                variant: root.currentTab === "bloatware" ? "primary" : "ghost"
                onClicked: root.selectTab("bloatware")
            }

            Item { Layout.fillWidth: true }

            LccBadge {
                text: "Dry-Run · Audit · Rollback"
                variant: "neutral"
            }
        }
    }

    // Active tab viewport
    Item {
        Layout.fillWidth: true
        Layout.fillHeight: true

        StartupTab {
            id: startupTab
            anchors.fill: parent
            visible: root.currentTab === "startup"
            startupViewModel: root.startupViewModel
        }

        CleanerTab {
            id: cleanerTab
            anchors.fill: parent
            visible: root.currentTab === "cleaner"
            cleanerViewModel: root.cleanerViewModel
        }

        StorageTab {
            id: storageTab
            anchors.fill: parent
            visible: root.currentTab === "storage"
            storageViewModel: root.storageViewModel
        }

        SettingsTab {
            id: settingsTab
            anchors.fill: parent
            visible: root.currentTab === "settings"
            optimizerViewModel: root.optimizerViewModel
        }

        BloatwareTab {
            id: bloatwareTab
            anchors.fill: parent
            visible: root.currentTab === "bloatware"
            optimizerViewModel: root.optimizerViewModel
        }
    }
}
