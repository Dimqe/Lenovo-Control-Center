pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Templates as T
import LegionControlCenter.DesignSystem

FocusScope {
    id: root

    property var model: []
    property int currentIndex: 0
    property string placeholderText: "Select..."
    property string errorText: ""
    property string accessibleName: ""
    property string accessibleDescription: ""

    signal activated(int index)

    readonly property int count: {
        if (!model || typeof model === "string") {
            return 0
        }
        if (typeof model.count === "number") {
            return model.count
        }
        if (model.length !== undefined) {
            return model.length
        }
        return 0
    }

    readonly property string currentText: (currentIndex >= 0 && currentIndex < count)
        ? itemLabel(currentIndex)
        : ""

    readonly property var currentValue: (currentIndex >= 0 && currentIndex < count)
        ? itemValue(currentIndex)
        : undefined

    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)
    readonly property bool hasError: errorText.length > 0
    readonly property bool hovered: trigger.hovered || triggerMouse.containsMouse
    readonly property bool visualFocus: trigger.visualFocus
    readonly property alias popupOpen: popup.opened

    property int highlightedIndex: -1

    function itemLabel(index) {
        if (index < 0 || index >= count) {
            return ""
        }
        var entry = (typeof model.get === "function") ? model.get(index) : model[index]
        if (entry === undefined || entry === null) {
            return ""
        }
        if (typeof entry === "object") {
            if (entry.label !== undefined) {
                return String(entry.label)
            }
            if (entry.text !== undefined) {
                return String(entry.text)
            }
            if (entry.value !== undefined) {
                return String(entry.value)
            }
            return ""
        }
        return String(entry)
    }

    function itemValue(index) {
        if (index < 0 || index >= count) {
            return undefined
        }
        var entry = (typeof model.get === "function") ? model.get(index) : model[index]
        if (entry === undefined || entry === null) {
            return undefined
        }
        if (typeof entry === "object") {
            if (entry.value !== undefined) {
                return entry.value
            }
            return itemLabel(index)
        }
        return entry
    }

    function openPopup() {
        if (!root.enabled || root.count === 0) {
            return
        }
        highlightedIndex = (currentIndex >= 0 && currentIndex < count) ? currentIndex : 0
        popup.open()
        listView.positionViewAtIndex(highlightedIndex, ListView.Contain)
    }

    function selectIndex(index) {
        if (index < 0 || index >= count) {
            return
        }
        currentIndex = index
        activated(index)
    }

    implicitWidth: 220
    implicitHeight: trigger.height + (hasError ? (Theme.space1 + errorLabel.implicitHeight) : 0)
    activeFocusOnTab: enabled

    Accessible.role: Accessible.ComboBox
    Accessible.name: accessibleName.length > 0 ? accessibleName : (currentText.length > 0 ? currentText : placeholderText)
    Accessible.description: accessibleDescription.length > 0 ? accessibleDescription : errorText

    Column {
        id: wrapper
        anchors.fill: parent
        spacing: Theme.space1

        T.Control {
            id: trigger
            width: parent.width
            height: 32
            focus: true
            enabled: root.enabled
            hoverEnabled: true
            activeFocusOnTab: false
            focusPolicy: Qt.TabFocus

            Accessible.role: Accessible.ComboBox
            Accessible.name: root.Accessible.name
            Accessible.description: root.Accessible.description

            Keys.onPressed: function(event) {
                if (!root.enabled) {
                    return
                }
                if (event.key === Qt.Key_Space || event.key === Qt.Key_Return
                        || event.key === Qt.Key_Enter || event.key === Qt.Key_Down
                        || event.key === Qt.Key_Up) {
                    event.accepted = true
                    root.openPopup()
                }
            }

            background: Rectangle {
                id: triggerBg
                radius: Theme.radiusSm
                color: !root.enabled
                    ? Theme.bgInput
                    : (root.hovered || popup.opened ? Theme.bgSurfaceHover : Theme.bgInput)
                border.width: root.hairlineWidth
                border.color: {
                    if (!root.enabled) {
                        return Theme.borderSubtle
                    }
                    if (root.hasError) {
                        return Theme.statusDanger
                    }
                    if (popup.opened || root.hovered) {
                        return Theme.borderStrong
                    }
                    return Theme.borderDefault
                }
                opacity: triggerMouse.pressed && triggerMouse.containsMouse ? 0.92 : 1.0

                Behavior on color {
                    ColorAnimation { duration: Theme.motionFast }
                }
                Behavior on border.color {
                    ColorAnimation { duration: Theme.motionFast }
                }

                Rectangle {
                    anchors.fill: parent
                    radius: triggerBg.radius
                    color: "transparent"
                    border.width: root.hairlineWidth
                    border.color: Theme.accentFocus
                    visible: trigger.visualFocus
                }
            }

            contentItem: Item {
                Text {
                    id: valueText
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.space3
                    anchors.right: chevronIcon.left
                    anchors.rightMargin: Theme.space2
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.currentText.length > 0 ? root.currentText : root.placeholderText
                    color: {
                        if (!root.enabled) {
                            return Theme.textDisabled
                        }
                        return root.currentText.length > 0 ? Theme.textPrimary : Theme.textMuted
                    }
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.typeBody
                    font.weight: Theme.typeBodyWeight
                    elide: Text.ElideRight
                }

                LccIcon {
                    id: chevronIcon
                    name: "chevron-down"
                    iconSize: 16
                    color: root.enabled ? Theme.textSecondary : Theme.textDisabled
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.space3
                    anchors.verticalCenter: parent.verticalCenter
                    rotation: popup.opened ? 180 : 0
                    Accessible.ignored: true

                    Behavior on rotation {
                        NumberAnimation { duration: Theme.motionFast }
                    }
                }
            }

            MouseArea {
                id: triggerMouse
                anchors.fill: parent
                enabled: root.enabled
                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                onClicked: {
                    trigger.forceActiveFocus(Qt.MouseFocusReason)
                    if (popup.opened) {
                        popup.close()
                    } else {
                        root.openPopup()
                    }
                }
            }

            T.Popup {
                id: popup
                parent: trigger
                z: 100
                x: 0
                y: trigger.height + Theme.space1
                width: Math.max(trigger.width, 160)
                height: Math.min(280, listView.contentHeight + Theme.space1 * 2)
                padding: Theme.space1
                modal: false
                focus: true
                closePolicy: T.Popup.CloseOnEscape | T.Popup.CloseOnPressOutsideParent

                T.Overlay.modeless: Item {}

                enter: Transition {
                    NumberAnimation {
                        property: "opacity"
                        from: 0.0
                        to: 1.0
                        duration: Theme.motionFast
                    }
                }

                exit: Transition {
                    NumberAnimation {
                        property: "opacity"
                        from: 1.0
                        to: 0.0
                        duration: Theme.motionFast
                    }
                }

                background: Rectangle {
                    radius: Theme.radiusMd
                    color: Theme.bgSurfaceElevated
                    border.width: root.hairlineWidth
                    border.color: Theme.borderDefault
                }

                contentItem: FocusScope {
                    id: popupFocusScope
                    focus: true

                    Keys.onPressed: function(event) {
                        if (event.key === Qt.Key_Down) {
                            event.accepted = true
                            if (root.count > 0) {
                                root.highlightedIndex = Math.min(root.count - 1, Math.max(0, root.highlightedIndex + 1))
                                listView.positionViewAtIndex(root.highlightedIndex, ListView.Contain)
                            }
                        } else if (event.key === Qt.Key_Up) {
                            event.accepted = true
                            if (root.count > 0) {
                                root.highlightedIndex = Math.max(0, root.highlightedIndex - 1)
                                listView.positionViewAtIndex(root.highlightedIndex, ListView.Contain)
                            }
                        } else if (event.key === Qt.Key_Home) {
                            event.accepted = true
                            if (root.count > 0) {
                                root.highlightedIndex = 0
                                listView.positionViewAtIndex(0, ListView.Contain)
                            }
                        } else if (event.key === Qt.Key_End) {
                            event.accepted = true
                            if (root.count > 0) {
                                root.highlightedIndex = root.count - 1
                                listView.positionViewAtIndex(root.highlightedIndex, ListView.Contain)
                            }
                        } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Space) {
                            event.accepted = true
                            if (root.highlightedIndex >= 0 && root.highlightedIndex < root.count) {
                                root.selectIndex(root.highlightedIndex)
                            }
                            popup.close()
                            trigger.forceActiveFocus(Qt.TabFocusReason)
                        } else if (event.key === Qt.Key_Escape) {
                            event.accepted = true
                            popup.close()
                            trigger.forceActiveFocus(Qt.TabFocusReason)
                        }
                    }

                    ListView {
                        id: listView
                        anchors.fill: parent
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        model: root.count

                        delegate: Item {
                            id: optionDelegate
                            required property int index

                            readonly property bool isSelected: index === root.currentIndex
                            readonly property bool isHighlighted: index === root.highlightedIndex || optionMouse.containsMouse

                            width: listView.width
                            height: 32

                            Rectangle {
                                id: optionBg
                                anchors.fill: parent
                                radius: Theme.radiusXs
                                color: {
                                    if (optionDelegate.isSelected) {
                                        return Theme.accentFocusTint
                                    }
                                    if (optionDelegate.isHighlighted) {
                                        return Theme.bgSurfaceHover
                                    }
                                    return "transparent"
                                }

                                // 2px left accent bar for selected option
                                Rectangle {
                                    visible: optionDelegate.isSelected
                                    width: 2
                                    height: 18
                                    radius: 1
                                    color: Theme.accentFocus
                                    anchors.left: parent.left
                                    anchors.leftMargin: 2
                                    anchors.verticalCenter: parent.verticalCenter
                                }

                                Text {
                                    anchors.left: parent.left
                                    anchors.leftMargin: Theme.space3
                                    anchors.right: checkIcon.left
                                    anchors.rightMargin: Theme.space2
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: root.itemLabel(optionDelegate.index)
                                    color: (optionDelegate.isSelected || optionDelegate.isHighlighted)
                                        ? Theme.textPrimary
                                        : Theme.textSecondary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.typeBody
                                    font.weight: optionDelegate.isSelected ? Theme.typeBodyMediumWeight : Theme.typeBodyWeight
                                    elide: Text.ElideRight
                                }

                                LccIcon {
                                    id: checkIcon
                                    visible: optionDelegate.isSelected
                                    name: "check"
                                    iconSize: 16
                                    color: Theme.accentFocus
                                    anchors.right: parent.right
                                    anchors.rightMargin: Theme.space2
                                    anchors.verticalCenter: parent.verticalCenter
                                    Accessible.ignored: true
                                }
                            }

                            MouseArea {
                                id: optionMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onEntered: root.highlightedIndex = optionDelegate.index
                                onClicked: {
                                    root.selectIndex(optionDelegate.index)
                                    popup.close()
                                    trigger.forceActiveFocus(Qt.MouseFocusReason)
                                }
                            }
                        }
                    }
                }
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
