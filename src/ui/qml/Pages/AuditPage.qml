pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Templates as T
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

/// Audit Log & Rollback page (TASKS.md LCC-008, DESIGN_SYSTEM.md §2-§4, §8).
///
/// Features:
/// - Filter bar: Module selector, AuditResult status selector (including Partial Success
///   and System Reboot), search input, and refresh action.
/// - Virtualized LccDataTable displaying chronological audit entries.
/// - Collapsible JSON Diff Drawer with structured Old -> New diff preview, pretty-printed
///   Previous/New JSON payloads, RollbackConflict warning banner, and Rollback button
///   (enabled strictly when `reversible && !rolledBack && !rollbackBusy`).
Item {
    id: root

    property var auditViewModel: null

    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)
    readonly property bool hasSelection: auditViewModel ? auditViewModel.hasSelection : false
    readonly property var selectedEntry: auditViewModel ? auditViewModel.selectedEntry : ({})
    readonly property int selectedEntryId: auditViewModel ? auditViewModel.selectedEntryId : 0
    readonly property bool canRollbackSelected: auditViewModel ? auditViewModel.canRollbackSelected : false
    readonly property bool rollbackBusy: auditViewModel ? auditViewModel.rollbackBusy : false
    readonly property bool loading: auditViewModel ? auditViewModel.loading : false
    readonly property int totalCount: auditViewModel ? auditViewModel.totalCount : 0
    readonly property int filteredCount: auditViewModel ? auditViewModel.filteredCount : 0
    readonly property bool hasPendingConflict: auditViewModel
        ? (auditViewModel.hasPendingConflict && auditViewModel.conflictEntryId === selectedEntryId && selectedEntryId > 0)
        : false
    readonly property string conflictMessage: auditViewModel ? auditViewModel.conflictMessage : ""
    readonly property string lastError: auditViewModel ? auditViewModel.lastError : ""
    readonly property string lastFeedback: auditViewModel ? auditViewModel.lastFeedback : ""
    readonly property string lastFeedbackVariant: auditViewModel ? auditViewModel.lastFeedbackVariant : "info"

    property bool drawerDismissed: false
    readonly property bool drawerOpen: hasSelection && !drawerDismissed
    readonly property int drawerTargetWidth: width < 980 ? Math.min(340, Math.floor(width * 0.44)) : 380

    // Read-only introspection aliases for deterministic QuickTest verification
    readonly property alias table: auditTable
    readonly property alias moduleSelect: moduleFilterSelect
    readonly property alias statusSelect: statusFilterSelect
    readonly property alias searchInput: filterSearchInput
    readonly property alias reloadButton: refreshButton
    readonly property alias toolbarContainer: toolbarCard
    readonly property alias contentSplitArea: splitArea
    readonly property alias rollbackButton: drawerRollbackButton
    readonly property bool rollbackButtonEnabled: drawerRollbackButton.enabled
    readonly property int tableRowCount: auditTable.rows

    readonly property var tableColumns: [
        { title: "Time (UTC)", width: 152, minWidth: 140, mono: true, numeric: true, sortable: true },
        { title: "Module", width: 104, minWidth: 88, secondary: true, sortable: true },
        { title: "Action", width: 156, minWidth: 120, mono: true, sortable: true },
        { title: "Target", stretch: true, minWidth: 150, mono: true, sortable: true },
        { title: "Status", width: 124, minWidth: 108, sortable: true },
        { title: "Rollback", width: 108, minWidth: 96, secondary: true, sortable: true }
    ]

    function syncFilterSelectIndices() {
        if (!auditViewModel) {
            return
        }
        const modVal = auditViewModel.moduleFilter
        const mods = auditViewModel.availableModules
        for (let i = 0; i < mods.length; ++i) {
            if (mods[i].value === modVal) {
                if (moduleFilterSelect.currentIndex !== i) {
                    moduleFilterSelect.currentIndex = i
                }
                break
            }
        }
        const stVal = auditViewModel.statusFilter
        const sts = auditViewModel.availableStatuses
        for (let j = 0; j < sts.length; ++j) {
            if (sts[j].value === stVal) {
                if (statusFilterSelect.currentIndex !== j) {
                    statusFilterSelect.currentIndex = j
                }
                break
            }
        }
    }

    function openDrawerForRow(row) {
        if (!auditViewModel) {
            return
        }
        drawerDismissed = false
        auditViewModel.setSelectedRow(row)
    }

    function closeDrawer() {
        drawerDismissed = true
        if (auditViewModel) {
            auditViewModel.clearSelection()
        }
    }

    implicitWidth: 880
    implicitHeight: 540

    Accessible.role: Accessible.Pane
    Accessible.name: "Audit Log"
    Accessible.description: "Chronological log of system changes with diff preview and rollback controls"

    onAuditViewModelChanged: syncFilterSelectIndices()
    Component.onCompleted: syncFilterSelectIndices()

    Connections {
        target: root.auditViewModel
        enabled: root.auditViewModel !== null

        function onFiltersChanged() {
            root.syncFilterSelectIndices()
        }
        function onEntriesChanged() {
            root.syncFilterSelectIndices()
        }
        function onSelectionChanged() {
            if (root.auditViewModel && auditTable.selectedRow !== root.auditViewModel.selectedRow) {
                auditTable.selectedRow = root.auditViewModel.selectedRow
            }
            if (root.auditViewModel && root.auditViewModel.hasSelection) {
                root.drawerDismissed = false
            }
        }
    }

    Keys.onEscapePressed: function(event) {
        if (root.drawerOpen) {
            event.accepted = true
            root.closeDrawer()
        }
    }

    // Top filter & action bar
    Rectangle {
        id: toolbarCard
        z: 2
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: toolbarFlow.implicitHeight + Theme.space3 * 2
        radius: Theme.radiusMd
        color: Theme.bgSurface
        border.width: root.hairlineWidth
        border.color: Theme.borderDefault

        Flow {
            id: toolbarFlow
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Theme.space3
            spacing: Theme.space2

            LccSelect {
                id: moduleFilterSelect
                width: 168
                model: root.auditViewModel ? root.auditViewModel.availableModules : [{ label: "All Modules", value: "all" }]
                placeholderText: "Module"
                accessibleName: "Filter by module"
                enabled: root.auditViewModel !== null && !root.loading
                onActivated: function(index) {
                    if (root.auditViewModel) {
                        const val = moduleFilterSelect.itemValue(index)
                        root.auditViewModel.setModuleFilter(val !== undefined ? String(val) : "all")
                    }
                }
            }

            LccSelect {
                id: statusFilterSelect
                width: 176
                model: root.auditViewModel ? root.auditViewModel.availableStatuses : [{ label: "All Statuses", value: "all" }]
                placeholderText: "Status"
                accessibleName: "Filter by status"
                enabled: root.auditViewModel !== null && !root.loading
                onActivated: function(index) {
                    if (root.auditViewModel) {
                        const val = statusFilterSelect.itemValue(index)
                        root.auditViewModel.setStatusFilter(val !== undefined ? String(val) : "all")
                    }
                }
            }

            LccInput {
                id: filterSearchInput
                width: 220
                iconName: "search"
                placeholderText: "Search action or target..."
                accessibleName: "Search audit entries"
                enabled: root.auditViewModel !== null
                text: root.auditViewModel ? root.auditViewModel.searchQuery : ""
                onTextEdited: {
                    if (root.auditViewModel) {
                        root.auditViewModel.setSearchQuery(text)
                    }
                }
            }

            LccButton {
                id: clearFiltersButton
                visible: root.auditViewModel !== null && (
                    root.auditViewModel.moduleFilter !== "all"
                    || root.auditViewModel.statusFilter !== "all"
                    || root.auditViewModel.searchQuery.length > 0
                )
                text: "Reset"
                variant: "ghost"
                size: "md"
                iconName: "x"
                accessibleDescription: "Clear all audit log filters"
                onClicked: {
                    if (root.auditViewModel) {
                        root.auditViewModel.clearFilters()
                    }
                }
            }

            LccButton {
                id: refreshButton
                text: "Refresh"
                variant: "secondary"
                size: "md"
                iconName: "refresh-cw"
                loading: root.loading
                enabled: root.auditViewModel !== null
                accessibleDescription: "Reload audit log entries from local database"
                onClicked: {
                    if (root.auditViewModel) {
                        root.auditViewModel.refresh()
                    }
                }
            }

            Item {
                width: Math.max(120, countText.implicitWidth + Theme.space2)
                height: 32

                Text {
                    id: countText
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.space1
                    text: root.filteredCount === root.totalCount
                        ? (root.totalCount + (root.totalCount === 1 ? " entry" : " entries"))
                        : (root.filteredCount + " of " + root.totalCount + " entries")
                    color: Theme.textSecondary
                    font.family: Theme.fontMono
                    font.pixelSize: Theme.typeCaption
                    font.weight: Theme.typeCaptionWeight
                    font.features: Theme.tnumFeatures
                }
            }
        }
    }

    // Inline feedback / error banner (optional, non-blocking)
    Rectangle {
        id: feedbackBanner
        visible: root.lastFeedback.length > 0 || root.lastError.length > 0
        anchors.top: toolbarCard.bottom
        anchors.topMargin: visible ? Theme.space3 : 0
        anchors.left: parent.left
        anchors.right: parent.right
        height: visible ? (feedbackRow.implicitHeight + Theme.space2 * 2) : 0
        radius: Theme.radiusSm
        color: {
            const v = root.lastError.length > 0 ? "danger" : root.lastFeedbackVariant
            if (v === "ok") {
                return Theme.statusOkBg
            }
            if (v === "warn") {
                return Theme.statusWarnBg
            }
            if (v === "danger") {
                return Theme.statusDangerBg
            }
            return Theme.bgSurface
        }
        border.width: root.hairlineWidth
        border.color: {
            const v = root.lastError.length > 0 ? "danger" : root.lastFeedbackVariant
            if (v === "ok") {
                return Theme.statusOkBorder
            }
            if (v === "warn") {
                return Theme.statusWarnBorder
            }
            if (v === "danger") {
                return Theme.statusDangerBorder
            }
            return Theme.borderDefault
        }

        Row {
            id: feedbackRow
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.leftMargin: Theme.space3
            anchors.rightMargin: Theme.space3
            spacing: Theme.space2

            LccIcon {
                readonly property string effectiveVariant: root.lastError.length > 0 ? "danger" : root.lastFeedbackVariant
                name: {
                    if (effectiveVariant === "ok") {
                        return "circle-check"
                    }
                    if (effectiveVariant === "warn") {
                        return "triangle-exclamation-point"
                    }
                    if (effectiveVariant === "danger") {
                        return "circle-exclamation-point"
                    }
                    return "info"
                }
                iconSize: 16
                color: {
                    if (effectiveVariant === "ok") {
                        return Theme.statusOk
                    }
                    if (effectiveVariant === "warn") {
                        return Theme.statusWarn
                    }
                    if (effectiveVariant === "danger") {
                        return Theme.statusDanger
                    }
                    return Theme.statusInfo
                }
                anchors.verticalCenter: parent.verticalCenter
                Accessible.ignored: true
            }

            Text {
                width: Math.max(120, feedbackRow.width - 24)
                text: root.lastError.length > 0 ? root.lastError : root.lastFeedback
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeCaption
                font.weight: Theme.weightMedium
                lineHeightMode: Text.FixedHeight
                lineHeight: Theme.typeCaptionLineHeight
                wrapMode: Text.WordWrap
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    // Main split workspace: Virtualized LccDataTable + Collapsible JSON Diff Drawer
    Item {
        id: splitArea
        z: 1
        anchors.top: feedbackBanner.visible ? feedbackBanner.bottom : toolbarCard.bottom
        anchors.topMargin: Theme.space3
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom

        LccDataTable {
            id: auditTable
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.right: diffDrawer.visible ? diffDrawer.left : parent.right
            anchors.rightMargin: diffDrawer.visible ? Theme.space3 : 0
            model: root.auditViewModel ? root.auditViewModel.tableModel : null
            columns: root.tableColumns
            loading: root.loading
            loadingText: "Loading audit history..."
            emptyTitle: root.totalCount === 0 ? "No audit entries yet" : "No matching audit entries"
            emptyDescription: root.totalCount === 0
                ? "System modifications executed through Legion Control Center will appear here with diff history and rollback controls."
                : "Adjust the module, status, or search filter to view recorded entries."
            emptyIconName: "scroll-text"
            emptyActionText: root.totalCount > 0 ? "Reset Filters" : ""
            accessibleName: "Audit Log Table"
            accessibleDescription: "Chronological list of audited system actions"

            onRowClicked: function(row) {
                root.openDrawerForRow(row)
            }
            onRowActivated: function(row) {
                root.openDrawerForRow(row)
            }
            onSelectedRowChanged: {
                if (root.auditViewModel && auditTable.selectedRow !== root.auditViewModel.selectedRow) {
                    if (auditTable.selectedRow >= 0) {
                        root.drawerDismissed = false
                    }
                    root.auditViewModel.setSelectedRow(auditTable.selectedRow)
                }
            }
            onSortRequested: function(column, order) {
                if (root.auditViewModel) {
                    root.auditViewModel.sortByColumn(column, order)
                }
            }
            onEmptyActionClicked: {
                if (root.auditViewModel) {
                    root.auditViewModel.clearFilters()
                }
            }
        }

        // JSON Diff & Rollback Inspector Drawer
        Rectangle {
            id: diffDrawer
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.right: parent.right
            width: root.drawerOpen ? root.drawerTargetWidth : 0
            visible: width > 0
            clip: true
            radius: Theme.radiusMd
            color: Theme.bgSurface
            border.width: root.hairlineWidth
            border.color: Theme.borderDefault

            Behavior on width {
                NumberAnimation {
                    duration: Theme.motionLayout
                    easing.type: Easing.OutCubic
                }
            }

            Accessible.role: Accessible.Pane
            Accessible.name: "Audit Entry Diff Inspector"

            // Drawer Header
            Item {
                id: drawerHeader
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.margins: Theme.space4
                implicitHeight: Math.max(drawerTitleCol.implicitHeight, drawerCloseButton.height)

                Column {
                    id: drawerTitleCol
                    anchors.left: parent.left
                    anchors.right: drawerCloseButton.left
                    anchors.rightMargin: Theme.space2
                    spacing: Theme.space2

                    Text {
                        width: parent.width
                        text: root.selectedEntry.action !== undefined ? String(root.selectedEntry.action) : "Entry Details"
                        color: Theme.textPrimary
                        font.family: Theme.fontMono
                        font.pixelSize: Theme.typeSectionTitle
                        font.weight: Theme.typeSectionTitleWeight
                        lineHeightMode: Text.FixedHeight
                        lineHeight: Theme.typeSectionTitleLineHeight
                        elide: Text.ElideRight
                    }

                    Flow {
                        width: parent.width
                        spacing: Theme.space1

                        LccBadge {
                            text: root.selectedEntry.statusLabel !== undefined ? String(root.selectedEntry.statusLabel) : ""
                            variant: root.selectedEntry.statusVariant !== undefined ? String(root.selectedEntry.statusVariant) : "neutral"
                            showDot: true
                        }

                        LccBadge {
                            visible: Boolean(root.selectedEntry.elevated)
                            text: "UAC"
                            variant: "warn"
                        }

                        LccBadge {
                            visible: Boolean(root.selectedEntry.rolledBack)
                            text: "Rolled Back"
                            variant: "info"
                        }

                        LccBadge {
                            visible: !Boolean(root.selectedEntry.reversible) && !Boolean(root.selectedEntry.rolledBack)
                            text: "Irreversible"
                            variant: "neutral"
                        }
                    }
                }

                LccButton {
                    id: drawerCloseButton
                    anchors.right: parent.right
                    anchors.top: parent.top
                    variant: "ghost"
                    size: "sm"
                    iconName: "x"
                    accessibleDescription: "Close diff inspector drawer"
                    onClicked: root.closeDrawer()
                }
            }

            Rectangle {
                id: drawerHeaderDivider
                anchors.top: drawerHeader.bottom
                anchors.topMargin: Theme.space3
                anchors.left: parent.left
                anchors.right: parent.right
                height: root.hairlineWidth
                color: Theme.borderSubtle
            }

            // Scrollable Drawer Body
            Flickable {
                id: drawerBodyScroll
                anchors.top: drawerHeaderDivider.bottom
                anchors.bottom: drawerFooterDivider.top
                anchors.left: parent.left
                anchors.right: parent.right
                contentWidth: width
                contentHeight: drawerBodyCol.implicitHeight + Theme.space4 * 2
                clip: true
                boundsBehavior: Flickable.StopAtBounds

                Column {
                    id: drawerBodyCol
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.margins: Theme.space4
                    spacing: Theme.space3

                    // Metadata strip
                    Rectangle {
                        width: parent.width
                        implicitHeight: metaCol.implicitHeight + Theme.space3 * 2
                        radius: Theme.radiusSm
                        color: Theme.bgInput
                        border.width: root.hairlineWidth
                        border.color: Theme.borderSubtle

                        Column {
                            id: metaCol
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: Theme.space3
                            spacing: Theme.space2

                            Row {
                                width: parent.width
                                spacing: Theme.space3

                                Column {
                                    width: Math.floor((parent.width - Theme.space3) * 0.4)
                                    spacing: 2

                                    Text {
                                        text: "Entry ID"
                                        color: Theme.textMuted
                                        font.family: Theme.fontUi
                                        font.pixelSize: Theme.typeCaption
                                    }
                                    Text {
                                        text: "#" + root.selectedEntryId
                                        color: Theme.textPrimary
                                        font.family: Theme.fontMono
                                        font.pixelSize: Theme.typeMonoData
                                        font.features: Theme.tnumFeatures
                                    }
                                }

                                Column {
                                    width: Math.floor((parent.width - Theme.space3) * 0.6)
                                    spacing: 2

                                    Text {
                                        text: "Timestamp (UTC)"
                                        color: Theme.textMuted
                                        font.family: Theme.fontUi
                                        font.pixelSize: Theme.typeCaption
                                    }
                                    Text {
                                        text: root.selectedEntry.timestamp !== undefined ? String(root.selectedEntry.timestamp) : "--"
                                        color: Theme.textPrimary
                                        font.family: Theme.fontMono
                                        font.pixelSize: Theme.typeMonoData
                                        font.features: Theme.tnumFeatures
                                    }
                                }
                            }

                            Column {
                                width: parent.width
                                spacing: 2

                                Text {
                                    text: "Module"
                                    color: Theme.textMuted
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.typeCaption
                                }
                                Text {
                                    width: parent.width
                                    text: root.selectedEntry.module !== undefined ? String(root.selectedEntry.module) : ""
                                    color: Theme.textPrimary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.typeBody
                                    elide: Text.ElideRight
                                }
                            }

                            Column {
                                width: parent.width
                                spacing: 2

                                Text {
                                    text: "Target"
                                    color: Theme.textMuted
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.typeCaption
                                }
                                Text {
                                    width: parent.width
                                    text: root.selectedEntry.target !== undefined ? String(root.selectedEntry.target) : ""
                                    color: Theme.textPrimary
                                    font.family: Theme.fontMono
                                    font.pixelSize: Theme.typeMonoData
                                    font.features: Theme.tnumFeatures
                                    wrapMode: Text.WrapAnywhere
                                }
                            }
                        }
                    }

                    // Recorded error / partial_success / system_reboot summary
                    Rectangle {
                        visible: root.selectedEntry.errorMessage !== undefined && String(root.selectedEntry.errorMessage).length > 0
                        width: parent.width
                        implicitHeight: entryErrCol.implicitHeight + Theme.space3 * 2
                        radius: Theme.radiusSm
                        color: root.selectedEntry.status === "failed" ? Theme.statusDangerBg : Theme.statusWarnBg
                        border.width: root.hairlineWidth
                        border.color: root.selectedEntry.status === "failed" ? Theme.statusDangerBorder : Theme.statusWarnBorder

                        Column {
                            id: entryErrCol
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: Theme.space3
                            spacing: Theme.space1

                            Text {
                                text: "Status Detail"
                                color: root.selectedEntry.status === "failed" ? Theme.statusDanger : Theme.statusWarn
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.typeCaption
                                font.weight: Theme.weightSemiBold
                            }
                            Text {
                                width: parent.width
                                text: root.selectedEntry.errorMessage !== undefined ? String(root.selectedEntry.errorMessage) : ""
                                color: Theme.textPrimary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.typeCaption
                                lineHeightMode: Text.FixedHeight
                                lineHeight: Theme.typeCaptionLineHeight
                                wrapMode: Text.WordWrap
                            }
                        }
                    }

                    // RollbackConflict alert card
                    Rectangle {
                        id: conflictAlertCard
                        visible: root.hasPendingConflict
                        width: parent.width
                        implicitHeight: conflictCol.implicitHeight + Theme.space3 * 2
                        radius: Theme.radiusSm
                        color: Theme.statusDangerBg
                        border.width: root.hairlineWidth
                        border.color: Theme.statusDangerBorder

                        Column {
                            id: conflictCol
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: Theme.space3
                            spacing: Theme.space2

                            Row {
                                spacing: Theme.space2

                                LccIcon {
                                    name: "triangle-exclamation-point"
                                    iconSize: 16
                                    color: Theme.statusDanger
                                    anchors.verticalCenter: parent.verticalCenter
                                    Accessible.ignored: true
                                }

                                Text {
                                    text: "Rollback Conflict Detected"
                                    color: Theme.statusDanger
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.typeCaption
                                    font.weight: Theme.weightSemiBold
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                            }

                            Text {
                                width: parent.width
                                text: root.conflictMessage
                                color: Theme.textPrimary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.typeCaption
                                lineHeightMode: Text.FixedHeight
                                lineHeight: Theme.typeCaptionLineHeight
                                wrapMode: Text.WordWrap
                            }

                            Row {
                                spacing: Theme.space2

                                LccButton {
                                    id: inlineOverwriteButton
                                    text: "Overwrite & Rollback"
                                    variant: "danger"
                                    size: "sm"
                                    loading: root.rollbackBusy
                                    enabled: !root.rollbackBusy
                                    onClicked: {
                                        if (root.auditViewModel) {
                                            root.auditViewModel.confirmOverwriteRollback(root.selectedEntryId)
                                        }
                                    }
                                }

                                LccButton {
                                    id: inlineDismissConflictButton
                                    text: "Dismiss"
                                    variant: "secondary"
                                    size: "sm"
                                    enabled: !root.rollbackBusy
                                    onClicked: {
                                        if (root.auditViewModel) {
                                            root.auditViewModel.dismissConflict()
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Structured Diff Preview (Old -> New)
                    Rectangle {
                        id: structuredDiffCard
                        readonly property var items: (root.selectedEntry.diffItems !== undefined) ? root.selectedEntry.diffItems : []
                        visible: items.length > 0
                        width: parent.width
                        implicitHeight: diffListCol.implicitHeight
                        radius: Theme.radiusSm
                        color: Theme.bgInput
                        border.width: root.hairlineWidth
                        border.color: Theme.borderDefault
                        clip: true

                        Column {
                            id: diffListCol
                            width: parent.width
                            spacing: 0

                            Rectangle {
                                width: parent.width
                                height: 28
                                color: Theme.bgSidebar

                                Text {
                                    anchors.left: parent.left
                                    anchors.leftMargin: Theme.space3
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: "State Diff (" + structuredDiffCard.items.length + ")"
                                    color: Theme.textSecondary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.typeCaption
                                    font.weight: Theme.weightMedium
                                }

                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    height: root.hairlineWidth
                                    color: Theme.borderSubtle
                                }
                            }

                            Repeater {
                                model: structuredDiffCard.items

                                delegate: Item {
                                    id: diffItemRow
                                    required property int index
                                    required property var modelData

                                    width: diffListCol.width
                                    implicitHeight: diffItemCol.implicitHeight + Theme.space2 * 2

                                    Column {
                                        id: diffItemCol
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        anchors.margins: Theme.space2
                                        anchors.leftMargin: Theme.space3
                                        anchors.rightMargin: Theme.space3
                                        spacing: Theme.space1

                                        Text {
                                            width: parent.width
                                            text: diffItemRow.modelData.target !== undefined ? String(diffItemRow.modelData.target) : ""
                                            color: Theme.textPrimary
                                            font.family: Theme.fontMono
                                            font.pixelSize: Theme.typeMonoData
                                            font.weight: Theme.weightMedium
                                            font.features: Theme.tnumFeatures
                                            elide: Text.ElideMiddle
                                        }

                                        Flow {
                                            width: parent.width
                                            spacing: Theme.space2

                                            Text {
                                                text: diffItemRow.modelData.oldValue !== undefined ? String(diffItemRow.modelData.oldValue) : "(none)"
                                                color: Theme.textSecondary
                                                font.family: Theme.fontMono
                                                font.pixelSize: Theme.typeMonoData
                                                font.features: Theme.tnumFeatures
                                            }

                                            Text {
                                                text: "\u2192"
                                                color: Theme.textMuted
                                                font.family: Theme.fontMono
                                                font.pixelSize: Theme.typeMonoData
                                            }

                                            Text {
                                                text: diffItemRow.modelData.newValue !== undefined ? String(diffItemRow.modelData.newValue) : "(none)"
                                                color: Theme.statusInfo
                                                font.family: Theme.fontMono
                                                font.pixelSize: Theme.typeMonoData
                                                font.features: Theme.tnumFeatures
                                            }
                                        }
                                    }

                                    Rectangle {
                                        visible: diffItemRow.index < structuredDiffCard.items.length - 1
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        height: root.hairlineWidth
                                        color: Theme.borderSubtle
                                    }
                                }
                            }
                        }
                    }

                    // Pretty-printed Previous State JSON
                    Column {
                        width: parent.width
                        spacing: Theme.space1

                        Text {
                            text: "Previous State (JSON)"
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeCaption
                            font.weight: Theme.weightMedium
                        }

                        Rectangle {
                            width: parent.width
                            implicitHeight: prevJsonText.implicitHeight + Theme.space3 * 2
                            radius: Theme.radiusSm
                            color: Theme.bgInput
                            border.width: root.hairlineWidth
                            border.color: Theme.borderSubtle

                            Text {
                                id: prevJsonText
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: Theme.space3
                                text: root.selectedEntry.previousStatePretty !== undefined
                                    ? String(root.selectedEntry.previousStatePretty)
                                    : "{}"
                                color: Theme.textSecondary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeMonoData
                                font.features: Theme.tnumFeatures
                                lineHeightMode: Text.FixedHeight
                                lineHeight: Theme.typeMonoDataLineHeight
                                wrapMode: Text.WrapAnywhere
                            }
                        }
                    }

                    // Pretty-printed New State JSON
                    Column {
                        width: parent.width
                        spacing: Theme.space1

                        Text {
                            text: "New State (JSON)"
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeCaption
                            font.weight: Theme.weightMedium
                        }

                        Rectangle {
                            width: parent.width
                            implicitHeight: newJsonText.implicitHeight + Theme.space3 * 2
                            radius: Theme.radiusSm
                            color: Theme.bgInput
                            border.width: root.hairlineWidth
                            border.color: Theme.borderSubtle

                            Text {
                                id: newJsonText
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: Theme.space3
                                text: root.selectedEntry.newStatePretty !== undefined
                                    ? String(root.selectedEntry.newStatePretty)
                                    : "{}"
                                color: Theme.textPrimary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.typeMonoData
                                font.features: Theme.tnumFeatures
                                lineHeightMode: Text.FixedHeight
                                lineHeight: Theme.typeMonoDataLineHeight
                                wrapMode: Text.WrapAnywhere
                            }
                        }
                    }
                }
            }

            // Drawer Footer with Rollback button (enabled strictly when reversible && !rolledBack)
            Rectangle {
                id: drawerFooterDivider
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: drawerFooter.top
                height: root.hairlineWidth
                color: Theme.borderSubtle
            }

            Item {
                id: drawerFooter
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 56

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.space4
                    anchors.right: drawerRollbackButton.left
                    anchors.rightMargin: Theme.space2
                    anchors.verticalCenter: parent.verticalCenter
                    text: {
                        if (Boolean(root.selectedEntry.rolledBack)) {
                            return "Already rolled back"
                        }
                        if (!Boolean(root.selectedEntry.reversible)) {
                            return "Not reversible"
                        }
                        return "Verified rollback available"
                    }
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.typeCaption
                    elide: Text.ElideRight
                }

                LccButton {
                    id: drawerRollbackButton
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.space4
                    anchors.verticalCenter: parent.verticalCenter
                    text: "Rollback"
                    variant: "primary"
                    size: "md"
                    iconName: "rotate-ccw"
                    enabled: root.canRollbackSelected
                    loading: root.rollbackBusy
                    accessibleDescription: "Rollback the selected audited change to its previous state"
                    onClicked: {
                        if (root.auditViewModel) {
                            root.auditViewModel.requestRollbackSelected()
                        }
                    }
                }
            }
        }
    }
}
