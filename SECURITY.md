# Legion Control Center — Безпека та системні операції (`SECURITY.md`)

> **Філософія безпеки:** Принцип найменших привілеїв (Least Privilege), відсутність секретів у командному рядку, явна згода користувача перед кожною зміною ОС (Diff-Preview), протоколювання (`AuditLog`) та верифікований відкат (`Rollback`).

---

## 1. Модель загроз (Threat Model)

1. **Локальна ескалація привілеїв (LPE) через IPC або CLI:** Сторонній не-привілейований процес у сесії намагається прочитати секрет із аргументів запуску або підключитися до Named Pipe `legion-helper.exe`.
2. **DLL Hijacking / Side-loading:** Підміна `nvml.dll` чи системних DLL у робочій директорії.
3. **Аварійна або деструктивна дія:** Випадкове завершення критичного процесу ОС, PID Reuse Race, видалення файлів через symlink/junction traversal, завислий PowerShell-скрипт або подвійне виконання операції.
4. **Ризик драйверів ядра (Ring-0):** Відомі вразливості `WinRing0`, блокування через Windows 11 HVCI (Memory Integrity) або конфлікти з kernel-рівневими античітами.
5. **Надмірні права у фоні:** Постійний запуск усього додатку з правами адміністратора розширює наслідки будь-якої вразливості в UI/парсерах.

---

## 2. Матриця привілеїв (3-рівнева модель)

| Модуль / Функція | Потрібні права | Виконуваний процес | Примітка |
|---|---|---|---|
| Весь інтерфейс, Dashboard, Tray, Launcher | **Standard User (`asInvoker`)** | `legion-ui.exe` | Ніколи не використовує `requireAdministrator` |
| Телеметрія PDH (CPU/GPU/Disk/Net), DXGI, NVML, SMBIOS | **Standard User** | `legion-ui.exe` | `nvml.dll` вантажиться виключно через `LOAD_LIBRARY_SEARCH_SYSTEM32` |
| Список процесів та дії над своїми процесами | **Standard User** | `legion-ui.exe` | Перевірка `(PID + CreationTime)` + `ProtectedProcessGuard` |
| Завершення / пріоритет elevated-процесу | **UAC On-Demand** | `legion-helper.exe` | Через Diff-Preview та Named Pipe allowlist |
| Startup `HKCU`, User Startup Folder | **Standard User** | `legion-ui.exe` | Оборотне вимикання через `StartupApproved` |
| Startup `HKLM`, Common Startup, System Tasks | **UAC On-Demand** | `legion-helper.exe` | Перевірка allowlist та збереження попереднього стану |
| Очищення `%TEMP%`, User caches | **Standard User** | `legion-ui.exe` | Dry-Run + вік > 24 год + Кошик за замовчуванням |
| Очищення `C:\Windows\Temp` | **UAC On-Demand** | `legion-helper.exe` | Канонічний шлях обчислює сам Helper (зовнішні шляхи ігноруються) |
| Storage Analyzer | **Standard User** | `legion-ui.exe` | Ігнорує reparse points та не завантажує OneDrive placeholders |
| Безпечні налаштування Windows (`HKCU`) | **Standard User** | `legion-ui.exe` | Курований каталог, попередній стан в `audit_log` |
| Безпечні налаштування Windows (`HKLM`) | **UAC On-Demand** | `legion-helper.exe` | Виключно курований whitelist дескрипторів |
| Automation: PowerShell, Hotkeys, WASAPI, PowerPlan | **Standard User** | `legion-ui.exe` | PowerShell у Job Object із preview та таймаутом |
| Розширені Ring-0 датчики (LibreHardwareMonitor) | **Opt-In Windows Service (`LegionSensorBridge`)** | `legion-sensor-bridge.exe` | **Не встановлюється і не запускається за замовчуванням** (`RS-01`), Session 0, read-only pipe |

---

## 3. Захист IPC-каналу (`legion-ui.exe` ↔ `legion-helper.exe`)

1. **Нуль секретів в аргументах командного рядка:** `legion-ui.exe` передає при запуску helper-а лише не-секретний випадковий `pipeId` (UUID). Усі секретні токени сесії генеруються і передаються виключно всередині вже автентифікованого Named Pipe.
2. **Ексклюзивний Named Pipe та суворий DACL:**
   - Ім'я: `\\.\pipe\LegionControlCenter_v1_<sessionId>_<pipeId>`, прапор `FILE_FLAG_FIRST_PIPE_INSTANCE`, `maxInstances = 1`.
   - DACL (`SECURITY_ATTRIBUTES`): доступ лише SID поточного користувача, `BUILTIN\Administrators` та `NT AUTHORITY\SYSTEM`.
3. **Взаємна перевірка ядром ОС і підписом:**
   - Helper перевіряє PID клієнта (`GetNamedPipeClientProcessId`), збіг Session ID, збіг User SID, канонічний шлях `<InstallDir>\legion-ui.exe` (`GetFinalPathNameByHandleW`) та **в Release-збірках** дійсний Authenticode-підпис + SHA-256 thumbprint сертифіката (`WinVerifyTrust`).
   - UI аналогічно перевіряє сервер (`GetNamedPipeServerProcessId`, шлях `<InstallDir>\legion-helper.exe`, прапор `TokenElevation`, підпис + thumbprint).
   - **Debug vs Release:** Режим без підпису (`LCC_ALLOW_UNSIGNED_IPC_DEV=ON`) допускається **лише в Debug-збірці** (з фатальною помилкою CMake в Release) і все одно вимагає збіг User SID + бінарника з директорії збірки.
   - **Сумісність з LGPLv3:** Перевірка `WinVerifyTrust` стосується лише PE-образу `legion-ui.exe` / `legion-helper.exe` і не блокує заміну користувачем динамічних Qt `.dll`.
4. **Анти-replay сесійний токен:** Після проходження взаємної перевірки Helper видає в кадрі `handshake.ack` 128-бітний `sessionToken` (`BCryptGenRandom`). Кожен запит перевіряє `sessionToken`, монотонно зростаючий `requestId` та унікальний per-request `nonce`.
5. **Обмеження розміру, таймаути та валідація Helper:**
   - Максимальний кадр: **`256 KB` (`262 144` байт)**. Перевищення негайно закриває канал.
   - Таймаути: `30 s` підключення UAC, `15 s` запит (`60 s` для `Windows\Temp`), `60 s` idle-вихід.
   - Без сліпих повторних запитів (retries) для мутуючих команд.
   - Helper виконує **повну повторну валідацію** на своїй стороні: allowlist із 7 команд, JSON-схема, `ProtectedProcessGuard`, `(PID + CreationTime)`, канонічні шляхи.
   - **Аварійне завершення Helper:** При `ERROR_BROKEN_PIPE` або падінні процесу `legion-helper.exe` активна операція фіксується в `audit_log` як `failed`, стан каналу очищається.

---

## 4. Підтвердження (Confirmation UX), Audit Log та Rollback

### Обов’язковий ланцюжок системної зміни
1. **Dry-Run (де застосовно):** Оцінка обсягу змін без модифікації ОС.
2. **Diff-Preview (`LccConfirmDialog`):** Показ точної цілі, `Було -> Стане`, рівня ризику, вимоги UAC та ознаки зворотності.
3. **Блокування повторного запуску:** Не допускається паралельне виконання двох однакових мутуючих операцій (`ErrorCode::AlreadyRunning`).
4. **Аудит (`audit_log`):** Записуються всі результати — `success`, `partial_success`, `failed`, `cancelled` (включно зі скасуванням UAC).

### Безпечний Rollback
- Перед виконанням відкоту `IRollbackHandler::verifyCanRollback()` перевіряє **фактичний поточний стан об'єкта** в ОС. Якщо стан уже змінено користувачем або сторонньою програмою поза LCC — повертається `ErrorCode::RollbackConflict` і діалог запитує явне підтвердження перезапису.
- Повторний відкат уже відкоченої операції (`rolled_back == true`) жорстко блокується.

---

## 5. Захисні механізми модулів

- **`ProtectedProcessGuard`:** Блокує завершення/зміну пріоритету для `IsProcessCritical()` та процесів із `resources/rules/protected_processes.json` (`System`, `smss.exe`, `csrss.exe`, `wininit.exe`, `services.exe`, `lsass.exe`, `winlogon.exe`, `dwm.exe`, `MsMpEng.exe`, `NisSrv.exe`, `SecurityHealthService.exe` та ін.). Перевіряється точний збіг `(PID + ProcessCreationTime)`. Пріоритет `Realtime` заблоковано.
- **Cleaner & Storage Analyzer:** Ігнорування `FILE_ATTRIBUTE_REPARSE_POINT`, захист OneDrive (`FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS`), канонізація через `GetFinalPathNameByHandleW`, віковий фільтр `> 24 год` для temp-файлів, Кошик (`FOF_ALLOWUNDO`) за замовчуванням.
- **Automation & PowerShell:** Імпортовані сценарії/CLI завантажуються вимкненими до ручного перегляду коду (Preview) користувачем. PowerShell запускається з `-NoProfile -NonInteractive` у Win32 Job Object (`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`) із таймаутом та кнопкою `Stop`.
- **Gaming:** Заборонено DLL-ін'єкції в процеси ігор (лише зовнішній borderless HUD). Стан до гри зберігається у `pre_game_snapshot` з відновленням після крашу UI, перезавантаження Windows (`SystemBootTime`) і повагою до ручних змін користувача під час гри.
- **LibreHardwareMonitor / Ring-0 (`RS-01`):** Винесено в опційний Windows Service `LegionSensorBridge` (`legion-sensor-bridge.exe`), який не встановлюється за замовчуванням і вимагає явного прийняття попереджень щодо `WinRing0`/`PawnIO`, Windows 11 HVCI та античіт-систем.

---

## 6. Абсолютні червоні лінії безпеки (Absolute Red Lines)

1. Заборонено вимикати чи послаблювати **Windows Defender**, **Microsoft Defender Firewall**, **SmartScreen**, **UAC**, **TPM/Secure Boot** або **HVCI**.
2. Заборонено виконувати приховані команди (`cmd.exe /c`, `powershell -WindowStyle Hidden`) без явного відображення користувачу.
3. Заборонено реалізовувати "чистильники реєстру".
4. Заборонено будь-які DLL-інжектори або API-хукінг у процеси ігор.
5. Заборонено передавати секрети через аргументи командного рядка.
6. Заборонено відправляти будь-які локальні дані, логи або дампи на зовнішні сервери.
