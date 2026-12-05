# RS-05 Research Spike — Win11 Frameless Window: `QWindowKit` vs Custom `QAbstractNativeEventFilter`

> **Spike ID:** `RS-05`  
> **Blocks:** `LCC-003` (Phase 1 — Qt 6 Quick Bootstrap, Win11 DWM Titlebar & System Tray)  
> **Status:** **`VERIFIED (DECIDED)`** — Chosen approach: **Custom Win32 `QAbstractNativeEventFilter` (`DwmTitlebar`)**  
> **Target Environment Verified:** Windows 11 x64, **Qt 6.12.1 LTS** (`C:\Qt\6.12.1\msvc2022_64`, `win64_msvc2022_64`), **MSVC v143** (`19.44.35230.0`), **Direct3D 11 RHI**, **Per-Monitor V2 DPI + `PassThrough`**

---

## 1. Decision Summary

**Chosen Approach:** Custom Win32 `QAbstractNativeEventFilter` encapsulated in Layer 4 (`src/platform/win32/DwmTitlebar.hpp` / `DwmTitlebar.cpp`).  
**Rejected Alternative:** Third-party library `stdware/qwindowkit` (`QWindowKit`).

---

## 2. Comparative Evaluation (`QWindowKit` vs Custom `QAbstractNativeEventFilter`)

| Criterion | `QWindowKit` (`stdware/qwindowkit`) | Custom `QAbstractNativeEventFilter` (`DwmTitlebar`) |
|---|---|---|
| **Maintenance Status** | Active (`v1.5.0` released `2026-01-18`, `main` `v1.6.0.0`, latest commit `28d474f` on `2026-12-03`, 45 open issues including multi-monitor border/redraw edge cases such as `#152`, `#246`). | Owned directly in `src/platform/win32/DwmTitlebar.*` (~350–450 LOC), zero external upstream lag. |
| **Licensing** | Apache-2.0 (permissive, compatible). | Project-owned C++20 code; uses only public Qt 6.12 LGPLv3 APIs + Windows SDK (`dwmapi`, `user32`, `shell32`). |
| **Qt 6.12.1 Compatibility & LGPLv3 ABI Risk** | **High Risk.** Verified directly in `src/core/CMakeLists.txt` (`QT_INCLUDE_PRIVATE Core Gui`), `src/quick/CMakeLists.txt` (`QT_INCLUDE_PRIVATE Core Gui Quick`), and root `CMakeLists.txt` (`set(QT_NO_PRIVATE_MODULE_WARNING ON)`). Linking against `Qt6::CorePrivate`, `Qt6::GuiPrivate`, and `Qt6::QuickPrivate` breaks binary compatibility across Qt patch updates (`6.12.1 → 6.12.2` for `CVE-2026-123706`) and conflicts with LGPLv3 §4(d) DLL-replacement guarantees (`DEPENDENCIES.md` §7.1, §7.6). | **Zero Risk.** Uses strictly public Qt 6.12.1 APIs (`QAbstractNativeEventFilter`, `QQuickWindow`, `QGuiApplication`, `QScreen`) and documented Win32/DWM APIs (`DwmExtendFrameIntoClientArea`, `DwmSetWindowAttribute`, `WM_NCCALCSIZE`, `WM_NCHITTEST`, `WM_GETMINMAXINFO`, `WM_DPICHANGED`, `WM_SETTINGCHANGE`). 100% ABI-safe across Qt 6.12.x DLL swaps. |
| **`vcpkg` & Build-System Impact** | **Not present in `vcpkg`** at pinned baseline `9eec002df1cd109f8f104cd966a763daf9751489` (`C:\dev\vcpkg\ports\qwindowkit` does not exist). Root `CMakeLists.txt` also appends `/manifest:no` globally to `CMAKE_EXE_LINKER_FLAGS` on MSVC, which would interfere with `src/app/app.manifest` (`asInvoker` + `PerMonitorV2`) unless patched/isolated. | **Zero external dependencies.** No changes to `vcpkg.json` or `builtin-baseline`. Native integration with `app.manifest` and `lcc_apply_compiler_options` (`/W4 /WX`). |
| **Platform Scope & Complexity** | Multi-OS framework (Windows + macOS + X11 + Wayland, Qt 5 + Qt 6, Widgets + Quick) with ~10k+ LOC and custom QML module registration. Unnecessary complexity for a Windows 11-only Qt Quick app. | Purpose-built for Windows 11 22H2+ (Build 22621+) + Qt 6.12 Quick (`Direct3D11`), zero `Qt6Widgets.dll`, ~400 LOC behind Layer 4 boundary. |
| **Win11 Snap Layouts & Multi-DPI** | Supported via Win32 `HTMAXBUTTON` + `WM_NCCALCSIZE`, with historical multi-monitor edge cases when borders are customized. | Direct Win32 control over `WS_CAPTION \| WS_THICKFRAME \| WS_MAXIMIZEBOX \| WS_MINIMIZEBOX \| WS_SYSMENU`, `WM_NCCALCSIZE` (exact `GetSystemMetricsForDpi` maximized insets + auto-hide taskbar support), `WM_NCHITTEST` (`HTMAXBUTTON`, `HTCAPTION`, `HTCLIENT`, DPI-scaled resize edges), `WM_NCLBUTTONDOWN/UP` handling for `HTMAXBUTTON`, `WM_GETMINMAXINFO` DPI-scaled `960×620` minimum, and `WM_DPICHANGED`. |

---

## 3. Empirical Prototype Evidence on Installed Qt 6.12.1

A standalone Win32 + Qt 6.12.1 Quick prototype (`rs05_prototype`, compiled with `MSVC v143` `19.44.35230.0` `/std:c++20 /W4`, `PerMonitorV2` manifest, `PassThrough` rounding policy, and `QSGRendererInterface::Direct3D11`) was built and executed against the two physical monitors attached to the development machine:

- **Monitor 0 (`C27G4Z`, Primary):** `1920×1080`, Work Area `(0,0)..(1920,1032)`, **DPI `96×96` (`100%`)**
- **Monitor 1 (`\\.\DISPLAY1`):** `2560×1600`, Work Area `(-2560,-249)..(0,1267)` (`2560×1516`), **DPI `168×168` (`175%`, fractional HiDPI)**

### Observed Prototype Results (`EXIT_CODE=0`, 0 compiler warnings)

| Check | Result |
|---|---|
| Qt runtime version & RHI backend | `QtVersion=6.12.1`, `FrameSwapped=1`, `GraphicsApi=4 (QSGRendererInterface::Direct3D11)` |
| DWM Win11 attributes | `DwmExtendFrameIntoClientArea` = `S_OK (0x0)`, `DWMWA_WINDOW_CORNER_PREFERENCE (DWMWCP_ROUND)` = `S_OK (0x0)`, `DWMWA_USE_IMMERSIVE_DARK_MODE` = `S_OK (0x0)` |
| Monitor 0 (`100%`, `96 DPI`) Normal | `qtDpr=1`, `htCaption=2 (HTCAPTION)`, `htMax=9 (HTMAXBUTTON)`, `htClose=1 (HTCLIENT)`, `htLeft=10 (HTLEFT)` |
| Monitor 0 (`100%`) Maximized & Restored | `winRect=(-8,-8..1928,1040)` → **`clientSize=1920×1032`** (exact 1:1 match to work area `1920×1032`), `zoomed=1`, `htLeft=1`; restore returns cleanly to original bounds (`zoomed=0`) |
| Transition `Monitor 0 (100%) → Monitor 1 (175%)` | `WM_DPICHANGED` fired; `dpi=168`, **`qtDpr=1.75`** (`PassThrough` fractional DPR preserved without rounding to `2.0`), `clientSize=2128×1398` (exact `1.75×` scaling), `htCaption=2`, `htMax=9 (HTMAXBUTTON)`, `htLeft=10` |
| Monitor 1 (`175%`) Maximized & Restored | `winRect=(-2572,-261..12,1279)` → **`clientSize=2560×1516`** (exact 1:1 match to Monitor 1 work area `2560×1516`, DPI-scaled `12px` frame inset), `zoomed=1`; restore returns cleanly to `2128×1398` |
| Return transition `Monitor 1 (175%) → Monitor 0 (100%)` | `WM_DPICHANGED` fired (`dpiChangedCalls=2`, `lastDpi=96`), `qtDpr=1`, **`clientSize=1216×799`** (exact round-trip, zero DPI drift) |
| Binary DLL dependencies (`dumpbin /dependents`) | Only `Qt6Quick.dll`, `Qt6Gui.dll`, `Qt6Core.dll` — **0 `Qt6Widgets.dll`**, **0 Qt Private DLLs**, **0 GPLv3 modules** |

### Prototype Insight Applied to Production `DwmTitlebar`
- Calling `window->show()` before `DwmTitlebar::attach()` initially adds standard Win32 non-client frame dimensions (`+16×39` at 100% DPI), which become client area once `WM_NCCALCSIZE` removes the titlebar. Production `AppController` / `DwmTitlebar` therefore applies the clamped default logical size (`1200×760`, clamped to `<= 90%` of work area) **after** `DwmTitlebar::attach()` completes `SWP_FRAMECHANGED`, guaranteeing exact logical dimensions on startup.

---

## 4. Known Limitations & Remaining Manual QA

1. **Exact `150%` monitor scaling vs tested `175%`:** The attached secondary monitor is physically configured at `175%` (`168 DPI`, fractional) while the primary is `100%` (`96 DPI`). Fractional HiDPI transition (`1.0 ↔ 1.75`) and `PassThrough` rounding were verified live; exact `125%` and `150%` (`1080p@150%` and `2560×1440@125%/150%`) visual verification remains in the `TESTING.md` manual QA checklist (without altering the user's display settings during automated runs).
2. **Interactive visual verification of OS-rendered Win11 Snap Layouts flyout & mouse drag:** Programmatic verification confirmed the exact Win32/DWM contract (`WS_MAXIMIZEBOX`, `WM_NCHITTEST == HTMAXBUTTON`, `WM_NCHITTEST == HTCAPTION`, `DwmExtendFrameIntoClientArea`, `DWMWCP_ROUND`). Visual hover-flyout and live drag-across-monitor inspection are deferred to manual QA once the complete UI shell lands in `LCC-005` (per user preference not to open an unfinished UI window before `LCC-005`).
3. **Windows 10 fallback:** Legion Control Center targets Windows 11 22H2+ (`Build 22621+`). `DWMWA_WINDOW_CORNER_PREFERENCE` and `DWMWA_BORDER_COLOR` failures on unsupported builds are treated as non-fatal graceful degradation.
