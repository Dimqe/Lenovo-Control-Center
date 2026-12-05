# LCC-005 Implementation Plan — Complex UI Components (`LccDataTable`, `LccConfirmDialog`) & Application Shell

> **Status:** Planning & Pre-Implementation Analysis (Awaiting Human Approval)  
> **Task ID:** `LCC-005` (Phase 1 — Shell & Design System)  
> **Verified Git Baseline:** Branch `main`, `HEAD` = `550b18e` (`feat(LCC-004): implement design system and base components`), clean working tree  
> **Frozen Contract Baseline:** `src/core/include/lcc/contracts/` frozen at `b0778e1` (**DO NOT MODIFY**)  
> **Do Not Modify (per `TASKS.md` & `AGENTS.md`):** `src/core/`, `src/platform/win32/DwmTitlebar.*`, `src/platform/win32/SingleInstanceGuard.*`, `src/app/AppController.*`, `src/app/TrayController.*`, `src/app/LccSvgIconProvider.*`, `src/ui/qml/DesignSystem/Theme.qml`, `src/ui/qml/Components/Lcc{Icon,Button,Card,Badge,Input,Toggle,Select,Toast,EmptyState}.qml`, `vcpkg.json`

---

## 1. Exact Scope, Dependencies & Acceptance Criteria

### 1.1. Objective (from `TASKS.md`, `DESIGN_SYSTEM.md`, `ROADMAP.md`, `MODULES.md`)
Complete Phase 1 by building the complex reusable UI controls and assembling the full Windows 11 Application Shell atop the `LCC-003` DWM window foundation and `LCC-004` Design System:
1. **`NavigationController` (`src/app/NavigationController.hpp/.cpp`):** Layer 2 `QObject` managing the 9 top-level routes (7 core modules: `Dashboard`, `Hardware`, `Processes`, `Optimizer`, `Launcher`, `Automation`, `Gaming` + bottom-pinned `Audit Log` and `Settings`), active route state, keyboard-friendly next/previous navigation, and route metadata using Lucide `1.87.0` icons already bundled in `resources/resources.qrc`.
2. **`LccDataTable.qml` (`src/ui/qml/Components/LccDataTable.qml`):** Virtualized `TableView`-based data grid (`34px` header, `36px` row, `#FAFAFA`/`#A1A1AA` contrast via `Theme.textPrimary`/`Theme.textSecondary`, `tnum` tabular figures for numeric columns, row selection with `Theme.accentFocusTint` + `2px` `Theme.accentFocus` bar, `LccEmptyState` empty fallback, keyboard `Up`/`Down`/`Home`/`End`/`Enter`).
3. **`LccConfirmDialog.qml` (`src/ui/qml/Components/LccConfirmDialog.qml`):** Modal confirmation dialog for all future system mutations (`LCC-008`, `LCC-016`–`LCC-020`, `LCC-024`): risk level badge (`Safe` / `Caution` / `Destructive`), optional UAC elevation badge (`shield-exclamation-point`), structured Diff-Preview (`Target`, `Old -> New`), mandatory acknowledgement checkbox for destructive/irreversible actions, strict keyboard focus trap inside the dialog, and `Esc` to cancel.
4. **`LccSidebarNav.qml` (`src/ui/qml/Components/LccSidebarNav.qml`):** Collapsible left navigation rail (`220px` expanded / `56px` collapsed, auto-collapses when window width `< 1120px`, `Theme.motionLayout` `220ms` `Easing.OutCubic` / `0ms` under `reducedMotion`, `1px` right hairline `Theme.borderSubtle`, keyboard `Up`/`Down`/`Enter`/`Space`, `visualFocus` ring).
5. **`CustomTitleBar.qml` (`src/ui/qml/Shell/CustomTitleBar.qml`):** `38px` Win11 DWM-integrated titlebar using `Theme.*` tokens exclusively (replacing the temporary hardcoded-hex titlebar from `LCC-003`), with app brand/title left, centered quick Command Palette button (`Ctrl+K` hint), and right window controls (`Minimize`, `Maximize/Restore` hit-tested as `HTMAXBUTTON`, `Close`), cleanly reporting interactive hit-test rectangles to `DwmTitlebar`.
6. **`StatusBar.qml` (`src/ui/qml/Shell/StatusBar.qml`):** `28px` bottom status strip (`Theme.bgSidebar`, top hairline `Theme.borderSubtle`, `11px` `Theme.typeMicro`) displaying polling rate (`1 Hz` default shell state), `LegionSensorBridge` status (`Disabled` by default), active Gaming/Automation profile indicator (`Idle`), and last audit event summary.
7. **`MainWindow.qml` (`src/ui/qml/Shell/MainWindow.qml`):** Composes `CustomTitleBar`, `LccSidebarNav`, centered workspace canvas (`maxWidth: 1440px`, `24px` horizontal padding or `16px` when width `< 1100px`), and `StatusBar`; binds `Theme.reducedMotion` to `appController.reducedMotion`; wires local `Ctrl+K` shortcut; renders clean route placeholder views via `LccEmptyState` until feature pages arrive in `LCC-008`–`LCC-027`.

### 1.2. Dependencies
- **`LCC-001` (`b0778e1` / `c713d83`):** `DONE` — frozen C++20 contracts (`ActionRiskLevel`, `ActionDiffItem`, `ActionPreview` in `AutomationTypes.hpp` inform `LccConfirmDialog`'s schema).
- **`LCC-002` (`5c292f9`):** `DONE` — SQLite + `EventBus`.
- **`LCC-003` (`d3eb0a9`):** `IN_PROGRESS (Ready for Review)` — `DwmTitlebar`, `AppController`, `TrayController`, `SingleInstanceGuard`, D3D11 RHI bootstrap. All programmatic prerequisites are complete; deferred manual visual `150%` DPI & Win11 Snap Layouts flyout QA will be executed together at the end of `LCC-005`.
- **`LCC-004` (`550b18e`):** `DONE` — `Theme.qml`, `LccSvgIconProvider`, bundled `Inter v4.1` / `JetBrains Mono v2.304` / 42 Lucide `1.87.0` icons, and all 9 base `Lcc*` components.
- **Blocking Research Spikes:** None (`RS-05` and `RS-08` are `VERIFIED`).

### 1.3. Acceptance Criteria (`TASKS.md`, `DESIGN_SYSTEM.md`, `ROADMAP.md`)
- `LccDataTable` scrolls smoothly over **1,000+ rows** without freezes (virtualized `TableView` delegate recycling, `34px` header, `36px` row, `#FAFAFA`/`#A1A1AA` contrast, `tnum` numeric cells).
- `LccConfirmDialog` renders risk level, UAC badge, `Target` / `Old -> New` Diff-Preview, enforces an irreversible-action checkbox when applicable, traps `Tab`/`Shift+Tab` focus strictly inside the dialog while open, and closes on `Esc`.
- `LccSidebarNav` expands (`220px`) and collapses (`56px`) cleanly, auto-collapses below `1120px` window width, and supports `Up`/`Down`/`Enter`/`Space` keyboard navigation.
- `MainWindow.qml` adapts cleanly down to **`960×620`** logical px without clipping or overlap, and centers workspace content at `maxWidth: 1440px` on QHD `2560×1440`.
- `Theme.reducedMotion` is synchronized with `appController.reducedMotion` in `MainWindow.qml` (zero coupling from `src/core/` to QML).
- `DwmTitlebar` hit-test regions remain accurate for `Minimize`, `Maximize/Restore` (`HTMAXBUTTON` Snap Layouts), `Close`, and the centered `Ctrl+K` button across resize, maximize, and DPI changes.
- Zero `ColorOverlay`, `IconImage`, `MultiEffect`, `Qt5Compat`, hardcoded `#hex` outside `Theme.qml` (including removing the temporary hardcoded `#hex` values in `MainWindow.qml`), emojis, AI gradients, or corner radii `> 10px`.
- Automated tests (`tst_confirm_and_table.qml` + `NavigationController` unit coverage) pass 100% across `windows-msvc-debug`, `windows-msvc-release`, and `windows-msvc-ci` (`/WX`) with `0` warnings and `0` regressions in `LCC-001`–`LCC-004`.
- Cold start remains `< 800 ms` and `FORBIDDEN_DLLS=NONE` (`0` `Qt6Widgets.dll` or GPLv3 modules).

### 1.4. Explicitly Out of Scope (Do Not Implement in `LCC-005`)
- No IPC, `legion-helper.exe`, `RollbackEngine`, or `ConfirmDialogBridge` (`LCC-006`–`LCC-008`).
- No telemetry polling, `DashboardPage`, `LccLineChart`, or `HardwarePage` (`LCC-009`–`LCC-013`).
- No global `Ctrl+Shift+Space` hotkey or `LauncherWindow.qml` (`LCC-021`–`LCC-022`); `Ctrl+K` in `LCC-005` only emits a shell signal / shows a lightweight placeholder toast or non-blocking status feedback.
- No business logic or fake telemetry numbers in `StatusBar` or placeholder route views.

---

## 2. Codebase Inspection & Integration Risks

### 2.1. Current Implementation Audit
- **`src/ui/qml/Shell/MainWindow.qml`:** Currently 223 lines with temporary hardcoded hex colors (`#09090B`, `#0C0C0E`, `#16161A`, `#1E1E24`, `#FAFAFA`, `#A1A1AA`, `#EF4444`) and inline titlebar controls syncing `minButton`, `maxButton`, and `closeButton` rects to `dwmTitlebar`. `LCC-005` extracts the titlebar to `CustomTitleBar.qml`, switches all colors/typography/radii to `Theme.*` and `LccIcon`, and adds `LccSidebarNav`, workspace container, and `StatusBar`.
- **`src/ui/CMakeLists.txt`:** `lcc_ui_shell` currently omits `OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/LegionControlCenter/Shell"` (causing a harmless CMake `qmllint` warning) and does not yet import/link `LegionControlCenter.DesignSystem` and `LegionControlCenter.Components`. Adding `OUTPUT_DIRECTORY` and `IMPORTS`/`target_link_libraries` to `lcc_ui_shell` will eliminate that warning and enable clean `qmllint` across Shell QML files.
- **`src/app/DwmTitlebar` (`src/platform/win32/DwmTitlebar.hpp`):** Already supports `setMaximizeButtonRect(x, y, w, h)`, `setInteractiveRect(key, x, y, w, h)`, `clearInteractiveRect(key)`, `minimizeWindow()`, `toggleMaximizeRestore()`, `closeWindow()`, and `showSystemMenu(x, y)`. **No changes to `DwmTitlebar.*` are required.**
- **`src/app/AppController` (`src/app/AppController.hpp`):** Already exposes `reducedMotion`, `systemAnimationsEnabled`, `reducedMotionMode`, `closeToTray`, and `shouldHideOnClose()`. **No changes to `AppController.*` are required.**
- **`resources/resources.qrc`:** All 9 navigation icons (`layout-dashboard`, `cpu`, `activity`, `sliders-horizontal`, `command`, `workflow`, `gamepad-2`, `scroll-text`, `settings`) plus shell/dialog icons (`panel-left`, `shield-exclamation-point`, `shield-check`, `triangle-exclamation-point`, `circle-exclamation-point`, `info`, `x`, `check`, `chevron-up`, `chevron-down`, `inbox`, `search`) are **already bundled** in `LCC-004` — zero new external downloads or asset changes are needed.

### 2.2. Scope Clarifications & Minor Wiring Required (Beyond `TASKS.md` Line 120)
1. **CMake & `main.cpp` minimal registration:**
   - `src/app/CMakeLists.txt`: add `NavigationController.hpp` and `NavigationController.cpp` to `lcc_app_lib`.
   - `src/app/main.cpp`: instantiate `lcc::app::NavigationController navigationController;` and register `engine.rootContext()->setContextProperty(QStringLiteral("navigationController"), &navigationController);` (2–3 lines only).
   - `src/ui/CMakeLists.txt`: add `LccDataTable.qml`, `LccConfirmDialog.qml`, `LccSidebarNav.qml` explicitly to `lcc_ui_components`; add `CustomTitleBar.qml` and `StatusBar.qml` explicitly to `lcc_ui_shell` (plus `IMPORTS` and `OUTPUT_DIRECTORY`); zero `file(GLOB)`.
   - `tests/CMakeLists.txt`: add `tst_confirm_and_table` (`QuickTest` + `windeployqt`) and unit tests for `NavigationController`.
2. **Existing `LCC-003` test compatibility (`test_single_instance.cpp`):**
   - `QtQuickBootstrapTest.MainWindowModuleLoadsWithDirect3D11AndAttachesDwmTitlebar` loads `LegionControlCenter.Shell/MainWindow` with `appController` and `dwmTitlebar` context properties, **without** `navigationController` unless `MainWindow.qml` guards `navigationController` safely (just as it guards `dwmTitlebar ? ...` and `appController ? ...`). Keeping `MainWindow.qml` resilient when `navigationController` is null guarantees zero regressions in `test_single_instance` without modifying `LCC-003` tests.

### 2.3. Key Technical Risks & Mitigations
| Risk | Impact | Mitigation |
|---|---|---|
| **Hit-test desync in `CustomTitleBar`** | Moving/resizing the `Ctrl+K` button or window controls without re-syncing `dwmTitlebar.setInteractiveRect` breaks window drag or clicks | Re-sync hit rects on `widthChanged`, `heightChanged`, `xChanged`, `visibilityChanged`, and `Component.onCompleted` using `mapToItem(rootWindow.contentItem, 0, 0)` |
| **Qt 6 `TableView` virtualization & model flexibility in `LccDataTable`** | `TableView` requires a `QAbstractTableModel` (or `TableModel` from `Qt.labs.qmlmodels`) and explicit `columnWidthProvider` to avoid collapsed columns or delegate leaks | Support any `QAbstractTableModel` (for `LCC-008`/`LCC-016`) AND provide a clean JS/Qt `columns` descriptor + `columnWidthProvider` + `forceLayout()` on resize; test with a real 1,000-row `QAbstractTableModel` in `tst_confirm_and_table` |
| **Focus trap escape in `LccConfirmDialog`** | `Tab` / `Shift+Tab` could leak focus back to the sidebar or titlebar behind the modal | Use `T.Dialog` / `T.Popup` with `modal: true`, `closePolicy: Popup.CloseOnEscape`, explicit `KeyNavigation.tab` / `KeyNavigation.backtab` cycle across dialog controls, and restore focus to the previously active item on close |
| **Sidebar auto-collapse vs manual toggle conflict** | Resizing across `1120px` could fight user manual collapse state | Track `userCollapsed` separately from `autoCollapsed: windowWidth < 1120`; effective `collapsed: autoCollapsed || userCollapsed` (while allowing temporary expand or clear deterministic threshold behavior documented in tests) |
| **960×620 floor & 1080p@150% vertical budget** | `38px` titlebar + `28px` statusbar = `66px` chrome, leaving `554px` workspace height; oversized margins or non-scrolling dialogs could clip | Constrain `LccConfirmDialog` `implicitHeight` to `Math.min(contentHeight, parent.height - Theme.space8)` with internal `Flickable` for long diff lists; keep workspace canvas scrollable |

---

## 3. Proposed File Structure

```text
src/app/
├── NavigationController.hpp       # Layer 2 QObject: 9 routes, currentRouteId, navigateTo(), next/prev
├── NavigationController.cpp       # Deterministic route table (zero <windows.h>, zero core/QML coupling)
├── CMakeLists.txt                 # Add NavigationController.hpp/.cpp to lcc_app_lib
└── main.cpp                       # Register navigationController context property (~3 lines)

src/ui/
├── CMakeLists.txt                 # Add 3 complex Lcc* to lcc_ui_components; CustomTitleBar & StatusBar to lcc_ui_shell
└── qml/
    ├── Components/
    │   ├── LccDataTable.qml       # Virtualized TableView (34px header, 36px row, tnum, keyboard, empty state)
    │   ├── LccConfirmDialog.qml   # Modal risk/UAC/Diff-Preview dialog, focus trap, Esc, irreversible checkbox
    │   └── LccSidebarNav.qml      # 220px/56px sidebar, <1120px auto-collapse, Up/Down keyboard nav
    └── Shell/
        ├── CustomTitleBar.qml     # 38px DWM titlebar, brand, centered Ctrl+K trigger, window controls
        ├── StatusBar.qml          # 28px bottom status bar (1 Hz, SensorBridge, Profile, Audit status)
        └── MainWindow.qml         # Full shell layout, Theme.reducedMotion binding, 960x620..1440px canvas

tests/
├── CMakeLists.txt                 # Register tst_confirm_and_table (QuickTest) & NavigationController tests
└── qml/
    ├── tst_confirm_and_table.cpp  # QuickTest harness + 1000-row QAbstractTableModel fixture + NavigationController
    └── tst_confirm_and_table.qml  # QuickTest suite for LccDataTable, LccConfirmDialog, LccSidebarNav & Shell
```

---

## 4. Phased Implementation Milestones & Model Allocation

Routine C++/QML work is allocated to **Neon Medium**; **Neon High** is reserved strictly for the complex virtualized `TableView` + modal focus-trap milestone (Milestone 2).

| Milestone | Scope & Deliverables | Independently Verifiable Gate | Recommended Model |
|---|---|---|---|
| **Milestone 1: `NavigationController` + CMake Wiring** | Implement `src/app/NavigationController.hpp/.cpp` (9 routes, `currentRouteId`, `navigateTo`, `navigateRelative`, `routeCount`, `routes` `QVariantList` with Lucide 1.87.0 icon names); register in `src/app/CMakeLists.txt` & `src/app/main.cpp`; add unit tests in `tests/unit/test_navigation_controller.cpp` (or inside test suite) | Debug build + `ctest -R NavigationController` 100% green (`0` warnings, `0` regressions) | **Neon Medium** |
| **Milestone 2: `LccDataTable.qml` & `LccConfirmDialog.qml`** | Implement virtualized `TableView` `LccDataTable.qml` (`34px` header, `36px` row, `tnum`, sorting hook, selection, keyboard `Up`/`Down`/`Home`/`End`/`Enter`, `LccEmptyState`) and `LccConfirmDialog.qml` (risk levels, UAC badge, Diff-Preview `Target`/`Old -> New`, irreversible checkbox, strict `Tab`/`Shift+Tab` focus trap, `Esc` cancel); register in `src/ui/CMakeLists.txt` | Debug build + `lcc_ui_components_qmllint` (`0` warnings) + static hygiene scan clean | **Neon High** *(complex Qt 6 `TableView` virtualization, column sizing, and modal focus-trap semantics)* |
| **Milestone 3: `LccSidebarNav`, `CustomTitleBar`, `StatusBar` & `MainWindow` Shell** | Implement `LccSidebarNav.qml` (`220px`/`56px`, `<1120px` auto-collapse, `Up`/`Down`), `CustomTitleBar.qml` (`38px`, `Ctrl+K`, `DwmTitlebar` hit-test sync), `StatusBar.qml` (`28px`), and update `MainWindow.qml` (Theme tokens, `Theme.reducedMotion` binding, `maxWidth: 1440px` canvas, `960×620` floor, `Ctrl+K` shortcut, null-safe `navigationController`); update `src/ui/CMakeLists.txt` | Debug build + `qmllint` (`0` warnings) + `test_single_instance` passes + `legion-ui.exe --smoke-exit` renders D3D11 frame `< 800 ms` | **Neon Medium** |
| **Milestone 4: `tst_confirm_and_table` Suite, Multi-Preset Verification & Visual QA Prep** | Implement `tests/qml/tst_confirm_and_table.cpp` (with 1,000-row `QAbstractTableModel` fixture) and `tests/qml/tst_confirm_and_table.qml` (1000-row scroll, sorting/selection, dialog Diff-Preview/UAC/focus-trap/`Esc`, sidebar `<1120px` auto-collapse & keyboard nav, `960×620` shell fit); run Debug, Release, CI (`/WX`), static hygiene scan, and `dumpbin` DLL audit | Debug, Release, and CI (`/WX`) 100% green (`0` warnings, `0` regressions, `FORBIDDEN_DLLS=NONE`, cold start `< 800 ms`) | **Neon Medium** *(escalate to Neon High only if `TableView` or focus-trap integration tests expose Qt 6.12 edge cases)* |

---

## 5. Testing & Manual Visual QA Requirements

### 5.1. Automated Tests (`ctest`)
1. **`NavigationController` tests:** Default route (`dashboard`), `navigateTo()` valid/invalid route IDs, idempotency on same route, `navigateRelative(+1/-1)` wrap/clamp behavior, all 9 route icon names exist in `LccSvgIconProvider::availableIcons()`.
2. **`tst_confirm_and_table.qml` (`Qt6::QuickTest`):**
   - **`LccDataTable`:** Loads a 1,000-row C++ `QAbstractTableModel`; verifies `34px` header height, `36px` row height, virtualized viewport scrolling (`contentY` jump to row 500 & row 999 without freeze), row selection via click & keyboard (`Down`/`Up`/`Home`/`End`), sort signal emission, and `LccEmptyState` display on a 0-row model.
   - **`LccConfirmDialog`:** Verifies `Safe`/`Caution`/`Destructive` badges, UAC badge visibility (`requiresElevation`), Diff-Preview rendering (`Target`, `Old -> New`), Confirm button disabled until irreversible checkbox is checked when `reversible === false && risk === "destructive"`, `Tab`/`Shift+Tab` focus trap staying inside the dialog, `Esc` emitting `cancelled()` and closing, and Confirm emitting `confirmed()`.
   - **`LccSidebarNav`:** Verifies `220px` expanded width, `56px` collapsed width, automatic collapse when `windowWidth < 1120`, keyboard `Up`/`Down`/`Enter` route activation, and `Accessible.*` roles.
   - **Shell (`CustomTitleBar`, `StatusBar`, `MainWindow`):** Verifies `38px` titlebar, `28px` status bar, `960×620` minimum geometry with zero negative/clipped layout dimensions, `Theme.reducedMotion` synchronization, and `Ctrl+K` shortcut activation.
3. **Static Hygiene Gate:** `0` occurrences of `ColorOverlay`, `IconImage`, `MultiEffect`, `Qt5Compat`, hardcoded `#hex` outside `Theme.qml` (including `MainWindow.qml`), emojis, gradients, `radius > 10`, or `file(GLOB)`.
4. **Full Preset & Binary Verification:** `windows-msvc-debug`, `windows-msvc-release`, `windows-msvc-ci` (`/WX`), `dumpbin /dependents`, `FORBIDDEN_DLLS=NONE`, and Release `legion-ui.exe --smoke-exit` (`< 800 ms`).

### 5.2. Manual Visual QA Checklist (Windows 11 — Includes Deferred `LCC-003` / `LCC-004` Checks)
Per `TESTING.md` §5 and the deferred review notes in `TASKS.md`, `LCC-005` is the first milestone with a complete interactive shell suitable for human visual inspection. Manual visual QA must be explicitly executed (or explicitly marked deferred if not run) for:
- **QHD `2560×1440` at `100%`, `125%`, `150%` DPI:** Crisp `Inter` / `JetBrains Mono` fonts, hairline borders without subpixel blur, sharp Lucide SVGs, centered `1440px` workspace canvas.
- **FHD `1920×1080` at `150%` DPI (`1280×720` logical, `~672px` work area):** `960×620` minimum window fits comfortably with zero clipped controls; sidebar auto-collapses below `1120px`.
- **Win11 Snap Layouts & Multi-DPI Drag (`100% ↔ 150%`):** Hovering `Maximize/Restore` triggers native Win11 Snap Layouts flyout; clicking `Ctrl+K` or `Minimize`/`Close` works reliably; dragging between monitors updates DPI cleanly.
- **Keyboard-only walkthrough & Reduced Motion:** `Tab`/`Shift+Tab` shows `1px solid #3B82F6` focus ring only on keyboard focus; toggling Windows `SPI_GETCLIENTAREAANIMATION` makes all transitions instant (`0 ms`).

---

## 6. Definition of Done (`LCC-005`)

- [ ] `NavigationController`, `LccDataTable`, `LccConfirmDialog`, `LccSidebarNav`, `CustomTitleBar`, `StatusBar`, and updated `MainWindow.qml` implemented strictly within `DESIGN_SYSTEM.md` and `ARCHITECTURE.md` boundaries.
- [ ] Zero modifications to frozen `LCC-001` contracts (`src/core/include/lcc/contracts/`), `src/core/`, `DwmTitlebar.*`, `AppController.*`, `vcpkg.json`, or `LCC-004` base components.
- [ ] `windows-msvc-debug`, `windows-msvc-release`, and `windows-msvc-ci` (`/WX`) build with exit code `0` and `0` compiler warnings in `src/`.
- [ ] `ctest` passes 100% across all three presets (all `LCC-001`–`LCC-004` tests + new `LCC-005` tests).
- [ ] `qmllint` passes with `0` warnings on `lcc_ui_components` and `lcc_ui_shell`, and static hygiene scan reports `0` violations.
- [ ] Release `legion-ui.exe --smoke-exit` renders `< 800 ms` with `FORBIDDEN_DLLS=NONE`.
- [ ] Manual visual QA results (or explicit pending status) documented honestly in `TESTING.md` / `TASKS.md` before final commit approval.
