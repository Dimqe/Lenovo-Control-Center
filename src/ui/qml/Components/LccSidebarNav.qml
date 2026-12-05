pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Templates as T
import LegionControlCenter.DesignSystem

/// Collapsible left navigation sidebar (220px expanded / 56px collapsed, auto-collapsing
/// below 1120px window width) driven directly by Layer 2 NavigationController
/// (DESIGN_SYSTEM.md §4, §8).
Rectangle {
    id: root

    property var navigation: null
    property real windowWidth: 1200
    property bool userCollapsed: false
    property string accessibleName: "Main Navigation"

    signal routeSelected(string routeId)

    readonly property int expandedWidth: 220
    readonly property int collapsedWidth: 56
    readonly property int autoCollapseThreshold: 1120
    readonly property bool autoCollapsed: windowWidth > 0 && windowWidth < autoCollapseThreshold
    readonly property bool collapsed: autoCollapsed || userCollapsed
    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)

    readonly property var primaryRoutes: (navigation && navigation.primaryRoutes) ? navigation.primaryRoutes : []
    readonly property var footerRoutes: (navigation && navigation.footerRoutes) ? navigation.footerRoutes : []
    readonly property string currentRouteId: (navigation && navigation.currentRouteId) ? navigation.currentRouteId : ""
    readonly property int currentIndex: (navigation && navigation.currentIndex !== undefined) ? navigation.currentIndex : -1
    readonly property int totalRouteCount: primaryRoutes.length + footerRoutes.length

    function activateRoute(routeId) {
        if (!navigation || !routeId) {
            return
        }
        if (navigation.navigateTo(routeId)) {
            routeSelected(routeId)
        }
    }

    function navigateByDelta(delta) {
        if (!navigation || totalRouteCount <= 0) {
            return
        }
        if (navigation.navigateRelative(delta, false)) {
            routeSelected(navigation.currentRouteId)
            focusRouteAtIndex(navigation.currentIndex)
        }
    }

    function navigateToBoundary(toEnd) {
        if (!navigation || totalRouteCount <= 0) {
            return
        }
        const target = toEnd ? (totalRouteCount - 1) : 0
        if (navigation.navigateToIndex(target)) {
            routeSelected(navigation.currentRouteId)
            focusRouteAtIndex(target)
        }
    }

    function focusRouteAtIndex(flatIndex) {
        if (flatIndex < 0) {
            return
        }
        if (flatIndex < primaryRepeater.count) {
            const item = primaryRepeater.itemAt(flatIndex)
            if (item) {
                item.forceActiveFocus(Qt.TabFocusReason)
            }
            return
        }
        const footerIdx = flatIndex - primaryRepeater.count
        if (footerIdx >= 0 && footerIdx < footerRepeater.count) {
            const fItem = footerRepeater.itemAt(footerIdx)
            if (fItem) {
                fItem.forceActiveFocus(Qt.TabFocusReason)
            }
        }
    }

    implicitWidth: collapsed ? collapsedWidth : expandedWidth
    width: implicitWidth
    color: Theme.bgSidebar
    clip: true

    Behavior on implicitWidth {
        NumberAnimation {
            duration: Theme.motionLayout
            easing.type: Easing.OutCubic
        }
    }

    Accessible.role: Accessible.List
    Accessible.name: accessibleName

    // Top collapse toggle row
    Item {
        id: headerBar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 40

        Text {
            visible: !root.collapsed
            anchors.left: parent.left
            anchors.leftMargin: Theme.space3
            anchors.verticalCenter: parent.verticalCenter
            text: "NAVIGATION"
            color: Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.typeMicro
            font.weight: Theme.typeMicroWeight
            font.letterSpacing: 0.6
        }

        T.Control {
            id: collapseToggle
            width: 28
            height: 28
            anchors.verticalCenter: parent.verticalCenter
            anchors.right: root.collapsed ? undefined : parent.right
            anchors.rightMargin: root.collapsed ? 0 : Theme.space2
            anchors.horizontalCenter: root.collapsed ? parent.horizontalCenter : undefined
            enabled: !root.autoCollapsed
            hoverEnabled: true
            activeFocusOnTab: enabled
            focusPolicy: Qt.TabFocus

            Accessible.role: Accessible.Button
            Accessible.name: root.collapsed ? "Expand navigation sidebar" : "Collapse navigation sidebar"
            Accessible.onPressAction: {
                if (!root.autoCollapsed) {
                    root.userCollapsed = !root.userCollapsed
                }
            }

            Keys.onPressed: function(event) {
                if (!enabled || event.isAutoRepeat) {
                    return
                }
                if (event.key === Qt.Key_Space || event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                    event.accepted = true
                    root.userCollapsed = !root.userCollapsed
                }
            }

            background: Rectangle {
                radius: Theme.radiusSm
                color: collapseToggle.enabled && collapseToggle.hovered ? Theme.bgSurfaceHover : "transparent"
                border.width: collapseToggle.visualFocus ? root.hairlineWidth : 0
                border.color: collapseToggle.visualFocus ? Theme.accentFocus : "transparent"

                Behavior on color {
                    ColorAnimation { duration: Theme.motionFast }
                }
            }

            contentItem: Item {
                LccIcon {
                    anchors.centerIn: parent
                    name: "panel-left"
                    iconSize: 16
                    color: collapseToggle.enabled
                        ? (collapseToggle.hovered ? Theme.textPrimary : Theme.textSecondary)
                        : Theme.textDisabled
                    Accessible.ignored: true
                }
            }

            TapHandler {
                enabled: collapseToggle.enabled
                onTapped: root.userCollapsed = !root.userCollapsed
            }
        }
    }

    // Primary 7 module routes
    Column {
        id: primaryList
        anchors.top: headerBar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: Theme.space2
        anchors.rightMargin: Theme.space2
        spacing: Theme.space1

        Repeater {
            id: primaryRepeater
            model: root.primaryRoutes

            delegate: T.Control {
                id: navItem
                required property int index
                required property var modelData

                readonly property string routeId: (modelData && modelData.id) ? String(modelData.id) : ""
                readonly property string routeTitle: (modelData && modelData.title) ? String(modelData.title) : ""
                readonly property string routeSubtitle: (modelData && modelData.subtitle) ? String(modelData.subtitle) : ""
                readonly property string routeIcon: (modelData && modelData.iconName) ? String(modelData.iconName) : "inbox"
                readonly property bool isActive: root.currentRouteId === routeId

                width: primaryList.width
                height: 34
                hoverEnabled: true
                activeFocusOnTab: true
                focusPolicy: Qt.TabFocus

                Accessible.role: Accessible.ListItem
                Accessible.name: routeTitle
                Accessible.description: routeSubtitle
                Accessible.checked: isActive
                Accessible.onPressAction: root.activateRoute(navItem.routeId)

                Keys.onPressed: function(event) {
                    if (event.key === Qt.Key_Down) {
                        event.accepted = true
                        root.navigateByDelta(1)
                    } else if (event.key === Qt.Key_Up) {
                        event.accepted = true
                        root.navigateByDelta(-1)
                    } else if (event.key === Qt.Key_Home) {
                        event.accepted = true
                        root.navigateToBoundary(false)
                    } else if (event.key === Qt.Key_End) {
                        event.accepted = true
                        root.navigateToBoundary(true)
                    } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Space) {
                        event.accepted = true
                        root.activateRoute(navItem.routeId)
                    }
                }

                background: Rectangle {
                    radius: Theme.radiusSm
                    color: {
                        if (navItem.isActive) {
                            return Theme.accentFocusTint
                        }
                        if (navItem.hovered) {
                            return Theme.bgSurfaceHover
                        }
                        return "transparent"
                    }
                    border.width: navItem.visualFocus ? root.hairlineWidth : 0
                    border.color: navItem.visualFocus ? Theme.accentFocus : "transparent"

                    Behavior on color {
                        ColorAnimation { duration: Theme.motionFast }
                    }

                    // 2px active route indicator bar (DESIGN_SYSTEM.md §8)
                    Rectangle {
                        visible: navItem.isActive
                        width: 2
                        height: 18
                        radius: 1
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        color: Theme.accentFocus
                    }
                }

                contentItem: Item {
                    LccIcon {
                        id: itemIcon
                        name: navItem.routeIcon
                        iconSize: 16
                        color: (navItem.isActive || navItem.hovered) ? Theme.textPrimary : Theme.textSecondary
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: root.collapsed ? undefined : parent.left
                        anchors.leftMargin: root.collapsed ? 0 : Theme.space2
                        anchors.horizontalCenter: root.collapsed ? parent.horizontalCenter : undefined
                        Accessible.ignored: true
                    }

                    Text {
                        visible: !root.collapsed
                        anchors.left: itemIcon.right
                        anchors.leftMargin: Theme.space2
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.space2
                        anchors.verticalCenter: parent.verticalCenter
                        text: navItem.routeTitle
                        color: (navItem.isActive || navItem.hovered) ? Theme.textPrimary : Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeBodyMedium
                        font.weight: navItem.isActive ? Theme.weightSemiBold : Theme.typeBodyMediumWeight
                        elide: Text.ElideRight
                    }
                }

                T.ToolTip {
                    visible: root.collapsed && (navItem.hovered || navItem.visualFocus)
                    text: navItem.routeTitle
                    delay: Theme.reducedMotion ? 0 : 250
                    x: navItem.width + Theme.space2
                    y: (navItem.height - height) / 2
                    padding: Theme.space2

                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: Theme.bgSurfaceElevated
                        border.width: root.hairlineWidth
                        border.color: Theme.borderDefault
                    }

                    contentItem: Text {
                        text: navItem.routeTitle
                        color: Theme.textPrimary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                        font.weight: Theme.weightMedium
                    }
                }

                TapHandler {
                    onTapped: root.activateRoute(navItem.routeId)
                }
            }
        }
    }

    // Footer divider + 2 pinned utility routes (Audit Log, Settings)
    Rectangle {
        id: footerDivider
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: footerList.top
        anchors.leftMargin: Theme.space2
        anchors.rightMargin: Theme.space2
        anchors.bottomMargin: Theme.space2
        height: root.hairlineWidth
        color: Theme.borderSubtle
    }

    Column {
        id: footerList
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.leftMargin: Theme.space2
        anchors.rightMargin: Theme.space2
        anchors.bottomMargin: Theme.space2
        spacing: Theme.space1

        Repeater {
            id: footerRepeater
            model: root.footerRoutes

            delegate: T.Control {
                id: footerItem
                required property int index
                required property var modelData

                readonly property string routeId: (modelData && modelData.id) ? String(modelData.id) : ""
                readonly property string routeTitle: (modelData && modelData.title) ? String(modelData.title) : ""
                readonly property string routeSubtitle: (modelData && modelData.subtitle) ? String(modelData.subtitle) : ""
                readonly property string routeIcon: (modelData && modelData.iconName) ? String(modelData.iconName) : "settings"
                readonly property bool isActive: root.currentRouteId === routeId

                width: footerList.width
                height: 34
                hoverEnabled: true
                activeFocusOnTab: true
                focusPolicy: Qt.TabFocus

                Accessible.role: Accessible.ListItem
                Accessible.name: routeTitle
                Accessible.description: routeSubtitle
                Accessible.checked: isActive
                Accessible.onPressAction: root.activateRoute(footerItem.routeId)

                Keys.onPressed: function(event) {
                    if (event.key === Qt.Key_Down) {
                        event.accepted = true
                        root.navigateByDelta(1)
                    } else if (event.key === Qt.Key_Up) {
                        event.accepted = true
                        root.navigateByDelta(-1)
                    } else if (event.key === Qt.Key_Home) {
                        event.accepted = true
                        root.navigateToBoundary(false)
                    } else if (event.key === Qt.Key_End) {
                        event.accepted = true
                        root.navigateToBoundary(true)
                    } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Space) {
                        event.accepted = true
                        root.activateRoute(footerItem.routeId)
                    }
                }

                background: Rectangle {
                    radius: Theme.radiusSm
                    color: {
                        if (footerItem.isActive) {
                            return Theme.accentFocusTint
                        }
                        if (footerItem.hovered) {
                            return Theme.bgSurfaceHover
                        }
                        return "transparent"
                    }
                    border.width: footerItem.visualFocus ? root.hairlineWidth : 0
                    border.color: footerItem.visualFocus ? Theme.accentFocus : "transparent"

                    Behavior on color {
                        ColorAnimation { duration: Theme.motionFast }
                    }

                    Rectangle {
                        visible: footerItem.isActive
                        width: 2
                        height: 18
                        radius: 1
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        color: Theme.accentFocus
                    }
                }

                contentItem: Item {
                    LccIcon {
                        id: footerIcon
                        name: footerItem.routeIcon
                        iconSize: 16
                        color: (footerItem.isActive || footerItem.hovered) ? Theme.textPrimary : Theme.textSecondary
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: root.collapsed ? undefined : parent.left
                        anchors.leftMargin: root.collapsed ? 0 : Theme.space2
                        anchors.horizontalCenter: root.collapsed ? parent.horizontalCenter : undefined
                        Accessible.ignored: true
                    }

                    Text {
                        visible: !root.collapsed
                        anchors.left: footerIcon.right
                        anchors.leftMargin: Theme.space2
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.space2
                        anchors.verticalCenter: parent.verticalCenter
                        text: footerItem.routeTitle
                        color: (footerItem.isActive || footerItem.hovered) ? Theme.textPrimary : Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeBodyMedium
                        font.weight: footerItem.isActive ? Theme.weightSemiBold : Theme.typeBodyMediumWeight
                        elide: Text.ElideRight
                    }
                }

                T.ToolTip {
                    visible: root.collapsed && (footerItem.hovered || footerItem.visualFocus)
                    text: footerItem.routeTitle
                    delay: Theme.reducedMotion ? 0 : 250
                    x: footerItem.width + Theme.space2
                    y: (footerItem.height - height) / 2
                    padding: Theme.space2

                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: Theme.bgSurfaceElevated
                        border.width: root.hairlineWidth
                        border.color: Theme.borderDefault
                    }

                    contentItem: Text {
                        text: footerItem.routeTitle
                        color: Theme.textPrimary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.typeCaption
                        font.weight: Theme.weightMedium
                    }
                }

                TapHandler {
                    onTapped: root.activateRoute(footerItem.routeId)
                }
            }
        }
    }

    // Crisp 1px right border (DESIGN_SYSTEM.md §4)
    Rectangle {
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        width: root.hairlineWidth
        color: Theme.borderSubtle
    }
}
