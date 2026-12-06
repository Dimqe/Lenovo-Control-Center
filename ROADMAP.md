# Legion Control Center — Дорожня карта розробки (`ROADMAP.md`)

> **Призначення:** План реалізації у 10 послідовних етапах (Phase 0 – Phase 9) і 28 атомарних завданнях (`LCC-001` – `LCC-028`).  
> **Залізне правило послідовності:** UI-завдання ніколи не реалізують бізнес-логіку чи інтерфейси, поки відповідні контракти й core-сервіси не завершені. Усі залежні Research Spikes (`RS-01` – `RS-09`) виконуються **до** старту заблокованих ними завдань.

---

## 1. Граф залежностей етапів (Phase 0 – Phase 9)

```mermaid
flowchart TD
    P0["Phase 0: Foundation & Core\n(LCC-001..002)"]
    P1["Phase 1: Shell & Design System\n(LCC-003..005)"]
    P2["Phase 2: Security, IPC & Rollback\n(LCC-006..008)"]
    P3["Phase 3: Telemetry & Dashboard\n(LCC-009..011)"]
    P4["Phase 4: Hardware Monitor & Bridge\n(LCC-012..014)"]
    P5["Phase 5: Process Manager\n(LCC-015..016)"]
    P6["Phase 6: Optimizer\n(LCC-017..020)"]
    P7["Phase 7: App Launcher\n(LCC-021..022)"]
    P8["Phase 8: Automation Engine\n(LCC-023..024)"]
    P9["Phase 9: Gaming, Hardening & Release\n(LCC-025..028)"]

    P0 --> P1
    P0 --> P2
    P1 -.->|"LCC-005 -> LCC-008 (Confirm/Audit UI)"| P2
    P1 --> P3
    P2 --> P4
    P3 --> P4
    P2 --> P5
    P3 --> P5
    P1 --> P6
    P2 --> P6
    P1 --> P7
    P2 --> P8
    P3 --> P8
    P7 --> P8
    P5 --> P9
    P7 --> P9
    P8 --> P9
    P3 --> P9
```

---

## 2. Дослідницькі спайки (`RS-01` – `RS-09`) та їх блокування

Повні картки з причинами, критеріями завершення та офіційними джерелами див. у [DEPENDENCIES.md](file:///c:/Users/petrm/OneDrive/Desktop/LEGION%20CONTROL%20CENTER/DEPENDENCIES.md):

| ID | Тема дослідження `[Потребує верифікації]` | Блокує завдання / Статус |
|---|---|---|
| `RS-08` | Фіксація `vcpkg.json` `builtin-baseline` (`9eec002df1cd109f8f104cd966a763daf9751489`, `2026.10.16`), точних версій пакетів (`spdlog 1.17.0#1`, `fmt 12.2.0#1`, `nlohmann-json 3.12.0#2`, `sqlite3 3.53.4#2`, `gtest 1.18.0`), **`Qt 6.12.1 LTS`** та toolchain MSVC v143 | `LCC-001` — **`VERIFIED (DONE)`** *(дослідницьке блокування знято; локальний toolchain встановлено й перевірено Qt Widgets smoke-тестом: VS Community 2026, MSVC v143 `19.44.35230`, CMake `3.31.12`, Ninja `1.13.2`, Git `2.46.1.windows.1`, `vcpkg` у `C:\dev\vcpkg`, Qt `6.12.1` у `C:\Qt\6.12.1\msvc2022_64`; `vcpkg` manifest і QML/Quick/`QuickTest` перевіряються в `LCC-001` / `LCC-003`)* |
| `RS-05` | `QWindowKit` vs власний `QAbstractNativeEventFilter` для Win11 Snap Layouts на Qt 6.12 RHI D3D11 та Multi-DPI (`100%`/`125%`/`150%`, `2560×1440`) | `LCC-003` — **`VERIFIED (DECIDED)`** *(обрано власний `DwmTitlebar` `QAbstractNativeEventFilter` без Qt Private API; прототип на Qt 6.12.1 D3D11 + 2 моніторах `100%`/`175%` задокументовано в `docs/RS-05-FRAMELESS-WINDOW-RESEARCH.md`)* |
| `RS-04` | Ліцензія `nvml.h` vs мінімальні власні ABI-оголошення + доступність метрик NVML (зокрема Hotspot) | `LCC-010` (`UNVERIFIED`) |
| `RS-03` | Права Win11 для `IOCTL_STORAGE_QUERY_PROPERTY` (NVMe/SATA SMART температури під `asInvoker`) | `LCC-012` (`UNVERIFIED`) |
| `RS-06` | Read-only схема Lenovo WMI (`LENOVO_GAMEZONE_DATA`) та безпека на не-Lenovo ПК | `LCC-012` (`UNVERIFIED`) |
| `RS-01` | Драйвер ядра LibreHardwareMonitor (`PawnIO` vs `WinRing0`), сумісність з Win11 HVCI, Defender, античітами та ліцензійні деталі | `LCC-014` — **`UNVERIFIED`** (`PARTIAL (BLOCKED BY RS-01)`): `WinRing0` = **`VERIFIED INCOMPATIBLE`** (`CVE-2020-14979`, Defender/HVCI/античіти), `PawnIO` = **`UNVERIFIED`** (конфлікт FACEIT AC, GPL-2.0-or-later, потребує тесту Win11 HVCI); Opt-In `install`/`start` заблоковано (`docs/research/RS-01-driver-compatibility.md`) |
| `RS-09` | Зміна дефолтного аудіопристрою Windows 11 (`IPolicyConfig` vs обмеження v1.0 документованим WASAPI volume/mute) | `LCC-023`, `LCC-025` — **`VERIFIED (DECIDED)`** *(для v1.0 затверджено тільки публічний WASAPI — `IMMDeviceEnumerator`, `IAudioEndpointVolume`, `IMMNotificationClient` під `asInvoker` для гучності, mute та моніторингу пристроїв із `VerifyFirst` rollback; зміну стандартного аудіопристрою через недокументований `IPolicyConfig` виключено з v1.0: `0` збігів у Win11 SDK `10.0.26100.0`/`10.0.28000.0`, `IPolicyConfigVista` повертає `E_NOINTERFACE` на Win11 `26300.10075`)* |
| `RS-02` | Інтеграція Intel PresentMon (`PresentMonAPI2`) у CMake та робота без UAC (`Performance Log Users`) | `LCC-026` — **`VERIFIED (DECIDED)`** *(затверджено опційне динамічне завантаження `PresentMonAPI2.dll` через clean-room C ABI без пакування SDK-бінарників і без UAC + явна перевірка прав `Performance Log Users` `S-1-5-32-559` та статусу сервісу PresentMon; при відсутності DLL/сервісу/прав — чиста деградація в `Unavailable` (`NaN` FPS/1% low/frametime) із повним збереженням тривалості, профілю та CPU/GPU/RAM метрик у `game_sessions` — див. `DEPENDENCIES.md` §8.2)* |
| `RS-07` | Комерційне ліцензування HWiNFO Shared Memory / Everything SDK | Post-v1.0 (`UNVERIFIED`) |

---

## 3. Етапи розробки (Phase 0 – Phase 9)

### Phase 0: Фундамент, збірка та базове ядро (`LCC-001` – `LCC-002`)
- **Мета:** Зафіксувати відтворюваний toolchain (`RS-08` — `VERIFIED`: baseline `9eec002df1cd109f8f104cd966a763daf9751489`, **`Qt 6.12.1 LTS`**), зібрати `lcc_core` (`Result<T, E>` + `Result<void, E>`, `spdlog`, `ConfigManager`, `RingBuffer`), оформити Candidate-контракти в `src/core/include/lcc/contracts/` (заморожуються після рев'ю `LCC-001`), підключити SQLite (`lcc.db`) та `EventBus`.
- **Завдання:** `LCC-001` (Neon High, дослідницький спайк `RS-08` завершено, локальний toolchain встановлено й синхронізовано — готово до старту за командою початку реалізації; поточний статус `LCC-001` — `TODO`), `LCC-002` (Carbon High, після `LCC-001`).
- **Критерії готовності:** Debug & Release збірки з нуля без попереджень, 100% unit-тестів `lcc_core`, SQLite міграцій та `EventBus`, затвердження та замороження контрактів.

### Phase 1: Каркас додатку та Дизайн-система (`LCC-003` – `LCC-005`)
- **Мета:** Запустити `legion-ui.exe` (`asInvoker`, RHI D3D11, Per-Monitor V2 DPI, `PassThrough`), нативний Win11 titlebar, системний трей (`Shell_NotifyIconW`) та повну бібліотеку QML-компонентів із `LccSvgIconProvider` (`Qt6::Svg`).
- **Завдання:** `LCC-003` (Neon High, після `LCC-001` + `RS-05`), `LCC-004` (Carbon High), `LCC-005` (Carbon High).
- **Критерії готовності:** Холодний старт `< 800 ms`, коректний рендер на `2560×1440` і `1920×1080 @ 150%` (`minSize 960×620`), проходження QML-тестів компонентів та відсутність будь-яких `ColorOverlay`/`IconImage`/GPLv3 модулів.

### Phase 2: Безпека, привілейований IPC та Rollback Engine (`LCC-006` – `LCC-008`)
- **Мета:** Побудувати взаємно автентифікований Named Pipe IPC без секретів у командному рядку, `legion-helper.exe` (UAC on-demand), `ActionCoordinator`, `RollbackEngine` з перевіркою `RollbackConflict` та сторінку `AuditPage.qml`.
- **Завдання:** `LCC-006` (Neon High), `LCC-007` (Neon High), `LCC-008` (Carbon High).
- **Критерії готовності:** Негативні інтеграційні тести відхиляють replay, чужі SID/шляхи, перевищення `256 KB` кадру та невідомі команди; падіння Helper фіксується в `audit_log`; Rollback виявляє конфлікти ручних змін.

### Phase 3: Рушій телеметрії та Dashboard (`LCC-009` – `LCC-011`)
- **Мета:** Реалізувати ізольований багатопотоковий збір метрик (PDH CPU/Disk/Net/GPU, DXGI інвентаризація, динамічний NVML) з таймаутом `1500 ms` і circuit breaker, розділеними частотами (`1 Hz` збір/VM для Dashboard, `2 Hz` для HUD), кастомними графіками `QSGGeometryNode` (з обробкою D3D11 device lost) та `DashboardPage.qml`.
- **Завдання:** `LCC-009` (Neon High), `LCC-010` (Neon High, після `RS-04`), `LCC-011` (Carbon High).
- **Критерії готовності:** Завислий провайдер не блокує інші сенсори; Dashboard працює на `1 Hz` за `< 1.5%` CPU, графіки коректно відновлюються після `sceneGraphInvalidated()`.

### Phase 4: Hardware Monitor та опційний Windows Service сенсорів (`LCC-012` – `LCC-014`)
- **Мета:** Реалізувати детальну інвентаризацію (CPU топологія, SMBIOS Type 17 з чесними межами прошивки, Storage/NVMe за `RS-03`, діагностичний експорт) та опційний Opt-In сервіс `LegionSensorBridge` (`legion-sensor-bridge.exe`, MPL-2.0) після завершення `RS-01`.
- **Завдання:** `LCC-012` (Neon High, після `RS-03`, `RS-06`), `LCC-013` (Carbon High), `LCC-014` (Neon High, після `LCC-007`, `LCC-012`, `RS-01`).
- **Критерії готовності:** Повна інвентаризація працює без прав адміна; `LegionSensorBridge` не встановлюється за замовчуванням і постачається з повним пакетом вимог MPL-2.0.

### Phase 5: Process Manager (`LCC-015` – `LCC-016`)
- **Мета:** Швидкий знімок процесів (`< 25 ms`), асинхронний кеш `WinVerifyTrust`, `ProtectedProcessGuard` (включно з `(PID + CreationTime)` на боці UI і Helper), віртуалізована таблиця та бічний інспектор.
- **Завдання:** `LCC-015` (Neon High), `LCC-016` (Carbon High).
- **Критерії готовності:** Стабільний скрол та виділення при оновленні раз на секунду; 100% блокування дій над критичними процесами.

### Phase 6: Optimizer (`LCC-017` – `LCC-020`)
- **Мета:** Реалізувати всі 5 підмодулів оптимізації з Dry-Run, Diff-Preview, Reparse/Recall-захистом, concurrency lock (`AlreadyRunning`) та перевіркою Rollback.
- **Завдання:** `LCC-017` (`DONE` — Carbon High — Startup), `LCC-018` (`DONE` — Carbon High — Cleaner, UI інтегровано в `LCC-020`), `LCC-019` (`DONE` — Neon High — NTFS Storage Analyzer + `StorageTab.qml`), `LCC-020` (`DONE` — Settings Engine, Bloatware Detector та інтеграція 5 вкладок у `OptimizerPage.qml`).
- **Критерії готовності:** Негативні тести symlink/allowlist/rollback-conflict зелені; усі 5 вкладок працюють у `OptimizerPage.qml`.

### Phase 7: App Launcher (`LCC-021` – `LCC-022`)
- **Мета:** Глобальний хоткей `Ctrl+Shift+Space` (змінний) + `Ctrl+K`, індекс програм/файлів/команд, дисковий кеш іконок, Fuzzy/Frecency ранкер та пре-прогрітий `LauncherWindow.qml`.
- **Завдання:** `LCC-021` (`DONE` — Neon High — `HotkeyManager`, `ILauncherProvider`, `ShellIconCache`, Fuzzy/Frecency Ranker та `LauncherService`), `LCC-022` (`DONE` — пре-прогрітий `LauncherWindow.qml`, `LauncherViewModel`, `LauncherIconProvider` та `CustomCommandsSection.qml`).
- **Критерії готовності:** Відкриття вікна `< 50 ms`, запит пошуку по 5000+ елементах `< 15 ms`.

### Phase 8: Automation Engine (`LCC-023` – `LCC-024`)
- **Мета:** Подієвий рушій тригерів, типізованих дій (`PowerPlan`, публічний WASAPI — `IMMDeviceEnumerator`, `IAudioEndpointVolume`, `IMMNotificationClient` для гучності, mute й моніторингу пристроїв за `RS-09` `VERIFIED (DECIDED)`, без `IPolicyConfig`, програми, opt-in макроси без рекурсії), PowerShell у Win32 Job Object та UI конструктора правил.
- **Завдання:** `LCC-023` (`DONE` — Neon High — Automation Engine, тригери, типізовані дії, публічний WASAPI за `RS-09` без `IPolicyConfig`, opt-in макроси, `PowerShellJobRunner` у Win32 Job Object), `LCC-024` (`DONE` — `AutomationViewModel`, `AutomationPage.qml`, `RuleBuilderPanel`, `ScriptPreviewDialog` із SHA-256 схваленням та `LiveConsolePanel`).
- **Критерії готовності:** `Stop` і таймаут вбивають усе дерево процесів PowerShell; імпортовані правила вимагають ручного схвалення після preview.

### Phase 9: Gaming Module, Загартування та Реліз (`LCC-025` – `LCC-028`)
- **Мета:** Детектор ігор, відпрацювання всіх 6 сценаріїв відновлення ігрових профілів, borderless HUD (`2 Hz`), статистика сесій (+ опційний PresentMon після `RS-02`), Gaming UI та фінальне LGPLv3/MPL-2.0 пакування й регресія.
- **Завдання:** `LCC-025` (`DONE` — Neon High — `SteamLibraryParser`, `EpicManifestParser`, `GameDetector`, 6-сценарійний `GameProfileLifecycle` із SQLite `pre_game_snapshot` та публічним WASAPI за `RS-09` без `IPolicyConfig`, anti-cheat-safe click-through `HudOverlayWindow`), `LCC-026` (`DONE` — Neon High — `PresentMonWin32Adapter` clean-room C ABI / `PresentMonProvider` за `RS-02` без UAC, `GameSessionAnalytics` / `SqliteGameSessionRepository`, інтеграція з `GameProfileLifecycle`), `LCC-027` (`DONE` — Carbon High — `GamingViewModel`, `GamingPage.qml`, `GameLibraryPanel`, `GameProfileEditorPanel` з `RS-09` та попередженням `Borderless Windowed`, `SessionHistoryPanel` з `LccLineChart`), `LCC-028` (`DONE` — Carbon High — `package_release.ps1`, `verify_lgpl_bundle.ps1`, `EULA.txt`, `THIRD-PARTY-NOTICES.txt`, `legion_setup.iss`, аудит ZIP-бандлу та фінальна 3-пресетна регресія).
- **Критерії готовності:** Пройдені всі кількісні пороги `TESTING.md` та юридичний чеклист релізу.

---

## 4. Розподіл завдань між моделями

| Модель | Профіль | Завдання (14 + 14 = 28) |
|---|---|---|
| **Neon High** | Системний фундамент, Win32/NT/IOCTL, взаємно автентифікований IPC, телеметрія + NVML + Scene Graph графіки, SMBIOS/Storage, `LegionSensorBridge`, Process Guard, NTFS Scanner, Launcher core, Automation/Job runtime, Gaming lifecycle/HUD/PresentMon | `LCC-001`, `LCC-003`, `LCC-006`, `LCC-007`, `LCC-009`, `LCC-010`, `LCC-012`, `LCC-014`, `LCC-015`, `LCC-019`, `LCC-021`, `LCC-023`, `LCC-025`, `LCC-026` |
| **Carbon High** | SQLite/Audit/EventBus, Design System QML + `LccSvgIconProvider`, ViewModels & QML-сторінки, Startup/Cleaner/Settings/Bloatware за готовими контрактами, Launcher UI, Automation UI, Gaming UI, Packaging & LGPL/MPL bundle checks | `LCC-002`, `LCC-004`, `LCC-005`, `LCC-008`, `LCC-011`, `LCC-013`, `LCC-016`, `LCC-017`, `LCC-018`, `LCC-020`, `LCC-022`, `LCC-024`, `LCC-027`, `LCC-028` |
