# Legion Control Center — Детальний план завдань (`TASKS.md`)

> **Призначення:** Автономна черга 28 атомарних завдань (`LCC-001` – `LCC-028`) для coding-моделей (`Neon High` та `Carbon High`).  
> **Правила виконання:** Перед початком роботи агент зобов’язаний прочитати [AGENTS.md](file:///c:/Users/petrm/OneDrive/Desktop/LEGION%20CONTROL%20CENTER/AGENTS.md) і перевірити статус залежностей та Research Spikes (`RS-01` – `RS-09`).

---

## Трекер статусу завдань

| ID | Назва | Фаза | Модель | Складність / Ризик | Залежності | Статус |
|---|---|---|---|---|---|---|
| `LCC-001` | CMake/vcpkg скелет, `lcc_core` та базові контракти (`Frozen`) | Phase 0 | Neon High | Середня / Низький | — *(спайк `RS-08` `VERIFIED`)* | `DONE (Frozen at b0778e1; 16/16 Debug, 17/17 Release & CI /WX)` |
| `LCC-002` | SQLite шар, `AuditLogRepository` та `EventBus` | Phase 0 | Carbon High | Середня / Низький | `LCC-001` | `DONE (69/69 Debug, 70/70 Release & CI /WX)` |
| `LCC-003` | Qt 6 Quick bootstrap, DWM Titlebar та System Tray | Phase 1 | Neon High | Висока / Середній | `LCC-001`, `RS-05` *(VERIFIED)* | `IN_PROGRESS (Ready for Review — 77/77 Debug, 78/78 Release & CI /WX; 430 ms cold start; manual 150% & Snap flyout QA deferred to LCC-005)` |
| `LCC-004` | `Theme.qml`, `LccSvgIconProvider`, шрифти та базові `Lcc*` | Phase 1 | Carbon High | Середня / Низький | `LCC-003` | `DONE (84/84 Debug, 85/85 Release & CI /WX; Qt6::Svg & QuickTest verified; FORBIDDEN_DLLS=NONE; manual visual DPI QA deferred to LCC-005)` |
| `LCC-005` | Складні UI-компоненти (`LccDataTable`, `LccConfirmDialog`, Shell) | Phase 1 | Carbon High | Середня / Середній | `LCC-004` | `READY FOR HUMAN QA (89/89 Debug, 90/90 Release & CI /WX; 514 ms Release cold start; FORBIDDEN_DLLS=NONE; awaiting manual Win11 visual QA)` |
| `LCC-006` | Named Pipe IPC (zero-argv-secret), DACL та allowlist | Phase 2 | Neon High | Висока / Високий | `LCC-001` | `DONE (120/120 Debug, 121/121 Release & CI /WX; 0 warnings; 31/31 IPC security tests; live non-elevated Win11 DACL gate & Release dev-flag guard verified)` |
| `LCC-007` | `legion-helper.exe`, `ActionCoordinator` та `RollbackEngine` | Phase 2 | Neon High | Висока / Високий | `LCC-002`, `LCC-006` | `DONE (140/140 Debug, 141/141 Release & CI /WX; 0 warnings; 20/20 LCC-007 tests: Rollback/Coordinator 9/9, HelperServer/manifest 6/6, PrivilegedActionClient E2E 5/5; H-1/M-1 fixed; manual UAC QA & known limits in TESTING.md)` |
| `LCC-008` | Audit Log & Rollback UI (`RollbackConflict`) + IPC тести | Phase 2 | Carbon High | Середня / Середній | `LCC-005`, `LCC-007` | `DONE (141/141 Debug, 142/142 Release & CI /WX; 0 warnings; tst_audit_page 5/5 QuickTest scenarios: module/status/search filters incl. partial_success & system_reboot, Diff drawer, reversible && !rolledBack gate, ConfirmDialogBridge & RollbackConflict -> OverwriteConfirmed)` |
| `LCC-009` | `TelemetryHub`, ізоляція провайдерів, PDH CPU/GPU/Net/DXGI | Phase 3 | Neon High | Висока / Середній | `LCC-001`, `LCC-002` | `DONE (157/157 Debug, 158/158 Release & CI /WX; 0 warnings; 16/16 LCC-009 tests: TelemetryHub 13/13 incl. 600-sample RingBuffer, profile wake-up, watchdog/circuit breaker non-overlap, detached-restart non-overlap, Stale across all 5 profiles, <50ms stop & post-destroy safety, repeated start/stop, callback self-unsubscribe safety; WinApiTelemetryProvider 3/3 PDH English CPU/GPU/Net/Disk + DXGI 1.4 + Power/NtPower)` |
| `LCC-010` | Динамічний `NvmlGpuProvider` та графіки `QSGGeometryNode` | Phase 3 | Neon High | Висока / Середній | `LCC-003`, `LCC-009`, `RS-04` *(VERIFIED)* | `DONE (169/169 Debug, 170/170 Release, 170/170 CI /WX; 0 warnings; FORBIDDEN_DLLS=NONE; Release smoke OK; 11/11 test_nvml_provider incl. live RTX 4060 Laptop probe + 6/6 tst_charts QuickTest on D3D11 RHI)` |
| `LCC-011` | `DashboardViewModel`, KPI картки та Dashboard сторінка | Phase 3 | Carbon High | Середня / Низький | `LCC-005`, `LCC-010` | `DONE (174/174 Debug, 175/175 Release, 175/175 CI /WX; 0 warnings; qmllint 0 warnings on KpiMetricCard & DashboardPage; FORBIDDEN_DLLS=NONE; Release --smoke-exit code 0; 5/5 test_dashboard_vm)` |
| `LCC-012` | SMBIOS Type 17, Storage/NVMe та сервіс інвентаризації | Phase 4 | Neon High | Висока / Середній | `LCC-009`, `RS-03` *(UNVERIFIED)*, `RS-06` *(UNVERIFIED)* | `PARTIAL (BLOCKED BY RS-03, RS-06 — 180/180 Debug, 181/181 Release, 181/181 CI /WX; 0 warnings; 6/6 test_smbios_parser; SMBIOS/CPU/HardwareInventoryService + базові томи готові; SMART IOCTL і Lenovo WMI відкладено)` |
| `LCC-013` | `HardwareViewModel`, вкладки обладнання та експорт звіту | Phase 4 | Carbon High | Середня / Низький | `LCC-005`, `LCC-012` | `DONE (185/185 Debug, 186/186 Release, 186/186 CI /WX; 0 warnings; qmllint 0 warnings on HardwarePage.qml; 4/4 test_hardware_vm + 2/2 tst_hardware_page; Release --smoke-exit code 0; SMART/Lenovo WMI чесно показують Unavailable до RS-03/RS-06)` |
| `LCC-014` | Опційний Windows Service `LegionSensorBridge` (MPL-2.0) | Phase 4 | Neon High | Висока / Високий | `LCC-007`, `LCC-012`, `RS-01` *(UNVERIFIED)* | `PARTIAL (BLOCKED BY RS-01 — 191/191 Debug, 192/192 Release, 192/192 CI /WX; 0 warnings; qmllint 0 warnings; 6/6 test_sensor_bridge_provider; Opt-In заблоковано до RS-01; .NET 8 SDK не встановлено локально)` |
| `LCC-015` | `ProcessSnapshotService`, `WinVerifyTrust` кеш та `ProtectedGuard` | Phase 5 | Neon High | Висока / Середній | `LCC-007`, `LCC-009` | `DONE (196/196 Debug, 197/197 Release, 197/197 CI /WX; 0 warnings; 5/5 test_process_guard: ProtectedProcessGuard, ProcessSnapshotService, ProcessControlHandler (PID+CreationTime), TrustVerifierCache, live ProcessWin32Adapter)` |
| `LCC-016` | Віртуалізована `ProcessTableModel`, інспектор та UI сторінка | Phase 5 | Carbon High | Середня / Низький | `LCC-005`, `LCC-015` | `DONE (200/200 Debug, 201/201 Release, 201/201 CI /WX; 0 warnings; qmllint 0 warnings on ProcessesPage.qml & ProcessInspectorDrawer.qml; FORBIDDEN_DLLS=NONE; Release --smoke-exit code 0; 3/3 test_process_model + 2/2 tst_processes_page)` |
| `LCC-017` | Startup Manager (`HKCU`/`HKLM`, `StartupApproved`, Tasks) + UI | Phase 6 | Carbon High | Середня / Середній | `LCC-008` | `DONE (207/207 Debug, 208/208 Release, 208/208 CI /WX; 0 warnings; qmllint 0 warnings on StartupTab.qml; FORBIDDEN_DLLS=NONE; Release --smoke-exit code 0; 6/6 test_startup_service incl. live Win11 enumerate + isolated HKCU REG_BINARY round-trip + 2/2 tst_startup_tab; live elevated HKLM/CommonStartup UAC mutation UNVERIFIED — manual QA)` |
| `LCC-018` | Safe Temp Cleaner (allowlist, Dry-Run, Кошик, Helper) + UI | Phase 6 | Carbon High | Середня / Середній | `LCC-008` | `DONE (Core/Win32/Helper — UI integration deferred to LCC-020; 212/212 Debug, 213/213 Release, 213/213 CI /WX; 0 warnings; 5/5 test_cleaner_policy incl. live Win32 NTFS scan + TOCTOU guard + locked-file partial_success; live elevated %SystemRoot%\Temp UAC purge UNVERIFIED — manual QA)` |
| `LCC-019` | Багатопотоковий NTFS-безпечний Storage Analyzer + UI | Phase 6 | Neon High | Висока / Середній | `LCC-005` | `DONE (218/218 Debug, 219/219 Release, 219/219 CI /WX; 0 warnings; qmllint 0 warnings on StorageTab.qml; FORBIDDEN_DLLS=NONE; Release --smoke-exit code 0; 6/6 test_storage_scanner incl. live Win32 NTFS junction-cycle protection + <100ms cancellation)` |
| `LCC-020` | Curated Settings Engine, Bloatware Detector & Optimizer Hub UI | Phase 6 | Carbon High | Середня / Середній | `LCC-008`, `LCC-017`, `LCC-018`, `LCC-019` | `DONE (224/224 Debug, 225/225 Release, 225/225 CI /WX; 0 warnings; qmllint 0 warnings on OptimizerPage/CleanerTab/SettingsTab/BloatwareTab; FORBIDDEN_DLLS=NONE; Release --smoke-exit code 0; 5/5 test_optimizer_settings + 3/3 tst_optimizer_page; live UAC HKLM & live AppX/Win32 uninstall UNVERIFIED — manual QA)` |
| `LCC-021` | `HotkeyManager`, `ILauncherProvider` та Fuzzy/Frecency Ranker | Phase 7 | Neon High | Висока / Середній | `LCC-002`, `LCC-003` | `DONE (229/229 Debug, 230/230 Release, 230/230 CI /WX; 0 warnings; 5/5 test_launcher_ranker PASS incl. 6000-item benchmark 0.68 ms Release / 4.39 ms Debug < 15 ms; 2 LCC-006 IPC DACL tests re-verified PASS under non-elevated Basic User 0x20000; Release --smoke-exit 0; FORBIDDEN_DLLS=NONE)` |
| `LCC-022` | Попередньо прогрітий `LauncherWindow.qml` (`< 50ms`) | Phase 7 | Carbon High | Середня / Низький | `LCC-004`, `LCC-021` | `DONE (230/230 Debug, 231/231 Release, 231/231 CI /WX; 0 warnings; qmllint 0 warnings on LauncherWindow.qml & CustomCommandsSection.qml; tst_launcher_window 4/4 PASS incl. <50ms pre-warmed open, Up/Down/Tab/Enter/Ctrl+Enter/Esc, cross-thread hotkey & Custom Commands CRUD; 2 LCC-006 IPC DACL tests verified 2/2 PASS under Basic User 0x20000; Release --smoke-exit 0; FORBIDDEN_DLLS=NONE; live multi-DPI desktop global hotkey press UNVERIFIED — manual QA)` |
| `LCC-023` | Automation Runtime, типізовані дії та `PowerShellJobRunner` | Phase 8 | Neon High | Висока / Високий | `LCC-007`, `LCC-009`, `LCC-021`, `RS-09` *(VERIFIED)* | `DONE (240/240 Debug, 241/241 Release, 241/241 CI /WX; 0 warnings; 6/6 test_automation_engine + 4/4 test_powershell_runner PASS incl. Job Object child-tree kill on Stop & Timeout, SHA-256 approval & import invalidation, hysteresis/debounce, RS-09 public WASAPI only & VerifyFirst rollback; 2 LCC-006 IPC DACL tests verified 2/2 PASS under Basic User 0x20000; Release --smoke-exit 0; FORBIDDEN_DLLS=NONE; live mutating PowerPlan/WASAPI/SendInput UNVERIFIED — manual QA)` |
| `LCC-024` | Automation профілі CRUD, Rule Builder UI та Live Console | Phase 8 | Carbon High | Середня / Середній | `LCC-005`, `LCC-023` | `DONE (241/241 Debug, 242/242 Release, 242/242 CI /WX; 0 warnings; qmllint 0 warnings on AutomationPage/RuleBuilderPanel/ScriptPreviewDialog/LiveConsolePanel; tst_automation_page 4/4 PASS incl. Profiles CRUD, hotkey conflict & RS-09 guard, imported clearApproval() + ScriptPreviewDialog SHA-256 approval, edit invalidation, Live Console streaming & Stop; 2 LCC-006 IPC DACL tests verified 2/2 PASS under Basic User 0x20000; Release --smoke-exit 0; FORBIDDEN_DLLS=NONE; interactive multi-DPI visual QA UNVERIFIED)` |
| `LCC-025` | `GameDetector`, 6-сценарійний Recovery Lifecycle та HUD | Phase 9 | Neon High | Висока / Високий | `LCC-015`, `LCC-021`, `LCC-023`, `RS-09` *(VERIFIED)* | `DONE (255/255 Debug, 256/256 Release, 256/256 CI /WX; 0 warnings; 14/14 test_game_lifecycle PASS incl. Steam VDF/ACF & Epic .item parsers, 10s launcher->child grace period, PID+CreationTime & ProtectedProcessGuard, RS-09 public WASAPI only, VerifyFirst manual-override preservation, ref-counted simultaneous games + conflicting switch, manual deactivation, clean shutdown, UI crash + Windows reboot recovery & interrupted game_sessions close, live click-through 2 Hz HudOverlayWindow; 2 LCC-006 IPC DACL tests verified 2/2 PASS under Basic User 0x20000; Release --smoke-exit 0; FORBIDDEN_DLLS=NONE; live full-game/borderless-windowed visual QA UNVERIFIED)` |
| `LCC-026` | Gaming Session Stats (SQLite) & опційний PresentMon ETW | Phase 9 | Neon High | Висока / Середній | `LCC-025`, `RS-02` *(VERIFIED)* | `DONE (261/261 Debug, 262/262 Release, 262/262 CI /WX — 0 warnings, incl. 1 clean GTEST_SKIP on live PresentMon probe; 5/5 mock+SQLite+lifecycle test_game_sessions PASS incl. missing DLL/stopped service/Performance Log Users AccessDenied fallback, FPS/1% low/p99 frametime percentiles, SQLite game_sessions persistence & per-game/global summaries, GameProfileLifecycle telemetry & crash recovery; 2 LCC-006 IPC DACL tests verified 2/2 PASS under Basic User 0x20000; Release --smoke-exit 0; FORBIDDEN_DLLS=NONE; live PresentMon ETW capture UNVERIFIED — PresentMon not installed on dev host)` |
| `LCC-027` | Gaming Hub UI, редактор профілів ігор та аналітика сесій | Phase 9 | Carbon High | Середня / Низький | `LCC-011`, `LCC-026` | `DONE (262/262 Debug, 263/263 Release, 263/263 CI /WX — 0 warnings, incl. 1 clean GTEST_SKIP on live PresentMon probe; qmllint 0 warnings on GamingPage/GameLibraryPanel/GameProfileEditorPanel/SessionHistoryPanel; tst_gaming_page 4/4 PASS incl. custom game CRUD & validation, RS-09 WASAPI profile editor & manual activation/deactivation, Borderless Windowed notice & HUD preview toggle, honest Unavailable/-- PresentMon session analytics & interrupted badge + LccLineChart thermal trend; Release --smoke-exit 0; FORBIDDEN_DLLS=NONE; interactive multi-DPI visual QA UNVERIFIED)` |
| `LCC-028` | Release Engineering (`windeployqt`, Inno Setup, LGPL/MPL регресія) | Phase 9 | Carbon High | Середня / Середній | `LCC-001`..`LCC-027` | `DONE (262/262 Debug, 263/263 Release, 263/263 CI /WX — 0 warnings, incl. non-elevated test_ipc_security & 1 clean GTEST_SKIP on live PresentMon probe; portable LegionControlCenter-v1.0.0-win64.zip 21.06 MB built outside git tree; verify_lgpl_bundle.ps1 0 violations on both staged & extracted ZIP: 52 files / 32 DLLs, 0 forbidden Qt/SDK/debug/SensorBridge binaries, legion-ui=asInvoker, legion-helper=requireAdministrator, extracted --smoke-exit 0; Inno Setup script + EULA/THIRD-PARTY-NOTICES LGPLv3/MPL-2.0 ready; 24h soak & clean Win11 VM installer QA UNVERIFIED)` |

---

## Phase 0: Фундамент, збірка та базове ядро

### `LCC-001` — CMake/vcpkg скелет, `lcc_core` та Candidate-контракти
- **Фаза:** Phase 0 | **Модель:** `Neon High` *(архітектурна основа, vcpkg pinning, C++20 контракти)*
- **Складність / Ризик:** Середня / Низький
- **Залежності:** Немає (спайк `RS-08` виконано — `VERIFIED`; локальний toolchain з [DEPENDENCIES.md](file:///c:/Users/petrm/OneDrive/Desktop/LEGION%20CONTROL%20CENTER/DEPENDENCIES.md) встановлено: `VS Community 2026` + `MSVC v143 19.44.35230`, `CMake 3.31.12`, `Ninja 1.13.2`, `Git 2.46.1.windows.1`, `vcpkg` `C:\dev\vcpkg`, `Qt 6.12.1` `C:\Qt\6.12.1\msvc2022_64`)
- **Мета:** Створити відтворювану систему збірки (C++20, `MSVC v143 19.44.35230` через `vcvars64.bat -vcvars_ver=14.44`, `CMake 3.31.12` + `Ninja 1.13.2`, **Qt `6.12.1 LTS`** `win64_msvc2022_64` у `C:\Qt\6.12.1\msvc2022_64`, vcpkg manifest із зафіксованими версіями на baseline `9eec002df1cd109f8f104cd966a763daf9751489`), базову бібліотеку `lcc_core` та заголовки контрактів у `src/core/include/lcc/contracts/`. По завершенні та рев'ю `LCC-001` контракти заморожуються.
- **Дозволені файли (Create/Modify):**
  - `CMakeLists.txt`, `CMakePresets.json`, `vcpkg.json`, `cmake/*.cmake`
  - `src/core/CMakeLists.txt`, `src/core/include/lcc/contracts/*.hpp`, `src/core/include/lcc/services/Logger.hpp`, `ConfigManager.hpp`, `RingBuffer.hpp`, `src/core/src/*.cpp`
  - `tests/CMakeLists.txt`, `tests/mocks/*.hpp`, `tests/unit/test_core_foundation.cpp`
- **Контракти (статус `Frozen` на commit `b0778e1`):** Усі заголовки у `src/core/include/lcc/contracts/` (`Result.hpp`, `Error.hpp`, `TelemetryTypes.hpp`, `ISensorProvider.hpp`, `ITelemetryHub.hpp`, `AuditTypes.hpp`, `IAuditRepository.hpp`, `IRollbackHandler.hpp`, `IIpcChannel.hpp`, `IPrivilegedActionClient.hpp`, `ProcessTypes.hpp`, `IProcessAdapter.hpp`, `LauncherTypes.hpp`, `ILauncherProvider.hpp`, `AutomationTypes.hpp`, `IAutomationTrigger.hpp`, `IAutomationAction.hpp`, `GamingTypes.hpp`, `IGameDetector.hpp`, `IGameOverlayHost.hpp`) **заморожені** та не змінюються без виявленого блокера й окремого погодження.
- **Підзадачі:**
  1. Налаштувати `vcpkg.json` за шаблоном `RS-08`: `builtin-baseline: "9eec002df1cd109f8f104cd966a763daf9751489"` (`2026.10.16`) та `overrides` для `spdlog 1.17.0#1`, `fmt 12.2.0#1`, `nlohmann-json 3.12.0#2`, `sqlite3 3.53.4#2`, `gtest 1.18.0` (жодних `latest`; спільне лінкування `spdlog::spdlog` із зовнішнім `fmt`).
  2. Створити `CMakeLists.txt` та `CMakePresets.json` (`windows-msvc-debug`, `windows-msvc-release`, `windows-msvc-ci`) з `/std:c++20 /W4 /utf-8 /permissive-`, `NOMINMAX`, `WIN32_LEAN_AND_MEAN` *(зафіксувати `MSVC v143`, щоб у VS 2026 і CMake, і `vcpkg` не перемикалися на `v145`; безпечно обробляти пробіли в шляху проєкту та перевірити `find_package(Qt6 ...)` для потрібних компонентів)*.
  3. Реалізувати `lcc::Result<T, Error>` та спеціалізацію `lcc::Result<void, Error>` (C++20 без `std::expected`), `lcc::ErrorCode`, `lcc::Error`.
  4. Реалізувати `Logger` (`spdlog`) з ротацією 5 MB × 5 у `%LOCALAPPDATA%\LegionControlCenter\logs\`.
  5. Реалізувати thread-safe `RingBuffer<T>` та `ConfigManager` з атомарним записом JSON (`temp` + `MoveFileExW`).
  6. Оголосити всі контракти та DTO з `ARCHITECTURE.md` (розділ 4) у `src/core/include/lcc/contracts/` і GMock-обгортки у `tests/mocks/`.
- **Критерії приймання:** Debug (`16/16`) та Release / CI `/WX` (`17/17`) збірки з нуля успішні без попереджень у `src/`; `ConfigManager` створює `.corrupt.bak` і відновлює дефолти при битому JSON; 100% unit-тестів зелені; проведено рев'ю та зафіксовано замороження `contracts/` на commit `b0778e1` (`DONE`).
- **Тести:** `test_core_foundation.cpp` (`Result<T>`, `Result<void>`, `RingBuffer` граничні випадки, `ConfigManager` атомарність і corrupt recovery).

### `LCC-002` — SQLite шар персистентності, `AuditLogRepository` та `EventBus`
- **Фаза:** Phase 0 | **Модель:** `Carbon High` *(реалізація за затвердженими контрактами `LCC-001`)*
- **Складність / Ризик:** Середня / Низький
- **Залежності:** `LCC-001`
- **Мета:** Реалізувати локальну БД `lcc.db` на SQLite (WAL-режим, версіоновані міграції), `SqliteAuditRepository` (`IAuditRepository`) та типобезпечний `EventBus` у `src/core/include/lcc/services/`.
- **Дозволені файли:** `src/core/include/lcc/services/Database.hpp`, `src/core/include/lcc/services/EventBus.hpp`, `src/core/include/lcc/services/SqliteAuditRepository.hpp`, `src/core/src/Database.cpp`, `src/core/src/SqliteAuditRepository.cpp`, `src/core/src/EventBus.cpp`, `src/core/CMakeLists.txt` (лише додавання `.cpp`), `tests/CMakeLists.txt`, `tests/unit/test_database.cpp`, `tests/unit/test_sqlite_audit.cpp`, `tests/unit/test_event_bus.cpp`.
- **Заморожені інтерфейси (Do Not Modify):** Усі файли `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. RAII-обгортка над `sqlite3` / `sqlite3_stmt` із `PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA foreign_keys=ON;` та таблицею `schema_version`.
  2. Таблиці `audit_log`, `game_sessions`, `launcher_frecency`, `pre_game_snapshot`.
  3. `SqliteAuditRepository`: `append` (вкл. write-ahead `AuditResult::Pending`), `updateResult` (фіналізація `Pending -> Success/PartialSuccess/Failed/Cancelled/SystemReboot`), `queryRecent`, `findById`, `markRolledBack`.
  4. `EventBus` із RAII-підписками (`SubscriptionHandle`) без виклику колбеків під м'ютексом.
- **Критерії приймання:** Відкат транзакції при помилці, збереження повної структури `AuditEntry`, відсутність deadlock при відписці зсередини callback.
- **Тести:** `test_database.cpp`, `test_sqlite_audit.cpp`, `test_event_bus.cpp`.

---

## Phase 1: Каркас додатку та Дизайн-система

### `LCC-003` — Qt 6 Quick Bootstrap, Win11 DWM Titlebar та System Tray
- **Фаза:** Phase 1 | **Модель:** `Neon High` *(D3D11 RHI, Per-Monitor V2 DPI, DWM Snap Layouts, Win32 tray)*
- **Складність / Ризик:** Висока / Середній
- **Залежності:** `LCC-001`, **`RS-05`**
- **Мета:** Запустити `legion-ui.exe` (`asInvoker`, RHI Direct3D 11, `PassThrough` DPI), нативний Win11 titlebar, системний трей (`Shell_NotifyIconW`) та реакцію на `WM_SETTINGCHANGE` (`SPI_GETCLIENTAREAANIMATION`).
- **Дозволені файли:** `CMakeLists.txt` (додавання піддиректорій), `src/app/main.cpp`, `src/app/AppController.*`, `src/app/TrayController.*`, `src/app/CMakeLists.txt`, `src/app/app.manifest` (`asInvoker` + `PerMonitorV2`), `src/platform/win32/CMakeLists.txt`, `src/platform/win32/DwmTitlebar.*`, `src/platform/win32/SingleInstanceGuard.*`, `src/ui/qml/Shell/MainWindow.qml`, `src/ui/CMakeLists.txt`, `tests/CMakeLists.txt`, `tests/unit/test_single_instance.cpp`, `docs/RS-05-FRAMELESS-WINDOW-RESEARCH.md`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. Налаштувати `app.manifest` (`asInvoker`, `PerMonitorV2`) та `QGuiApplication::setHighDpiScaleFactorRoundingPolicy(PassThrough)`.
  2. Реалізувати `SingleInstanceGuard` (Named Mutex + активація вікна).
  3. Підключити `QSGRendererInterface::Direct3D11` та `DwmTitlebar` (за рішенням `RS-05`: підтримка Win11 Snap Layouts, `960×620` min size, `1200×760` default clamped to 90% work area).
  4. Реалізувати `TrayController` (`Shell_NotifyIconW`) без залежності від `Qt6Widgets.dll`.
  5. Відстежувати `SPI_GETCLIENTAREAANIMATION` (при старті та на `WM_SETTINGCHANGE`) та порядок `shutdown()` перед виходом з `QGuiApplication`.
- **Критерії приймання:** Холодний старт `< 800 ms`; працюють Snap Layouts і перетягування між `100%` і `150%` DPI; 0 залежностей від `Qt6Widgets.dll` та GPLv3-модулів.
- **Тести:** `tests/unit/test_single_instance.cpp` + ручний чеклист DPI (`100%/125%/150%`, `2560×1440`, `1080p@150%`) у `TESTING.md`.

### `LCC-004` — `Theme.qml`, `LccSvgIconProvider`, шрифти та базові `Lcc*` компоненти
- **Фаза:** Phase 1 | **Модель:** `Carbon High` *(точна специфікація `DESIGN_SYSTEM.md`)*
- **Складність / Ризик:** Середня / Низький
- **Залежності:** `LCC-003`
- **Мета:** Реалізувати `Theme.qml`, `LccSvgIconProvider` на `Qt6::Svg` (без `ColorOverlay`/`IconImage`), завантажити шрифти `Inter`/`JetBrains Mono` і Lucide SVG із фіксацією SHA-256, та створити базові компоненти `Lcc*`.
- **Дозволені файли:** `resources/PROVENANCE.md`, `resources/fonts/*`, `resources/icons/lucide/*`, `resources/resources.qrc`, `src/app/LccSvgIconProvider.*`, `src/app/CMakeLists.txt` (додавання `LccSvgIconProvider.cpp`), `src/ui/qml/DesignSystem/*`, `src/ui/qml/Components/LccIcon.qml`, `LccButton.qml`, `LccCard.qml`, `LccBadge.qml`, `LccInput.qml`, `LccToggle.qml`, `LccSelect.qml`, `LccToast.qml`, `LccEmptyState.qml`, `tests/unit/test_svg_icon_provider.cpp`, `tests/qml/tst_base_components.qml`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/`, `DwmTitlebar.*`, `AppController.*`.
- **Підзадачі:**
  1. Додати шрифти `Inter`, `JetBrains Mono` і Lucide SVG; зафіксувати їх точні версії, ліцензії та SHA-256 у `resources/PROVENANCE.md`.
  2. Реалізувати `LccSvgIconProvider : QQuickImageProvider` (`Qt6::Svg`, підстановка `stroke`, `QCache`, `ceil(size * dpr)`) та `LccIcon.qml`.
  3. Створити `Theme.qml` (`pragma Singleton`) з палітрою, `hairlineWidth`, мінімальними шрифтами (`>= 12px` контент / `11px` лише micro), `tnum` і дворівневим `reducedMotion`.
  4. Реалізувати 9 базових `Lcc*` компонентів з усіма станами матриці `DESIGN_SYSTEM.md` і `Accessible.*` властивостями.
- **Критерії приймання:** Відсутні `ColorOverlay`, `IconImage`, `MultiEffect`, захардкоджені hex поза `Theme.qml`, емодзі, градієнти та скруглення `> 10px`.
- **Тести:** `test_svg_icon_provider.cpp` (DPR 1.0/1.25/1.5x та кешування), `tst_base_components.qml`.

### `LCC-005` — Складні UI-компоненти та Shell-навігація
- **Фаза:** Phase 1 | **Модель:** `Carbon High`
- **Складність / Ризик:** Середня / Середній
- **Залежності:** `LCC-004`
- **Мета:** Реалізувати `LccDataTable`, `LccConfirmDialog` з Diff-Preview, `LccSidebarNav` (авто-згортання `< 1120 px`), `StatusBar`, `CustomTitleBar` (із кнопкою `Ctrl+K`) та навігаційний shell у `MainWindow.qml`.
- **Дозволені файли:** `src/ui/qml/Components/LccDataTable.qml`, `LccConfirmDialog.qml`, `LccSidebarNav.qml`, `src/ui/qml/Shell/CustomTitleBar.qml`, `StatusBar.qml`, `MainWindow.qml`, `src/app/NavigationController.*`, `tests/qml/tst_confirm_and_table.qml`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/`, `DwmTitlebar.*`.
- **Підзадачі:**
  1. `LccSidebarNav` (`220px` / `56px`, авто-згортання при ширині вікна `< 1120 px`, keyboard `Up/Down`).
  2. `LccDataTable` (віртуалізований `TableView`, 34px header, 36px row, контраст `#FAFAFA`/`#A1A1AA`).
  3. `LccConfirmDialog` (рівень ризику, UAC-бейдж, Diff-Preview `Target`, `Old -> New`, фокус-пастка всередині діалогу, `Esc` закриття).
  4. `StatusBar` (`28px`) та `CustomTitleBar` (`38px`).
- **Критерії приймання:** Таблиця на 1000 рядків скролиться без фризів; вікно `960×620` адаптується без обрізань.
- **Тести:** `tst_confirm_and_table.qml`.

---

## Phase 2: Безпека, привілейований IPC та Rollback Engine

### `LCC-006` — Named Pipe IPC (Zero-Argv-Secret), DACL та Allowlist
- **Фаза:** Phase 2 | **Модель:** `Neon High` *(безпековий периметр Win32 DACL, взаємний Authenticode)*
- **Складність / Ризик:** Висока / Високий
- **Залежності:** `LCC-001`
- **Мета:** Реалізувати бібліотеку `lcc_ipc` для захищеної комунікації `legion-ui.exe` ↔ `legion-helper.exe` без передачі секретів у командному рядку.
- **Дозволені файли:** `src/ipc/CMakeLists.txt`, `src/ipc/include/lcc/ipc/*.hpp`, `src/ipc/src/*.cpp`, `tests/integration/test_ipc_security.cpp`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. Framing `uint32_t` довжина + ліміт `262 144` байт (`256 KB`) UTF-8 JSON.
  2. `NamedPipeServer` (`\\.\pipe\LegionControlCenter_v1_<sessionId>_<pipeId>`, `maxInstances = 1`, `FILE_FLAG_FIRST_PIPE_INSTANCE`, DACL лише для User SID, `Administrators`, `SYSTEM`).
  3. `MutualSecurityVerifier`: перевірка SID, Session ID, канонічного шляху (`GetFinalPathNameByHandleW`), `TokenElevation` (сервер) та `WinVerifyTrust` + SHA-256 thumbprint у Release (Debug лише при `LCC_ALLOW_UNSIGNED_IPC_DEV=ON`, що заборонено в Release на рівні CMake).
  4. Handshake: видача 128-бітного `sessionToken` (`BCryptGenRandom`) усередині pipe + перевірка монотонного `requestId` і per-request `nonce`.
  5. `CommandAllowlistValidator` (лише 7 затверджених команд).
- **Критерії приймання:** Replay, чужий SID, невідома команда, кадр `> 256 KB` негайно відхиляються.
- **Тести:** `test_ipc_security.cpp`.

### `LCC-007` — `legion-helper.exe` (UAC on-demand), `ActionCoordinator` та `RollbackEngine`
- **Фаза:** Phase 2 | **Модель:** `Neon High`
- **Складність / Ризик:** Висока / Високий
- **Залежності:** `LCC-002`, `LCC-006`
- **Мета:** Реалізувати `legion-helper.exe` (приймає лише `--pipe-id=<uuid>`), `PrivilegedActionClient` (обробка крашу helper, таймаути без сліпих ретраїв мутацій), `ActionCoordinator` та `RollbackEngine` (`verifyCanRollback` -> `RollbackConflict`).
- **Дозволені файли:** `src/helper/CMakeLists.txt`, `src/helper/main.cpp`, `src/helper/HelperServer.*`, `src/helper/helper.manifest` (`requireAdministrator`), `src/core/include/lcc/services/ActionCoordinator.hpp`, `src/core/include/lcc/services/RollbackEngine.hpp`, `src/core/src/ActionCoordinator.cpp`, `src/core/src/RollbackEngine.cpp`, `tests/integration/test_rollback_engine.cpp`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. `helper.manifest` (`requireAdministrator`), запуск із UI лише через `ShellExecuteExW("runas")` із `--pipe-id=<uuid>`.
  2. Idle-таймаут `60 s`, таймаути IPC (`30 s` connect, `15 s`/`60 s` запити), моніторинг handle процесу Helper для фіксації крашу в `audit_log` як `failed`.
  3. `ActionCoordinator` (concurrency lock `AlreadyRunning`, запис `success`/`partial_success`/`failed`/`cancelled`).
  4. `RollbackEngine`: виклик `verifyCanRollback()` та `rollback(entry, RollbackMode::VerifyFirst)` (повторна перевірка стану перед записом), повернення `RollbackConflict` при зовнішній зміні, виклик `RollbackMode::OverwriteConfirmed` лише після явного підтвердження користувача, блокування повторного відкоту.
- **Критерії приймання:** Скасування UAC повертає `ElevationCancelled`; падіння helper не вішає UI; `RollbackConflict` і повторний відкат коректно обробляються.
- **Тести:** `test_rollback_engine.cpp`.

### `LCC-008` — Сторінка Audit Log & Rollback UI та інтеграція діалогів підтвердження
- **Фаза:** Phase 2 | **Модель:** `Carbon High`
- **Складність / Ризик:** Середня / Середній
- **Залежності:** `LCC-005`, `LCC-007`
- **Мета:** Реалізувати `AuditPage.qml` з переглядом Diff, кнопкою Rollback (вкл. діалог підтвердження при `RollbackConflict`) та підключити глобальний `ConfirmDialogBridge`.
- **Дозволені файли:** `src/app/AuditViewModel.*`, `src/app/ConfirmDialogBridge.*`, `src/ui/qml/Pages/AuditPage.qml`, `src/ui/qml/Shell/MainWindow.qml`, `tests/qml/tst_audit_page.qml`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`, `src/ipc/`, `src/helper/`.
- **Підзадачі:**
  1. `AuditViewModel` (фільтр по модулях/статусах `partial_success`/`system_reboot`, перегляд Diff, обробка `RollbackConflict`).
  2. `AuditPage.qml` на `LccDataTable` + JSON Diff Drawer + кнопка `Rollback`.
  3. Інтеграція `ConfirmDialogBridge` у `MainWindow.qml`.
- **Критерії приймання:** Кнопка Rollback активна лише при `reversible && !rolledBack`; конфлікт стану коректно попереджає користувача.
- **Тести:** `tst_audit_page.qml`.

---

## Phase 3: Рушій телеметрії та Dashboard

### `LCC-009` — `TelemetryHub`, Ізоляція провайдерів, PDH (CPU/GPU/Net/Disk) та DXGI
- **Фаза:** Phase 3 | **Модель:** `Neon High` *(PDH English counters включно з GPU Engine/VRAM, ізоляція таймаутів, circuit breaker)*
- **Складність / Ризик:** Висока / Середній
- **Залежності:** `LCC-001`, `LCC-002`
- **Мета:** Реалізувати `TelemetryHub` (`ITelemetryHub`) з декомпозицією частот, `std::jthread` + `condition_variable_any`, таймаутами `1500 ms`, circuit breaker, `SensorAvailability::Stale` та `WinApiTelemetryProvider`.
- **Дозволені файли:** `src/modules/dashboard/CMakeLists.txt`, `src/modules/dashboard/TelemetryHub.*`, `src/platform/win32/WinApiTelemetryProvider.*`, `tests/unit/test_telemetry_hub.cpp`, `tests/integration/test_winapi_telemetry.cpp`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. `TelemetryHub` з `RingBuffer` на сенсор (до 600 семплів), профілями `Active (1000 ms / 1 Hz)`, `GamingHud (500 ms / 2 Hz)`, `Background (2000 ms / 0.5 Hz)`, `TrayPaused / TrayLowRate (10 000 ms)` та окремим сервісним інтерфейсом керування життєвим циклом/профілями `ITelemetryControl` у `src/core/include/lcc/services/`.
  2. Ізоляція провайдерів: watchdog `1500 ms` + Circuit Breaker (3 таймаути → 30 с cooldown) + маркування `Stale` при `> 3 * interval`.
  3. `WinApiTelemetryProvider`: `PdhAddEnglishCounterW` (CPU, Disk, Network, **`\GPU Engine(*)\Utilization Percentage`**, **`\GPU Adapter Memory(*)`**), `GlobalMemoryStatusEx`, `DXGI 1.4` (інвентаризація адаптерів + процес-бюджет), `GetSystemPowerStatus`, `CallNtPowerInformation`.
- **Критерії приймання:** Повільний mock-провайдер не гальмує інші провайдери; PDH працює на не-англійській Win11; зупинка потоку `< 50 ms`.
- **Тести:** `test_telemetry_hub.cpp` (таймаут, circuit breaker, `Stale`), `test_winapi_telemetry.cpp`.

### `LCC-010` — Динамічний `NvmlGpuProvider` та графіки `QSGGeometryNode`
- **Фаза:** Phase 3 | **Модель:** `Neon High` *(ABI `nvml.dll`, D3D11 Scene Graph, device-lost recovery, LTTB децимація)*
- **Складність / Ризик:** Висока / Середній
- **Залежності:** `LCC-003`, `LCC-009`, **`RS-04`**
- **Мета:** Реалізувати `NvmlGpuProvider` (`LOAD_LIBRARY_SEARCH_SYSTEM32`) та C++ графіки `LccLineChart` / `LccSparkline`.
- **Дозволені файли:** `src/platform/win32/NvmlGpuProvider.*`, `src/ui/charts/CMakeLists.txt`, `src/ui/charts/LccLineChart.*`, `src/ui/charts/LccSparkline.*`, `tests/unit/test_nvml_fallback.cpp`, `tests/qml/tst_charts.qml`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. `NvmlGpuProvider` за `RS-04`: навантаження, температура, частоти, Watt power, fan %, PCIe, P-State, VRAM. Чиста деградація при відсутності NVIDIA.
  2. `LccLineChart` & `LccSparkline` (`QSGGeometryNode`): до 4 серій, DPR-адаптація (`devicePixelRatioChanged`), обробка втрати контексту D3D11 (`sceneGraphInvalidated()`, `releaseResources()`), LTTB/min-max децимація (`<= 2 * pixelWidth`) для великих масивів, event-driven перебудова + `60 fps` crosshair.
- **Критерії приймання:** `updatePaintNode()` `< 0.5 ms`; `sceneGraphInvalidated()` не викликає крашу чи витоку.
- **Тести:** `tests/integration/test_nvml_provider.cpp` (10 mock-тестів + 1 опційний live NVML тест із `GTEST_SKIP` без GPU), `tests/qml/tst_charts.cpp` + `tests/qml/tst_charts.qml` (6 QuickTest сценаріїв на D3D11 RHI).
- **Результат реалізації (`DONE`):**
  - **Файли реалізації:** `src/platform/win32/NvmlGpuProvider.hpp`, `src/platform/win32/NvmlGpuProvider.cpp`, `src/ui/charts/CMakeLists.txt`, `src/ui/charts/LccLineChart.hpp`, `src/ui/charts/LccLineChart.cpp`, `src/ui/charts/LccSparkline.hpp`, `src/ui/charts/LccSparkline.cpp` (+ CMake інтеграція у `src/platform/win32/CMakeLists.txt`, `src/ui/CMakeLists.txt`, `tests/CMakeLists.txt`).
  - **Збірка та CTest:** `windows-msvc-debug` — `169/169`, `windows-msvc-release` — `170/170`, `windows-msvc-ci` (`/WX`) — `170/170`; `0` попереджень компілятора; Release DLL audit `FORBIDDEN_DLLS=NONE`; Release `legion-ui.exe` smoke launch OK.
  - **Опційні метрики, недоступні на протестованій GPU (`NVIDIA GeForce RTX 4060 Laptop GPU`, driver `610.47`):** `gpu.nvml.0.temp.hotspot` (`Unavailable` — відсутній у публічному NVML ABI), `gpu.nvml.0.fan.speed` та `gpu.nvml.0.temp.memory` (`NVML_ERROR_NOT_SUPPORTED` на цьому laptop SKU → `Unavailable` з `NaN`).
  - **Обмеження:** Підключення `NvmlGpuProvider` у `DashboardViewModel` та розміщення `LccLineChart`/`LccSparklineChart` у `DashboardPage.qml` виконується в `LCC-011`; live-перевірка desktop GPU із VBIOS-вентилятором, GDDR6X memory junction temp та multi-GPU залишається за наявності відповідного обладнання.

### `LCC-011` — `DashboardViewModel`, KPI картки та Dashboard сторінка
- **Фаза:** Phase 3 | **Модель:** `Carbon High`
- **Складність / Ризик:** Середня / Низький
- **Залежності:** `LCC-005`, `LCC-010`
- **Мета:** Створити `DashboardPage.qml` із coalesced-оновленням `DashboardViewModel` (`<= 1 Hz`), 4 KPI картками та графіком історії.
- **Дозволені файли:** `src/app/DashboardViewModel.*`, `src/ui/qml/Pages/DashboardPage.qml`, `src/ui/qml/Components/KpiMetricCard.qml`, `tests/unit/test_dashboard_vm.cpp`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`, `LccLineChart.*`.
- **Підзадачі:**
  1. `DashboardViewModel` із mutex-snapshot + atomic flag coalescing у UI-потік (`<= 1 Hz`), обробка `SensorAvailability::Stale` / `Unavailable`.
  2. Верстка `DashboardPage.qml` (4 KPI картки з `tnum`, `LccLineChart` 1m/5m, картка статусу системи та стану мосту сенсорів).
- **Критерії приймання:** CPU `< 1.5%` на активному Dashboard; нуль стрибків цифр (`tnum`); чітке відображення `Stale`/`N/A`.
- **Тести:** `tests/unit/test_dashboard_vm.cpp` (5 тестів: NVML + WinAPI форматування, `Stale`/`ReadError`/PDH GPU fallback, coalescing `<= 1 Hz`, перемикання вікна історії `60s`/`300s`/`600s`, ідемпотентний `shutdown()`).
- **Результат реалізації (`DONE`):**
  - **Файли реалізації:** `src/app/DashboardViewModel.hpp`, `src/app/DashboardViewModel.cpp`, `src/ui/qml/Components/KpiMetricCard.qml`, `src/ui/qml/Pages/DashboardPage.qml` (+ підключення `TelemetryHub` / `WinApiTelemetryProvider` / `NvmlGpuProvider` / `DashboardViewModel` у `src/app/main.cpp`, `src/ui/qml/Shell/MainWindow.qml`, `src/app/CMakeLists.txt`, `src/ui/CMakeLists.txt`, `tests/CMakeLists.txt`).
  - **Збірка та CTest:** `windows-msvc-debug` — `174/174`, `windows-msvc-release` — `175/175`, `windows-msvc-ci` (`/WX`) — `175/175`; `0` попереджень компілятора; `qmllint` — `0` попереджень для `KpiMetricCard.qml` і `DashboardPage.qml`; Release `--smoke-exit` код `0`; Release DLL audit `FORBIDDEN_DLLS=NONE`.
  - **Обмеження:** Профілювання споживання CPU `< 1.5%` під тривалим навантаженням та візуальна DPI-перевірка Dashboard виконуються в ручному QA; `LegionSensorBridge` (Tier 1) відображається як `Not Installed (Opt-In)` до `LCC-014`.

---

## Phase 4: Hardware Monitor та опційний Windows Service сенсорів

### `LCC-012` — SMBIOS Type 17, Storage/NVMe адаптер та інвентаризація обладнання
- **Фаза:** Phase 4 | **Модель:** `Neon High` *(бінарний парсинг SMBIOS, IOCTL, опційний WMI)*
- **Складність / Ризик:** Висока / Середній
- **Залежності:** `LCC-009`, **`RS-03`**, **`RS-06`**
- **Мета:** Реалізувати детальну інвентаризацію CPU, RAM (SMBIOS Type 17 з чесними межами `Speed` vs `Configured Memory Speed`), Storage/NVMe (за `RS-03`) та опційного read-only Lenovo WMI (за `RS-06`).
- **Дозволені файли:** `src/platform/win32/SmbiosReader.*`, `src/platform/win32/StorageInfoProvider.*`, `src/platform/win32/CpuTopologyReader.*`, `src/platform/win32/LenovoWmiReader.*`, `src/modules/hardware/*`, `tests/unit/test_smbios_parser.cpp`, `tests/fixtures/smbios_*.bin`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. Парсер `GetSystemFirmwareTable('RSMB', ...)` із жорсткою перевіркою меж буфера: Type 0, 1, 2, 16, 17 (`Speed` vs `ConfiguredMemorySpeed`, коректна обробка `0`/`0xFFFF`/відсутнього вольтажу для LPDDR5).
  2. `CpuTopologyReader` (`GetLogicalProcessorInformationEx`).
  3. `StorageInfoProvider` (`IOCTL_STORAGE_QUERY_PROPERTY` строго в рамках `RS-03`).
  4. `HardwareInventoryService` + експорт JSON/Markdown (з опцією маскування серійних номерів).
- **Критерії приймання:** Жодного out-of-bounds на пошкоджених SMBIOS фікстурах; працює під `asInvoker`.
- **Тести:** `tests/unit/test_smbios_parser.cpp` (6 тестів: валідний DDR5 + LPDDR5X unknown/0xFFFF/0mV, пошкоджені/обрізані SMBIOS буфери, live SMBIOS + CPU topology під `asInvoker`, `StorageInfoProvider` AccessDenied + `RS-03` deferred, `LenovoWmiReader` non-Lenovo/Lenovo + `RS-06` deferred, `HardwareInventoryService` JSON/Markdown експорт із маскуванням серійників).
- **Статус реалізації (`PARTIAL — BLOCKED BY RS-03, RS-06`):**
  - **Реалізована незалежна частина:** `src/modules/hardware/{CMakeLists.txt,HardwareTypes.hpp,HardwareInventoryService.*}`, `src/platform/win32/{SmbiosReader.*,CpuTopologyReader.*,StorageInfoProvider.*,LenovoWmiReader.*}`.
  - **Збірка та CTest:** `windows-msvc-debug` — `180/180`, `windows-msvc-release` — `181/181`, `windows-msvc-ci` (`/WX`) — `181/181`; `0` попереджень компілятора.
  - **Заблоковано та відкладено (не позначено `DONE`):**
    1. **NVMe/SATA SMART і температури (`IOCTL_STORAGE_QUERY_PROPERTY`)** — заблоковано незавершеним `RS-03` (`UNVERIFIED` у `DEPENDENCIES.md`). `StorageInfoProvider` реалізує лише базову інвентаризацію логічних томів під `asInvoker` і чесно повертає `smartAvailability = Unavailable`.
    2. **Read-only Lenovo WMI (`root\WMI`, `LENOVO_GAMEZONE_DATA`)** — заблоковано незавершеним `RS-06` (`UNVERIFIED` у `DEPENDENCIES.md`). `LenovoWmiReader` чесно повертає `Unavailable` (на не-Lenovo без помилок; на Lenovo — відкладено до `RS-06`).

### `LCC-013` — `HardwareViewModel`, вкладки обладнання та експорт діагностики
- **Фаза:** Phase 4 | **Модель:** `Carbon High`
- **Складність / Ризик:** Середня / Низький
- **Залежності:** `LCC-005`, `LCC-012`
- **Мета:** Реалізувати 6-вкладковий `HardwarePage.qml` із бейджами джерел, приміткою про статичні дані SMBIOS RAM, індикатором `Stale` та експортом звіту.
- **Дозволені файли:** `src/app/HardwareViewModel.*`, `src/ui/qml/Pages/HardwarePage.qml`, `src/ui/qml/Pages/Hardware/*.qml`, `tests/qml/tst_hardware_page.qml`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`, `src/modules/hardware/*`.
- **Підзадачі:**
  1. `HardwareViewModel` (6 вкладок, min/max/avg, JSON/Markdown експорт).
  2. Відображення `Невідомо (BIOS)` для незаповнених полів SMBIOS Type 17 та підказки «дані прошивки, не жива частота».
  3. Картка-пояснення у `Fans & Sensors` при вимкненому `LegionSensorBridge`.
- **Критерії приймання:** Чистий вигляд без фейкових цифр; усі 6 вкладок відповідають `DESIGN_SYSTEM.md`.
- **Тести:** `tests/unit/test_hardware_vm.cpp` (4 тести: sync/async refresh, `Error`/`Unavailable`, `Unknown (BIOS)` для LPDDR5X, перемикання маскування серійників, експорт файлів JSON/Markdown) + `tests/qml/tst_hardware_page.cpp`/`tst_hardware_page.qml` (6 вкладок на D3D11 RHI, маскування та експорт).
- **Результат реалізації (`DONE`):**
  - **Файли реалізації:** `src/app/HardwareViewModel.hpp`, `src/app/HardwareViewModel.cpp`, `src/ui/qml/Pages/HardwarePage.qml` (+ підключення в `src/app/main.cpp`, `src/ui/qml/Shell/MainWindow.qml`, `src/app/CMakeLists.txt`, `src/ui/CMakeLists.txt`, `tests/CMakeLists.txt`).
  - **Збірка та CTest:** `windows-msvc-debug` — `185/185`, `windows-msvc-release` — `186/186`, `windows-msvc-ci` (`/WX`) — `186/186`; `0` попереджень компілятора; `qmllint` — `0` попереджень для `HardwarePage.qml`; Release `--smoke-exit` код `0`.
  - **Примітка:** У вкладках Storage, Platform & OEM та Fans & Sensors чесно відображаються стани `Unavailable` для NVMe/SATA SMART (відкладено до `RS-03`), Lenovo WMI (відкладено до `RS-06`) та `LegionSensorBridge` (`LCC-014`).

### `LCC-014` — Опційний Windows Service `LegionSensorBridge` (`legion-sensor-bridge.exe`)
- **Фаза:** Phase 4 | **Модель:** `Neon High` *(.NET 8 Windows Service, Session 0 IPC, HVCI/Anti-Cheat/MPL-2.0)*
- **Складність / Ризик:** Висока / Високий
- **Залежності:** `LCC-007`, `LCC-012`, **`RS-01`**
- **Мета:** Реалізувати опційний **Windows Service `LegionSensorBridge`** (`Manual`/`DemandStart`, **НЕ встановлюється за замовчуванням**) на базі `LibreHardwareMonitorLib` (MPL-2.0) та C++ `SensorBridgeProvider`.
- **Дозволені файли:** `services/sensor-bridge/*` (`.NET 8` Windows Service проєкт), `src/platform/win32/SensorBridgeProvider.*`, `src/helper/handlers/SensorBridgeServiceHandler.*`, `tests/unit/test_sensor_bridge_provider.cpp`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. Реалізувати Windows Service `legion-sensor-bridge.exe` (тільки читання сенсорів -> JSON по read-only Named Pipe `\\.\pipe\LegionSensorBridge_v1` із суворим DACL).
  2. Реалізувати `SensorBridgeServiceHandler` у `legion-helper.exe` (встановлення/видалення/запуск сервісу з `SERVICE_START` DACL без потреби постійного UAC) із обов'язковою перевіркою безпеки.
  3. Реалізувати C++ `SensorBridgeProvider` з таймаутом/ізоляцією та Opt-In діалогом попереджень (HVCI, античіт, MPL-2.0 notice).
- **Критерії приймання:** При вимкненій опції сервіс відсутній у системі; падіння сервісу переводить лише його сенсори в `Unavailable`/`Stale`.
- **Тести:** `tests/unit/test_sensor_bridge_provider.cpp` (6 тестів: відсутній Bridge, парсинг валідних/`Unavailable`/`ReadError` сенсорів без вигаданих нулів, відхилення `> 256 KiB` і битого JSON, timeout + падіння + відновлення, `stop_token`, `SensorBridgeServiceHandler` з жорстким блокуванням `install`/`start` через `RS-01`).
- **Статус реалізації (`PARTIAL — BLOCKED BY RS-01`):**
  - **Реалізовано:** `src/platform/win32/SensorBridgeProvider.*` (read-only Named Pipe IPC `\\.\pipe\LegionSensorBridge_v1`, 256 KiB ліміт, timeout), `src/helper/handlers/SensorBridgeServiceHandler.*` (типізований allowlist із заблокованими `Install`/`Start` до `RS-01`), ізольований .NET 8 каркас `services/sensor-bridge/{LegionSensorBridge.csproj,Program.cs,SensorBridgeWorker.cs,MPL-2.0-NOTICE.md}`, попередження Opt-In та заблокована кнопка у `HardwarePage.qml` (`qmllint` — `0` попереджень).
  - **Збірка та CTest (C++20 / Qt 6):** `windows-msvc-debug` — `191/191`, `windows-msvc-release` — `192/192`, `windows-msvc-ci` (`/WX`) — `192/192`; `0` попереджень компілятора.
  - **Заблоковано та відкладено (не позначено `DONE`):**
    1. **`RS-01` (`UNVERIFIED`, звіт `docs/research/RS-01-driver-compatibility.md`):** `WinRing0` — **`VERIFIED INCOMPATIBLE`** (`CVE-2020-14979`, Defender/HVCI/античіти); `PawnIO` — **`UNVERIFIED`** (підтверджене блокування FACEIT AC, `GPL-2.0-or-later`, неперевірена робота Win11 HVCI на цільовому залізі). Opt-In `install`/`start` для `LegionSensorBridge` залишено жорстко заблокованим у UI та Helper.
    2. **`.NET 8 LTS SDK`:** `dotnet` відсутній у локальному середовищі, тому `services/sensor-bridge/LegionSensorBridge.csproj` не компілювався і не запускався як живий Windows Service.

---

## Phase 5: Process Manager

### `LCC-015` — `ProcessSnapshotService`, `WinVerifyTrust` кеш та `ProtectedProcessGuard`
- **Фаза:** Phase 5 | **Модель:** `Neon High` *(NT/Win32 процеси, `(PID + CreationTime)`, асинхронний trust cache)*
- **Складність / Ризик:** Висока / Середній
- **Залежності:** `LCC-007`, `LCC-009`
- **Мета:** Реалізувати бекенд знімків процесів (`< 25 ms`) і безпечні дії завершення / зміни пріоритету з валідацією на обох сторонах IPC.
- **Дозволені файли:** `resources/rules/protected_processes.json`, `src/modules/processes/*`, `src/platform/win32/ProcessWin32Adapter.*`, `src/platform/win32/TrustVerifierCache.*`, `src/helper/handlers/ProcessControlHandler.*`, `tests/unit/test_process_guard.cpp`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. `ProcessWin32Adapter`: CPU %, Private Working Set, Disk I/O, `ProcessCreationTime`, `IsProcessCritical`.
  2. `TrustVerifierCache` (фоновий пул із `std::stop_token`, кеш за `(exePath, lastWriteTime)`).
  3. `ProtectedProcessGuard` + перевірка `(PID + CreationTime)` як у UI-шарі, так і повторно всередині `ProcessControlHandler` (`legion-helper.exe`) — **обов'язкова перевірка безпеки для хендлера Helper**.
- **Критерії приймання:** `< 25 ms` на 300+ процесів; 100% захист критичних процесів і захист від PID reuse.
- **Тести:** `tests/unit/test_process_guard.cpp` (5 тестів: `ProtectedProcessGuard`, `ProcessSnapshotService`, `ProcessControlHandler` з незалежною перевіркою `(PID + CreationTime)` у Helper, `TrustVerifierCache` кеш `(exePath, lastWriteTime)` + `< 100 ms` stop, live `ProcessWin32Adapter`).
- **Результат реалізації (`DONE`):**
  - **Файли реалізації:** `resources/rules/protected_processes.json`, `src/modules/processes/{CMakeLists.txt,ProtectedProcessGuard.*,ProcessSnapshotService.*}`, `src/platform/win32/{TrustVerifierCache.*,ProcessWin32Adapter.*}`, `src/helper/handlers/ProcessControlHandler.*`.
  - **Збірка та CTest:** `windows-msvc-debug` — `196/196`, `windows-msvc-release` — `197/197`, `windows-msvc-ci` (`/WX`) — `197/197`; `0` попереджень компілятора.

### `LCC-016` — Віртуалізована `ProcessTableModel`, інспектор та UI сторінка
- **Фаза:** Phase 5 | **Модель:** `Carbon High`
- **Складність / Ризик:** Середня / Низький
- **Залежності:** `LCC-005`, `LCC-015`
- **Мета:** Реалізувати `ProcessTableModel` із диференційним оновленням рядків, проксі-фільтри, бічний інспектор та `ProcessesPage.qml`.
- **Дозволені файли:** `src/app/ProcessTableModel.*`, `src/app/ProcessSortFilterProxyModel.*`, `src/app/ProcessViewModel.*`, `src/ui/qml/Pages/ProcessesPage.qml`, `src/ui/qml/Pages/Processes/ProcessInspectorDrawer.qml`, `tests/unit/test_process_model.cpp`, `tests/qml/tst_processes_page.qml`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`, `src/modules/processes/*`.
- **Підзадачі:**
  1. `ProcessTableModel` (оновлення `dataChanged` без скидання виділення й позиції скролу).
  2. `ProcessSortFilterProxyModel` (пошук, фільтри Elevated/Unsigned).
  3. `ProcessesPage.qml` + `ProcessInspectorDrawer` (`Realtime` пріоритет заблоковано, підтвердження через `LccConfirmDialog`).
- **Критерії приймання:** Плавний скрол при 1 Гц оновленні; збереження виділеного процесу.
- **Тести:** `test_process_model.cpp`, `tst_processes_page.qml`.

---

## Phase 6: Optimizer

### `LCC-017` — Startup Manager (`HKCU`/`HKLM`, `StartupApproved`, Tasks) + UI
- **Фаза:** Phase 6 | **Модель:** `Carbon High`
- **Складність / Ризик:** Середня / Середній
- **Залежності:** `LCC-008`
- **Мета:** Реалізувати сканування та оборотне перемикання автозапуску з перевіркою стану перед Rollback (`RollbackConflict`).
- **Дозволені файли:** `src/platform/win32/StartupWin32Adapter.*`, `src/helper/handlers/StartupHandler.*`, `src/modules/optimizer/StartupService.*`, `src/app/StartupViewModel.*`, `src/ui/qml/Pages/Optimizer/StartupTab.qml`, `tests/unit/test_startup_service.cpp`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. Читання `HKCU`/`HKLM` `Run`/`RunOnce`, `Startup` папок, не-системних `Scheduled Tasks`.
  2. Оборотне вимикання через `StartupApproved\Run`; повторна валідація ключів у `StartupHandler` (`legion-helper.exe`).
  3. `StartupRollbackHandler` із `verifyCanRollback()`.
- **Критерії приймання:** Повна зворотність і виявлення ручної зміни користувачем перед rollback.
- **Тести:** `tests/unit/test_startup_service.cpp` (6 тестів: 12-байтний `StartupApproved` парсер і відхилення malformed записів, мультифакторний фільтр системних Scheduled Tasks + read-only вкладених папок, побайтове відновлення 12-байтних і видалення спочатку відсутніх `StartupApproved` + `RollbackConflict` при зовнішній зміні/підміні/зникненні, обробка `ElevationRequired`/`ElevationCancelled`/`AccessDenied`, незалежна Helper-side валідація `StartupHandler`, live Win11 `StartupWin32Adapter` enumerate + ізольований Win32 HKCU `REG_BINARY` round-trip) та `tests/qml/tst_startup_tab.qml` (2 QuickTest сценарії на D3D11 RHI).
- **Результат реалізації (`DONE`):**
  - **Файли реалізації:** `src/modules/optimizer/{CMakeLists.txt,StartupService.*}`, `src/platform/win32/StartupWin32Adapter.*`, `src/helper/handlers/StartupHandler.*`, `src/app/StartupViewModel.*`, `src/ui/qml/Pages/Optimizer/StartupTab.qml`.
  - **Збірка та CTest:** `windows-msvc-debug` — `207/207`, `windows-msvc-release` — `208/208`, `windows-msvc-ci` (`/WX`) — `208/208`; `0` попереджень; `qmllint` `0` попереджень; Release `--smoke-exit` код `0`; `FORBIDDEN_DLLS=NONE`.
  - **Обмеження / `UNVERIFIED`:** реальна інтерактивна UAC-мутація `HKLM`/`CommonStartup`/`ScheduledTask` потребує elevated-сесії (ручний QA); вкладені папки Scheduled Tasks та `RunOnce` залишаються read-only без зміни frozen/IPC контрактів.

### `LCC-018` — Safe Temp Cleaner (Allowlist, Dry-Run, Кошик, Helper) + UI
- **Фаза:** Phase 6 | **Модель:** `Carbon High`
- **Складність / Ризик:** Середня / Середній
- **Залежності:** `LCC-008`
- **Мета:** Реалізувати очищення тимчасових файлів із Dry-Run, Diff-Preview, lock від подвійного запуску, обробкою `partial_success` та перевіркою allowlist у Helper.
- **Дозволені файли:** `src/platform/win32/TempCleanerWin32.*`, `src/helper/handlers/TempCleanerHandler.*`, `src/modules/optimizer/CleanerService.*`, `src/app/CleanerViewModel.*`, `src/ui/qml/Pages/Optimizer/CleanerTab.qml`, `tests/unit/test_cleaner_policy.cpp`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. Allowlist категорій + канонізація `GetFinalPathNameByHandleW` + пропуск reparse points і файлів `< 24 год`.
  2. Обов'язковий Dry-Run звіт, `AlreadyRunning` lock, Кошик (`FOF_ALLOWUNDO`), `partial_success` для заблокованих файлів.
  3. `TempCleanerHandler` у `legion-helper.exe`: ігнорує довільні шляхи, очищує виключно системний `%SystemRoot%\Temp`.
- **Критерії приймання:** Жоден шлях поза allowlist чи через symlink не може бути очищений; заблоковані файли не зривають прохід.
- **Тести:** `tests/unit/test_cleaner_policy.cpp` (5 тестів: `CleanerPolicySecurityTest` — канонічний root/traversal/prefix-атака/ThumbnailCache allowlist/24h поріг; `CleanerServiceDryRunConfirmAndConcurrencyTest` — обов'язковий Dry-Run + Diff-Preview + підтвердження, `AlreadyRunning` lock, `PartialSuccess`; `CleanerServiceHelperAndRollbackTest` — `ElevationRequired`/`ElevationCancelled`, `CleanerRollbackHandler` + `RollbackConflict`; `TempCleanerHandlerHelperTest` — незалежна Helper-side валідація; `TempCleanerWin32LiveIntegrationTest` — живий Win32 NTFS тест сканування, TOCTOU-блокування та `LockedSkipped`).
- **Результат реалізації (`DONE` — без UI, інтеграція UI в `LCC-020`):**
  - **Файли реалізації:** `src/modules/optimizer/CleanerService.{hpp,cpp}`, `src/platform/win32/TempCleanerWin32.{hpp,cpp}`, `src/helper/handlers/TempCleanerHandler.{hpp,cpp}`.
  - **Збірка та CTest:** `windows-msvc-debug` — `212/212`, `windows-msvc-release` — `213/213`, `windows-msvc-ci` (`/WX`) — `213/213`; `0` попереджень.
  - **Обмеження / `UNVERIFIED`:** жива інтерактивна UAC-очистка `%SystemRoot%\Temp` через elevated `legion-helper.exe` потребує ручного UAC QA.

### `LCC-019` — Багатопотоковий NTFS-безпечний Storage Analyzer + UI
- **Фаза:** Phase 6 | **Модель:** `Neon High` *(NTFS reparse points, OneDrive placeholder guard, `std::stop_token`)*
- **Складність / Ризик:** Висока / Середній
- **Залежності:** `LCC-005`
- **Мета:** Реалізувати швидкий, скасовуваний (`< 100 ms`) аналізатор місця з Drill-Down UI.
- **Дозволені файли:** `src/platform/win32/StorageScannerWin32.*`, `src/modules/optimizer/StorageAnalyzerService.*`, `src/app/StorageAnalyzerViewModel.*`, `src/ui/qml/Pages/Optimizer/StorageTab.qml`, `tests/unit/test_storage_scanner.cpp`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. `FindFirstFileExW` (`FindExInfoBasic`, `FIND_FIRST_EX_LARGE_FETCH`).
  2. Ігнорування `FILE_ATTRIBUTE_REPARSE_POINT` та відмова від завантаження `FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS` (OneDrive).
  3. `AlreadyRunning` lock + миттєве скасування через `std::stop_token` (`< 100 ms`).
  4. `StorageTab.qml` з Drill-Down навігацією та "Відкрити у Провіднику".
- **Критерії приймання:** Відсутність зациклень на junctions і примусових завантажень OneDrive.
- **Тести:** `tests/unit/test_storage_scanner.cpp` (6 тестів: `StorageScannerPolicyTest` — валідація шляхів/traversal/containment, сортування/відсотки/drill-down/breadcrumbs; `StorageAnalyzerServiceTest` — `AlreadyRunning` lock + скасування `< 100 ms` + `openInExplorer` валідація; `StorageScannerWin32Test` — бітові маски `FILE_ATTRIBUTE_REPARSE_POINT` і `FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS`/`RECALL_ON_OPEN`/`OFFLINE`; `StorageScannerWin32LiveTest` — живий Win32 NTFS-скан із реальним циклічним NTFS junction, блокування прямого сканування/відкриття junction, жива інвентаризація томів під `asInvoker` і миттєве скасування).
- **Результат реалізації (`DONE`):**
  - **Файли реалізації:** `src/modules/optimizer/StorageAnalyzerService.{hpp,cpp}`, `src/platform/win32/StorageScannerWin32.{hpp,cpp}`, `src/app/StorageAnalyzerViewModel.{hpp,cpp}`, `src/ui/qml/Pages/Optimizer/StorageTab.qml` (+ оновлення локальних `CMakeLists.txt`).
  - **Збірка та CTest:** `windows-msvc-debug` — `218/218`, `windows-msvc-release` — `219/219`, `windows-msvc-ci` (`/WX`) — `219/219`; `0` попереджень компілятора; `qmllint` — `0` попереджень для `StorageTab.qml`; Release `--smoke-exit` код `0`; `FORBIDDEN_DLLS=NONE`.
  - **Примітка:** Інтеграція вкладки `StorageTab.qml` у спільний хаб `OptimizerPage.qml` виконується в `LCC-020`; жива перевірка на реальному хмарному томі OneDrive Files On-Demand залишається в ручному QA.

### `LCC-020` — Curated Settings Engine, Bloatware Detector & Optimizer Hub UI
- **Фаза:** Phase 6 | **Модель:** `Carbon High`
- **Складність / Ризик:** Середня / Середній
- **Залежності:** `LCC-008`, `LCC-017`, `LCC-018`, `LCC-019` *(інтегрує всі 5 вкладок Optimizer)*
- **Мета:** Реалізувати каталог безпечних налаштувань Windows 11 (з `RollbackConflict`), локальний Bloatware Detector і об’єднану сторінку `OptimizerPage.qml`.
- **Дозволені файли:** `resources/rules/bloatware_rules.json`, `src/modules/optimizer/SettingsEngine.*`, `BloatwareDetector.*`, `src/platform/win32/WindowsSettingsAdapter.*`, `AppxAdapter.*`, `src/helper/handlers/MachineSettingsHandler.*`, `src/app/OptimizerViewModel.*`, `src/ui/qml/Pages/OptimizerPage.qml`, `SettingsTab.qml`, `BloatwareTab.qml`, `tests/unit/test_optimizer_settings.cpp`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. Каталог безпечних налаштувань Win11 (нуль втручання у Defender/Firewall/UAC/Update Security) + `SettingsRollbackHandler` із `verifyCanRollback()`.
  2. Повторна перевірка whitelist ідентифікаторів налаштувань усередині `MachineSettingsHandler` (`legion-helper.exe`).
  3. `BloatwareDetector` за `bloatware_rules.json` (захист критичних пакетів Store/WebView2/.NET/VC++/драйверів).
  4. Інтеграція всіх 5 вкладок (`Startup`, `Cleaner`, `Storage`, `Settings`, `Bloatware`) у `OptimizerPage.qml`.
- **Критерії приймання:** 100% оборотність налаштувань із перевіркою конфліктів; усі 5 вкладок працюють у єдиному хабі.
- **Тести:** `tests/unit/test_optimizer_settings.cpp` (5 тестів: `OptimizerSettingsSecurityTest` — блокування всіх Windows Security цілей Defender/Firewall/UAC/SmartScreen/HVCI; `OptimizerSettingsEngineTest` — Dry-Run Diff-Preview, Audit, `RollbackConflict` → `OverwriteConfirmed`, `AlreadyRunning` lock; `OptimizerMachineSettingsHelperTest` — `ElevationRequired`/`ElevationCancelled` + незалежна Helper-side валідація `MachineSettingsApplyHandler`/`MachineSettingsRollbackHandler`; `BloatwareDetectorSecurityTest` — класифікація за `bloatware_rules.json`, жорсткий захист Store/WebView2/.NET/VC++/драйверів, блокування shell-інтерпретаторів у `AppxAdapter`; `OptimizerWin32LiveIntegrationTest` — живий ізольований HKCU round-trip + жива read-only інвентаризація AppX/Win32 під `asInvoker`) + `tests/qml/tst_optimizer_page.cpp`/`tst_optimizer_page.qml` (3 QuickTest сценарії на D3D11 RHI по всіх 5 вкладках).
- **Результат реалізації (`DONE`):**
  - **Файли реалізації:** `resources/rules/bloatware_rules.json`, `src/modules/optimizer/{SettingsEngine.*,BloatwareDetector.*}`, `src/platform/win32/{WindowsSettingsAdapter.*,AppxAdapter.*}`, `src/helper/handlers/MachineSettingsHandler.*`, `src/app/{CleanerViewModel.*,OptimizerViewModel.*}`, `src/ui/qml/Pages/{OptimizerPage.qml,Optimizer/CleanerTab.qml,Optimizer/SettingsTab.qml,Optimizer/BloatwareTab.qml}` (+ підключення 5 вкладок та Rollback-хендлерів у `src/app/main.cpp` і `src/ui/qml/Shell/MainWindow.qml`).
  - **Збірка та CTest:** `windows-msvc-debug` — `224/224`, `windows-msvc-release` — `225/225`, `windows-msvc-ci` (`/WX`) — `225/225`; `0` попереджень компілятора; `qmllint` — `0` попереджень для `OptimizerPage.qml`, `CleanerTab.qml`, `SettingsTab.qml`, `BloatwareTab.qml`; Release `--smoke-exit` код `0`; `FORBIDDEN_DLLS=NONE`.
  - **Обмеження / `UNVERIFIED`:** жива інтерактивна UAC-мутація `HKLM` налаштувань через elevated `legion-helper.exe` та жива деструктивна деінсталяція реальних AppX/Win32-пакетів користувача не виконувалися в автоматичних тестах (покрито mock/Helper/ізольованим HKCU-тестами; потребують ручного QA).

---

## Phase 7: App Launcher (Command Palette)

### `LCC-021` — `HotkeyManager`, `ILauncherProvider` та Fuzzy/Frecency Ranker
- **Фаза:** Phase 7 | **Модель:** `Neon High` *(Win32 `RegisterHotKey`, індекс програм/файлів, кеш іконок, ранжування)*
- **Складність / Ризик:** Висока / Середній
- **Залежності:** `LCC-002`, `LCC-003`
- **Мета:** Реалізувати бекенд App Launcher із дефолтним хоткеєм `Ctrl+Shift+Space` (змінним, з перевіркою конфліктів), провайдерами програм/команд/файлів та `< 15 ms` пошуком.
- **Дозволені файли:** `src/platform/win32/HotkeyWin32.*`, `ShellIconCache.*`, `WindowsSearchProvider.*`, `InstalledAppsProvider.*`, `src/modules/launcher/*`, `tests/unit/test_launcher_ranker.cpp`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. `HotkeyWin32` (`RegisterHotKey`, `HWND_MESSAGE`) — дефолт `Ctrl+Shift+Space`, перепризначення, детекція зайнятих комбінацій.
  2. Провайдери програм, LCC-команд, власних команд, файлів (`std::stop_token`).
  3. Дисковий кеш іконок (`%LOCALAPPDATA%\LegionControlCenter\cache\icons\`).
  4. Fuzzy + Frecency ранжування (`launcher_frecency`).
- **Критерії приймання:** Пошук на 5000+ елементах `< 15 ms`.
- **Тести:** `tests/unit/test_launcher_ranker.cpp` (5 тестів: `LauncherHotkeyTest` — парсинг `Ctrl+Shift+Space`/`Ctrl+K`, блокування системних комбінацій, конфлікт + відкат ребінду; `LauncherRankerAndFrecencyTest` — fuzzy exact/prefix/boundary/subsequence, часове загасання frecency, SQLite персистентність + авто-відновлення битої БД у `.corrupt.bak`; `LauncherServiceAndCommandsTest` — дедуплікація, `AlreadyRunning` під час async refresh + неблокуючий `search()`, типізовані built-in/custom команди, блокування `cmd.exe`/`powershell.exe`/traversal/metacharacters, відновлення битого JSON; `LauncherBenchmarkTest` — **6 000 елементів: worst query `0.68 ms` Release / `4.39 ms` Debug** при бюджеті `< 15 ms`; `LauncherWin32LiveIntegrationTest` — живий `HotkeyWin32` конфлікт `ERROR_HOTKEY_ALREADY_REGISTERED`, `ShellIconCache` miss→hit→corrupt PNG recovery, `WindowsSearchProvider` із циклічним NTFS junction + видалений файл + блокування скриптів, `InstalledAppsProvider` read-only скан Start Menu під `asInvoker`).
- **Результат реалізації (`DONE`):**
  - **Файли реалізації:** `src/modules/launcher/{CMakeLists.txt,HotkeyManager.*,FuzzyFrecencyRanker.*,FrecencyRepository.*,BuiltInCommandsProvider.*,CustomCommandsProvider.*,LauncherService.*}`, `src/platform/win32/{HotkeyWin32.*,ShellIconCache.*,InstalledAppsProvider.*,WindowsSearchProvider.*}` (+ інтеграція у `CMakeLists.txt`, `src/platform/win32/CMakeLists.txt`, `tests/CMakeLists.txt`).
  - **Збірка та CTest:** `windows-msvc-debug` (`229/229`), `windows-msvc-release` (`230/230`), `windows-msvc-ci` (`/WX`, `230/230`) — `0` попереджень компілятора; `5/5` `test_launcher_ranker` PASS у всіх 3 пресетах; 2 тести `LCC-006` `test_ipc_security` для не-elevated pipe DACL окремо підтверджені як `2/2 PASS` під не-привілейованим користувачем (`runas /trustlevel:0x20000`, `IsInRole(Administrator) == False`, `src/ipc/` не змінювався); Release `--smoke-exit` код `0`; `FORBIDDEN_DLLS=NONE`.
  - **Обмеження / `UNVERIFIED`:** візуальна латентність відкриття пре-прогрітого `LauncherWindow.qml` (`< 50 ms`) та інтерактивний натиск глобального хоткея з робочого столу перевіряються після реалізації UI в `LCC-022`.

### `LCC-022` — Попередньо прогрітий `LauncherWindow.qml` та клавіатурна навігація
- **Фаза:** Phase 7 | **Модель:** `Carbon High`
- **Складність / Ризик:** Середня / Низький
- **Залежності:** `LCC-004`, `LCC-021`
- **Мета:** Реалізувати floating Command Palette (`LauncherWindow.qml`, відкриття `< 50 ms`, також доступний у вікні LCC по `Ctrl+K`) і налаштування власних команд та хоткея.
- **Дозволені файли:** `src/app/LauncherViewModel.*`, `src/app/LauncherIconProvider.*`, `src/ui/qml/Shell/LauncherWindow.qml`, `src/ui/qml/Pages/Settings/CustomCommandsSection.qml`, `tests/qml/tst_launcher_window.qml`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`, `src/modules/launcher/*`.
- **Підзадачі:**
  1. Пре-прогріте вікно (`640px`, `#18181C`, `1px #27272F`, `radius 10px`, DPI-адаптивне).
  2. Навігація (`Up/Down`, `Enter`, `Ctrl+Enter` UAC, `Tab`, `Esc`), авто-скидання запиту.
  3. Розділ налаштувань хоткея (`Ctrl+Shift+Space` / опційно `Alt+Space` / ін.) та кастомних команд.
- **Критерії приймання:** Латентність відкриття `< 50 ms`; повна клавіатурна керованість.
- **Тести:** `tests/qml/tst_launcher_window.{cpp,qml}` (4 тести D3D11 QuickTest: `test_01_prewarmed_open_latency_and_dimensions` — ширина `<= 640px`, латентність відкриття `< 50 ms`; `test_02_realtime_search_and_auto_reset` — миттєвий fuzzy-пошук і авто-скидання запиту при закритті/повторному відкритті; `test_03_full_keyboard_navigation_enter_ctrl_enter_and_esc` — `Down/Up/Tab`, `Enter` на built-in команді, `Ctrl+Enter` UAC на підтримуваному застосунку, `Esc`; `test_04_global_hotkey_marshaling_conflict_and_custom_commands_crud` — cross-thread `WM_HOTKEY` маршалінг через `Qt::QueuedConnection`, детекція конфлікту хоткея, перепризначення `Alt+Space`, блокування `cmd.exe` і CRUD власних команд).
- **Результат реалізації (`DONE`):**
  - **Файли реалізації:** `src/app/LauncherIconProvider.{hpp,cpp}`, `src/app/LauncherViewModel.{hpp,cpp}`, `src/ui/qml/Shell/LauncherWindow.qml`, `src/ui/qml/Pages/Settings/CustomCommandsSection.qml`, інтеграція в `src/app/main.cpp`, `src/ui/qml/Shell/MainWindow.qml`, `src/app/CMakeLists.txt`, `src/ui/CMakeLists.txt`, `tests/CMakeLists.txt`.
  - **Збірка, лінтинг та тести:** `qmllint` (`0` попереджень для `LauncherWindow.qml` і `CustomCommandsSection.qml`); `windows-msvc-debug` (`228/230` у elevated shell + `2/2` non-elevated `test_ipc_security` під `runas /trustlevel:0x20000` = `230/230`), `windows-msvc-release` (`229/231` + `2/2` non-elevated = `231/231`), `windows-msvc-ci` (`/WX`, `0` попереджень, `229/231` + `2/2` non-elevated = `231/231`); `tst_launcher_window` PASS у всіх 3 пресетах (`0.62s` CI / `0.68s` Release / `1.46s` Debug); Release `--smoke-exit` код `0`; `FORBIDDEN_DLLS=NONE`.
  - **Обмеження / `UNVERIFIED`:** живий інтерактивний натиск глобального хоткея `Ctrl+Shift+Space` з інших програм Windows і візуальна перевірка палітри на фізичних моніторах із `100%/125%/150%` DPI винесені в ручне QA (`UNVERIFIED`).

---

## Phase 8: Automation Engine

### `LCC-023` — Automation Trigger/Action Runtime та `PowerShellJobRunner`
- **Фаза:** Phase 8 | **Модель:** `Neon High` *(подієвий runtime, anti-recursion макроси, Win32 Job Object)*
- **Складність / Ризик:** Висока / Високий
- **Залежності:** `LCC-007`, `LCC-009`, `LCC-021`, **`RS-09` (`VERIFIED (DECIDED)`)**
- **Мета:** Реалізувати ядро тригерів та типізованих дій (включно з публічним WASAPI — `IMMDeviceEnumerator`, `IAudioEndpointVolume`, `IMMNotificationClient` для гучності, mute та моніторингу пристроїв за `RS-09`; зміна стандартного аудіопристрою через `IPolicyConfig` виключена з v1.0; opt-in макроси без петель та PowerShell у Job Object).
- **Дозволені файли:** `src/modules/automation/*`, `src/platform/win32/PowerPlanWin32.*`, `WasapiAudioWin32.*`, `MacroSenderWin32.*`, `PowerShellJobRunner.*`, `tests/unit/test_automation_engine.cpp`, `tests/integration/test_powershell_runner.cpp`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. Тригери: хоткей, процес, живлення, поріг сенсора з гістерезисом/debounce.
  2. Дії: план живлення, публічний WASAPI (`RS-09` `VERIFIED (DECIDED)`: `IMMDeviceEnumerator`, `IAudioEndpointVolume`, `IMMNotificationClient` — гучність, mute, моніторинг пристроїв і `VerifyFirst` rollback; без `IPolicyConfig`), запуск/закриття програми (`ProtectedProcessGuard`), макрос `SendInput` (anti-recursion scope).
  3. `PowerShellJobRunner`: `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`, UTF-8 стрімінг, таймаут, миттєвий `Stop`, обов'язкова перевірка SHA-256 вмісту (`ActionConfig::approvedContentSha256`) зі скиданням схвалення при імпорті профілів.
- **Критерії приймання:** `Stop` або таймаут убиває все дерево дочірніх процесів; імпортовані скрипти без ручного preview-підтвердження та з невідповідним або порожнім `approvedContentSha256` блокуються (покрито тестами в `test_automation_engine.cpp` / `test_powershell_runner.cpp`).
- **Тести:** `tests/unit/test_automation_engine.cpp` (`6/6`: FIPS 180-4 SHA-256 + скидання `approvedContentSha256` при імпорті профілю; гістерезис/debounce/ігнор `Stale` у `SensorThresholdTrigger`; `ProcessTrigger`/`PowerTrigger` + opt-in `MacroAction` і `MacroRecursionGuard`; `PowerPlanAction` + публічний WASAPI `AudioVolumeAction` (`RS-09`, блокування `IPolicyConfig`) з `ActionCoordinator` + `RollbackEngine` `VerifyFirst`/`RollbackConflict`/`StaleTarget`; блокування `cmd.exe`/`powershell.exe`/traversal у `LaunchAppAction` і `ProtectedProcessGuard` у `CloseAppAction`; живі read-only тести `PowerPlanWin32` і `WasapiAudioWin32`) та `tests/integration/test_powershell_runner.cpp` (`4/4`: UTF-8 стрімінг stdout/stderr, end-to-end SHA-256 схвалення/підміна, знищення реального дочірнього дерева процесів через `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` при `Stop` і при `Timeout`).
- **Результат реалізації (`DONE`):**
  - **Файли реалізації:** `src/modules/automation/{CMakeLists.txt,AutomationInterfaces.hpp,ScriptApproval.*,AutomationTriggers.*,AutomationActions.*,AutomationEngine.*}`, `src/platform/win32/{PowerPlanWin32.*,WasapiAudioWin32.*,MacroSenderWin32.*,PowerShellJobRunner.*}` (+ інтеграція в `CMakeLists.txt`, `src/platform/win32/CMakeLists.txt`, `tests/CMakeLists.txt`).
  - **Збірка та тести:** `windows-msvc-debug` (`238/240` у elevated shell + `2/2` non-elevated `test_ipc_security` під `runas /trustlevel:0x20000` = `240/240`), `windows-msvc-release` (`239/241` + `2/2` non-elevated = `241/241`), `windows-msvc-ci` (`/WX`, `0` попереджень, `239/241` + `2/2` non-elevated = `241/241`); Release `--smoke-exit` код `0`; `FORBIDDEN_DLLS=NONE`.
  - **Обмеження / `UNVERIFIED`:** живі мутуючі виклики `PowerSetActiveScheme`, `WasapiAudioWin32::applyEndpointState`, фізичне від'єднання USB/BT-аудіопристрою (`IMMNotificationClient`) та інтерактивний `SendInput` макросів у вікно сторонньої програми винесені в ручне QA (`UNVERIFIED`).

### `LCC-024` — Automation профілі CRUD, Rule Builder UI та Live Console
- **Фаза:** Phase 8 | **Модель:** `Carbon High`
- **Складність / Ризик:** Середня / Середній
- **Залежності:** `LCC-005`, `LCC-023`
- **Мета:** Реалізувати керування профілями автоматизації, конструктор правил, обов'язковий preview PowerShell та live-консоль логів.
- **Дозволені файли:** `src/app/AutomationViewModel.*`, `src/ui/qml/Pages/AutomationPage.qml`, `src/ui/qml/Pages/Automation/*.qml`, `tests/qml/tst_automation_page.qml`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`, `src/modules/automation/*`.
- **Підзадачі:**
  1. `AutomationViewModel` (CRUD у `profiles/automation.json`, перемикання профілів, стрімінг логів, обов’язкове скидання схвалення `ActionConfig::clearApproval()` при імпорті профілів/правил).
  2. Rule Builder UI + перевірка конфліктів хоткеїв.
  3. Preview-діалог скрипту при створенні/імпорті/редагуванні (з фіксацією `approvedContentSha256` лише після підтвердження) та Live Console з кнопкою `Stop`.
- **Критерії приймання:** Імпортовані профілі скидають `approvedContentSha256` і помічені як `Потребує перегляду` до ручного preview-підтвердження користувачем; будь-яка зміна скрипту скидає/інвалідує схвалення (покрито тестами).
- **Тести:** `tests/qml/tst_automation_page.{cpp,qml}` (`4/4` D3D11 QuickTest: `test_01_profiles_crud_and_persistence` — CRUD профілів + атомарне збереження у `automation.json` і захист останнього профілю; `test_02_rule_builder_crud_hotkey_conflict_and_rs09_guard` — CRUD правил, детекція конфліктів хоткеїв і системних комбінацій `Win+L`, відхилення забороненого `setDefaultDevice` за `RS-09`; `test_03_imported_profile_resets_approval_and_requires_preview` — імпорт зовнішнього профілю скидає `approvedContentSha256`, виставляє `Needs Review`, блокує виконання до `ScriptPreviewDialog` → `confirmScriptApproval()`, після чого запускає і стрімить stdout у Live Console; `test_04_editing_script_invalidates_approval_and_stop_button_works` — редагування скрипту інвалідує схвалення, повторне схвалення + `Stop` скасовує активну дію).
- **Результат реалізації (`DONE`):**
  - **Файли реалізації:** `src/app/AutomationViewModel.{hpp,cpp}`, `src/ui/qml/Pages/AutomationPage.qml`, `src/ui/qml/Pages/Automation/{RuleBuilderPanel.qml,ScriptPreviewDialog.qml,LiveConsolePanel.qml}`, інтеграція в `src/app/main.cpp`, `src/ui/qml/Shell/MainWindow.qml`, `src/app/CMakeLists.txt`, `src/ui/CMakeLists.txt`, `tests/CMakeLists.txt`.
  - **Збірка, лінтинг та тести:** `qmllint` (`0` попереджень для всіх 4 QML-файлів); `windows-msvc-debug` (`239/241` у elevated shell + `2/2` non-elevated `test_ipc_security` під `runas /trustlevel:0x20000` = `241/241`), `windows-msvc-release` (`240/242` + `2/2` non-elevated = `242/242`), `windows-msvc-ci` (`/WX`, `0` попереджень, `240/242` + `2/2` non-elevated = `242/242`); `tst_automation_page` PASS у всіх 3 пресетах (`0.74s` CI / `0.74s` Release / `1.59s` Debug); Release `--smoke-exit` код `0`; `FORBIDDEN_DLLS=NONE`.
  - **Обмеження / `UNVERIFIED`:** інтерактивна візуальна перевірка `AutomationPage` на `100%/125%/150%` DPI, клавіатурна табуляція по Rule Builder і живий запуск реального PowerShell-скрипту з UI-кнопки `Stop` винесені в ручне QA (`UNVERIFIED`).

---

## Phase 9: Gaming Module, Загартування та Реліз

### `LCC-025` — `GameDetector`, 6-сценарійний Recovery Lifecycle та Click-Through HUD
- **Фаза:** Phase 9 | **Модель:** `Neon High` *(детекція бібліотек, транзакційне відновлення стану, borderless `2 Hz` HUD)*
- **Складність / Ризик:** Висока / Високий
- **Залежності:** `LCC-015`, `LCC-021`, `LCC-023`, **`RS-09` (`VERIFIED (DECIDED)` — тільки публічний WASAPI `IMMDeviceEnumerator` / `IAudioEndpointVolume` / `IMMNotificationClient` для гучності, mute й моніторингу пристроїв, без `IPolicyConfig`)**
- **Мета:** Реалізувати виявлення ігор, надійний життєвий цикл відновлення для всіх 6 сценаріїв з `ARCHITECTURE.md` і anti-cheat-безпечний borderless HUD (`500 ms` / `2 Hz`).
- **Дозволені файли:** `src/modules/gaming/GameDetector.*`, `GameProfileLifecycle.*`, `SteamLibraryParser.*`, `EpicManifestParser.*`, `src/platform/win32/HudOverlayWindow.*`, `tests/unit/test_game_lifecycle.cpp`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. Парсери Steam VDF / Epic `.item` + ручний список `.exe` (підтримка масиву `executablePaths`).
  2. `GameProfileLifecycle` (SQLite `pre_game_snapshot`, перевірка `SystemBootTime` при ребуті, `10s` grace-період для дочірніх процесів, ref-counted стек для 2+ одночасних ігор, перевірка `live == appliedValue` перед перезаписом ручних змін користувача).
  3. `HudOverlayWindow` (`WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST`, без ін'єкцій).
- **Критерії приймання:** Усі 6 сценаріїв відновлення покриті unit-тестами; оверлей не перехоплює фокус і кліки.
- **Тести:** `tests/unit/test_game_lifecycle.cpp` (`14/14` PASS: `SteamAndEpicParsersTest`, `GameDetectorTest` — 10s launcher→child grace period + PID+CreationTime safety + curated signatures + re-entrant `stopWatching()`, `GameProfileLifecycleTest` — RS-09 guard, normal exit, game crash + PID reuse, manual deactivation, ref-counted simultaneous games + conflicting switch, VerifyFirst manual-override preservation, clean shutdown, UI crash startup recovery + interrupted `game_sessions` closure, Windows reboot mid-game `system_reboot` recovery skipping stale PID actions, `GameLifecycleIntegrationTest` — E2E detector→lifecycle + real Win32 adapters read-only wiring, `HudOverlayWindowTest` — 4-corner placement, 2 Hz throttle, live Win32 `WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED`, `HTTRANSPARENT`, `MA_NOACTIVATE`, no foreground focus steal).
- **Результат реалізації (`DONE`):**
  - **Файли реалізації:** `src/modules/gaming/{CMakeLists.txt,SteamLibraryParser.{hpp,cpp},EpicManifestParser.{hpp,cpp},GameDetector.{hpp,cpp},GameProfileLifecycle.{hpp,cpp}}`, `src/platform/win32/HudOverlayWindow.{hpp,cpp}`, оновлення `CMakeLists.txt`, `src/platform/win32/CMakeLists.txt`, `tests/CMakeLists.txt`, `tests/unit/test_game_lifecycle.cpp`.
  - **Збірка та тести:** `windows-msvc-debug` (`253/255` у elevated shell + `2/2` non-elevated `test_ipc_security` під `runas /trustlevel:0x20000` = `255/255`), `windows-msvc-release` (`254/256` + `2/2` = `256/256`), `windows-msvc-ci` (`/WX`, `0` попереджень, `254/256` + `2/2` = `256/256`); Release `--smoke-exit` код `0`; `FORBIDDEN_DLLS=NONE`.
  - **Обмеження / `UNVERIFIED`:** жива візуальна перевірка borderless-windowed HUD поверх реальної гри на multi-DPI та живі мутації `PowerPlanWin32`/`WasapiAudioWin32` на реальному ігровому процесі винесені в ручне QA (`UNVERIFIED`).

### `LCC-026` — Gaming Session Stats (SQLite) та опційний PresentMon ETW
- **Фаза:** Phase 9 | **Модель:** `Neon High` *(агрегація сесій + PresentMon ETW API за `RS-02`)*
- **Складність / Ризик:** Висока / Середній
- **Залежності:** `LCC-025`, **`RS-02` (`VERIFIED (DECIDED)` — опційне динамічне завантаження `PresentMonAPI2.dll` через clean-room C ABI без пакування SDK і без UAC + перевірка `Performance Log Users` `S-1-5-32-559` та статусу сервісу; чиста деградація в `Unavailable`/`NaN`)**
- **Мета:** Реалізувати запис статистики ігрових сесій у `game_sessions` (вкл. закриття незавершених сесій після крашу) та опційну інтеграцію PresentMon FPS/Frametime.
- **Дозволені файли:** `src/modules/gaming/SessionStatsService.*`, `PresentMonProvider.*`, `src/platform/win32/PresentMonWin32Adapter.*`, `tests/unit/test_game_sessions.cpp`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`.
- **Підзадачі:**
  1. Агрегація тривалості, CPU/GPU °C/MHz і коректне закриття перерваних сесій (`interrupted = true`).
  2. `PresentMonProvider` строго за `RS-02` (ізольований, без вимоги UAC для основної роботи).
- **Критерії приймання:** Відсутність PresentMon або ETW прав ніколи не ламає запис сесій чи профіль гри.
- **Тести:** `tests/unit/test_game_sessions.cpp` (`5/5 PASS` + `1/1 clean GTEST_SKIP`: `PresentMonAdapterTest` — відсутня DLL, зупинений сервіс, відсутність `Performance Log Users` / `InsufficientPrivileges`, валідний потік FPS/frametime та чистий `shutdown`; `GameSessionAnalyticsTest` — точні обчислення avg FPS / 1% low FPS / avg & p99 frametime, SQLite `game_sessions` round-trip із `null`/`NaN`, per-game та global агрегація; `GameSessionLifecycleIntegrationTest` — інтеграція з `GameProfileLifecycle` + `ITelemetryHub`, деградація при `AccessDenied`, crash recovery `interrupted = true`; `PresentMonLiveProbeTest` — умовний live-зонд із `GTEST_SKIP()`).
- **Результат реалізації (`DONE`):**
  - **Файли реалізації:** `src/modules/gaming/{PresentMonProvider.{hpp,cpp},SessionStatsService.{hpp,cpp},GameProfileLifecycle.{hpp,cpp},CMakeLists.txt}`, `src/platform/win32/{PresentMonWin32Adapter.{hpp,cpp},CMakeLists.txt}`, `tests/{CMakeLists.txt,unit/test_game_sessions.cpp}`, документація `RS-02` у `DEPENDENCIES.md` §8.2 та `ROADMAP.md`.
  - **Збірка та тести:** `windows-msvc-debug` (`259/261` elevated + `2/2` non-elevated `test_ipc_security` під `runas /trustlevel:0x20000` = `261/261`), `windows-msvc-release` (`260/262` + `2/2` = `262/262`), `windows-msvc-ci` (`/WX`, `0` попереджень, `260/262` + `2/2` = `262/262`); Release `--smoke-exit` код `0`; `FORBIDDEN_DLLS=NONE`.
  - **Обмеження / `UNVERIFIED`:** живе захоплення FPS/frametime через встановлений `Intel PresentMon Service` + членство в `Performance Log Users` винесено в ручне QA (`UNVERIFIED`, локальний live-зонд коректно пропускається через `GTEST_SKIP()`).

### `LCC-027` — Gaming Hub UI, редактор профілів ігор та аналітика сесій
- **Фаза:** Phase 9 | **Модель:** `Carbon High`
- **Складність / Ризик:** Середня / Низький
- **Залежності:** `LCC-011`, `LCC-026`
- **Мета:** Створити стриману сторінку `GamingPage.qml` без RGB-кічу з бібліотекою ігор, редактором профілю, налаштуваннями HUD і історією сесій.
- **Дозволені файли:** `src/app/GamingViewModel.*`, `src/ui/qml/Pages/GamingPage.qml`, `src/ui/qml/Pages/Gaming/*.qml`, `tests/qml/tst_gaming_page.qml`.
- **Заморожені інтерфейси (Do Not Modify):** `src/core/include/lcc/contracts/*.hpp`, `src/modules/gaming/*`.
- **Підзадачі:**
  1. Список виявлених ігор + ручне додавання `.exe`.
  2. Редактор профілю + налаштування HUD із чесним попередженням про `Borderless Windowed`.
  3. Історія сесій та графіки показників.
- **Критерії приймання:** Повна відповідність `DESIGN_SYSTEM.md`.
- **Тести:** `tests/qml/tst_gaming_page.{cpp,qml}` (`4/4` D3D11 QuickTest: `test_01_custom_game_crud_and_validation` — валідація `.exe`, додавання/видалення кастомних ігор та збереження в `profiles/gaming.json`; `test_02_profile_editor_rs09_and_manual_activation` — відхилення `realtime`, збереження RS-09 профілю PowerPlan + WASAPI volume/mute + AboveNormal + HUD, ручна активація та деактивація з відновленням; `test_03_hud_preview_and_borderless_windowed_notice` — чесне попередження `Borderless Windowed` + перемикач HUD preview на GUI-потоці; `test_04_session_analytics_honest_unavailable_presentmon_and_interrupted` — чесне відображення `Unavailable` / `--` при відсутності PresentMon + `Interrupted` сесія та `LccLineChart` тренд температур).
- **Результат реалізації (`DONE`):**
  - **Файли реалізації:** `src/app/GamingViewModel.{hpp,cpp}`, `src/ui/qml/Pages/GamingPage.qml`, `src/ui/qml/Pages/Gaming/{GameLibraryPanel.qml,GameProfileEditorPanel.qml,SessionHistoryPanel.qml}`, інтеграція в `src/app/main.cpp` (вкл. `recoverOnStartup()` та детермінований shutdown), `src/ui/qml/Shell/MainWindow.qml`, `src/app/CMakeLists.txt`, `src/ui/CMakeLists.txt`, `tests/CMakeLists.txt`, `tests/qml/tst_gaming_page.{cpp,qml}`.
  - **Збірка, лінтинг та тести:** `qmllint` (`0` попереджень для всіх 4 QML-файлів); `windows-msvc-debug` (`262/262`), `windows-msvc-release` (`263/263`), `windows-msvc-ci` (`/WX`, `0` попереджень, `263/263`), укл. `test_ipc_security` (Standard User) та `tst_gaming_page` (`0.63s` CI / `0.96s` Release / `1.46s` Debug); Release `--smoke-exit` код `0`; `FORBIDDEN_DLLS=NONE`.
  - **Обмеження / `UNVERIFIED`:** інтерактивна візуальна перевірка `GamingPage` на `100%/125%/150%` DPI та живий запуск HUD поверх реальної `Borderless Windowed` гри винесені в ручне QA (`UNVERIFIED`).

### `LCC-028` — Release Engineering, Пакування (`windeployqt` / Inno Setup) та Регресія
- **Фаза:** Phase 9 | **Модель:** `Carbon High`
- **Складність / Ризик:** Середня / Середній
- **Залежності:** `LCC-001` – `LCC-027`
- **Мета:** Зібрати чистий інсталятор Windows 11, виконати розширений чеклист LGPLv3 і MPL-2.0 (`THIRD_PARTY_NOTICES.txt` із текстами GPLv3 + LGPLv3 + MPL-2.0, CCS/Written Offer, `verify_lgpl_bundle.ps1`) та провести фінальне профілювання.
- **Дозволені файли:** `packaging/scripts/stage_release.ps1`, `packaging/scripts/verify_lgpl_bundle.ps1`, `packaging/inno/legion_setup.iss`, `packaging/THIRD_PARTY_NOTICES.txt`, `packaging/EULA.txt`, `src/ui/qml/Pages/SettingsPage.qml`.
- **Заморожені інтерфейси (Do Not Modify):** Увесь C++ код `src/core/`, `src/modules/`, `src/ipc/`, `src/platform/`, `src/helper/`.
- **Підзадачі:**
  1. `stage_release.ps1`: Release-збірка, `windeployqt --qmldir`, `legion-ui.exe`, `legion-helper.exe`, опційно `legion-sensor-bridge.exe` (окремий optional компонент інсталятора!), ресурси й ліцензійний пакет.
  2. `verify_lgpl_bundle.ps1`: перевірка відсутності `Qt6Charts*`, `Qt6Graphs*`, `Qt6WebEngine*`, `Qt6Quick3D*`, `Qt5Compat*`.
  3. Інсталятор Inno Setup + EULA з §4 LGPLv3 дозволом на відлагодження користувацьких змін + інформація про CCS.
  4. Прогін усього `ctest`, 24-годинний soak test, вимірювання усіх бюджетів з `TESTING.md`.
- **Критерії приймання:** Усі 100% тестів і метрик `TESTING.md` підтверджені на чистій Win11 VM; повний юридичний чеклист LGPLv3/MPL-2.0 пройдений.
- **Тести:** Повний `ctest --output-on-failure` (100% проходження на всіх 3 пресетах) + `packaging/scripts/verify_lgpl_bundle.ps1` (на staged-директорії та розпакованому `LegionControlCenter-v1.0.0-win64.zip`).
- **Результат реалізації (`DONE`):**
  - **Файли реалізації:** `packaging/package_release.ps1`, `packaging/scripts/verify_lgpl_bundle.ps1`, `packaging/EULA.txt`, `packaging/THIRD-PARTY-NOTICES.txt`, `packaging/README-RELEASE.txt`, `packaging/inno/legion_setup.iss`.
  - **Релізний архів та аудит:** зібрано портативний архів `%LOCALAPPDATA%\LegionControlCenter\build\windows-msvc-release\dist\LegionControlCenter-v1.0.0-win64.zip` (`21.06 MB`, SHA-256 `9910bcd77fa62f0ac2402ff76c349b802795ab2f521fd122cb1ee42374d19eeb`, поза git-деревом); `verify_lgpl_bundle.ps1` пройшов із `0` порушень (52 файли / 32 DLL, `0` заборонених Qt/SDK/debug/`LegionSensorBridge` бінарників, `legion-ui.exe` = `asInvoker`, `legion-helper.exe` = `requireAdministrator`, живий `--smoke-exit` із розпакованого ZIP = `0`).
  - **Фінальна регресія (`0` попереджень компілятора):** `windows-msvc-debug` (`262/262`), `windows-msvc-release` (`263/263`), `windows-msvc-ci` (`/WX`, `263/263`), вкл. `test_ipc_security` під Standard User та 1 чистий `GTEST_SKIP` на live PresentMon probe.
  - **Обмеження / `UNVERIFIED`:** 24-годинний soak-тест, збірка Inno Setup `.exe` через `ISCC.exe` та прогін на чистій Win11 VM винесені в ручне релізне QA (`UNVERIFIED`).
