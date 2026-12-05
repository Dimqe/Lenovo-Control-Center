pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Templates as T
import LegionControlCenter.DesignSystem

/// Reusable virtualized data table built on Qt Quick TableView (DESIGN_SYSTEM.md §8).
///
/// API:
/// - `model`: Any QAbstractTableModel (or TableView-compatible model).
/// - `columns`: Array of column descriptor objects:
///     `{ title, width, minWidth, stretch, align, mono, numeric, secondary, sortable }`
/// - `selectedRow`: Currently selected row index (-1 if none).
/// - `loading`: Displays a loading state overlay and suppresses row interaction.
/// - `emptyTitle` / `emptyDescription` / `emptyIconName` / `emptyActionText`:
///     Forwarded to LccEmptyState when `!loading && rows === 0`.
/// - Signals: `rowClicked(int row)`, `rowActivated(int row)`,
///     `sortRequested(int column, int order)`, `emptyActionClicked()`.
T.Control {
    id: root

    property var model: null
    property var columns: []
    property int selectedRow: -1
    property int sortColumn: -1
    property int sortOrder: Qt.AscendingOrder
    property bool loading: false
    property string loadingText: "Loading..."
    property string emptyTitle: "No data available"
    property string emptyDescription: ""
    property string emptyIconName: "inbox"
    property string emptyActionText: ""
    property string accessibleName: "Data Table"
    property string accessibleDescription: ""

    signal rowClicked(int row)
    signal rowActivated(int row)
    signal sortRequested(int column, int order)
    signal emptyActionClicked()

    readonly property int headerHeight: 34
    readonly property int rowHeight: 36
    readonly property int rows: tableView.rows
    readonly property int columnCount: Math.max(columns ? columns.length : 0, tableView.columns)
    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)
    readonly property real contentY: tableView.contentY
    readonly property real contentHeight: tableView.contentHeight
    readonly property int instantiatedDelegateCount: _delegateCount

    property int hoveredRow: -1
    property int _delegateCount: 0
    property int _layoutRevision: 0

    implicitWidth: 640
    implicitHeight: 320
    padding: 0
    activeFocusOnTab: enabled && !loading
    focusPolicy: Qt.TabFocus

    Accessible.role: Accessible.Table
    Accessible.name: accessibleName
    Accessible.description: accessibleDescription

    function columnSpec(colIndex) {
        if (!columns || colIndex < 0 || colIndex >= columns.length) {
            return null
        }
        return columns[colIndex]
    }

    function columnTitle(colIndex) {
        const spec = columnSpec(colIndex)
        if (spec && spec.title !== undefined) {
            return String(spec.title)
        }
        return "Column " + (colIndex + 1)
    }

    function isColumnMono(colIndex) {
        const spec = columnSpec(colIndex)
        return Boolean(spec && spec.mono)
    }

    function isColumnNumeric(colIndex) {
        const spec = columnSpec(colIndex)
        return Boolean(spec && (spec.numeric || spec.mono))
    }

    function isColumnSecondary(colIndex) {
        const spec = columnSpec(colIndex)
        return Boolean(spec && spec.secondary)
    }

    function isColumnSortable(colIndex) {
        const spec = columnSpec(colIndex)
        return Boolean(spec && spec.sortable)
    }

    function columnAlignment(colIndex) {
        const spec = columnSpec(colIndex)
        if (spec && spec.align === "right") {
            return Text.AlignRight
        }
        if (spec && spec.align === "center") {
            return Text.AlignHCenter
        }
        if (spec && spec.align === "left") {
            return Text.AlignLeft
        }
        if (spec && spec.numeric) {
            return Text.AlignRight
        }
        return Text.AlignLeft
    }

    function resolvedColumnWidth(colIndex) {
        // Touch _layoutRevision so bindings re-evaluate when geometry or columns change.
        const rev = _layoutRevision
        if (rev < 0) {
            return 120
        }
        const totalCols = columnCount
        if (totalCols <= 0) {
            return 120
        }

        const available = Math.max(0, viewportFrame.width)
        let fixedSum = 0
        let stretchCount = 0
        let minWidths = []
        let fixedWidths = []
        let isStretch = []

        for (let i = 0; i < totalCols; ++i) {
            const spec = columnSpec(i)
            const minW = (spec && typeof spec.minWidth === "number" && spec.minWidth > 0) ? spec.minWidth : 80
            const hasExplicitWidth = (spec && typeof spec.width === "number" && spec.width > 0)
            const stretch = Boolean(spec && spec.stretch)
            minWidths.push(minW)
            isStretch.push(stretch)
            if (hasExplicitWidth && !stretch) {
                const w = Math.max(minW, spec.width)
                fixedWidths.push(w)
                fixedSum += w
            } else if (stretch) {
                fixedWidths.push(minW)
                fixedSum += minW
                stretchCount += 1
            } else {
                const defaultW = Math.max(minW, 120)
                fixedWidths.push(defaultW)
                fixedSum += defaultW
            }
        }

        const extra = Math.max(0, available - fixedSum)
        if (stretchCount > 0 && extra > 0) {
            const share = Math.floor(extra / stretchCount)
            const remainder = extra - (share * stretchCount)
            let stretchSeen = 0
            for (let j = 0; j < totalCols; ++j) {
                if (isStretch[j]) {
                    fixedWidths[j] += share + (stretchSeen === stretchCount - 1 ? remainder : 0)
                    stretchSeen += 1
                }
            }
        } else if (stretchCount === 0 && extra > 0 && totalCols > 0) {
            fixedWidths[totalCols - 1] += extra
        }

        if (colIndex >= 0 && colIndex < fixedWidths.length) {
            return Math.max(40, fixedWidths[colIndex])
        }
        return 120
    }

    function refreshLayout() {
        _layoutRevision += 1
        tableView.forceLayout()
    }

    function scrollToRow(rowIndex) {
        if (tableView.rows <= 0) {
            return
        }
        const clamped = Math.max(0, Math.min(tableView.rows - 1, rowIndex))
        tableView.positionViewAtRow(clamped, TableView.Contain)
    }

    function selectRow(rowIndex) {
        if (tableView.rows <= 0) {
            selectedRow = -1
            return
        }
        const clamped = Math.max(0, Math.min(tableView.rows - 1, rowIndex))
        selectedRow = clamped
        scrollToRow(clamped)
    }

    function triggerSort(colIndex) {
        if (!isColumnSortable(colIndex) || !root.enabled || root.loading) {
            return
        }
        if (sortColumn === colIndex) {
            sortOrder = (sortOrder === Qt.AscendingOrder) ? Qt.DescendingOrder : Qt.AscendingOrder
        } else {
            sortColumn = colIndex
            sortOrder = Qt.AscendingOrder
        }
        sortRequested(sortColumn, sortOrder)
    }

    onColumnsChanged: refreshLayout()
    onModelChanged: {
        hoveredRow = -1
        if (selectedRow >= tableView.rows) {
            selectedRow = tableView.rows > 0 ? tableView.rows - 1 : -1
        }
        refreshLayout()
    }

    Keys.onPressed: function(event) {
        if (!root.enabled || root.loading || tableView.rows <= 0) {
            return
        }
        const visiblePage = Math.max(1, Math.floor(tableView.height / root.rowHeight))
        if (event.key === Qt.Key_Down) {
            selectRow(selectedRow < 0 ? 0 : selectedRow + 1)
            event.accepted = true
        } else if (event.key === Qt.Key_Up) {
            selectRow(selectedRow < 0 ? tableView.rows - 1 : selectedRow - 1)
            event.accepted = true
        } else if (event.key === Qt.Key_Home) {
            selectRow(0)
            event.accepted = true
        } else if (event.key === Qt.Key_End) {
            selectRow(tableView.rows - 1)
            event.accepted = true
        } else if (event.key === Qt.Key_PageDown) {
            selectRow(selectedRow < 0 ? 0 : selectedRow + visiblePage)
            event.accepted = true
        } else if (event.key === Qt.Key_PageUp) {
            selectRow(selectedRow < 0 ? 0 : selectedRow - visiblePage)
            event.accepted = true
        } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Space) {
            if (selectedRow >= 0 && selectedRow < tableView.rows) {
                rowActivated(selectedRow)
                event.accepted = true
            }
        }
    }

    contentItem: Rectangle {
        id: frame
        radius: Theme.radiusMd
        color: Theme.bgSurface
        border.width: root.hairlineWidth
        border.color: root.visualFocus ? Theme.accentFocus : Theme.borderDefault
        clip: true

        Behavior on border.color {
            ColorAnimation { duration: Theme.motionFast }
        }

        // Fixed 34px header bar synchronized with TableView horizontal scroll
        Rectangle {
            id: headerBar
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: root.headerHeight
            color: Theme.bgSidebar
            clip: true

            Row {
                id: headerRow
                x: -tableView.contentX
                height: parent.height
                spacing: 0

                Repeater {
                    model: root.columnCount

                    delegate: Item {
                        id: headerCell
                        required property int index

                        readonly property bool sortable: root.isColumnSortable(index)
                        readonly property bool isSorted: root.sortColumn === index
                        readonly property int textAlign: root.columnAlignment(index)
                        readonly property string headerTitle: root.columnTitle(index)

                        width: root.resolvedColumnWidth(index)
                        height: root.headerHeight

                        Accessible.role: Accessible.ColumnHeader
                        Accessible.name: headerTitle

                        Rectangle {
                            anchors.fill: parent
                            color: headerCell.sortable && headerHover.hovered ? Theme.bgSurfaceHover : "transparent"

                            Behavior on color {
                                ColorAnimation { duration: Theme.motionFast }
                            }
                        }

                        HoverHandler {
                            id: headerHover
                            enabled: root.enabled && !root.loading && headerCell.sortable
                            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                        }

                        TapHandler {
                            enabled: root.enabled && !root.loading && headerCell.sortable
                            onTapped: root.triggerSort(headerCell.index)
                        }

                        Item {
                            anchors.fill: parent
                            anchors.leftMargin: Theme.space3
                            anchors.rightMargin: Theme.space3

                            Text {
                                id: headerText
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.left: headerCell.textAlign === Text.AlignRight ? undefined : parent.left
                                anchors.right: headerCell.textAlign === Text.AlignRight
                                    ? (sortIcon.visible ? sortIcon.left : parent.right)
                                    : (sortIcon.visible ? sortIcon.left : parent.right)
                                anchors.rightMargin: sortIcon.visible ? Theme.space1 : 0
                                text: headerCell.headerTitle
                                color: headerCell.isSorted ? Theme.textPrimary : Theme.textSecondary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.typeCaption
                                font.weight: Theme.weightMedium
                                lineHeightMode: Text.FixedHeight
                                lineHeight: Theme.typeCaptionLineHeight
                                horizontalAlignment: headerCell.textAlign
                                elide: Text.ElideRight
                            }

                            LccIcon {
                                id: sortIcon
                                visible: headerCell.sortable && headerCell.isSorted
                                name: root.sortOrder === Qt.AscendingOrder ? "chevron-up" : "chevron-down"
                                iconSize: 12
                                color: Theme.textSecondary
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                Accessible.ignored: true
                            }
                        }
                    }
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: root.hairlineWidth
                color: Theme.borderSubtle
            }
        }

        // Virtualized table body viewport
        Item {
            id: viewportFrame
            anchors.top: headerBar.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            clip: true

            onWidthChanged: root.refreshLayout()

            TableView {
                id: tableView
                anchors.fill: parent
                visible: !root.loading && tableView.rows > 0
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                reuseItems: true
                columnSpacing: 0
                rowSpacing: 0
                model: root.model

                columnWidthProvider: function(col) {
                    return root.resolvedColumnWidth(col)
                }

                rowHeightProvider: function(row) {
                    return root.rowHeight
                }

                onRowsChanged: {
                    if (root.selectedRow >= rows) {
                        root.selectedRow = rows > 0 ? rows - 1 : -1
                    }
                }

                T.ScrollBar.vertical: T.ScrollBar {
                    id: vScrollBar
                    policy: tableView.contentHeight > tableView.height
                        ? T.ScrollBar.AsNeeded
                        : T.ScrollBar.AlwaysOff
                    implicitWidth: 8

                    contentItem: Rectangle {
                        implicitWidth: 6
                        radius: 3
                        color: vScrollBar.pressed
                            ? Theme.textSecondary
                            : (vScrollBar.hovered ? Theme.borderStrong : Theme.borderDefault)
                    }
                }

                T.ScrollBar.horizontal: T.ScrollBar {
                    id: hScrollBar
                    policy: tableView.contentWidth > tableView.width
                        ? T.ScrollBar.AsNeeded
                        : T.ScrollBar.AlwaysOff
                    implicitHeight: 8

                    contentItem: Rectangle {
                        implicitHeight: 6
                        radius: 3
                        color: hScrollBar.pressed
                            ? Theme.textSecondary
                            : (hScrollBar.hovered ? Theme.borderStrong : Theme.borderDefault)
                    }
                }

                delegate: Rectangle {
                    id: cellDelegate

                    required property int row
                    required property int column
                    required property var display

                    readonly property bool isSelected: root.selectedRow === row
                    readonly property bool isHovered: root.hoveredRow === row
                    readonly property bool useMono: root.isColumnMono(column)
                    readonly property bool useTnum: root.isColumnNumeric(column)
                    readonly property bool useSecondary: root.isColumnSecondary(column)
                    readonly property int cellAlign: root.columnAlignment(column)
                    readonly property string cellText: (display !== undefined && display !== null)
                        ? String(display)
                        : ""

                    implicitHeight: root.rowHeight
                    color: {
                        if (isSelected) {
                            return Theme.accentFocusTint
                        }
                        if (isHovered) {
                            return Theme.bgSurfaceHover
                        }
                        return "transparent"
                    }

                    Component.onCompleted: root._delegateCount += 1
                    Component.onDestruction: root._delegateCount -= 1

                    Accessible.role: Accessible.Cell
                    Accessible.name: cellText

                    // Left 2px active selection bar on column 0 (DESIGN_SYSTEM.md §8)
                    Rectangle {
                        visible: cellDelegate.column === 0 && cellDelegate.isSelected
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: 2
                        color: Theme.accentFocus
                    }

                    Text {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: Theme.space3
                        anchors.rightMargin: Theme.space3
                        anchors.verticalCenter: parent.verticalCenter
                        text: cellDelegate.cellText
                        color: {
                            if (!root.enabled) {
                                return Theme.textDisabled
                            }
                            if (cellDelegate.isSelected) {
                                return Theme.textPrimary
                            }
                            return cellDelegate.useSecondary ? Theme.textSecondary : Theme.textPrimary
                        }
                        font.family: cellDelegate.useMono ? Theme.fontMono : Theme.fontUi
                        font.pixelSize: cellDelegate.useMono ? Theme.typeMonoData : Theme.typeBody
                        font.weight: cellDelegate.useMono ? Theme.typeMonoDataWeight : Theme.typeBodyWeight
                        font.features: cellDelegate.useTnum ? Theme.tnumFeatures : ({})
                        lineHeightMode: Text.FixedHeight
                        lineHeight: cellDelegate.useMono ? Theme.typeMonoDataLineHeight : Theme.typeBodyLineHeight
                        horizontalAlignment: cellDelegate.cellAlign
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                    }

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: root.hairlineWidth
                        color: Theme.borderSubtle
                    }

                    HoverHandler {
                        enabled: root.enabled && !root.loading
                        onHoveredChanged: {
                            if (hovered) {
                                root.hoveredRow = cellDelegate.row
                            } else if (root.hoveredRow === cellDelegate.row) {
                                root.hoveredRow = -1
                            }
                        }
                    }

                    TapHandler {
                        enabled: root.enabled && !root.loading
                        onTapped: {
                            root.forceActiveFocus(Qt.MouseFocusReason)
                            root.selectedRow = cellDelegate.row
                            root.rowClicked(cellDelegate.row)
                        }
                        onDoubleTapped: {
                            root.forceActiveFocus(Qt.MouseFocusReason)
                            root.selectedRow = cellDelegate.row
                            root.rowActivated(cellDelegate.row)
                        }
                    }
                }
            }

            // Empty state using existing LccEmptyState component
            LccEmptyState {
                id: emptyState
                anchors.centerIn: parent
                width: Math.min(parent.width, 420)
                visible: !root.loading && tableView.rows === 0
                iconName: root.emptyIconName
                title: root.emptyTitle
                description: root.emptyDescription
                actionText: root.emptyActionText
                onActionClicked: root.emptyActionClicked()
            }

            // Loading state overlay
            Item {
                id: loadingOverlay
                anchors.fill: parent
                visible: root.loading

                Accessible.role: Accessible.StaticText
                Accessible.name: root.loadingText

                Row {
                    anchors.centerIn: parent
                    spacing: Theme.space2

                    LccIcon {
                        id: loadingIcon
                        name: "loader-circle"
                        iconSize: 16
                        color: Theme.textSecondary
                        anchors.verticalCenter: parent.verticalCenter
                        Accessible.ignored: true

                        RotationAnimator on rotation {
                            running: root.loading && root.visible && !Theme.reducedMotion
                            from: 0
                            to: 360
                            duration: 900
                            loops: Animation.Infinite
                        }

                        Connections {
                            target: Theme
                            function onReducedMotionChanged() {
                                if (Theme.reducedMotion) {
                                    loadingIcon.rotation = 0
                                }
                            }
                        }
                    }

                    Text {
                        text: root.loadingText
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeBody
                        font.weight: Theme.typeBodyWeight
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
            }
        }
    }
}
