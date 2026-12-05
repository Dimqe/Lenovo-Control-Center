import QtQuick

Window {
    id: root

    width: 1200
    height: 760
    minimumWidth: 960
    minimumHeight: 620
    visible: false
    title: "Legion Control Center"
    color: "#09090B"

    readonly property int titlebarHeight: dwmTitlebar ? dwmTitlebar.titlebarHeight : 38
    readonly property bool reducedMotion: appController ? appController.reducedMotion : false
    readonly property int hoverDurationMs: reducedMotion ? 0 : 100
    readonly property real hairline: Math.max(1, Math.round(Screen.devicePixelRatio)) / Screen.devicePixelRatio

    function syncTitlebarHitRegions() {
        if (!dwmTitlebar) {
            return
        }
        var maxPos = maxButton.mapToItem(root.contentItem, 0, 0)
        dwmTitlebar.setMaximizeButtonRect(maxPos.x, maxPos.y, maxButton.width, maxButton.height)

        var minPos = minButton.mapToItem(root.contentItem, 0, 0)
        dwmTitlebar.setInteractiveRect("minButton", minPos.x, minPos.y, minButton.width, minButton.height)

        var closePos = closeButton.mapToItem(root.contentItem, 0, 0)
        dwmTitlebar.setInteractiveRect("closeButton", closePos.x, closePos.y, closeButton.width, closeButton.height)
    }

    onWidthChanged: syncTitlebarHitRegions()
    onHeightChanged: syncTitlebarHitRegions()
    Component.onCompleted: syncTitlebarHitRegions()

    onClosing: function(closeEvent) {
        if (appController && appController.shouldHideOnClose()) {
            closeEvent.accepted = false
            root.hide()
        }
    }

    // Minimalist Win11 DWM Titlebar Shell (38px height, DESIGN_SYSTEM.md Zinc/Obsidian surfaces;
    // full Theme.qml, LccIcon, Sidebar, StatusBar, and CustomTitleBar arrive in LCC-004/LCC-005).
    Rectangle {
        id: titlebar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: root.titlebarHeight
        color: "#0C0C0E"

        Text {
            anchors.left: parent.left
            anchors.leftMargin: 16
            anchors.verticalCenter: parent.verticalCenter
            text: root.title
            color: "#FAFAFA"
            font.pixelSize: 13
            font.weight: Font.Medium
        }

        Row {
            id: windowControls
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.right: parent.right
            spacing: 0

            // Minimize button
            Rectangle {
                id: minButton
                width: 46
                height: parent.height
                color: minMouse.containsMouse ? "#16161A" : "transparent"

                Behavior on color {
                    ColorAnimation { duration: root.hoverDurationMs }
                }

                Rectangle {
                    width: 10
                    height: root.hairline
                    anchors.centerIn: parent
                    color: minMouse.containsMouse ? "#FAFAFA" : "#A1A1AA"
                }

                MouseArea {
                    id: minMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: {
                        if (dwmTitlebar) {
                            dwmTitlebar.minimizeWindow()
                        } else {
                            root.showMinimized()
                        }
                    }
                }
            }

            // Maximize / Restore button (hit-tested as Win32 HTMAXBUTTON for Windows 11 Snap Layouts)
            Rectangle {
                id: maxButton
                width: 46
                height: parent.height
                readonly property bool hovered: dwmTitlebar ? dwmTitlebar.maximizeButtonHovered : false
                readonly property bool pressed: dwmTitlebar ? dwmTitlebar.maximizeButtonPressed : false
                readonly property bool isMax: dwmTitlebar ? dwmTitlebar.maximized : (root.visibility === Window.Maximized)
                color: pressed ? "#1E1E24" : (hovered ? "#16161A" : "transparent")

                Behavior on color {
                    ColorAnimation { duration: root.hoverDurationMs }
                }

                // Single square (normal) or offset double square (maximized)
                Item {
                    width: 10
                    height: 10
                    anchors.centerIn: parent

                    Rectangle {
                        visible: !maxButton.isMax
                        anchors.fill: parent
                        color: "transparent"
                        border.width: root.hairline
                        border.color: maxButton.hovered ? "#FAFAFA" : "#A1A1AA"
                    }

                    Rectangle {
                        visible: maxButton.isMax
                        x: 2
                        y: 0
                        width: 8
                        height: 8
                        color: "transparent"
                        border.width: root.hairline
                        border.color: maxButton.hovered ? "#FAFAFA" : "#A1A1AA"
                    }

                    Rectangle {
                        visible: maxButton.isMax
                        x: 0
                        y: 2
                        width: 8
                        height: 8
                        color: "#0C0C0E"
                        border.width: root.hairline
                        border.color: maxButton.hovered ? "#FAFAFA" : "#A1A1AA"
                    }
                }
            }

            // Close button
            Rectangle {
                id: closeButton
                width: 46
                height: parent.height
                color: closeMouse.containsMouse ? "#EF4444" : "transparent"

                Behavior on color {
                    ColorAnimation { duration: root.hoverDurationMs }
                }

                Item {
                    width: 10
                    height: 10
                    anchors.centerIn: parent

                    Rectangle {
                        width: 12
                        height: root.hairline
                        anchors.centerIn: parent
                        rotation: 45
                        antialiasing: true
                        color: closeMouse.containsMouse ? "#FAFAFA" : "#A1A1AA"
                    }

                    Rectangle {
                        width: 12
                        height: root.hairline
                        anchors.centerIn: parent
                        rotation: -45
                        antialiasing: true
                        color: closeMouse.containsMouse ? "#FAFAFA" : "#A1A1AA"
                    }
                }

                MouseArea {
                    id: closeMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: {
                        if (dwmTitlebar) {
                            dwmTitlebar.closeWindow()
                        } else {
                            root.close()
                        }
                    }
                }
            }
        }

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: root.hairline
            color: "#1E1E24"
        }
    }

    // Minimal canvas placeholder (shell navigation and design system components land in LCC-004/LCC-005).
    Rectangle {
        id: workspaceCanvas
        anchors.top: titlebar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        color: "#09090B"
    }
}
