pragma Singleton

import QtQuick

QtObject {
    id: theme

    // Surfaces (Zinc/Obsidian neutral scale — DESIGN_SYSTEM.md §2)
    readonly property color bgCanvas: "#09090B"
    readonly property color bgSidebar: "#0C0C0E"
    readonly property color bgSurface: "#111114"
    readonly property color bgSurfaceHover: "#16161A"
    readonly property color bgSurfaceElevated: "#18181C"
    readonly property color bgInput: "#0D0D10"

    // Borders
    readonly property color borderSubtle: "#1E1E24"
    readonly property color borderDefault: "#27272F"
    readonly property color borderStrong: "#383844"

    // Text (WCAG AA contrast policy)
    readonly property color textPrimary: "#FAFAFA"
    readonly property color textSecondary: "#A1A1AA"
    readonly property color textMuted: "#71717A"
    readonly property color textDisabled: "#52525B"

    // Accents & Focus
    readonly property color accentPrimaryBg: "#FAFAFA"
    readonly property color accentPrimaryFg: "#09090B"
    readonly property color accentFocus: "#3B82F6"
    readonly property color accentFocusTint: Qt.rgba(59 / 255, 130 / 255, 246 / 255, 0.12)

    // Semantic Status (fg, 10% bg, 25% border)
    readonly property color statusOk: "#22C55E"
    readonly property color statusOkBg: Qt.rgba(34 / 255, 197 / 255, 94 / 255, 0.10)
    readonly property color statusOkBorder: Qt.rgba(34 / 255, 197 / 255, 94 / 255, 0.25)

    readonly property color statusWarn: "#F59E0B"
    readonly property color statusWarnBg: Qt.rgba(245 / 255, 158 / 255, 11 / 255, 0.10)
    readonly property color statusWarnBorder: Qt.rgba(245 / 255, 158 / 255, 11 / 255, 0.25)

    readonly property color statusDanger: "#EF4444"
    readonly property color statusDangerBg: Qt.rgba(239 / 255, 68 / 255, 68 / 255, 0.10)
    readonly property color statusDangerBorder: Qt.rgba(239 / 255, 68 / 255, 68 / 255, 0.25)

    readonly property color statusInfo: "#38BDF8"
    readonly property color statusInfoBg: Qt.rgba(56 / 255, 189 / 255, 248 / 255, 0.10)
    readonly property color statusInfoBorder: Qt.rgba(56 / 255, 189 / 255, 248 / 255, 0.25)

    // Chart Series (max 4 series — DESIGN_SYSTEM.md §2)
    readonly property color chartCpu: "#3B82F6"
    readonly property color chartGpu: "#10B981"
    readonly property color chartRam: "#A1A1AA"
    readonly property color chartAux: "#F59E0B"
    readonly property color chartGrid: "#1E1E24"

    // Typography (SIL OFL 1.1 bundled fonts — DESIGN_SYSTEM.md §3)
    readonly property string fontUi: "Inter"
    readonly property string fontMono: "JetBrains Mono"
    readonly property var tnumFeatures: ({ "tnum": 1 })

    readonly property int weightRegular: 400
    readonly property int weightMedium: 500
    readonly property int weightSemiBold: 600

    readonly property int typePageTitle: 20
    readonly property int typePageTitleWeight: weightSemiBold
    readonly property int typePageTitleLineHeight: 28

    readonly property int typeSectionTitle: 14
    readonly property int typeSectionTitleWeight: weightSemiBold
    readonly property int typeSectionTitleLineHeight: 20

    readonly property int typeBody: 13
    readonly property int typeBodyWeight: weightRegular
    readonly property int typeBodyLineHeight: 20

    readonly property int typeBodyMedium: 13
    readonly property int typeBodyMediumWeight: weightMedium
    readonly property int typeBodyMediumLineHeight: 20

    readonly property int typeCaption: 12
    readonly property int typeCaptionWeight: weightRegular
    readonly property int typeCaptionLineHeight: 16

    // Hard Floor: 11px allowed strictly for badges, hotkeys, and status bar.
    readonly property int typeMicro: 11
    readonly property int typeMicroWeight: weightMedium
    readonly property int typeMicroLineHeight: 14

    readonly property int typeKpiHero: 24
    readonly property int typeKpiHeroWeight: weightSemiBold
    readonly property int typeKpiHeroLineHeight: 32

    readonly property int typeMonoData: 12
    readonly property int typeMonoDataWeight: weightRegular
    readonly property int typeMonoDataLineHeight: 18

    // Spacing (4px grid — DESIGN_SYSTEM.md §4)
    readonly property int space1: 4
    readonly property int space2: 8
    readonly property int space3: 12
    readonly property int space4: 16
    readonly property int space5: 20
    readonly property int space6: 24
    readonly property int space8: 32

    // Radii (hard cap <= 10px — DESIGN_SYSTEM.md §4)
    readonly property int radiusXs: 4
    readonly property int radiusSm: 6
    readonly property int radiusMd: 8
    readonly property int radiusLg: 10

    // DPI Hairline snapping (100%, 125%, 150%+)
    function hairline(dpr) {
        var d = (typeof dpr === "number" && isFinite(dpr) && dpr > 0) ? dpr : 1.0
        return Math.max(1, Math.round(d)) / d
    }
    readonly property real hairlineWidth: hairline(1.0)

    // Motion & Two-Level Reduced Motion (bound externally in shell — DESIGN_SYSTEM.md §7)
    property bool reducedMotion: false
    readonly property int motionFast: reducedMotion ? 0 : 100
    readonly property int motionNormal: reducedMotion ? 0 : 160
    readonly property int motionLayout: reducedMotion ? 0 : 220

    // Converts a QML color to RRGGBB or AARRGGBB hex (without '#') for image://lcc-icons URLs.
    function colorToHex(c) {
        if (c === undefined || c === null) {
            return "FAFAFA"
        }
        var col = (typeof c === "string") ? Qt.color(c) : c
        if (!col || col.r === undefined) {
            return "FAFAFA"
        }
        function byteHex(n) {
            var clamped = Math.max(0, Math.min(255, Math.round(n)))
            var s = clamped.toString(16).toUpperCase()
            return s.length < 2 ? "0" + s : s
        }
        var r = byteHex(col.r * 255)
        var g = byteHex(col.g * 255)
        var b = byteHex(col.b * 255)
        var a = Math.round(Math.max(0, Math.min(1, col.a)) * 255)
        if (a < 255) {
            return byteHex(a) + r + g + b
        }
        return r + g + b
    }
}
