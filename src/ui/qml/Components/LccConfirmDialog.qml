pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Templates as T
import LegionControlCenter.DesignSystem

/// Reusable modal confirmation dialog with risk level, UAC indicator, Diff-Preview
/// (Target, Old -> New), irreversible-action confirmation checkbox, strict keyboard
/// focus trap, safe initial focus (Cancel), and Escape cancellation (DESIGN_SYSTEM.md §8,
/// SECURITY.md §4).
///
/// Security boundary: Presentation-only. Emits `confirmed()` or `cancelled()` to the
/// caller; never executes privileged operations or bypasses ActionCoordinator / helper.
T.Popup {
    id: root

    property string title: ""
    property string description: ""
    property string riskLevel: "safe" // "safe" | "caution" | "destructive"
    property bool requiresElevation: false
    property bool reversible: true
    property bool requireIrreversibleAck: false
    property string irreversibleAckText: "I understand this action cannot be undone."
    property string targetSummary: ""
    property var diffItems: [] // Array of { target: string, oldValue: string, newValue: string }
    property string confirmText: "Confirm"
    property string cancelText: "Cancel"
    property bool busy: false
    property string accessibleName: ""
    property string accessibleDescription: ""

    signal confirmed()
    signal cancelled()

    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)
    readonly property bool needsAck: !reversible || requireIrreversibleAck
    readonly property bool isDangerous: riskLevel === "destructive" || needsAck
    readonly property bool ackChecked: ackCheckControl.checked
    readonly property bool canConfirm: !busy && (!needsAck || ackChecked)
    readonly property int diffCount: (diffItems && diffItems.length !== undefined) ? diffItems.length : 0

    readonly property string riskBadgeVariant: {
        if (riskLevel === "destructive") {
            return "danger"
        }
        if (riskLevel === "caution") {
            return "warn"
        }
        return "ok"
    }

    readonly property string riskBadgeLabel: {
        if (riskLevel === "destructive") {
            return "Destructive"
        }
        if (riskLevel === "caution") {
            return "Caution"
        }
        return "Safe"
    }

    readonly property string riskIconName: {
        if (riskLevel === "destructive") {
            return "circle-exclamation-point"
        }
        if (riskLevel === "caution") {
            return "triangle-exclamation-point"
        }
        return "shield-check"
    }

    readonly property color riskAccentColor: {
        if (riskLevel === "destructive") {
            return Theme.statusDanger
        }
        if (riskLevel === "caution") {
            return Theme.statusWarn
        }
        return Theme.statusOk
    }

    readonly property color riskBgColor: {
        if (riskLevel === "destructive") {
            return Theme.statusDangerBg
        }
        if (riskLevel === "caution") {
            return Theme.statusWarnBg
        }
        return Theme.statusOkBg
    }

    readonly property color riskBorderColor: {
        if (riskLevel === "destructive") {
            return Theme.statusDangerBorder
        }
        if (riskLevel === "caution") {
            return Theme.statusWarnBorder
        }
        return Theme.statusOkBorder
    }

    // Read-only introspection properties for deterministic focus/UI testing
    readonly property bool cancelHasFocus: cancelButton.activeFocus
    readonly property bool confirmHasFocus: confirmButton.activeFocus
    readonly property bool ackHasFocus: ackCheckControl.activeFocus
    readonly property bool closeHasFocus: closeIconButton.activeFocus

    property bool _resultEmitted: false
    property Item _previousFocusItem: null

    function cancel() {
        if (!root.opened && !root.visible) {
            return
        }
        if (!_resultEmitted) {
            _resultEmitted = true
            root.cancelled()
        }
        root.close()
    }

    function confirm() {
        if (!root.opened || !root.canConfirm) {
            return
        }
        if (!_resultEmitted) {
            _resultEmitted = true
            root.confirmed()
        }
        root.close()
    }

    function _focusRing() {
        let items = []
        if (cancelButton.enabled && cancelButton.visible) {
            items.push(cancelButton)
        }
        if (confirmButton.enabled && confirmButton.visible) {
            items.push(confirmButton)
        }
        if (closeIconButton.enabled && closeIconButton.visible) {
            items.push(closeIconButton)
        }
        if (root.needsAck && ackCheckControl.enabled && ackCheckControl.visible) {
            items.push(ackCheckControl)
        }
        return items
    }

    function _focusNext(backward) {
        const ring = _focusRing()
        if (ring.length === 0) {
            return
        }
        let idx = -1
        for (let i = 0; i < ring.length; ++i) {
            if (ring[i].activeFocus) {
                idx = i
                break
            }
        }
        let targetIdx = 0
        if (idx >= 0) {
            targetIdx = backward
                ? ((idx - 1 + ring.length) % ring.length)
                : ((idx + 1) % ring.length)
        } else {
            targetIdx = backward ? (ring.length - 1) : 0
        }
        ring[targetIdx].forceActiveFocus(backward ? Qt.BacktabFocusReason : Qt.TabFocusReason)
    }

    anchors.centerIn: T.Overlay.overlay
    modal: true
    dim: true
    focus: true
    padding: 0
    closePolicy: T.Popup.CloseOnEscape

    readonly property real _overlayWidth: T.Overlay.overlay ? T.Overlay.overlay.width : (parent ? parent.width : 640)
    readonly property real _overlayHeight: T.Overlay.overlay ? T.Overlay.overlay.height : (parent ? parent.height : 560)

    width: Math.min(520, Math.max(360, _overlayWidth - Theme.space8))
    height: Math.min(
        headerSection.implicitHeight + bodyColumn.implicitHeight + footerSection.implicitHeight + Theme.space5 + Theme.space4 * 2,
        Math.max(240, _overlayHeight - Theme.space8)
    )

    enter: Transition {
        NumberAnimation {
            property: "opacity"
            from: 0.0
            to: 1.0
            duration: Theme.motionNormal
            easing.type: Easing.OutCubic
        }
    }
    exit: Transition {
        NumberAnimation {
            property: "opacity"
            from: 1.0
            to: 0.0
            duration: Theme.motionFast
            easing.type: Easing.OutCubic
        }
    }

    T.Overlay.modal: Rectangle {
        color: Qt.rgba(Theme.bgCanvas.r, Theme.bgCanvas.g, Theme.bgCanvas.b, 0.72)
    }

    onAboutToShow: {
        _resultEmitted = false
        ackCheckControl.checked = false
        const win = root.parent ? root.parent.Window.window : null
        _previousFocusItem = win ? win.activeFocusItem : null
    }

    onOpened: {
        // Initial focus always lands on the safe action (Cancel).
        cancelButton.forceActiveFocus(Qt.TabFocusReason)
    }

    onClosed: {
        if (!_resultEmitted) {
            _resultEmitted = true
            root.cancelled()
        }
        if (_previousFocusItem && _previousFocusItem.visible && _previousFocusItem.enabled) {
            _previousFocusItem.forceActiveFocus(Qt.OtherFocusReason)
        }
        _previousFocusItem = null
    }

    background: Rectangle {
        radius: Theme.radiusLg
        color: Theme.bgSurfaceElevated
        border.width: root.hairlineWidth
        border.color: Theme.borderDefault
    }

    contentItem: FocusScope {
        id: dialogScope
        focus: true
        implicitWidth: root.width
        implicitHeight: root.height

        Accessible.role: Accessible.Dialog
        Accessible.name: root.accessibleName.length > 0 ? root.accessibleName : root.title
        Accessible.description: root.accessibleDescription.length > 0 ? root.accessibleDescription : root.description

        // Strict focus trap and Escape / Enter safety handling
        Keys.onPressed: function(event) {
            if (event.key === Qt.Key_Escape) {
                event.accepted = true
                root.cancel()
                return
            }
            if (event.key === Qt.Key_Tab) {
                event.accepted = true
                root._focusNext((event.modifiers & Qt.ShiftModifier) !== 0)
                return
            }
            if (event.key === Qt.Key_Backtab) {
                event.accepted = true
                root._focusNext(true)
                return
            }
            // Enter on dialog scope must never accidentally confirm a dangerous action.
            if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                if (root.isDangerous && !confirmButton.activeFocus) {
                    event.accepted = true
                }
            }
        }

        // Header section
        Item {
            id: headerSection
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.topMargin: Theme.space5
            anchors.leftMargin: Theme.space5
            anchors.rightMargin: Theme.space5
            implicitHeight: Math.max(riskIconBox.height, headerTextColumn.implicitHeight, closeIconButton.height)

            Rectangle {
                id: riskIconBox
                width: 32
                height: 32
                radius: Theme.radiusSm
                color: root.riskBgColor
                border.width: root.hairlineWidth
                border.color: root.riskBorderColor
                anchors.left: parent.left
                anchors.top: parent.top

                LccIcon {
                    anchors.centerIn: parent
                    name: root.riskIconName
                    iconSize: 16
                    color: root.riskAccentColor
                    Accessible.ignored: true
                }
            }

            Column {
                id: headerTextColumn
                anchors.left: riskIconBox.right
                anchors.leftMargin: Theme.space3
                anchors.right: closeIconButton.left
                anchors.rightMargin: Theme.space2
                anchors.top: parent.top
                spacing: Theme.space2

                Text {
                    id: titleText
                    width: parent.width
                    text: root.title
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.typeSectionTitle
                    font.weight: Theme.typeSectionTitleWeight
                    lineHeightMode: Text.FixedHeight
                    lineHeight: Theme.typeSectionTitleLineHeight
                    wrapMode: Text.WordWrap
                }

                Flow {
                    width: parent.width
                    spacing: Theme.space2

                    LccBadge {
                        id: riskBadge
                        text: root.riskBadgeLabel
                        variant: root.riskBadgeVariant
                        showDot: true
                    }

                    Rectangle {
                        id: uacBadge
                        visible: root.requiresElevation
                        implicitWidth: uacRow.implicitWidth + Theme.space2 * 2
                        implicitHeight: Math.max(20, uacRow.implicitHeight + Theme.space1 * 2)
                        radius: Theme.radiusXs
                        color: Theme.statusWarnBg
                        border.width: root.hairlineWidth
                        border.color: Theme.statusWarnBorder

                        Accessible.role: Accessible.StaticText
                        Accessible.name: "Administrator privileges (UAC) required"

                        Row {
                            id: uacRow
                            anchors.centerIn: parent
                            spacing: Theme.space1

                            LccIcon {
                                name: "shield-exclamation-point"
                                iconSize: 12
                                color: Theme.statusWarn
                                anchors.verticalCenter: parent.verticalCenter
                                Accessible.ignored: true
                            }

                            Text {
                                text: "UAC Required"
                                color: Theme.statusWarn
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.typeMicro
                                font.weight: Theme.typeMicroWeight
                                lineHeightMode: Text.FixedHeight
                                lineHeight: Theme.typeMicroLineHeight
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }
                    }

                    LccBadge {
                        id: irreversibleBadge
                        visible: !root.reversible
                        text: "Irreversible"
                        variant: "danger"
                    }
                }
            }

            LccButton {
                id: closeIconButton
                anchors.right: parent.right
                anchors.top: parent.top
                variant: "ghost"
                size: "sm"
                iconName: "x"
                enabled: !root.busy
                accessibleDescription: "Cancel and close dialog"
                onClicked: root.cancel()

                Keys.onTabPressed: function(event) {
                    event.accepted = true
                    root._focusNext((event.modifiers & Qt.ShiftModifier) !== 0)
                }
                Keys.onBacktabPressed: function(event) {
                    event.accepted = true
                    root._focusNext(true)
                }
                Keys.onEscapePressed: function(event) {
                    event.accepted = true
                    root.cancel()
                }
            }
        }

        // Scrollable body (description, target, Diff-Preview, irreversible checkbox)
        Flickable {
            id: bodyScroll
            anchors.top: headerSection.bottom
            anchors.topMargin: Theme.space4
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: footerDivider.top
            anchors.leftMargin: Theme.space5
            anchors.rightMargin: Theme.space5
            anchors.bottomMargin: Theme.space4
            contentWidth: width
            contentHeight: bodyColumn.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            Column {
                id: bodyColumn
                width: bodyScroll.width
                spacing: Theme.space3

                Text {
                    id: descriptionText
                    visible: root.description.length > 0
                    width: parent.width
                    text: root.description
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.typeBody
                    font.weight: Theme.typeBodyWeight
                    lineHeightMode: Text.FixedHeight
                    lineHeight: Theme.typeBodyLineHeight
                    wrapMode: Text.WordWrap
                }

                // Optional top-level target summary
                Rectangle {
                    id: targetBox
                    visible: root.targetSummary.length > 0
                    width: parent.width
                    implicitHeight: targetCol.implicitHeight + Theme.space3 * 2
                    radius: Theme.radiusSm
                    color: Theme.bgInput
                    border.width: root.hairlineWidth
                    border.color: Theme.borderSubtle

                    Column {
                        id: targetCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.space3
                        spacing: Theme.space1

                        Text {
                            text: "Target"
                            color: Theme.textMuted
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeCaption
                            font.weight: Theme.weightMedium
                        }

                        Text {
                            width: parent.width
                            text: root.targetSummary
                            color: Theme.textPrimary
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.typeMonoData
                            font.weight: Theme.typeMonoDataWeight
                            font.features: Theme.tnumFeatures
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Theme.typeMonoDataLineHeight
                            wrapMode: Text.WrapAnywhere
                        }
                    }
                }

                // Diff-Preview section (Target, Old -> New)
                Rectangle {
                    id: diffContainer
                    visible: root.diffCount > 0
                    width: parent.width
                    implicitHeight: diffColumn.implicitHeight
                    radius: Theme.radiusSm
                    color: Theme.bgInput
                    border.width: root.hairlineWidth
                    border.color: Theme.borderDefault
                    clip: true

                    Column {
                        id: diffColumn
                        width: parent.width
                        spacing: 0

                        // Diff header strip
                        Rectangle {
                            width: parent.width
                            height: 28
                            color: Theme.bgSidebar

                            Text {
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.space3
                                anchors.verticalCenter: parent.verticalCenter
                                text: "Changes Preview (" + root.diffCount + ")"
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
                            model: root.diffItems

                            delegate: Item {
                                id: diffRow
                                required property int index
                                required property var modelData

                                readonly property string itemTarget: (modelData && modelData.target !== undefined)
                                    ? String(modelData.target) : ""
                                readonly property string itemOld: (modelData && modelData.oldValue !== undefined)
                                    ? String(modelData.oldValue) : ""
                                readonly property string itemNew: (modelData && modelData.newValue !== undefined)
                                    ? String(modelData.newValue) : ""

                                width: diffColumn.width
                                implicitHeight: diffEntryCol.implicitHeight + Theme.space2 * 2

                                Column {
                                    id: diffEntryCol
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.margins: Theme.space2
                                    anchors.leftMargin: Theme.space3
                                    anchors.rightMargin: Theme.space3
                                    spacing: Theme.space1

                                    Text {
                                        width: parent.width
                                        text: diffRow.itemTarget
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
                                            text: diffRow.itemOld.length > 0 ? diffRow.itemOld : "(none)"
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
                                            text: diffRow.itemNew.length > 0 ? diffRow.itemNew : "(removed)"
                                            color: root.riskLevel === "destructive"
                                                ? Theme.statusDanger
                                                : Theme.statusInfo
                                            font.family: Theme.fontMono
                                            font.pixelSize: Theme.typeMonoData
                                            font.features: Theme.tnumFeatures
                                        }
                                    }
                                }

                                Rectangle {
                                    visible: diffRow.index < root.diffCount - 1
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

                // Mandatory irreversible-action checkbox
                T.Control {
                    id: ackCheckControl
                    visible: root.needsAck
                    width: parent.width
                    implicitHeight: Math.max(24, ackRow.implicitHeight + Theme.space2)
                    hoverEnabled: true
                    enabled: !root.busy
                    activeFocusOnTab: visible && enabled
                    focusPolicy: Qt.TabFocus

                    property bool checked: false

                    function toggleChecked() {
                        if (!enabled) {
                            return
                        }
                        checked = !checked
                    }

                    Accessible.role: Accessible.CheckBox
                    Accessible.checked: ackCheckControl.checked
                    Accessible.name: root.irreversibleAckText
                    Accessible.onToggleAction: ackCheckControl.toggleChecked()

                    Keys.onPressed: function(event) {
                        if (event.key === Qt.Key_Tab) {
                            event.accepted = true
                            root._focusNext((event.modifiers & Qt.ShiftModifier) !== 0)
                            return
                        }
                        if (event.key === Qt.Key_Backtab) {
                            event.accepted = true
                            root._focusNext(true)
                            return
                        }
                        if (event.key === Qt.Key_Escape) {
                            event.accepted = true
                            root.cancel()
                            return
                        }
                        if (event.key === Qt.Key_Space && !event.isAutoRepeat) {
                            event.accepted = true
                            ackCheckControl.toggleChecked()
                            return
                        }
                        // Enter on checkbox must NOT trigger confirmation.
                        if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                            event.accepted = true
                        }
                    }

                    contentItem: Row {
                        id: ackRow
                        spacing: Theme.space2

                        Rectangle {
                            id: checkBoxVisual
                            width: 16
                            height: 16
                            radius: Theme.radiusXs
                            anchors.verticalCenter: parent.verticalCenter
                            color: ackCheckControl.checked ? Theme.accentFocus : Theme.bgInput
                            border.width: root.hairlineWidth
                            border.color: {
                                if (ackCheckControl.visualFocus) {
                                    return Theme.accentFocus
                                }
                                if (ackCheckControl.checked) {
                                    return Theme.accentFocus
                                }
                                return ackCheckControl.hovered ? Theme.borderStrong : Theme.borderDefault
                            }

                            Behavior on color {
                                ColorAnimation { duration: Theme.motionFast }
                            }
                            Behavior on border.color {
                                ColorAnimation { duration: Theme.motionFast }
                            }

                            LccIcon {
                                visible: ackCheckControl.checked
                                anchors.centerIn: parent
                                name: "check"
                                iconSize: 12
                                color: Theme.textPrimary
                                Accessible.ignored: true
                            }
                        }

                        Text {
                            width: Math.max(120, ackCheckControl.width - checkBoxVisual.width - Theme.space2)
                            text: root.irreversibleAckText
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeBody
                            font.weight: Theme.typeBodyWeight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Theme.typeBodyLineHeight
                            wrapMode: Text.WordWrap
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        enabled: ackCheckControl.enabled
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            ackCheckControl.forceActiveFocus(Qt.MouseFocusReason)
                            ackCheckControl.toggleChecked()
                        }
                    }
                }
            }
        }

        // Footer divider + Cancel / Confirm buttons
        Rectangle {
            id: footerDivider
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: footerSection.top
            height: root.hairlineWidth
            color: Theme.borderSubtle
        }

        Item {
            id: footerSection
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            implicitHeight: footerRow.implicitHeight + Theme.space4 * 2

            Row {
                id: footerRow
                anchors.right: parent.right
                anchors.rightMargin: Theme.space5
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.space2

                LccButton {
                    id: cancelButton
                    text: root.cancelText
                    variant: "secondary"
                    size: "md"
                    enabled: !root.busy
                    accessibleDescription: "Cancel operation without applying changes"
                    onClicked: root.cancel()

                    Keys.onTabPressed: function(event) {
                        event.accepted = true
                        root._focusNext((event.modifiers & Qt.ShiftModifier) !== 0)
                    }
                    Keys.onBacktabPressed: function(event) {
                        event.accepted = true
                        root._focusNext(true)
                    }
                    Keys.onEscapePressed: function(event) {
                        event.accepted = true
                        root.cancel()
                    }
                }

                LccButton {
                    id: confirmButton
                    text: root.confirmText
                    variant: root.riskLevel === "destructive" ? "danger" : "primary"
                    size: "md"
                    enabled: root.canConfirm
                    loading: root.busy
                    accessibleDescription: root.isDangerous
                        ? "Confirm potentially dangerous operation"
                        : "Confirm operation"
                    onClicked: root.confirm()

                    Keys.onTabPressed: function(event) {
                        event.accepted = true
                        root._focusNext((event.modifiers & Qt.ShiftModifier) !== 0)
                    }
                    Keys.onBacktabPressed: function(event) {
                        event.accepted = true
                        root._focusNext(true)
                    }
                    Keys.onEscapePressed: function(event) {
                        event.accepted = true
                        root.cancel()
                    }
                }
            }
        }
    }
}
