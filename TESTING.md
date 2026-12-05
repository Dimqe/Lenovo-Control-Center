# Legion Control Center — Стратегія тестування та якості (`TESTING.md`)

---

## 1. Піраміда тестування

```text
          /\
         /  \     Ручний Hardware / UAC / Multi-DPI (100-150%, QHD) / Win11 VM QA
        /----\
       /      \   Інтеграційні тести (Named Pipe IPC, SQLite, Rollback, PS Job, QML)
      /--------\
     /          \ Unit-тести (GoogleTest + GMock над ізольованими сервісами C++20)
    /____________\
```

Завдяки інверсії залежностей (Layer 3 не залежить від Win32 API чи QML), **> 80% логіки** покривається швидкими unit-тестами без запуску вікон чи модифікації реальної ОС.

---

## 2. Інструменти та рівні тестування

| Рівень | Інструмент | Що перевіряє |
|---|---|---|
| **C++ Unit Tests** | **GoogleTest + GMock** | `Result<T>` і `Result<void>`, `RingBuffer`, `ConfigManager`, `TelemetryHub` (ізоляція таймаутів/circuit breaker/`Stale`), `ProtectedProcessGuard`, `CleanerPolicy`, `LauncherRanker`, `AutomationEngine`, `GameProfileLifecycle`, парсер `SMBIOS` на бінарних фікстурах |
| **ViewModel & Model Tests** | **Qt Test (`QTest`, `QSignalSpy`)** | `DashboardViewModel` (coalescing батчів), `ProcessTableModel`, `ProcessSortFilterProxyModel`, `AuditViewModel`, `LccSvgIconProvider` (DPI rasterization + cache) |
| **UI Component Tests** | **Qt Quick Test (`QuickTest`)** | `LccButton`, `LccConfirmDialog`, `LccDataTable`, `LccLineChart` (вкл. симуляцію `sceneGraphInvalidated()`), `LauncherWindow`, навігація, keyboard focus, reduced motion |
| **Integration Tests** | **GoogleTest + Win32 Sandbox** | Named Pipe IPC (DACL, взаємна перевірка, `sessionToken` / anti-replay, `256 KB` ліміт, allowlist rejection, обробка падіння helper), SQLite міграції/аудит, `RollbackEngine` (`RollbackConflict`), `PowerShellJobRunner` timeout & tree kill |
| **Static Analysis & Hygiene** | MSVC `/W4 /WX`, `clang-tidy` | Небезпечні перетворення, витоки ресурсів, заборона `<windows.h>` у `src/core/`, заборона `ColorOverlay`/`IconImage`/hardcoded hex у QML |

---

## 3. Обов’язкові тестові сценарії та фікстури

### Безпека, IPC та Rollback
- Перевірка відсутності секретів у командному рядку запуску helper-а (тільки `--pipe-id`).
- Запит до Named Pipe без `handshake.ack` або з повторно використаним/старим `requestId` → `IpcSecurityViolation`.
- Команда поза allowlist (напр. `system.exec`) → `IpcUnauthorizedCommand`.
- Кадр `> 262 144` байт (`256 KB`) → миттєвий розрив до алокації буфера.
- Симуляція крашу helper-а під час виконання запиту → pending `AuditEntry` фіксується як `failed`.
- Спроба завершити процес із `protected_processes.json` або незбігу `(PID + CreationTime)` → `ProtectedTarget` / `StaleTarget`.
- Спроба очистити шлях поза allowlist або через symlink/junction traversal → блокування в `CleanerService`.
- Паралельний виклик тієї ж мутуючої операції оптимізатора → `AlreadyRunning`.
- Rollback після ручної зміни ключа користувачем поза LCC → `RollbackConflict`; повторний відкат уже відкоченого запису → відхилення.

### Телеметрія, Графіки та Обладнання
- Повільний/завислий mock `ISensorProvider` (`sample()` блокується > `1500 ms`) → спрацьовує watchdog та circuit breaker (після 3 таймаутів), а решта провайдерів (`WinAPI`, `NVML`) продовжують працювати без затримок.
- Відсутність оновлень `> 3 * interval` → `SensorAvailability::Stale`.
- Бінарні дампи **SMBIOS** (`tests/fixtures/`): DDR5 десктоп, DDR4 ноутбук, `0`/`0xFFFF` поля (розпаяна LPDDR5), обрізані/биті OEM таблиці без виходу за межі пам'яті.
- Симуляція втрати D3D11 контексту (`sceneGraphInvalidated` / `releaseResources`) на `LccLineChart` → чисте відновлення без крашу.

### Gaming Recovery (усі 6 сценаріїв)
- Краш UI при активному профілі → відновлення зі SQLite `pre_game_snapshot` при старті.
- Симуляція зміни `SystemBootTime` (перезавантаження Windows) → відновлення лише персистентних налаштувань, пропуск мертвих PID, статус `system_reboot`.
- Проміжний лаунчер гри закрився, дочірній процес стартував протягом `10s` grace-періоду → профіль зберігається активним.
- 2 одночасні гри → ref-counted стек: відновлення тільки після закриття останньої гри.
- Ручна зміна налаштування користувачем під час гри (`live != appliedValue`) → при виході з гри ручний вибір користувача не перезаписується.

---

## 4. Кількісні бюджети продуктивності та пам'яті (Performance Gates)

| Метрика | Цільовий бюджет | Метод вимірювання |
|---|---|---|
| Холодний старт `legion-ui.exe` до першого кадру | `< 800 ms` | `QElapsedTimer` від `main()` до `frameSwapped` |
| Відкриття `LauncherWindow` (`Ctrl+Shift+Space`) | `< 50 ms` | Таймер від `WM_HOTKEY` до завершення першого кадру |
| Пошук App Launcher (5000 елементів) | `< 15 ms` | GoogleTest benchmark (`test_launcher_ranker`) |
| Знімок 300+ процесів (`ProcessSnapshotService`) | `< 25 ms` | GoogleTest / інтеграційний профіль |
| `LccLineChart::updatePaintNode()` (4 серії × 300–600 точок) | `< 0.5 ms` | Внутрішній профайлер Scene Graph |
| Скасування `StorageAnalyzer` | `< 100 ms` | Інтеграційний тест на великому дереві папок |
| Private Working Set у треї (без HUD) | `< 35 MB` | Win32 `GetProcessMemoryInfo` після стабілізації 5 хв |
| Private Working Set з активним Dashboard | `< 140 MB` | Win32 `GetProcessMemoryInfo` (10-хвилинний прогін) |
| 24-годинний soak test (витік пам'яті / handles) | Плато `±5%`, `0` росту handles | Періодичний лог `Private Bytes` і `GetProcessHandleCount` |
| CPU usage на активному Dashboard (`1 Hz`) | `< 1.5%` | ETW / Windows Performance Recorder |

---

## 5. Матриця ручного QA на Windows 11 (Pre-Release Checklist)

| Сценарій | Очікуваний результат |
|---|---|
| **Чиста Windows 11 VM (без VS/Qt)** | Інсталятор встановлює, `verify_lgpl_bundle.ps1` підтверджує чистоту LGPLv3 і наявність текстів/CCS-інформації, `legion-ui.exe` запускається без UAC |
| **QHD `2560×1440` (100%, 125%, 150% DPI)** | Чіткі шрифти, hairline-межі та SVG-іконки без мила, maxWidth `1440px` центрування, Snap Layouts працюють |
| **FHD `1920×1080` при `150%` DPI** | Мінімальне вікно `960×620` повністю вміщається по висоті (`~672` логічних px) без обрізання елементів, сайдбар коректно адаптується |
| **Multi-Monitor з різним DPI (`100%` + `150%`)** | Перетягування вікна між екранами автоматично оновлює `LccSvgIconProvider` та `LccLineChart` без розмиття *(автоматизований прототип `RS-05` на Qt 6.12.1 D3D11 підтвердив `100% ↔ 175%` `WM_DPICHANGED`/`PassThrough`/`WM_NCCALCSIZE`/`HTMAXBUTTON`; ручна візуальна перевірка `150%` і hover-меню Win11 Snap Layouts відкладена до `LCC-005`)* |
| **Не-англійська локаль Windows 11 (Українська)** | PDH CPU/GPU/Disk працюють (`PdhAddEnglishCounterW`), кириличні шляхи в усіх модулях коректні |
| **UAC Скасування ("No" у вікні UAC)** | Дія скасована (`ElevationCancelled`), UI не зависає, запис у `audit_log` |
| **Увімкнений HVCI (Memory Integrity)** | `legion-ui.exe` працює бездоганно; опційний сервіс `LegionSensorBridge` коректно діагностує й попереджає при несумісності драйвера |
| **Reduced Motion (ОС або в налаштуваннях LCC)** | Усі переходи миттєві (`0 ms`) |
| **Система без NVIDIA GPU (AMD / Intel iGPU)** | Немає помилок NVML; Dashboard показує глобальну утилізацію GPU Engine % через PDH та VRAM через DXGI/PDH |
| **Реальний UAC запуск `legion-helper.exe` (`LCC-007`)** | Натискання "Yes" у системному вікні UAC запускає `legion-helper.exe` (`requireAdministrator`) із `--pipe-id=<uuid>`, проходить взаємну перевірку Win32 `MutualSecurityVerifier`, обробляє запит і завершується після `60 s` idle; натискання "No" повертає `ElevationCancelled` і фіксує `cancelled` в `audit_log` без зависання UI *(автоматизовані тести `LCC-007` перевіряють реальні вбудовані маніфести та живі Named Pipes через in-process launcher; реальний інтерактивний UAC-промпт перевіряється вручну)* |

### Відомі неблокуючі обмеження `LCC-007` (зафіксовано під час фінального аудиту)
- **Прив’язка `OverwriteConfirmed` до конкретного стану (`H-1`):** `RollbackEngine` забезпечує одноразовий дозвіл із TTL (`60 s`) та очищенням при відсутності конфлікту; повна прив’язка до хешу спостережуваного зовнішнього стану потребує розширення замороженого `IRollbackHandler` (окремий ADR за потреби в `LCC-020`).
- **Блокування `shutdown()` під час відкритого вікна UAC (`M-2`):** `ShellExecuteExW` із `SEE_MASK_NOASYNC` блокує worker-потік, доки користувач не підтвердить або не скасує системний UAC-промпт.
- **Сценарій "over-the-shoulder" UAC для облікового запису Standard User (`M-3`):** При підвищенні під іншим адміністративним SID `HelperServer` свідомо завершує автентифікацію fail-closed (`IpcSecurityViolation`), оскільки User SID не збігається з SID клієнта UI.
- **Окреме протоколювання невдалих спроб відкоту та крос-блокування apply↔rollback (`M-4`):** `RollbackEngine` оновлює `rolled_back = 1` на оригінальному записі; окремі audit-записи для спроб відкоту та спільне блокування з `ActionCoordinator` винесено в наступні фази.
- **Дрібні технічні обмеження (`L-1`–`L-7`):** додаткова перевірка `serverPid == launchedPid`, виклик `CoInitializeEx` перед `ShellExecuteExW`, збереження прав `Program Files` інсталятором (`LCC-028`), одноразова відмова на межі `60 s` idle-виходу helper-а без авто-retry, повернення `NotFound` для незареєстрованих команд Phase 4–6 (`LCC-014`–`LCC-020`), очищення завислих `Pending`-записів після крашу самого UI на старті, in-memory область дії lock-ів на інстанс `RollbackEngine`.

---

## 6. Crash Dumps та CI Gate

- `SetUnhandledExceptionFilter` + `MiniDumpWriteDump` зберігають локально останні 5 міні-дампів у `%LOCALAPPDATA%\LegionControlCenter\crashes\`.
- Жодне завдання не отримує статус `DONE` без 100% збірки (`Debug` і `Release`), 100% проходження `ctest`, перевірки ліцензійних обмежень і дотримання меж шарів та заморожених контрактів.
