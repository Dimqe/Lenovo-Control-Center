# Legion Control Center — Специфікація модулів (`MODULES.md`)

Цей документ описує функціональну й технічну специфікацію всіх 7 модулів Legion Control Center, джерела даних, вимоги привілеїв, поведінку при збоях і межі безпеки.

---

## 1. Dashboard

### Призначення
Оперативна панель стану системи у реальному часі з ключовими навантаженнями, температурами, частотами та короткою історією.

### Функціональні можливості
- **Hero KPI Cards (4 картки):** CPU (завантаження %, частота ГГц, температура °C якщо доступна), GPU (завантаження % через PDH/NVML, частота ядра для NVIDIA, глобальна VRAM зайнято/всього, температура °C для NVIDIA або Tier-1), RAM (зайнято/всього GB, %, статична швидкість MT/s з SMBIOS за наявності), Storage / Network активність.
- **Живі графіки в реальному часі:** До 4 серій, вікно `60` – `300` точок (`1–5 хв` при `1 Hz`) на базі `LccLineChart` (`QSGGeometryNode`), з перемиканням метрик та `60 fps` hover crosshair-тултіпом.
- **Швидкий статус системи:** Поточний план живлення Windows, джерело живлення (AC vs Battery), статус сервісу `LegionSensorBridge` (вимкнено / активний / circuit-open), останні події аудиту.
- **Декомпозиція частот:** Збір даних та ViewModel-батч працюють на `1 Hz` у активному Dashboard (`0.5 Hz` на інших вкладках, пауза у треї за відсутності активного HUD або сенсорних тригерів). Застарілі сенсори (`SensorAvailability::Stale`) візуально позначаються без обману користувача.

### Джерела даних і права
- **Tier 0 (Standard User):** PDH (`\Processor Information(_Total)\% Processor Time`, `\Processor Information(_Total)\% Processor Utility`, `\GPU Engine(*)\Utilization Percentage`, `\GPU Adapter Memory(*)`, диски, мережа), `GlobalMemoryStatusEx`, `DXGI 1.4` (тільки інвентаризація адаптерів та процес-бюджет VRAM), `GetSystemPowerStatus`, `CallNtPowerInformation`, `NvmlGpuProvider` (`nvml.dll` через `LOAD_LIBRARY_SEARCH_SYSTEM32`).
- **Tier 1 (Опційно, якщо увімкнено сервіс `LegionSensorBridge`):** Температура CPU package/cores, VRM, температури/вентилятори AMD/Intel GPU, корпусні вентилятори.

---

## 2. Hardware Monitor

### Призначення
Повна технічна інвентаризація та детальний моніторинг підсистем ПК з індикацією достовірності та джерела кожного датчика (`WinAPI`, `PDH`, `DXGI`, `NVML`, `SMBIOS`, `SensorBridge`).

### Підрозділи (Tabs)
1. **Processor (CPU):** Модель, архітектура, P-core / E-core топологія (`GetLogicalProcessorInformationEx`), кеші L1/L2/L3, поточна/базова частота, навантаження по логічних ядрах, температура (Tier 1).
2. **Graphics (GPU & Display):** Модель, версія драйвера (NVML / DXGI), обсяг Dedicated/Shared VRAM (DXGI + PDH глобальна утилізація); для **NVIDIA (NVML)** додатково: частоти Graphics/Memory, температура GPU (°C; Hotspot за підтримки `RS-04`), Watt power & limit, Fan %, PCIe Link Gen/Width, P-State; параметри підключених дисплеїв (роздільна здатність, герцовка, HDR, DPI).
3. **Memory (RAM):** Загальний обсяг, таблиця слотів DIMM (виробник, part number, форм-фактор, DDR4/DDR5, номінальний рейтинг `Speed` vs налаштований BIOS `Configured Memory Speed` у MT/s, вольтаж) через **SMBIOS Type 16/17** (`GetSystemFirmwareTable('RSMB', ...)`).
   - **Явне обмеження SMBIOS:** Це статичні дані прошивки часу завантаження, а не живий сенсор частоти; на частині систем (зокрема розпаяна LPDDR5/LPDDR5X) OEM BIOS повертає `0`/`0xFFFF` або не заповнює напругу — UI відображає `Невідомо (BIOS)` без вигаданих значень.
4. **Storage:** Фізичні диски (NVMe/SATA), модель, прошивка, інтерфейс, обсяг, розділи, статус SMART/температура у межах прав Standard User (`RS-03` `[Потребує верифікації]`).
5. **Fans & Sensors:** Зведена таблиця сенсорів (поточне / min / max / avg, статус `Available` / `Stale` / `TimedOut`) із бейджем джерела. Коли сервіс `LegionSensorBridge` вимкнений — чітка пояснювальна картка без помилок.
6. **System & Motherboard:** Виробник/модель плати (SMBIOS Type 1/2), BIOS версія/дата, збірка Windows 11, Secure Boot, TPM 2.0 (read-only), стан HVCI (Memory Integrity).

### Діагностичний експорт
- Експорт конфігурації та знімка сенсорів у `.json` або `.md` (з опцією приховування серійних номерів та імені комп’ютера).

---

## 3. Optimizer

### Призначення
Безпечне обслуговування та оптимізація Windows 11 із суворим дотриманням 8 правил безпеки (Dry-Run, Diff-Preview, канонічний Allowlist, захист від Reparse Points/OneDrive, блокування подвійного запуску `AlreadyRunning`, перевірка стану перед Rollback `RollbackConflict`, обробка часткового виконання `partial_success`, аудит кожної операції).

### Підмодулі
1. **Startup Manager (Автозапуск):** `HKCU`/`HKLM` `Run` & `RunOnce`, папки `Startup`, не-системні `Scheduled Tasks`. Оборотне вимикання через `StartupApproved\Run` (`HKCU` напряму, `HKLM` через `legion-helper.exe`) з перевіркою стану перед Rollback.
2. **Safe Temp Cleaner (Безпечне очищення):** Фіксований allowlist шляхів (`%TEMP%`, кеш мініатюр/DirectX Shader Cache, WER dumps, `C:\Windows\Temp` тільки через `legion-helper.exe`). Обов'язковий **Dry-Run**, ігнорування файлів `< 24 год`, захист від symlink/traversal через `GetFinalPathNameByHandleW`, Кошик (`FOF_ALLOWUNDO`) за замовчуванням, пропуск заблокованих файлів зі звітом `partial_success`.
3. **Storage Analyzer (Аналізатор місця):** Багатопотоковий обхід `FindFirstFileExW` (`FIND_FIRST_EX_LARGE_FETCH`), ігнорування `FILE_ATTRIBUTE_REPARSE_POINT`, захист від примусової гідратації OneDrive (`FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS`), швидке скасування через `std::stop_token`, Drill-Down таблиця з пропорційними смугами та "Відкрити у Провіднику".
4. **Curated Safe Windows Settings (Безпечні налаштування Win11):** Каталог декларативних налаштувань (UX, прозорість/анімації, плани живлення, Storage Sense, Game Mode) із показом Diff (`Було -> Стане`) та перевіркою конфлікту при Rollback (`RollbackConflict`).
5. **Bloatware Detector:** Локальний детектор на основі `resources/rules/bloatware_rules.json` (Uninstall Registry + AppX `PackageManager`) із поясненням причини позначення; ніколи не чіпає критичні компоненти Windows (Store, WebView2, .NET, VC++ Redist, драйвери).

### Заборонено в Optimizer
- Будь-які "чистильники реєстру", вимикання Defender/Firewall/SmartScreen/UAC/Update Security, фонове авто-видалення файлів без підтвердження.

---

## 4. Automation

### Призначення
Автоматизація повторюваних сценаріїв користувача (Trigger → Condition → Action).

### Можливості
- **Тригери (`IAutomationTrigger`):** Глобальна гаряча клавіша (`RegisterHotKey`), запуск/закриття процесу, живлення AC ↔ Battery, поріг температури/навантаження з гістерезисом, ручний запуск.
- **Умови (Conditions):** Час доби, активна гра, режим живлення, підключений дисплей.
- **Типізовані дії (`IAutomationAction`):**
  - План живлення (`PowerSetActiveScheme`).
  - Гучність / Mute через документований **WASAPI** (`IAudioEndpointVolume`); програмна зміна дефолтного пристрою виводу залежить від рішення **`RS-09`** (`[Потребує верифікації]`).
  - Запуск / м'яке закриття програми (із `ProtectedProcessGuard`).
  - Сповіщення (Toast).
  - **Макроси (Opt-In):** `SendInput` із налаштовуваними затримками та захистом від само-рекурсії.
  - **PowerShell-сценарії:** Виконання у **Win32 Job Object** (`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`) з `-NoProfile -NonInteractive`, переглядом повного тексту скрипту (Preview), потоковим UTF-8 виводом у консоль, таймаутом (дефолт 30 с) і кнопкою `Stop`. Імпортовані правила завантажуються вимкненими до явного схвалення користувачем.

---

## 5. Gaming

### Призначення
Керування ігровими профілями та моніторингом без DLL-ін'єкцій і ризику для античітів.

### Можливості
1. **Виявлення ігор (`IGameDetector`):** Локальне сканування бібліотек **Steam** (`libraryfolders.vdf`, `appmanifest_*.acf`), **Epic Games** (`Manifests/*.item`), опційно Xbox/Store та ручний список `.exe`.
2. **Ігрові профілі та гарантоване відновлення (6 сценаріїв):**
   - Налаштування: план живлення, whitelist фонових програм (м'яке закриття або `BelowNormal`), гучність/аудіо (`RS-09`), конфіг HUD.
   - Перед стартом гри `pre_game_snapshot` атомарно записується в `lcc.db`.
   - Стійкість до крайових випадків: відновлення після крашу UI при перезапуску; коректне оброблення перезавантаження ОС (через `SystemBootTime`); `10s` grace-період для дочірніх процесів/лаунчерів; ref-counted стек для кількох одночасних ігор; повага до ручних змін користувача під час гри (не перезаписує параметр, якщо поточне значення вже не дорівнює `appliedValue`).
3. **Anti-Cheat-Safe HUD (`IGameOverlayHost`):** Окреме прозоре `WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST` вікно (опитування `500 ms` / `2 Hz`), працює в режимі **Borderless Windowed** без жодного втручання в процес гри.
4. **Статистика сесій:** Збереження в `game_sessions` (тривалість, min/avg/max CPU & GPU °C/MHz, опційний FPS через PresentMon ETW — `[Потребує верифікації]` `RS-02`).

---

## 6. App Launcher (Command Palette)

### Призначення
Миттєвий клавіатурний запуск програм, пошук файлів та виконання команд LCC (`< 50 ms` відкриття).

### Можливості
- **Гарячі клавіші:** Глобальна за замовчуванням **`Ctrl+Shift+Space`** (налаштовується користувачем, із детекцією конфліктів `RegisterHotKey`; у т.ч. можна обрати `Alt+Space`), всередині вікна LCC — **`Ctrl+K`**.
- **Провайдери (`ILauncherProvider`):** Встановлені програми (Start Menu `.lnk`, Uninstall, AppX) + кеш іконок; швидкі команди LCC; власні CLI/URL команди користувача; пошук файлів через Windows Search з fallback на локальний інкрементальний індекс вибраних папок.
- **Ранжування:** Fuzzy-match + **Frecency** (SQLite `launcher_frecency`) із запитом `< 15 ms` на 5000+ елементах.
- **Навігація:** `Up/Down`, `Enter`, `Ctrl+Enter` (UAC-запуск), `Tab` (контекстні дії), `Esc`.

---

## 7. Process Manager

### Призначення
Швидкий, неблокуючий та безпечний менеджер активних процесів Windows 11.

### Можливості
- **Віртуалізована таблиця (`LccDataTable`):** PID, Ім'я, Видавець (`WinVerifyTrust` асинхронно з кешем), CPU %, RAM (`Private Working Set`), Disk Read/Write (B/s), Пріоритет, Elevated бейдж.
- **Фільтри та Інспектор:** Пошук по імені/PID/шляху, фільтри (`Усі`, `Користувацькі`, `Підвищені`, `Без підпису`), боковий Drawer із повним шляхом, командним рядком, батьківським процесом і статусом підпису.
- **Безпечне керування:** М'яке закриття (`WM_CLOSE`) перед `TerminateProcess`; зміна пріоритету (`Idle`..`High`; `Realtime` заблоковано); перевірка `(PID + ProcessCreationTime)`; блокування критичних процесів через `ProtectedProcessGuard`; elevated-процеси маршрутизуються через `LccConfirmDialog` → UAC → `legion-helper.exe`.
