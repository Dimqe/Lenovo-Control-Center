# LCC-004 Implementation Plan — `Theme.qml`, `LccSvgIconProvider`, Fonts & Base `Lcc*` Components

> **Status:** Planning & Pre-Implementation Analysis (Awaiting Human Approval)  
> **Task ID:** `LCC-004` (Phase 1 — Shell & Design System)  
> **Verified Git Baseline:** Branch `main`, `HEAD` = `d3eb0a9` (`feat(LCC-003): implement Qt Quick Windows application foundation`), clean working tree  
> **Frozen Contract Baseline:** `src/core/include/lcc/contracts/` frozen at `b0778e1` (**DO NOT MODIFY**)  
> **Do Not Modify (per `TASKS.md`):** `src/core/`, `src/platform/win32/DwmTitlebar.*`, `src/app/AppController.*`, `vcpkg.json`

---

## 1. Exact Scope, Dependencies & Acceptance Criteria (from `TASKS.md`)

### 1.1. Objective
Implement the Design System foundation specified in `DESIGN_SYSTEM.md`:
1. Embed locally pinned **Inter v4.1** (`400`/`500`/`600`), **JetBrains Mono v2.304** (`400`/`500`), and curated **Lucide Icons 1.87.0** SVG assets with exact version, license, source URL, and SHA-256 recorded in `resources/PROVENANCE.md`.
2. Implement C++ `LccSvgIconProvider` (`QQuickImageProvider` backed by `Qt6::Svg` / `QSvgRenderer` + `QCache<QString, QImage>`) and QML `LccIcon.qml`.
3. Implement `Theme.qml` (`pragma Singleton`) with the full color palette, typography scale (including `>= 12px` content floor, `11px` micro-only floor, `tnum` tabular figures), spacing/radii scale, `hairlineWidth` DPI snapping, and two-level `reducedMotion` durations.
4. Implement the **9 base `Lcc*` components** with the complete state matrix (`default`, `hover`, `active/pressed`, `focus-visible`, `disabled`, `loading`, `error`, `selected`, `empty`) and `Accessible.*` properties:
   - `LccIcon.qml`
   - `LccButton.qml`
   - `LccCard.qml`
   - `LccBadge.qml`
   - `LccInput.qml`
   - `LccToggle.qml`
   - `LccSelect.qml`
   - `LccToast.qml`
   - `LccEmptyState.qml`

### 1.2. Dependencies
- **`LCC-003`:** Committed at `d3eb0a9` (`77/77` Debug, `78/78` Release & CI `/WX`; `430 ms` cold start; `0` `Qt6Widgets.dll` / GPLv3 modules). *Note:* `LCC-003` remains `IN_PROGRESS (Ready for Review)` in `TASKS.md` only because manual visual `150%` DPI & Win11 Snap Layouts flyout QA is deferred until `LCC-005` per user preference. All programmatic Qt 6.12.1 Quick / D3D11 / CMake foundations required by `LCC-004` are in place.
- **Blocking Research Spikes:** None (`RS-05` and `RS-08` are `VERIFIED`).

### 1.3. Acceptance Criteria (`TASKS.md`)
- Zero usage of `ColorOverlay`, `IconImage` (`QtQuick.Controls.impl`), or `MultiEffect`.
- Zero hardcoded hex colors outside `Theme.qml` in any component QML file.
- Zero emojis, zero AI gradients, zero decorative glow/noise, zero corner radii `> 10px`.
- `LccSvgIconProvider` renders crisp Lucide SVGs at `1.0x`, `1.25x`, and `1.5x` DPR (`ceil(size * dpr)` physical pixels), substitutes `stroke` color accurately, and caches rendered images in `QCache`.
- All 9 base components implement the `DESIGN_SYSTEM.md` §8 state matrix, keyboard navigation (`Tab`/`Shift+Tab`, `visualFocus` `1px solid #3B82F6` ring only on keyboard focus), `Accessible.*` metadata, and `reducedMotion` (`0 ms` transitions).
- `test_svg_icon_provider.cpp` and `tst_base_components.qml` pass 100% across `windows-msvc-debug`, `windows-msvc-release`, and `windows-msvc-ci` (`/WX`) with zero regressions in `LCC-001`–`LCC-003`.

### 1.4. Explicitly Deferred to Later Phases (Out of Scope for `LCC-004`)
- **`LCC-005`:** `LccDataTable.qml`, `LccConfirmDialog.qml`, `LccSidebarNav.qml`, `CustomTitleBar.qml`, `StatusBar.qml`, `NavigationController.*`, full `MainWindow.qml` shell navigation, and interactive app review.
- **`LCC-010`:** `LccLineChart` / `LccSparkline` (`QSGGeometryNode`).
- **Any business logic, IPC, telemetry, or ViewModel wiring.**

---

## 2. Architecture Analysis & Pre-Implementation Conflict Audit

### 2.1. Layering & Integration with Existing Targets
- **Layer 3 (`src/core/`):** Untouched — remains pure C++20 STL with zero Qt/Win32 dependencies. Frozen contracts (`src/core/include/lcc/contracts/`) and `LCC-002` services (`EventBus`, `Database`, `SqliteAuditRepository`) are untouched.
- **Layer 4 (`src/platform/win32/`):** Untouched (`DwmTitlebar.*`, `SingleInstanceGuard.*` remain frozen for `LCC-004`).
- **Layer 2 (`src/app/`):**
  - `LccSvgIconProvider` (`QQuickImageProvider`) belongs in `src/app/` (`lcc_app_lib`), linking `Qt6::Svg` (LGPLv3, already verified by root `CMakeLists.txt`).
  - `AppController.*` remains untouched per `TASKS.md` Do-Not-Modify rule.
- **Layer 1 (`src/ui/`):**
  - Split cleanly into reusable static QML modules (compiled into resources via `qt_add_qml_module`, matching `LCC-003`'s `lcc_ui_shell` pattern):
    1. `LegionControlCenter.DesignSystem` (`lcc_ui_design_system` — singleton `Theme.qml`)
    2. `LegionControlCenter.Components` (`lcc_ui_components` — all 9 base `Lcc*.qml` components, depending on `LegionControlCenter.DesignSystem`)
    3. Existing `LegionControlCenter.Shell` (`lcc_ui_shell` — `MainWindow.qml`, kept untouched or minimally wired only if approved; full shell adoption happens in `LCC-005`).
- **Assets (`resources/`):**
  - Compiled into a static Qt resource library or `qt_add_resources` / `resources.qrc` linked by `lcc_app_lib` (and `test_svg_icon_provider` / `tst_base_components`) so icons and fonts are embedded directly in the binary with zero loose-file path fragility.

### 2.2. Architectural Conflicts / Scope Clarifications Identified Upfront
1. **`src/app/main.cpp` registration vs `TASKS.md` Allowed Files:**
   - `TASKS.md` line 105 lists `src/app/LccSvgIconProvider.*` and `src/app/CMakeLists.txt`, but does not explicitly list `src/app/main.cpp`.
   - To make `image://lcc-icons/...` and embedded `Inter`/`JetBrains Mono` fonts active in `legion-ui.exe`, `src/app/main.cpp` needs ~12 lines to load the 5 bundled `.ttf` fonts via `QFontDatabase::addApplicationFont()` and call `engine.addImageProvider(QStringLiteral("lcc-icons"), new lcc::app::LccSvgIconProvider())` (plus linking `lcc_ui_design_systemplugin` and `lcc_ui_componentsplugin`).
   - *Recommendation:* Explicitly approve this minimal wiring in `src/app/main.cpp` during `LCC-004` (or keep `main.cpp` untouched and defer engine wiring to `LCC-005`, testing `LccSvgIconProvider` + `Theme` + components standalone in `test_svg_icon_provider` and `tst_base_components` during `LCC-004`). Registering in `main.cpp` now is cleaner and verifies `windeployqt` deploys `Qt6Svg.dll` alongside `legion-ui.exe`.
2. **CMake files not explicitly listed in `TASKS.md` line 105:**
   - `src/ui/CMakeLists.txt` and `tests/CMakeLists.txt` must be updated to register the new QML modules and test targets explicitly (`AGENTS.md` §5.2 forbids `file(GLOB)`).
3. **`Theme.qml` ↔ `AppController::reducedMotion` decoupling:**
   - `Theme.qml` (`pragma Singleton`) must not reference `AppController` directly (which would couple Layer 1 to Layer 2 and break isolated `QuickTest` execution).
   - *Solution:* Expose writable `property bool reducedMotion: false` on `Theme.qml`, with computed `readonly property int motionFast: reducedMotion ? 0 : 100`, `motionNormal: reducedMotion ? 0 : 160`, `motionLayout: reducedMotion ? 0 : 220`. In `LCC-005`, `MainWindow.qml` binds `Theme.reducedMotion` to `appController.reducedMotion`; in `LCC-004`, `tst_base_components.qml` toggles `Theme.reducedMotion` directly to test both modes deterministically.
4. **External asset download (`Inter v4.1`, `JetBrains Mono v2.304`, `Lucide 1.87.0`):**
   - `resources/` does not exist yet. Fetching the pinned upstream releases from GitHub (`rsms/inter v4.1`, `JetBrains/JetBrainsMono v2.304`, `lucide-icons/lucide 1.87.0`) requires unsandboxed network download during Step 1, followed by local SHA-256 verification recorded in `resources/PROVENANCE.md`.
5. **Reusability in `LCC-005` and Future Modules (`LCC-008`–`LCC-027`):**
   - Because `LegionControlCenter.DesignSystem` (`Theme`) and `LegionControlCenter.Components` (`Lcc*`) are standalone static QML modules with zero dependency on `Shell` or any ViewModel, `LCC-005` (`LccDataTable`, `LccConfirmDialog`, `LccSidebarNav`, `CustomTitleBar`, `StatusBar`, `MainWindow`) and all 7 module pages (`Dashboard`, `Hardware`, `Processes`, `Optimizer`, `Launcher`, `Automation`, `Gaming`) simply write `import LegionControlCenter.DesignSystem` and `import LegionControlCenter.Components` without duplicating tokens, icons, or control states.

---

## 3. Proposed File Structure

```text
resources/
├── PROVENANCE.md                  # Exact versions, URLs, licenses (SIL OFL 1.1 / ISC), SHA-256 hashes
├── resources.qrc                  # Qt resource manifest for fonts & curated Lucide SVG icons
├── fonts/
│   ├── Inter-Regular.ttf          # Inter v4.1 (400)
│   ├── Inter-Medium.ttf           # Inter v4.1 (500)
│   ├── Inter-SemiBold.ttf         # Inter v4.1 (600)
│   ├── JetBrainsMono-Regular.ttf  # JetBrains Mono v2.304 (400)
│   └── JetBrainsMono-Medium.ttf   # JetBrains Mono v2.304 (500)
└── icons/lucide/                  # Curated Lucide 1.87.0 SVGs (~35–45 icons covering base UI, shell, & 7 modules)
    └── *.svg

src/app/
├── LccSvgIconProvider.hpp         # QQuickImageProvider + QCache<QString, QImage> (zero <windows.h>)
├── LccSvgIconProvider.cpp         # Qt6::Svg QSvgRenderer, stroke substitution, ceil(size*dpr), thread-safe cache
├── CMakeLists.txt                 # Add LccSvgIconProvider.* + resources.qrc + PRIVATE Qt6::Svg
└── main.cpp                       # (If approved) load bundled fonts & register "lcc-icons" image provider

src/ui/
├── CMakeLists.txt                 # Add lcc_ui_design_system (Theme singleton) & lcc_ui_components (9 Lcc* QMLs)
└── qml/
    ├── DesignSystem/
    │   └── Theme.qml              # pragma Singleton: palette, type scale, tnum, spacing, radii, hairline, motion
    └── Components/
        ├── LccIcon.qml            # image://lcc-icons/<name>?color=<hex>&size=<px>&dpr=<dpr>
        ├── LccButton.qml          # primary/secondary/ghost/danger; sm(28)/md(32)/lg(36); loading/disabled/focus
        ├── LccCard.qml            # bg.surface + 1px border.default + radius.md(8px) + optional header/hover
        ├── LccBadge.qml           # neutral/ok/warn/danger/info; 11px type.micro; radius.xs(4px); status dot
        ├── LccInput.qml           # bg.input + border.default/focus/danger + leading icon + error caption(12px)
        ├── LccToggle.qml          # 34x18px track, keyboard Space/Enter, focus ring, reducedMotion transition
        ├── LccSelect.qml          # Dropdown button + bg.surfaceElevated popup + Up/Down/Home/End/Enter/Esc
        ├── LccToast.qml           # Semantic status bar toast (ok/warn/danger/info), dismissible, reducedMotion
        └── LccEmptyState.qml      # 40x40 icon box (20px LccIcon) + title + secondary description + optional CTA

tests/
├── CMakeLists.txt                 # Register test_svg_icon_provider (GTest) & tst_base_components (QuickTest)
├── unit/
│   └── test_svg_icon_provider.cpp # DPR 1.0/1.25/1.5x pixel sizing, color substitution, QCache hit/miss, invalid inputs
└── qml/
    ├── tst_base_components.cpp    # Minimal QUICK_TEST_MAIN_WITH_SETUP runner registering LccSvgIconProvider & QML modules
    └── tst_base_components.qml    # QuickTest suite for Theme tokens, reducedMotion, and all 9 Lcc* components
```

---

## 4. Component Specifications & `DESIGN_SYSTEM.md` Compliance

### 4.1. `LccSvgIconProvider` (`src/app/LccSvgIconProvider.*`)
- **URL format (`DESIGN_SYSTEM.md` §5):** `image://lcc-icons/<name>?color=<hex>&size=<logicalPx>&dpr=<dpr>`
  - Validates `<name>` strictly against `[a-z0-9-]+` (blocks path traversal `..`, `/`, `\`).
  - Parses `color` (`#RRGGBB` or `#AARRGGBB`, default `#FAFAFA`; URL-encoded `%23` or raw hex without `#` both accepted safely).
  - Clamps `size` (`8..128`, default `16`) and `dpr` (`1.0..4.0`, default `1.0`).
  - Computes exact physical pixel dimensions: `const int px = static_cast<int>(std::ceil(size * dpr));`.
  - Reads `:/icons/lucide/<name>.svg`, substitutes `stroke="currentColor"` → `stroke="<validatedHex>"`, renders via `QSvgRenderer` into `QImage(px, px, QImage::Format_ARGB32_Premultiplied)` with `image.setDevicePixelRatio(dpr)`.
  - Thread-safe `QCache<QString, QImage>` guarded by `QMutex` (keyed by `name|color|px`). Returns transparent/empty image gracefully on unknown icon name without crashing.
  - Exposes deterministic test-inspection methods (`cacheHitCount()`, `cacheMissCount()`, `clearCache()`, `availableIcons()`) for `test_svg_icon_provider.cpp`.

### 4.2. `Theme.qml` (`pragma Singleton`)
Implements every token from `DESIGN_SYSTEM.md` §2–§4, §7:
- **Surfaces:** `bgCanvas` (`#09090B`), `bgSidebar` (`#0C0C0E`), `bgSurface` (`#111114`), `bgSurfaceHover` (`#16161A`), `bgSurfaceElevated` (`#18181C`), `bgInput` (`#0D0D10`).
- **Borders:** `borderSubtle` (`#1E1E24`), `borderDefault` (`#27272F`), `borderStrong` (`#383844`).
- **Text:** `textPrimary` (`#FAFAFA`), `textSecondary` (`#A1A1AA`), `textMuted` (`#71717A`), `textDisabled` (`#52525B`).
- **Accent:** `accentPrimaryBg` (`#FAFAFA`), `accentPrimaryFg` (`#09090B`), `accentFocus` (`#3B82F6`), `accentFocusTint` (`#1F3B82F6` / `Qt.rgba(59/255, 130/255, 246/255, 0.12)`).
- **Semantic Status:** `statusOk`/`OkBg`/`OkBorder`, `statusWarn`/`WarnBg`/`WarnBorder`, `statusDanger`/`DangerBg`/`DangerBorder`, `statusInfo`/`InfoBg`/`InfoBorder`.
- **Chart Series (4 colors):** `chartCpu` (`#3B82F6`), `chartGpu` (`#10B981`), `chartRam` (`#A1A1AA`), `chartAux` (`#F59E0B`), `chartGrid` (`#1E1E24`).
- **Typography:** `fontUi: "Inter"`, `fontMono: "JetBrains Mono"`, `tnumFeatures: ({ "tnum": 1 })`, plus exact sizes/weights/line-heights (`pageTitle 20/600/28`, `sectionTitle 14/600/20`, `body 13/400/20`, `bodyMedium 13/500/20`, `caption 12/400/16`, `micro 11/500/14`, `kpiHero 24/600/32`, `monoData 12/400/18`).
- **Spacing (4px grid):** `space1: 4`, `space2: 8`, `space3: 12`, `space4: 16`, `space5: 20`, `space6: 24`, `space8: 32`.
- **Radii (hard cap `<= 10px`):** `radiusXs: 4`, `radiusSm: 6`, `radiusMd: 8`, `radiusLg: 10`.
- **DPI Hairline helper:** `function hairline(dpr) { var d = dpr > 0 ? dpr : 1.0; return Math.max(1, Math.round(d)) / d; }`
- **Motion:** `property bool reducedMotion: false`, `motionFast` (`100` / `0`), `motionNormal` (`160` / `0`), `motionLayout` (`220` / `0`).

### 4.3. Base `Lcc*` Components (`src/ui/qml/Components/`)
All 9 components consume `Theme.*` exclusively (zero hardcoded hex), use `LccIcon` (zero emojis), cap radius `<= 10px`, render `1px solid Theme.accentFocus` only on `visualFocus`, expose `Accessible.role`/`name`/`description`, and respect `Theme.motionFast`/`motionNormal`:
1. **`LccIcon.qml`:** Wraps `Image` with `sourceSize` matching physical pixels (`Math.ceil(iconSize * dpr)`), `mipmap: false`, `smooth: true`, constructing `image://lcc-icons/<name>?color=<hexNoHash>&size=<iconSize>&dpr=<dpr>`.
2. **`LccButton.qml`:** Variants `"primary"`, `"secondary"`, `"ghost"`, `"danger"`; sizes `"sm"` (`28px`), `"md"` (`32px`), `"lg"` (`36px`); optional leading/trailing `LccIcon`; `loading` state (subtle rotating/pulsing `loader` SVG, disables repeat clicks); `disabled`, `hover`, `pressed`, `visualFocus`.
3. **`LccCard.qml`:** `Theme.bgSurface`, `Theme.borderDefault` (`hairline`), `Theme.radiusMd` (`8px`), `Theme.space4` (`16px`) padding, optional `title`/`subtitle` header slot and `interactive` hover border shift (`Theme.borderStrong`).
4. **`LccBadge.qml`:** Variants `"neutral"`, `"ok"`, `"warn"`, `"danger"`, `"info"`; optional 6px status dot; `11px` `type.micro`; `Theme.radiusXs` (`4px`); semantic `bg` (10%) and `border` (25%).
5. **`LccInput.qml`:** `Theme.bgInput`, `32px` height, `Theme.radiusSm` (`6px`), optional leading `LccIcon`, `placeholderText` (`Theme.textMuted`), `errorText` (switches border to `Theme.statusDanger`, displays `12px` error caption below), `disabled`, `visualFocus` ring.
6. **`LccToggle.qml`:** `34×18px` pill track (`radius: 9`), `14×14px` thumb, `Space`/`Enter` keyboard activation, `visualFocus` ring, `Theme.motionNormal` slide (`0 ms` when `reducedMotion`).
7. **`LccSelect.qml`:** Trigger button (`32px`, `LccIcon` `chevron-down`) + `Popup` (`Theme.bgSurfaceElevated`, `Theme.borderDefault`, `Theme.radiusMd`) with keyboard `Up`/`Down`/`Home`/`End`/`Enter`/`Esc`, `selected` state (`Theme.accentFocusTint` + `2px` left `Theme.accentFocus` bar), `disabled`, `errorText`.
8. **`LccToast.qml`:** Semantic status variants (`"ok"`, `"warn"`, `"danger"`, `"info"`), `LccIcon`, `13px` title + optional `12px` detail, close button, auto-dismiss timer (pauses on hover), `Theme.motionNormal` opacity fade.
9. **`LccEmptyState.qml`:** Centered layout with `40×40px` bordered icon box (`Theme.bgSurfaceElevated`, `Theme.radiusMd`) hosting a `20px` `LccIcon`, `14px` `sectionTitle`, `13px` `textSecondary` description, and optional primary/secondary `LccButton` action.

---

## 5. CMake & Dependency Changes

- **Zero changes to `vcpkg.json` or `builtin-baseline`** (`9eec002df1cd109f8f104cd966a763daf9751489`).
- **Qt 6.12.1 LGPLv3 components already verified in root `CMakeLists.txt`:** `Qt6::Svg` and `Qt6::QuickTest` are already found by `find_package(Qt6 REQUIRED COMPONENTS ...)`.
- **`src/app/CMakeLists.txt`:**
  - Add `LccSvgIconProvider.hpp`, `LccSvgIconProvider.cpp`, and `${CMAKE_SOURCE_DIR}/resources/resources.qrc` (`AUTORCC ON`) to `lcc_app_lib`.
  - Link `Qt6::Svg` (`PRIVATE` on `lcc_app_lib`).
  - Link `lcc_ui_design_system`, `lcc_ui_design_systemplugin`, `lcc_ui_components`, `lcc_ui_componentsplugin` on `legion-ui`.
- **`src/ui/CMakeLists.txt`:**
  - Mark `qml/DesignSystem/Theme.qml` with `set_source_files_properties(qml/DesignSystem/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)`.
  - Add `qt_add_qml_module(lcc_ui_design_system URI LegionControlCenter.DesignSystem VERSION 1.0 STATIC RESOURCE_PREFIX /qt/qml QML_FILES qml/DesignSystem/Theme.qml)`.
  - Add `qt_add_qml_module(lcc_ui_components URI LegionControlCenter.Components VERSION 1.0 STATIC RESOURCE_PREFIX /qt/qml QML_FILES ...)` listing all 9 `Lcc*.qml` files explicitly.
- **`tests/CMakeLists.txt`:**
  - Add `test_svg_icon_provider` (GoogleTest linking `lcc::app_lib`, `Qt6::Core`, `Qt6::Gui`, `Qt6::Quick`, `Qt6::Svg`, `GTest::gtest`, `GTest::gmock` + `windeployqt`).
  - Add `tst_base_components` (Qt QuickTest linking `lcc::app_lib`, `lcc::ui_design_system`, `lcc_ui_design_systemplugin`, `lcc::ui_components`, `lcc_ui_componentsplugin`, `Qt6::QuickTest`, `Qt6::QuickControls2` + `windeployqt` + `add_test(NAME tst_base_components COMMAND tst_base_components -platform offscreen)` or standard D3D11/offscreen execution verified in CTest).

---

## 6. Testing & Verification Strategy

1. **C++ Unit Tests (`tests/unit/test_svg_icon_provider.cpp`):**
   - Renders valid Lucide icons at `1.0x`, `1.25x`, and `1.5x` DPR; verifies exact physical image dimensions (`ceil(16 * 1.25) == 20`, `ceil(16 * 1.5) == 24`, `ceil(20 * 1.25) == 25`) and `devicePixelRatio()`.
   - Verifies stroke color substitution (pixel color sampling confirms non-transparent rendered strokes match requested `#22C55E` / `#EF4444` / `#FAFAFA`, not black/default).
   - Verifies `QCache` hit/miss behavior (second request for same `(name, color, px)` increments `cacheHitCount()` without re-parsing SVG; different color or DPR misses and caches separately).
   - Security/negative tests: rejects path traversal (`../`, `foo/bar`), unknown icon name, invalid hex color (falls back safely), out-of-range size/DPR clamped cleanly.
2. **QML Component Tests (`tests/qml/tst_base_components.qml`):**
   - `Theme` token verification: exact hex values, `typeMicro == 11`, content text `>= 12`, `hairline(1.0) == 1.0`, `hairline(1.25) == 0.8`, `hairline(1.5) == 1.333...`, `reducedMotion` toggling `motionFast/Normal/Layout` to `0`.
   - Component instantiation & interaction tests for all 9 `Lcc*` controls:
     - `LccIcon` URL generation and loaded status.
     - `LccButton` all 4 variants, 3 heights (`28`/`32`/`36`), click emission, `disabled` & `loading` click suppression, `Accessible.role`.
     - `LccToggle` click + `Space` key toggle, `34×18` geometry.
     - `LccInput` text entry, `errorText` state & `12px` error label.
     - `LccSelect` open popup, keyboard `Down`/`Enter`/`Esc` selection.
     - `LccCard`, `LccBadge`, `LccToast`, `LccEmptyState` rendering, semantic variants, and `Accessible.*` properties.
3. **Static Hygiene Gate:**
   - Automated check confirming `0` occurrences of `ColorOverlay`, `IconImage`, `MultiEffect`, `Qt5Compat`, hardcoded `#hex` outside `Theme.qml`, emojis, or `file(GLOB)`.
4. **Build & Runtime Verification:**
   - Full build + `ctest` across `windows-msvc-debug`, `windows-msvc-release`, and `windows-msvc-ci` (`/WX`) with `0` warnings and `0` regressions in `LCC-001`–`LCC-003`.
   - `dumpbin /dependents` and `FORBIDDEN_DLLS=NONE` check on `legion-ui.exe` confirming `Qt6Svg.dll` is deployed cleanly and `0` `Qt6Widgets.dll` / GPLv3 DLLs exist.

---

## 7. Phased Implementation Steps, Complexity & Model Recommendations

**Overall Estimated Complexity:** Medium / Low Risk (pure Layer 1/2 UI assets, C++ SVG provider, QML design system, and unit/QuickTest suites; zero Win32/kernel/IPC risk).

| Step | Scope & Deliverables | Independently Verifiable Gate | Recommended Model & Thinking |
|---|---|---|---|
| **Step 1: Assets & Provenance** | Download pinned `Inter v4.1` (3 `.ttf`), `JetBrains Mono v2.304` (2 `.ttf`), and curated `Lucide 1.87.0` SVGs (~40 icons); generate `resources/PROVENANCE.md` with SHA-256 hashes & `resources/resources.qrc` | All SHA-256 hashes verified locally; zero unverified/unlicensed assets | **Carbon (Medium)** or **Neon (Medium)** |
| **Step 2: `LccSvgIconProvider` + Unit Tests** | Implement `src/app/LccSvgIconProvider.hpp/.cpp`, wire `resources.qrc` + `Qt6::Svg` in `src/app/CMakeLists.txt`, add `tests/unit/test_svg_icon_provider.cpp` | Debug build + `ctest -R SvgIconProvider` 100% green (`1.0x`/`1.25x`/`1.5x` DPR, color, cache) | **Neon (Medium)** |
| **Step 3: `Theme.qml` + 9 Base `Lcc*` Components** | Implement `src/ui/qml/DesignSystem/Theme.qml` + all 9 `src/ui/qml/Components/Lcc*.qml` + `src/ui/CMakeLists.txt` (+ optional `main.cpp` font/provider registration if approved) | Debug build succeeds with `0` QML/CMake errors; static hygiene scan clean (`0` hardcoded hex/banned APIs) | **Carbon (High)** *(matches `TASKS.md` profile for `LCC-004`)* |
| **Step 4: `QuickTest` Suite & Full Preset Verification** | Implement `tests/qml/tst_base_components.cpp` & `tst_base_components.qml`, register in `tests/CMakeLists.txt`, run Debug, Release, CI (`/WX`), `dumpbin` DLL audit, update `TASKS.md` / `DEPENDENCIES.md` | Debug, Release, and CI (`/WX`) 100% green (`0` warnings, `0` regressions, `FORBIDDEN_DLLS=NONE`) | **Carbon (Medium)** or **Neon (Medium)** |

---

## 8. Risks, Mitigations & Open Questions for Human Approval

### Risks & Mitigations
- **Variable vs Static Font Weight Selection on Windows DirectWrite:** Static `.ttf` weights (`Inter-Regular.ttf`, `Inter-Medium.ttf`, `Inter-SemiBold.ttf`, `JetBrainsMono-Regular.ttf`, `JetBrainsMono-Medium.ttf`) avoid DirectWrite variable-axis quirks in Qt 6.
- **Qt `QuickTest` on headless/CI Windows runs:** Verify `tst_base_components` works under `ctest` with `windeployqt` deployed DLLs (using `-platform offscreen` or standard `windows` QPA without leaving visible windows open).
- **SVG stroke substitution edge cases:** Lucide 1.87.0 SVGs consistently use `stroke="currentColor"`; `LccSvgIconProvider` will validate the SVG loads cleanly via `QSvgRenderer::isValid()` after substitution.

### Open Questions Requiring Human Decision Before Starting Implementation
1. **`src/app/main.cpp` wiring:** Approve adding ~12 lines to `src/app/main.cpp` in `LCC-004` to load the bundled fonts (`QFontDatabase::addApplicationFont`) and register `LccSvgIconProvider` (`image://lcc-icons`) on `QQmlApplicationEngine`, or keep `main.cpp` untouched until `LCC-005`? *(Recommended: approve wiring in `LCC-004` so `legion-ui.exe` + `windeployqt` verify `Qt6Svg.dll` end-to-end.)*
2. **Asset download:** Confirm permission to fetch the exact pinned upstream releases (`Inter v4.1`, `JetBrains Mono v2.304`, `Lucide 1.87.0`) from GitHub during Step 1 and verify/record their SHA-256 hashes in `resources/PROVENANCE.md`.
3. **Curated Lucide icon set:** Approve including a curated set of ~35–45 Lucide 1.87.0 SVGs covering all `LCC-004` base components, `LCC-005` shell navigation, and the 7 planned modules (rather than bundling all 1,500+ Lucide icons into `legion-ui.exe`).
