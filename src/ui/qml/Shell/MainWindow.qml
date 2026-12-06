import QtQuick
import QtQuick.Layouts
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components
import LegionControlCenter.Pages

Window {
    id: root

    width: 1200
    height: 760
    minimumWidth: 960
    minimumHeight: 620
    visible: false
    title: "Legion Control Center"
    color: Theme.bgCanvas

    // Null-safe context bindings (supports isolated LCC-003/QuickTest harnesses where
    // optional context properties may be omitted).
    readonly property var activeAppController: (typeof appController !== "undefined" && appController !== null)
        ? appController : null
    readonly property var activeDwmTitlebar: (typeof dwmTitlebar !== "undefined" && dwmTitlebar !== null)
        ? dwmTitlebar : null
    readonly property var activeNavigation: (typeof navigationController !== "undefined" && navigationController !== null)
        ? navigationController : null
    readonly property var activeAuditViewModel: (typeof auditViewModel !== "undefined" && auditViewModel !== null)
        ? auditViewModel : null
    readonly property var activeDashboardViewModel: (typeof dashboardViewModel !== "undefined" && dashboardViewModel !== null)
        ? dashboardViewModel : null
    readonly property var activeHardwareViewModel: (typeof hardwareViewModel !== "undefined" && hardwareViewModel !== null)
        ? hardwareViewModel : null
    readonly property var activeProcessViewModel: (typeof processViewModel !== "undefined" && processViewModel !== null)
        ? processViewModel : null
    readonly property var activeStartupViewModel: (typeof startupViewModel !== "undefined" && startupViewModel !== null)
        ? startupViewModel : null
    readonly property var activeCleanerViewModel: (typeof cleanerViewModel !== "undefined" && cleanerViewModel !== null)
        ? cleanerViewModel : null
    readonly property var activeStorageAnalyzerViewModel: (typeof storageAnalyzerViewModel !== "undefined" && storageAnalyzerViewModel !== null)
        ? storageAnalyzerViewModel : null
    readonly property var activeOptimizerViewModel: (typeof optimizerViewModel !== "undefined" && optimizerViewModel !== null)
        ? optimizerViewModel : null
    readonly property var activeLauncherViewModel: (typeof launcherViewModel !== "undefined" && launcherViewModel !== null)
        ? launcherViewModel : null
    readonly property var activeAutomationViewModel: (typeof automationViewModel !== "undefined" && automationViewModel !== null)
        ? automationViewModel : null
    readonly property var activeGamingViewModel: (typeof gamingViewModel !== "undefined" && gamingViewModel !== null)
        ? gamingViewModel : null
    readonly property var activeConfirmDialogBridge: (typeof confirmDialogBridge !== "undefined" && confirmDialogBridge !== null)
        ? confirmDialogBridge : null

    readonly property alias confirmDialog: globalConfirmDialog
    readonly property alias auditPageView: auditPageItem
    readonly property alias dashboardPageView: dashboardPageItem
    readonly property alias hardwarePageView: hardwarePageItem
    readonly property alias processesPageView: processesPageItem
    readonly property alias optimizerPageView: optimizerPageItem
    readonly property alias automationPageView: automationPageItem
    readonly property alias gamingPageView: gamingPageItem
    readonly property alias launcherWindowView: launcherWindowItem

    readonly property int titlebarHeight: titleBar.titlebarHeight
    readonly property bool reducedMotion: Theme.reducedMotion
    readonly property real workspaceHorizontalPad: width < 1100 ? Theme.space4 : Theme.space6

    readonly property string currentRouteId: activeNavigation ? activeNavigation.currentRouteId : "dashboard"
    readonly property string currentRouteTitle: activeNavigation ? activeNavigation.currentTitle : "Dashboard"
    readonly property string currentRouteSubtitle: activeNavigation
        ? activeNavigation.currentSubtitle
        : "Application shell ready"
    readonly property string currentRouteIcon: activeNavigation ? activeNavigation.currentIconName : "layout-dashboard"

    property int commandPaletteTriggerCount: 0

    // Synchronize Theme.reducedMotion with AppController.reducedMotion (DESIGN_SYSTEM.md §7).
    Binding {
        target: Theme
        property: "reducedMotion"
        value: root.activeAppController ? root.activeAppController.reducedMotion : false
        when: root.activeAppController !== null
    }

    function triggerCommandPalette() {
        commandPaletteTriggerCount += 1
        if (root.activeLauncherViewModel) {
            root.activeLauncherViewModel.toggleLauncher()
            return
        }
        shellToast.title = "Command Palette"
        shellToast.detail = "App Launcher service is unavailable in isolated shell preview."
        shellToast.variant = "info"
        shellToast.open = true
    }

    function syncTitlebarHitRegions() {
        titleBar.syncHitRegions()
    }

    onWidthChanged: syncTitlebarHitRegions()
    onHeightChanged: syncTitlebarHitRegions()
    onVisibilityChanged: syncTitlebarHitRegions()
    Component.onCompleted: syncTitlebarHitRegions()

    onClosing: function(closeEvent) {
        if (root.activeAppController && root.activeAppController.shouldHideOnClose()) {
            closeEvent.accepted = false
            root.hide()
        }
    }

    // Local in-window Command Palette shortcut (DESIGN_SYSTEM.md §7)
    Shortcut {
        sequence: "Ctrl+K"
        context: Qt.WindowShortcut
        onActivated: root.triggerCommandPalette()
    }

    // Top: 38px DWM-integrated CustomTitleBar
    CustomTitleBar {
        id: titleBar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        dwmTitlebar: root.activeDwmTitlebar
        targetWindow: root
        hitTestRoot: root.contentItem
        title: root.title
        onCommandPaletteRequested: root.triggerCommandPalette()
    }

    // Bottom: 28px StatusBar
    StatusBar {
        id: statusBar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
    }

    // Middle body: Collapsible LccSidebarNav + centered Workspace Canvas (maxWidth 1440px)
    Item {
        id: shellBody
        anchors.top: titleBar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: statusBar.top

        LccSidebarNav {
            id: sidebarNav
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            navigation: root.activeNavigation
            windowWidth: root.width
        }

        Item {
            id: workspaceContainer
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.left: sidebarNav.right
            anchors.right: parent.right
            clip: true

            // Audit Log route uses full-height split layout so LccDataTable virtualizes cleanly.
            Item {
                id: auditWorkspace
                visible: root.currentRouteId === "audit"
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.topMargin: Theme.space6
                anchors.bottomMargin: Theme.space5
                width: Math.min(1440, Math.max(0, workspaceContainer.width - root.workspaceHorizontalPad * 2))

                Item {
                    id: auditRouteHeader
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    implicitHeight: Math.max(auditRouteHeaderText.implicitHeight, auditRouteBadge.implicitHeight)

                    Column {
                        id: auditRouteHeaderText
                        anchors.left: parent.left
                        anchors.right: auditRouteBadge.left
                        anchors.rightMargin: Theme.space3
                        spacing: Theme.space1

                        Text {
                            width: parent.width
                            text: root.currentRouteTitle
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typePageTitle
                            font.weight: Theme.typePageTitleWeight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Theme.typePageTitleLineHeight
                            elide: Text.ElideRight
                        }

                        Text {
                            width: parent.width
                            text: root.currentRouteSubtitle
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeBody
                            font.weight: Theme.typeBodyWeight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Theme.typeBodyLineHeight
                            wrapMode: Text.WordWrap
                        }
                    }

                    LccBadge {
                        id: auditRouteBadge
                        anchors.right: parent.right
                        anchors.top: parent.top
                        text: "Verified Rollback"
                        variant: "info"
                    }
                }

                AuditPage {
                    id: auditPageItem
                    anchors.top: auditRouteHeader.bottom
                    anchors.topMargin: Theme.space4
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    auditViewModel: root.activeAuditViewModel
                }
            }

            // Process Manager route uses full-height split layout so ListView virtualizes cleanly.
            Item {
                id: processesWorkspace
                visible: root.currentRouteId === "processes"
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.topMargin: Theme.space6
                anchors.bottomMargin: Theme.space5
                width: Math.min(1440, Math.max(0, workspaceContainer.width - root.workspaceHorizontalPad * 2))

                Item {
                    id: processesRouteHeader
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    implicitHeight: Math.max(processesRouteHeaderText.implicitHeight, processesRouteBadge.implicitHeight)

                    Column {
                        id: processesRouteHeaderText
                        anchors.left: parent.left
                        anchors.right: processesRouteBadge.left
                        anchors.rightMargin: Theme.space3
                        spacing: Theme.space1

                        Text {
                            width: parent.width
                            text: root.currentRouteTitle
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typePageTitle
                            font.weight: Theme.typePageTitleWeight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Theme.typePageTitleLineHeight
                            elide: Text.ElideRight
                        }

                        Text {
                            width: parent.width
                            text: root.currentRouteSubtitle
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeBody
                            font.weight: Theme.typeBodyWeight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Theme.typeBodyLineHeight
                            wrapMode: Text.WordWrap
                        }
                    }

                    LccBadge {
                        id: processesRouteBadge
                        anchors.right: parent.right
                        anchors.top: parent.top
                        text: "Live 1 Hz"
                        variant: "ok"
                        showDot: true
                    }
                }

                ProcessesPage {
                    id: processesPageItem
                    anchors.top: processesRouteHeader.bottom
                    anchors.topMargin: Theme.space4
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    processViewModel: root.activeProcessViewModel
                }
            }

            // Optimizer route hosts unified 5-tab OptimizerPage (LCC-020).
            Item {
                id: optimizerWorkspace
                visible: root.currentRouteId === "optimizer"
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.topMargin: Theme.space6
                anchors.bottomMargin: Theme.space5
                width: Math.min(1440, Math.max(0, workspaceContainer.width - root.workspaceHorizontalPad * 2))

                Item {
                    id: optimizerRouteHeader
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    implicitHeight: Math.max(optimizerRouteHeaderText.implicitHeight, optimizerRouteBadge.implicitHeight)

                    Column {
                        id: optimizerRouteHeaderText
                        anchors.left: parent.left
                        anchors.right: optimizerRouteBadge.left
                        anchors.rightMargin: Theme.space3
                        spacing: Theme.space1

                        Text {
                            width: parent.width
                            text: root.currentRouteTitle
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typePageTitle
                            font.weight: Theme.typePageTitleWeight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Theme.typePageTitleLineHeight
                            elide: Text.ElideRight
                        }

                        Text {
                            width: parent.width
                            text: root.currentRouteSubtitle
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeBody
                            font.weight: Theme.typeBodyWeight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Theme.typeBodyLineHeight
                            wrapMode: Text.WordWrap
                        }
                    }

                    LccBadge {
                        id: optimizerRouteBadge
                        anchors.right: parent.right
                        anchors.top: parent.top
                        text: "Optimizer Hub"
                        variant: "info"
                    }
                }

                OptimizerPage {
                    id: optimizerPageItem
                    anchors.top: optimizerRouteHeader.bottom
                    anchors.topMargin: Theme.space4
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    optimizerViewModel: root.activeOptimizerViewModel
                    startupViewModel: root.activeStartupViewModel
                    cleanerViewModel: root.activeCleanerViewModel
                    storageViewModel: root.activeStorageAnalyzerViewModel
                }
            }

            // Automation route hosts AutomationPage (Profiles CRUD, Rule Builder, Live Console — LCC-024).
            Item {
                id: automationWorkspace
                visible: root.currentRouteId === "automation"
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.topMargin: Theme.space6
                anchors.bottomMargin: Theme.space5
                width: Math.min(1440, Math.max(0, workspaceContainer.width - root.workspaceHorizontalPad * 2))

                Item {
                    id: automationRouteHeader
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    implicitHeight: Math.max(automationRouteHeaderText.implicitHeight, automationRouteBadge.implicitHeight)

                    Column {
                        id: automationRouteHeaderText
                        anchors.left: parent.left
                        anchors.right: automationRouteBadge.left
                        anchors.rightMargin: Theme.space3
                        spacing: Theme.space1

                        Text {
                            width: parent.width
                            text: root.currentRouteTitle
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typePageTitle
                            font.weight: Theme.typePageTitleWeight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Theme.typePageTitleLineHeight
                            elide: Text.ElideRight
                        }

                        Text {
                            width: parent.width
                            text: root.currentRouteSubtitle
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeBody
                            font.weight: Theme.typeBodyWeight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Theme.typeBodyLineHeight
                            wrapMode: Text.WordWrap
                        }
                    }

                    LccBadge {
                        id: automationRouteBadge
                        anchors.right: parent.right
                        anchors.top: parent.top
                        text: (root.activeAutomationViewModel && root.activeAutomationViewModel.engineRunning)
                            ? "Engine Active"
                            : "Automation"
                        variant: (root.activeAutomationViewModel && root.activeAutomationViewModel.engineRunning)
                            ? "ok"
                            : "info"
                        showDot: root.activeAutomationViewModel !== null && root.activeAutomationViewModel.engineRunning
                    }
                }

                AutomationPage {
                    id: automationPageItem
                    anchors.top: automationRouteHeader.bottom
                    anchors.topMargin: Theme.space4
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    automationViewModel: root.activeAutomationViewModel
                }
            }

            // Gaming Hub route uses full-height workspace for library, profile editor, HUD & session analytics (LCC-027).
            Item {
                id: gamingWorkspace
                visible: root.currentRouteId === "gaming"
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.topMargin: Theme.space6
                anchors.bottomMargin: Theme.space5
                width: Math.min(1440, Math.max(0, workspaceContainer.width - root.workspaceHorizontalPad * 2))

                Item {
                    id: gamingRouteHeader
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    implicitHeight: Math.max(gamingRouteHeaderText.implicitHeight, gamingRouteBadge.implicitHeight)

                    Column {
                        id: gamingRouteHeaderText
                        anchors.left: parent.left
                        anchors.right: gamingRouteBadge.left
                        anchors.rightMargin: Theme.space3
                        spacing: Theme.space1

                        Text {
                            width: parent.width
                            text: root.currentRouteTitle
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typePageTitle
                            font.weight: Theme.typePageTitleWeight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Theme.typePageTitleLineHeight
                            elide: Text.ElideRight
                        }

                        Text {
                            width: parent.width
                            text: root.currentRouteSubtitle
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeBody
                            font.weight: Theme.typeBodyWeight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Theme.typeBodyLineHeight
                            wrapMode: Text.WordWrap
                        }
                    }

                    LccBadge {
                        id: gamingRouteBadge
                        anchors.right: parent.right
                        anchors.top: parent.top
                        text: (root.activeGamingViewModel && root.activeGamingViewModel.profileActive)
                            ? "Profile Active"
                            : "Gaming Hub"
                        variant: (root.activeGamingViewModel && root.activeGamingViewModel.profileActive)
                            ? "ok"
                            : "info"
                        showDot: root.activeGamingViewModel !== null && root.activeGamingViewModel.profileActive
                    }
                }

                GamingPage {
                    id: gamingPageItem
                    anchors.top: gamingRouteHeader.bottom
                    anchors.topMargin: Theme.space4
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    gamingViewModel: root.activeGamingViewModel
                }
            }

            Flickable {
                id: workspaceScroll
                visible: root.currentRouteId !== "audit"
                    && root.currentRouteId !== "processes"
                    && root.currentRouteId !== "optimizer"
                    && root.currentRouteId !== "automation"
                    && root.currentRouteId !== "gaming"
                anchors.fill: parent
                clip: true
                contentWidth: width
                contentHeight: Math.max(height, workspaceFrame.implicitHeight + Theme.space6 * 2)
                boundsBehavior: Flickable.StopAtBounds

                Column {
                    id: workspaceFrame
                    x: Math.round((workspaceScroll.width - width) / 2)
                    y: Theme.space6
                    width: Math.min(1440, Math.max(0, workspaceScroll.width - root.workspaceHorizontalPad * 2))
                    spacing: Theme.space5

                    // Route Header
                    Item {
                        width: parent.width
                        implicitHeight: Math.max(routeHeaderText.implicitHeight, phaseBadge.implicitHeight)

                        Column {
                            id: routeHeaderText
                            anchors.left: parent.left
                            anchors.right: phaseBadge.left
                            anchors.rightMargin: Theme.space3
                            spacing: Theme.space1

                            Text {
                                width: parent.width
                                text: root.currentRouteTitle
                                color: Theme.textPrimary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.typePageTitle
                                font.weight: Theme.typePageTitleWeight
                                lineHeightMode: Text.FixedHeight
                                lineHeight: Theme.typePageTitleLineHeight
                                elide: Text.ElideRight
                            }

                            Text {
                                width: parent.width
                                text: root.currentRouteSubtitle
                                color: Theme.textSecondary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.typeBody
                                font.weight: Theme.typeBodyWeight
                                lineHeightMode: Text.FixedHeight
                                lineHeight: Theme.typeBodyLineHeight
                                wrapMode: Text.WordWrap
                            }
                        }

                        LccBadge {
                            id: phaseBadge
                            anchors.right: parent.right
                            anchors.top: parent.top
                            text: {
                                if (root.currentRouteId === "dashboard") {
                                    return "Live 1 Hz"
                                }
                                if (root.currentRouteId === "hardware") {
                                    return "Standard User"
                                }
                                if (root.currentRouteId === "launcher") {
                                    return (root.activeLauncherViewModel && root.activeLauncherViewModel.indexedCount > 0)
                                        ? (root.activeLauncherViewModel.indexedCount + " Indexed")
                                        : "Command Palette"
                                }
                                if (root.currentRouteId === "settings") {
                                    return "Launcher & Prefs"
                                }
                                return "Shell Preview"
                            }
                            variant: {
                                if (root.currentRouteId === "dashboard" || root.currentRouteId === "launcher") {
                                    return "ok"
                                }
                                if (root.currentRouteId === "hardware" || root.currentRouteId === "settings") {
                                    return "info"
                                }
                                return "neutral"
                            }
                            showDot: root.currentRouteId === "dashboard"
                        }
                    }

                    DashboardPage {
                        id: dashboardPageItem
                        visible: root.currentRouteId === "dashboard"
                        width: parent.width
                        dashboardViewModel: root.activeDashboardViewModel
                    }

                    HardwarePage {
                        id: hardwarePageItem
                        visible: root.currentRouteId === "hardware"
                        width: parent.width
                        hardwareViewModel: root.activeHardwareViewModel
                    }

                    Column {
                        id: launcherRouteView
                        visible: root.currentRouteId === "launcher"
                        width: parent.width
                        spacing: Theme.space4

                        LccCard {
                            width: parent.width
                            cardPadding: Theme.space4

                            Column {
                                id: inlineSearchColumn
                                width: parent.width
                                spacing: Theme.space3

                                property var inlineResults: []

                                function refreshInlineSearch() {
                                    if (!root.activeLauncherViewModel || launcherInlineSearch.text.trim().length === 0) {
                                        inlineResults = []
                                        return
                                    }
                                    inlineResults = root.activeLauncherViewModel.quickSearch(launcherInlineSearch.text, 8)
                                }

                                RowLayout {
                                    width: inlineSearchColumn.width
                                    spacing: Theme.space3

                                    LccInput {
                                        id: launcherInlineSearch
                                        Layout.fillWidth: true
                                        placeholderText: "Search indexed apps, files, and commands..."
                                        onTextChanged: inlineSearchColumn.refreshInlineSearch()
                                    }

                                    LccButton {
                                        text: "Open Command Palette (Ctrl+K)"
                                        size: "sm"
                                        variant: "primary"
                                        iconName: "command"
                                        enabled: root.activeLauncherViewModel !== null
                                        onClicked: root.triggerCommandPalette()
                                    }
                                }

                                Column {
                                    id: inlineResultsList
                                    visible: inlineSearchColumn.inlineResults.length > 0
                                    width: inlineSearchColumn.width
                                    spacing: Theme.space2

                                    Repeater {
                                        model: inlineSearchColumn.inlineResults

                                        delegate: Rectangle {
                                            id: inlineRow
                                            required property var modelData

                                            width: inlineResultsList.width
                                            height: 48
                                            radius: Theme.radiusSm
                                            color: Theme.bgSidebar
                                            border.width: root.hairlineWidth
                                            border.color: Theme.borderSubtle

                                            RowLayout {
                                                anchors.fill: parent
                                                anchors.leftMargin: Theme.space3
                                                anchors.rightMargin: Theme.space3
                                                spacing: Theme.space3

                                                LccIcon {
                                                    name: inlineRow.modelData.lucideIcon || "command"
                                                    iconSize: 16
                                                    color: Theme.textSecondary
                                                }

                                                Column {
                                                    Layout.fillWidth: true
                                                    spacing: 1

                                                    Text {
                                                        width: parent.width
                                                        text: inlineRow.modelData.title
                                                        color: Theme.textPrimary
                                                        font.family: Theme.fontUi
                                                        font.pixelSize: Theme.typeBody
                                                        font.weight: Theme.typeBodyMediumWeight
                                                        elide: Text.ElideRight
                                                    }

                                                    Text {
                                                        width: parent.width
                                                        visible: inlineRow.modelData.subtitle.length > 0
                                                        text: inlineRow.modelData.subtitle
                                                        color: Theme.textSecondary
                                                        font.family: Theme.fontUi
                                                        font.pixelSize: Theme.typeCaption
                                                        elide: Text.ElideMiddle
                                                    }
                                                }

                                                LccBadge {
                                                    text: inlineRow.modelData.kindLabel
                                                    variant: "neutral"
                                                }

                                                LccButton {
                                                    text: "Launch"
                                                    size: "sm"
                                                    variant: "secondary"
                                                    iconName: "play"
                                                    onClicked: {
                                                        if (root.activeLauncherViewModel) {
                                                            root.activeLauncherViewModel.executeItemById(inlineRow.modelData.id, false)
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }

                                Text {
                                    visible: launcherInlineSearch.text.trim().length > 0 && inlineSearchColumn.inlineResults.length === 0
                                    text: "No indexed apps or commands match \"" + launcherInlineSearch.text.trim() + "\"."
                                    color: Theme.textMuted
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.typeCaption
                                }
                            }
                        }

                        CustomCommandsSection {
                            width: parent.width
                            launcherViewModel: root.activeLauncherViewModel
                        }
                    }

                    CustomCommandsSection {
                        id: settingsCustomCommands
                        visible: root.currentRouteId === "settings"
                        width: parent.width
                        launcherViewModel: root.activeLauncherViewModel
                    }

                    // Clean route placeholder card for any unmapped future route
                    LccCard {
                        id: placeholderCard
                        visible: root.currentRouteId !== "dashboard"
                            && root.currentRouteId !== "hardware"
                            && root.currentRouteId !== "launcher"
                            && root.currentRouteId !== "settings"
                        width: parent.width

                        LccEmptyState {
                            width: parent.width
                            iconName: root.currentRouteIcon
                            title: root.currentRouteTitle + " Module"
                            description: "This module's backend service and live view are scheduled for an upcoming phase. Navigation and shell layout are active."
                        }
                    }
                }
            }
        }
    }

    // Global modal confirmation dialog driven by ConfirmDialogBridge (TASKS.md LCC-008)
    LccConfirmDialog {
        id: globalConfirmDialog
        parent: root.contentItem
        title: root.activeConfirmDialogBridge ? root.activeConfirmDialogBridge.title : ""
        description: root.activeConfirmDialogBridge ? root.activeConfirmDialogBridge.description : ""
        riskLevel: root.activeConfirmDialogBridge ? root.activeConfirmDialogBridge.riskLevel : "safe"
        requiresElevation: root.activeConfirmDialogBridge ? root.activeConfirmDialogBridge.requiresElevation : false
        reversible: root.activeConfirmDialogBridge ? root.activeConfirmDialogBridge.reversible : true
        requireIrreversibleAck: root.activeConfirmDialogBridge ? root.activeConfirmDialogBridge.requireIrreversibleAck : false
        irreversibleAckText: root.activeConfirmDialogBridge
            ? root.activeConfirmDialogBridge.irreversibleAckText
            : "I understand this action cannot be undone."
        targetSummary: root.activeConfirmDialogBridge ? root.activeConfirmDialogBridge.targetSummary : ""
        diffItems: root.activeConfirmDialogBridge ? root.activeConfirmDialogBridge.diffItems : []
        confirmText: root.activeConfirmDialogBridge ? root.activeConfirmDialogBridge.confirmText : "Confirm"
        cancelText: root.activeConfirmDialogBridge ? root.activeConfirmDialogBridge.cancelText : "Cancel"
        busy: root.activeConfirmDialogBridge ? root.activeConfirmDialogBridge.busy : false

        onConfirmed: {
            if (root.activeConfirmDialogBridge) {
                root.activeConfirmDialogBridge.accept()
            }
        }
        onCancelled: {
            if (root.activeConfirmDialogBridge) {
                root.activeConfirmDialogBridge.reject()
            }
        }
    }

    Connections {
        target: root.activeConfirmDialogBridge
        enabled: root.activeConfirmDialogBridge !== null

        function onDialogStateChanged() {
            if (!root.activeConfirmDialogBridge) {
                return
            }
            if (root.activeConfirmDialogBridge.open) {
                if (!globalConfirmDialog.opened && !globalConfirmDialog.visible) {
                    globalConfirmDialog.open()
                }
            } else {
                if (globalConfirmDialog.opened || globalConfirmDialog.visible) {
                    globalConfirmDialog.close()
                }
            }
        }
    }

    // Pre-warmed floating Command Palette window (LCC-022; < 50 ms open latency)
    LauncherWindow {
        id: launcherWindowItem
        anchorWindow: root
        launcherViewModel: root.activeLauncherViewModel
    }

    // Non-blocking shell notification toast (used by Ctrl+K fallback)
    LccToast {
        id: shellToast
        anchors.right: parent.right
        anchors.bottom: statusBar.top
        anchors.rightMargin: Theme.space4
        anchors.bottomMargin: Theme.space4
        open: false
        durationMs: 3000
    }
}
