import QtQuick
import QtTest
import LegionControlCenter.DesignSystem
import LegionControlCenter.Components

Item {
    id: testRoot
    width: 640
    height: 480

    TestCase {
        id: testCase
        name: "BaseComponentsTest"
        when: windowShown

        function cleanup() {
            Theme.reducedMotion = false
        }

        function test_theme_tokens_and_reduced_motion() {
            // Exact palette tokens (DESIGN_SYSTEM.md §2)
            compare(Theme.bgCanvas, Qt.color("#09090B"))
            compare(Theme.bgSidebar, Qt.color("#0C0C0E"))
            compare(Theme.bgSurface, Qt.color("#111114"))
            compare(Theme.bgSurfaceHover, Qt.color("#16161A"))
            compare(Theme.bgSurfaceElevated, Qt.color("#18181C"))
            compare(Theme.bgInput, Qt.color("#0D0D10"))
            compare(Theme.borderSubtle, Qt.color("#1E1E24"))
            compare(Theme.borderDefault, Qt.color("#27272F"))
            compare(Theme.borderStrong, Qt.color("#383844"))
            compare(Theme.textPrimary, Qt.color("#FAFAFA"))
            compare(Theme.textSecondary, Qt.color("#A1A1AA"))
            compare(Theme.textMuted, Qt.color("#71717A"))
            compare(Theme.textDisabled, Qt.color("#52525B"))
            compare(Theme.accentPrimaryBg, Qt.color("#FAFAFA"))
            compare(Theme.accentPrimaryFg, Qt.color("#09090B"))
            compare(Theme.accentFocus, Qt.color("#3B82F6"))
            compare(Theme.statusOk, Qt.color("#22C55E"))
            compare(Theme.statusWarn, Qt.color("#F59E0B"))
            compare(Theme.statusDanger, Qt.color("#EF4444"))
            compare(Theme.statusInfo, Qt.color("#38BDF8"))

            // Typography floors & tnum (DESIGN_SYSTEM.md §3)
            compare(Theme.fontUi, "Inter")
            compare(Theme.fontMono, "JetBrains Mono")
            compare(Theme.tnumFeatures["tnum"], 1)
            compare(Theme.typeMicro, 11)
            verify(Theme.typeCaption >= 12)
            verify(Theme.typeMonoData >= 12)
            verify(Theme.typeBody >= 13)
            compare(Theme.typeKpiHero, 24)

            // Radii hard cap <= 10px (DESIGN_SYSTEM.md §4)
            compare(Theme.radiusXs, 4)
            compare(Theme.radiusSm, 6)
            compare(Theme.radiusMd, 8)
            compare(Theme.radiusLg, 10)
            verify(Theme.radiusLg <= 10)

            // DPI Hairline snapping (100%, 125%, 150%)
            fuzzyCompare(Theme.hairline(1.0), 1.0, 0.0001)
            fuzzyCompare(Theme.hairline(1.25), 0.8, 0.0001)
            fuzzyCompare(Theme.hairline(1.5), 2.0 / 1.5, 0.0001)
            fuzzyCompare(Theme.hairline(0), 1.0, 0.0001)

            // colorToHex helper
            compare(Theme.colorToHex(Theme.statusOk), "22C55E")

            // Two-level Reduced Motion decoupling (DESIGN_SYSTEM.md §7)
            Theme.reducedMotion = false
            compare(Theme.motionFast, 100)
            compare(Theme.motionNormal, 160)
            compare(Theme.motionLayout, 220)

            Theme.reducedMotion = true
            compare(Theme.motionFast, 0)
            compare(Theme.motionNormal, 0)
            compare(Theme.motionLayout, 0)
        }

        Component {
            id: iconComp
            LccIcon {
                name: "check"
                color: Theme.statusOk
                iconSize: 20
            }
        }

        function test_lcc_icon() {
            var icon = createTemporaryObject(iconComp, testRoot)
            verify(icon !== null)
            compare(icon.width, 20)
            compare(icon.height, 20)
            verify(icon.source.toString().indexOf("image://lcc-icons/check?color=22C55E&size=20&dpr=") === 0)
            tryCompare(icon, "status", Image.Ready, 1000)
            compare(icon.Accessible.role, Accessible.Graphic)
            compare(icon.Accessible.name, "check")
        }

        Component {
            id: buttonComp
            LccButton {
                text: "Apply"
                variant: "primary"
                size: "md"
            }
        }

        Component {
            id: spyComp
            SignalSpy {}
        }

        function test_lcc_button_variants_sizes_and_states() {
            var btn = createTemporaryObject(buttonComp, testRoot)
            verify(btn !== null)
            compare(btn.height, 32)
            compare(btn.Accessible.role, Accessible.Button)
            compare(btn.Accessible.name, "Apply")

            btn.size = "sm"
            compare(btn.implicitHeight, 28)
            btn.size = "lg"
            compare(btn.implicitHeight, 36)
            btn.size = "md"
            compare(btn.implicitHeight, 32)

            // Verify all 4 variants resolve distinct tokens without errors
            btn.variant = "primary"
            compare(btn.resolvedBg, Theme.accentPrimaryBg)
            compare(btn.resolvedFg, Theme.accentPrimaryFg)

            btn.variant = "secondary"
            compare(btn.resolvedBg, Theme.bgSurface)

            btn.variant = "ghost"
            compare(btn.resolvedBg, Qt.color("transparent"))

            btn.variant = "danger"
            compare(btn.resolvedFg, Theme.statusDanger)

            var clickSpy = createTemporaryObject(spyComp, testRoot, { target: btn, signalName: "clicked" })
            mouseClick(btn)
            compare(clickSpy.count, 1)

            // Loading state suppresses clicks
            btn.loading = true
            mouseClick(btn)
            compare(clickSpy.count, 1)
            btn.loading = false

            // Disabled state suppresses clicks
            btn.enabled = false
            mouseClick(btn)
            compare(clickSpy.count, 1)
        }

        Component {
            id: cardComp
            LccCard {
                title: "Telemetry"
                subtitle: "Real-time CPU and GPU"
                interactive: true
                Text {
                    text: "Body Content"
                    color: Theme.textPrimary
                }
            }
        }

        function test_lcc_card() {
            var card = createTemporaryObject(cardComp, testRoot)
            verify(card !== null)
            compare(card.Accessible.role, Accessible.Button)
            compare(card.Accessible.name, "Telemetry")

            var clickSpy = createTemporaryObject(spyComp, testRoot, { target: card, signalName: "clicked" })
            mouseClick(card)
            compare(clickSpy.count, 1)

            card.selected = true
            verify(card.selected)

            card.interactive = false
            compare(card.Accessible.role, Accessible.Grouping)
        }

        Component {
            id: badgeComp
            LccBadge {
                text: "Active"
                variant: "ok"
                showDot: true
            }
        }

        function test_lcc_badge() {
            var badge = createTemporaryObject(badgeComp, testRoot)
            verify(badge !== null)
            compare(badge.radius, Theme.radiusXs)
            compare(badge.resolvedFg, Theme.statusOk)
            compare(badge.Accessible.role, Accessible.StaticText)
            compare(badge.Accessible.name, "Active")

            var variants = ["neutral", "ok", "warn", "danger", "info"]
            for (var i = 0; i < variants.length; ++i) {
                badge.variant = variants[i]
                verify(badge.implicitWidth > 0)
                verify(badge.implicitHeight >= 20)
            }
        }

        Component {
            id: inputComp
            LccInput {
                placeholderText: "Search processes..."
                iconName: "search"
                accessibleName: "Process Search"
            }
        }

        function test_lcc_input() {
            var input = createTemporaryObject(inputComp, testRoot)
            verify(input !== null)
            compare(input.implicitHeight, 32)
            compare(input.hasError, false)
            compare(input.Accessible.role, Accessible.EditableText)
            compare(input.Accessible.name, "Process Search")

            input.text = "legion"
            compare(input.text, "legion")

            input.errorText = "Invalid filter syntax"
            compare(input.hasError, true)
            verify(input.implicitHeight > 32)

            input.clear()
            compare(input.text, "")
        }

        Component {
            id: toggleComp
            LccToggle {
                accessibleName: "Reduced Motion"
            }
        }

        function test_lcc_toggle_click_and_keyboard() {
            var toggle = createTemporaryObject(toggleComp, testRoot)
            verify(toggle !== null)
            compare(toggle.implicitWidth, 34)
            compare(toggle.implicitHeight, 18)
            compare(toggle.checked, false)
            compare(toggle.Accessible.role, Accessible.CheckBox)
            compare(toggle.Accessible.checked, false)

            var spy = createTemporaryObject(spyComp, testRoot, { target: toggle, signalName: "toggled" })

            // Mouse click toggles
            mouseClick(toggle)
            compare(toggle.checked, true)
            compare(toggle.Accessible.checked, true)
            compare(spy.count, 1)

            // Keyboard Space toggles
            toggle.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Space)
            compare(toggle.checked, false)
            compare(spy.count, 2)

            // Disabled suppresses toggle
            toggle.enabled = false
            mouseClick(toggle)
            compare(toggle.checked, false)
            compare(spy.count, 2)
        }

        Component {
            id: selectComp
            LccSelect {
                model: [
                    { label: "System Default", value: 0 },
                    { label: "Always On", value: 1 },
                    { label: "Always Reduced", value: 2 }
                ]
                currentIndex: 0
                accessibleName: "Motion Mode"
            }
        }

        function test_lcc_select_popup_and_keyboard() {
            var sel = createTemporaryObject(selectComp, testRoot)
            verify(sel !== null)
            compare(sel.count, 3)
            compare(sel.currentText, "System Default")
            compare(sel.currentValue, 0)
            compare(sel.Accessible.role, Accessible.ComboBox)
            compare(sel.Accessible.name, "Motion Mode")

            var spy = createTemporaryObject(spyComp, testRoot, { target: sel, signalName: "activated" })

            sel.openPopup()
            tryCompare(sel, "popupOpen", true, 500)

            // Navigate Down -> Always On (index 1) and press Enter
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)
            tryCompare(sel, "popupOpen", false, 500)
            compare(sel.currentIndex, 1)
            compare(sel.currentText, "Always On")
            compare(sel.currentValue, 1)
            compare(spy.count, 1)

            // Open again and close with Escape without changing selection
            sel.openPopup()
            tryCompare(sel, "popupOpen", true, 500)
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Escape)
            tryCompare(sel, "popupOpen", false, 500)
            compare(sel.currentIndex, 1)

            // Error state
            sel.errorText = "Selection required"
            compare(sel.hasError, true)
            verify(sel.implicitHeight > 32)
        }

        Component {
            id: toastComp
            LccToast {
                variant: "warn"
                title: "High Temperature"
                detail: "GPU reached 86 C"
                durationMs: 0
            }
        }

        function test_lcc_toast() {
            var toast = createTemporaryObject(toastComp, testRoot)
            verify(toast !== null)
            compare(toast.resolvedIconName, "triangle-exclamation-point")
            compare(toast.resolvedAccent, Theme.statusWarn)
            compare(toast.Accessible.role, Accessible.AlertMessage)
            compare(toast.Accessible.name, "High Temperature")

            toast.variant = "ok"
            compare(toast.resolvedIconName, "circle-check")
            toast.variant = "danger"
            compare(toast.resolvedIconName, "circle-exclamation-point")
            toast.variant = "info"
            compare(toast.resolvedIconName, "info")

            var spy = createTemporaryObject(spyComp, testRoot, { target: toast, signalName: "dismissed" })
            toast.dismiss()
            compare(toast.open, false)
            compare(spy.count, 1)
            // Second dismiss is idempotent
            toast.dismiss()
            compare(spy.count, 1)
        }

        Component {
            id: emptyStateComp
            LccEmptyState {
                title: "No Audit Entries"
                description: "System changes will appear here once performed."
                actionText: "Refresh"
            }
        }

        function test_lcc_empty_state() {
            var empty = createTemporaryObject(emptyStateComp, testRoot)
            verify(empty !== null)
            compare(empty.iconName, "inbox")
            compare(empty.Accessible.role, Accessible.Grouping)
            compare(empty.Accessible.name, "No Audit Entries")
            verify(empty.implicitHeight > 80)

            var spy = createTemporaryObject(spyComp, testRoot, { target: empty, signalName: "actionClicked" })
            empty.actionClicked()
            compare(spy.count, 1)
        }
    }
}
