pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

/// Mandatory PowerShell script review & SHA-256 content approval modal (SECURITY.md §5, LCC-024).
T.Popup {
    id: root

    property var automationViewModel: null

    readonly property var vm: automationViewModel
    readonly property real effectiveDpr: (Screen.devicePixelRatio > 0) ? Screen.devicePixelRatio : 1.0
    readonly property real hairlineWidth: Theme.hairline(effectiveDpr)

    modal: true
    focus: true
    closePolicy: T.Popup.CloseOnEscape
    anchors.centerIn: parent
    width: Math.min(640, parent ? (parent.width - Theme.space8) : 640)
    padding: 0

    onOpened: cancelBtn.forceActiveFocus(Qt.TabFocusReason)
    onClosed: {
        if (root.vm && root.vm.scriptPreviewOpen) {
            root.vm.cancelScriptPreview()
        }
    }

    T.Overlay.modal: Rectangle {
        color: Qt.rgba(0, 0, 0, 0.65)
    }

    background: Rectangle {
        radius: Theme.radiusLg
        color: Theme.bgSurfaceElevated
        border.width: root.hairlineWidth
        border.color: Theme.borderDefault
    }

    contentItem: ColumnLayout {
        spacing: Theme.space4

        Item {
            Layout.fillWidth: true
            Layout.margins: Theme.space5
            implicitHeight: innerCol.implicitHeight

            ColumnLayout {
                id: innerCol
                anchors.fill: parent
                spacing: Theme.space4

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space3

                    LccIcon {
                        name: "shield-exclamation-point"
                        iconSize: 20
                        color: Theme.statusWarn
                    }

                    Column {
                        Layout.fillWidth: true
                        spacing: 2

                        Text {
                            width: parent.width
                            text: "Review PowerShell Script Before Approval"
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeSectionTitle
                            font.weight: Theme.typeSectionTitleWeight
                        }

                        Text {
                            width: parent.width
                            text: root.vm
                                ? ("Rule: " + root.vm.scriptPreviewRuleName + " · Runs in a Win32 Job Object (-NoProfile -NonInteractive)")
                                : ""
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeCaption
                            wrapMode: Text.WordWrap
                        }
                    }

                    LccBadge {
                        text: "Needs Review"
                        variant: "warn"
                    }
                }

                // Read-only script source preview
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 160
                    radius: Theme.radiusSm
                    color: Theme.bgInput
                    border.width: root.hairlineWidth
                    border.color: Theme.borderSubtle
                    clip: true

                    Flickable {
                        anchors.fill: parent
                        anchors.margins: Theme.space3
                        contentWidth: width
                        contentHeight: Math.max(height, codePreviewText.implicitHeight)
                        clip: true

                        Text {
                            id: codePreviewText
                            width: parent.width
                            text: root.vm ? root.vm.scriptPreviewCode : ""
                            color: Theme.textPrimary
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.typeMonoData
                            wrapMode: Text.WrapAnywhere
                        }
                    }
                }

                // Content-bound SHA-256 digest box
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: shaCol.implicitHeight + Theme.space3 * 2
                    radius: Theme.radiusSm
                    color: Theme.bgSidebar
                    border.width: root.hairlineWidth
                    border.color: Theme.borderSubtle

                    Column {
                        id: shaCol
                        anchors.fill: parent
                        anchors.margins: Theme.space3
                        spacing: Theme.space1

                        Text {
                            text: "Content-Bound SHA-256 Digest (invalidated automatically if script changes):"
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.typeCaption
                        }

                        Text {
                            width: parent.width
                            text: root.vm ? root.vm.scriptPreviewSha256 : ""
                            color: Theme.textPrimary
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.typeMonoData
                            font.features: Theme.tnumFeatures
                            elide: Text.ElideMiddle
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space2

                    Item { Layout.fillWidth: true }

                    LccButton {
                        id: cancelBtn
                        text: "Cancel"
                        variant: "secondary"
                        onClicked: {
                            if (root.vm) {
                                root.vm.cancelScriptPreview()
                            }
                            root.close()
                        }
                    }

                    LccButton {
                        id: approveBtn
                        text: "Approve & Enable"
                        variant: "primary"
                        iconName: "shield-check"
                        onClicked: {
                            if (root.vm) {
                                root.vm.confirmScriptApproval()
                            }
                            root.close()
                        }
                    }
                }
            }
        }
    }
}
