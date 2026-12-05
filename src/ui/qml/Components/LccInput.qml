import QtQuick
import QtQuick.Templates as T
import LegionControlCenter.DesignSystem

FocusScope {
    id: root

    property alias text: field.text
    property string placeholderText: ""
    property string iconName: ""
    property string errorText: ""
    property alias readOnly: field.readOnly
    property alias echoMode: field.echoMode
    property alias validator: field.validator
    property alias maximumLength: field.maximumLength
    property alias inputMethodHints: field.inputMethodHints
    property alias selectByMouse: field.selectByMouse
    property string accessibleName: ""
    property string accessibleDescription: ""

    signal accepted()
    signal editingFinished()
    signal textEdited()

    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)
    readonly property bool hasError: errorText.length > 0
    readonly property bool hovered: root.enabled && hoverHandler.hovered
    readonly property bool inputActiveFocus: field.activeFocus
    readonly property bool visualFocus: field.activeFocus && (
        field.focusReason === Qt.TabFocusReason
        || field.focusReason === Qt.BacktabFocusReason
        || field.focusReason === Qt.ShortcutFocusReason
    )

    implicitWidth: 240
    implicitHeight: inputBox.height + (hasError ? (Theme.space1 + errorLabel.implicitHeight) : 0)
    activeFocusOnTab: enabled

    Accessible.role: Accessible.EditableText
    Accessible.name: accessibleName.length > 0 ? accessibleName : placeholderText
    Accessible.description: accessibleDescription.length > 0 ? accessibleDescription : errorText

    function clear() {
        field.clear()
    }

    function selectAll() {
        field.selectAll()
    }

    Column {
        id: wrapper
        anchors.fill: parent
        spacing: Theme.space1

        Rectangle {
            id: inputBox
            width: parent.width
            height: 32
            radius: Theme.radiusSm
            color: root.enabled ? (root.hovered && !root.inputActiveFocus ? Theme.bgSurfaceHover : Theme.bgInput) : Theme.bgInput
            border.width: root.hairlineWidth
            border.color: {
                if (!root.enabled) {
                    return Theme.borderSubtle
                }
                if (root.hasError) {
                    return Theme.statusDanger
                }
                if (root.visualFocus) {
                    return Theme.accentFocus
                }
                if (root.inputActiveFocus || root.hovered) {
                    return Theme.borderStrong
                }
                return Theme.borderDefault
            }

            Behavior on color {
                ColorAnimation { duration: Theme.motionFast }
            }
            Behavior on border.color {
                ColorAnimation { duration: Theme.motionFast }
            }

            HoverHandler {
                id: hoverHandler
                enabled: root.enabled
                cursorShape: root.enabled ? Qt.IBeamCursor : Qt.ArrowCursor
            }

            LccIcon {
                id: leadingIcon
                visible: root.iconName.length > 0
                name: root.iconName
                iconSize: 16
                color: !root.enabled
                    ? Theme.textDisabled
                    : (root.inputActiveFocus ? Theme.textSecondary : Theme.textMuted)
                anchors.left: parent.left
                anchors.leftMargin: Theme.space3
                anchors.verticalCenter: parent.verticalCenter
                Accessible.ignored: true
            }

            Text {
                id: placeholderLabel
                visible: field.text.length === 0 && field.preeditText.length === 0
                text: root.placeholderText
                color: root.enabled ? Theme.textMuted : Theme.textDisabled
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeBody
                font.weight: Theme.typeBodyWeight
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
                anchors.left: parent.left
                anchors.leftMargin: field.leftPadding
                anchors.right: parent.right
                anchors.rightMargin: field.rightPadding
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                Accessible.ignored: true
            }

            T.TextField {
                id: field
                focus: true
                enabled: root.enabled
                activeFocusOnTab: false
                anchors.fill: parent
                leftPadding: root.iconName.length > 0 ? (Theme.space3 + 16 + Theme.space2) : Theme.space3
                rightPadding: Theme.space3
                topPadding: 0
                bottomPadding: 0
                verticalAlignment: TextInput.AlignVCenter
                selectByMouse: true
                color: root.enabled ? Theme.textPrimary : Theme.textDisabled
                selectionColor: Theme.accentFocusTint
                selectedTextColor: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.typeBody
                font.weight: Theme.typeBodyWeight
                background: Item {}

                Accessible.role: Accessible.EditableText
                Accessible.name: root.Accessible.name
                Accessible.description: root.Accessible.description

                onAccepted: root.accepted()
                onEditingFinished: root.editingFinished()
                onTextEdited: root.textEdited()
            }

            // Keyboard-only focus ring (1px solid Theme.accentFocus)
            Rectangle {
                anchors.fill: parent
                radius: inputBox.radius
                color: "transparent"
                border.width: root.hairlineWidth
                border.color: Theme.accentFocus
                visible: root.visualFocus
            }
        }

        Text {
            id: errorLabel
            visible: root.hasError
            width: parent.width
            text: root.errorText
            color: Theme.statusDanger
            font.family: Theme.fontUi
            font.pixelSize: Theme.typeCaption
            font.weight: Theme.typeCaptionWeight
            lineHeightMode: Text.FixedHeight
            lineHeight: Theme.typeCaptionLineHeight
            wrapMode: Text.WordWrap
        }
    }
}
