# Legion Control Center — Залежності, Windows API та Ліцензії (`DEPENDENCIES.md`)

> **Принцип верифікації:** Усі неперевірені в поточному середовищі технічні деталі (поведінка драйверів ядра, права IOCTL, умови сторонніх SDK) позначені міткою **`[Потребує верифікації]`** і зведені в Реєстрі дослідницьких спайків (Розділ 8). Базовий стек збірки, версії C++ пакетів та **`Qt 6.12.1 LTS`** верифіковано в межах **`RS-08` (`VERIFIED`)** та додаткового аудиту безпеки Qt.

---

## 1. Основні бібліотеки C++ та Qt 6 (верифіковано у `RS-08`)

У проєкті **заборонено** використовувати невизначені версії (`latest`). Усі C++ залежності фіксуються через `vcpkg.json` (`builtin-baseline` + `overrides`) на базі верифікованого релізу **Microsoft/vcpkg `2026.10.16`**:
- **Commit SHA (`builtin-baseline`):** `9eec002df1cd109f8f104cd966a763daf9751489`
- **Дата commit (UTC):** `2026-10-17T03:49:08Z` ([посилання на commit](https://github.com/microsoft/vcpkg/commit/9eec002df1cd109f8f104cd966a763daf9751489), [реліз 2026.10.16](https://github.com/microsoft/vcpkg/releases/tag/2026.10.16))
- **Triplet:** `x64-windows` (`VCPKG_TARGET_ARCHITECTURE x64`, `VCPKG_CRT_LINKAGE dynamic` `/MD`/`/MDd`, `VCPKG_LIBRARY_LINKAGE dynamic`, без записів `fail`/`skip` у `scripts/ci.baseline.txt`; у CI Microsoft [buildId=139127](https://dev.azure.com/vcpkg/public/_build/results?buildId=139127) протестовано `2809` портів під `x64-windows`).

| Компонент | Верифікована версія | Тип залежності | Ліцензія | Лінковка (`x64-windows`) | Офіційне джерело та сумісність |
|---|---|---|---|---|---|
| **Qt 6** (`Core`, `Gui`, `Qml`, `Quick`, `QuickControls2`, `QuickLayouts`, `Svg`, `Concurrent`, `Test`, `QuickTest`) | **`6.12.1 LTS`** (`qt.qt6.6121.win64_msvc2022_64`, build `6.12.1-0-202611180427`, реліз `2026-11-23`) | Пряма (зовні від vcpkg) | **LGPLv3** *(QtEntryPoint на Win: BSD-3-Clause)* | Динамічна (`.dll` через `windeployqt`) | [Qt 6.12 Windows](https://doc.qt.io/qt-6.12/windows.html), [Updates.xml](https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/qt6_6121/qt6_6121_msvc2022_64/Updates.xml) |
| **Заборонені модулі Qt:** `Qt Charts`, `Qt Graphs`, `Qt WebEngine`, `Qt Quick 3D`, `Qt5Compat.GraphicalEffects` | — | — | GPLv3-only / застарілий / надлишковий footprint | **ЗАБОРОНЕНО** | Графіки на `QSGGeometryNode`, іконки на `Qt6::Svg` (`LccSvgIconProvider`) |
| **spdlog** | **`1.17.0#1`** (`version-semver: 1.17.0`, `port-version: 1`) | Пряма (`vcpkg`) | **MIT** | Динамічна (`x64-windows`, `spdlog::spdlog`) | [vcpkg port](https://github.com/microsoft/vcpkg/blob/9eec002df1cd109f8f104cd966a763daf9751489/ports/spdlog/vcpkg.json), [v1.17.0](https://github.com/gabime/spdlog/releases/tag/v1.17.0); C++20 сумісна |
| **fmt** | **`12.2.0#1`** (`version: 12.2.0`, `port-version: 1`) | Транзитивна від `spdlog[fmt]` + фіксується явно | **MIT** | Динамічна (`x64-windows`) | [vcpkg port](https://github.com/microsoft/vcpkg/blob/9eec002df1cd109f8f104cd966a763daf9751489/ports/fmt/vcpkg.json), [v12.2.0](https://github.com/fmtlib/fmt/releases/tag/12.2.0); C++20 сумісна |
| **nlohmann-json** | **`3.12.0#2`** (`version-semver: 3.12.0`, `port-version: 2`) | Пряма (`vcpkg`) | **MIT** | Header-only | [vcpkg port](https://github.com/microsoft/vcpkg/blob/9eec002df1cd109f8f104cd966a763daf9751489/ports/nlohmann-json/vcpkg.json), [v3.12.0](https://github.com/nlohmann/json/releases/tag/v3.12.0); C++20 сумісна |
| **sqlite3** | **`3.53.4#2`** (`version: 3.53.4`, `port-version: 2`) | Пряма (`vcpkg`, `default-features: ["json1"]`) | **SQLite Blessing** (Public Domain) | Динамічна (`x64-windows`) | [vcpkg port](https://github.com/microsoft/vcpkg/blob/9eec002df1cd109f8f104cd966a763daf9751489/ports/sqlite3/vcpkg.json), [sqlite.org](https://sqlite.org/); C ABI сумісний із C++20 |
| **gtest** | **`1.18.0`** (`version-semver: 1.18.0`, `port-version: 0`) | Пряма (`vcpkg`, лише тести) | **BSD-3-Clause** | Динамічна (`x64-windows`, не входить у реліз) | [vcpkg port](https://github.com/microsoft/vcpkg/blob/9eec002df1cd109f8f104cd966a763daf9751489/ports/gtest/vcpkg.json), [v1.18.0](https://github.com/google/googletest/releases/tag/v1.18.0); C++20 сумісна |
| **QWindowKit** *(кандидат)* | **Відхилено (`RS-05`)** | Не використовується | **Apache-2.0** | — | Відхилено в [RS-05](file:///c:/Users/petrm/OneDrive/Desktop/LEGION%20CONTROL%20CENTER/docs/RS-05-FRAMELESS-WINDOW-RESEARCH.md): потребує `Qt6::CorePrivate/GuiPrivate/QuickPrivate` (ризик LGPLv3 ABI), відсутній у vcpkg baseline; обрано власний `DwmTitlebar` (`QAbstractNativeEventFilter`) |
| **.NET 8 LTS SDK** *(опційний міст)* | `8.0.x LTS` | Лише `services/sensor-bridge/` | **MIT** | Окрема збірка для `legion-sensor-bridge.exe` | Потрібен лише при збірці опційного сервісу (після `RS-01`) |

### 1.1. Взаємодія `spdlog` і `fmt` (перевірено у `ports/spdlog/portfile.cmake`)
За офіційним [portfile.cmake](https://github.com/microsoft/vcpkg/blob/9eec002df1cd109f8f104cd966a763daf9751489/ports/spdlog/portfile.cmake) на baseline `9eec002df1cd109f8f104cd966a763daf9751489`:
- `spdlog` за замовчуванням активує фічу `fmt` (`-DSPDLOG_FMT_EXTERNAL=ON`, `-DSPDLOG_USE_STD_FORMAT=OFF`), модифікує `include/spdlog/tweakme.h` (`#define SPDLOG_FMT_EXTERNAL`) і **фізично видаляє директорію `include/spdlog/fmt/bundled`**.
- Версія `1.17.0#1` містить два вбудовані backport-патчі (`#3541` та `#3543`), які забезпечують сумісність із `fmt 12.2.0#1`.
- **Правила безпеки від ODR-конфліктів:**
  1. Усі цілі проєкту (`lcc_core`, `legion-ui`, `legion-helper`, тести) мають лінкуватися однаково з компільованим таргетом `spdlog::spdlog` (заборонено змішувати `spdlog::spdlog` і `spdlog::spdlog_header_only`).
  2. У CMake та вихідному коді LCC **заборонено** визначати `SPDLOG_USE_STD_FORMAT` або `FMT_HEADER_ONLY` вручну.
  3. Оновлення версій `spdlog` і `fmt` виконується лише синхронно з єдиного протестованого baseline vcpkg.

### 1.2. Вибір і верифікація `Qt 6.12.1 LTS` (`win64_msvc2022_64`) за результатами аудиту безпеки
1. **Чому відхилено `Qt 6.8.3` та source-only `Qt 6.8.5`:**
   - Публічні prebuilt open-source бінарники Qt 6.8 завершилися на `6.8.3` (`26-Mar-2025`), яка містить низку відомих вразливостей 2025–2026 років (`qtsvg`: `CVE-2025-10728`, `CVE-2025-10729`, `CVE-2026-8168`; `qtbase`: `CVE-2026-116337`, `CVE-2026-105946`, `CVE-2026-107157`; `qtdeclarative`: `CVE-2026-123706`).
   - Відкритий реліз `Qt 6.8.5` (`v6.8.5-lts-lgpl`, `16-Oct-2026`) є **source-only** (не має готових бінарників `win64_msvc2022_64`) і через 12-місячне комерційне ембарго досі не включає 15+ патчів безпеки 2026 року без ручного бекпорту.
   - Комерційний `Qt 6.8 LTS` (`6.8.9`) вимагає щорічної підписки на кожного розробника (**3 800 €/рік** за `Qt for AD Professional` або **4 230 €/рік** за `Enterprise`, [qt.io/pricing](https://www.qt.io/pricing)), що економічно недоцільно при наявності активного open-source LTS.
2. **Підтримка, комплектність та безпека `Qt 6.12.1 LTS`:**
   - **Підтримка:** [Qt 6.12 for Windows](https://doc.qt.io/qt-6.12/windows.html) підтверджує повну підтримку Windows 11 `x86_64` з компілятором **MSVC v143** (`msvc2022_64` ABI). У базовому пакеті `qt.qt6.6121.win64_msvc2022_64` ([Updates.xml](https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/qt6_6121/qt6_6121_msvc2022_64/Updates.xml), зібрано на `Windows_11_24H2-MSVC2022-X86_64`, реліз `2026-11-23`) постачаються 10 обов’язкових **LGPLv3** компонентів проєкту (`Core`, `Gui`, `Qml`, `Quick`, `QuickControls2`, `QuickLayouts`, `Svg`, `Concurrent`, `Test`, `QuickTest` у складі `qtbase`, `qtdeclarative`, `qtsvg`, а також `qttools` із `windeployqt.exe`), а `QSGGeometryNode` ([doc.qt.io](https://doc.qt.io/qt-6.12/qsggeometrynode.html)) повністю підтримується.
   - **Стан CVE:** Усі відомі вразливості `qtsvg` 2025–2026 років (`CVE-2025-10728`, `CVE-2025-10729`, `CVE-2026-6210`, `CVE-2026-8168`) та базові CVE `qtbase` до листопада 2026 уже виправлені у `6.12.1`. Для єдиного пост-релізного бюлетеня `CVE-2026-123706` (`qtdeclarative`, `27-Nov-2026`) оновлення буде отримане штатно через наступний відкритий prebuilt patch `6.12.2` (активна відкрита підтримка prebuilt LTS-бінарників триває до осені 2027).
   - **Встановлення окремо від vcpkg:** У vcpkg `2026.10.16` порт `qtbase` має версію `6.11.2` і збирається з нуля. Тому **`Qt 6.12.1 LTS`** встановлюється через офіційний [Qt Online Installer](https://download.qt.io/official_releases/online_installers/qt-online-installer-windows-x64-online.exe) (без потреби у фільтрі *Archive*) або CLI `aqt install-qt windows desktop 6.12.1 win64_msvc2022_64`, а шлях передається в CMake через `CMAKE_PREFIX_PATH` (`C:\Qt\6.12.1\msvc2022_64`).
   - **Фактичний статус локальної перевірки (`C:\Qt\6.12.1\msvc2022_64`):**
     - *Smoke-тест збірки (перевірено):* окремий тестовий проєкт **Qt Widgets** успішно сконфігуровано й зібрано (`CMake 3.31.12` + `Ninja 1.13.2` + `MSVC v143` `19.44.35230` через `vcvars64.bat -vcvars_ver=14.44`), запущено та розгорнуто через `windeployqt` *(сам Legion Control Center не використовує `Qt6::Widgets`)*.
     - *CMake `find_package(Qt6 ...)` (перевірено в `LCC-001`):* усі 10 обов’язкових компонентів (`Core`, `Gui`, `Qml`, `Quick`, `QuickControls2`, `QuickLayouts`, `Svg`, `Concurrent`, `Test`, `QuickTest`) успішно знайдено у `C:/Qt/6.12.1/msvc2022_64/lib/cmake/Qt6` (`Qt 6.12.1`). *(Опційний приватний плагін `Qt6QmlAssetDownloaderPrivate` видає CMake warning про відсутній `Qt6TaskTree`, що не впливає на 10 потрібних компонентів.)*
     - *Перевірено у `LCC-003`:* лінкування та runtime `Qt6::Core/Gui/Qml/Quick/QuickControls2/Test`, `qt_add_qml_module`, рендеринг **Direct3D 11 RHI** (`430 ms` холодний старт у Release), `windeployqt --qmldir` (`0` `Qt6Widgets.dll` та `0` GPLv3-модулів).
     - *Перевірено у `LCC-004`:* лінкування та runtime `Qt6::Svg` (`LccSvgIconProvider`, DPR `1.0x`/`1.25x`/`1.5x`, `QCache`), `Qt6::QuickTest` (`tst_base_components`), шрифти `Inter v4.1` / `JetBrains Mono v2.304` та 42 Lucide `1.87.0` SVG (`resources/PROVENANCE.md`), `Qt6Svg.dll` у `windeployqt` (`FORBIDDEN_DLLS=NONE`).

### 1.3. Аудит модулів Qt 6.12 для іконок та ефектів (`IconImage`, `ColorOverlay`, `MultiEffect`)
1. **`ColorOverlay`:** Видалено у Qt 6 (застарілий пакет `Qt5Compat.GraphicalEffects` **заборонений**).
2. **`IconImage`:** Є приватним/внутрішнім типом `QtQuick.Controls.impl`, а не стабільним публічним QML API — **заборонено**.
3. **`MultiEffect` (`QtQuick.Effects`):** Наявний у `qtdeclarative` (LGPLv3), але створює позаекранний FBO-прохід на кожен елемент — не підходить для масових іконок у таблицях.
4. **Прийняте рішення:** Власний C++ `LccSvgIconProvider : QQuickImageProvider` на базі **`Qt6::Svg` (`QSvgRenderer`)** + кеш `QCache<QString, QImage>` + компонент `LccIcon.qml`.

---

## 2. Рекомендована структура майбутнього `vcpkg.json` (шаблон для `LCC-001`)

> **Примітка:** Цей блок є проектною специфікацією в документації. Сам файл `vcpkg.json` буде створено лише в завданні `LCC-001`.

```json
{
  "$schema": "https://raw.githubusercontent.com/microsoft/vcpkg-tool/main/docs/vcpkg.schema.json",
  "name": "legion-control-center",
  "version-semver": "0.1.0",
  "builtin-baseline": "9eec002df1cd109f8f104cd966a763daf9751489",
  "dependencies": [
    {
      "name": "spdlog",
      "default-features": false,
      "features": ["fmt", "tz-offset"]
    },
    "fmt",
    "nlohmann-json",
    {
      "name": "sqlite3",
      "default-features": false,
      "features": ["json1"]
    },
    "gtest"
  ],
  "overrides": [
    { "name": "spdlog", "version": "1.17.0", "port-version": 1 },
    { "name": "fmt", "version": "12.2.0", "port-version": 1 },
    { "name": "nlohmann-json", "version": "3.12.0", "port-version": 2 },
    { "name": "sqlite3", "version": "3.53.4", "port-version": 2 },
    { "name": "gtest", "version": "1.18.0", "port-version": 0 }
  ]
}
```

**Пояснення полів:**
- `builtin-baseline`: фіксує дерево портів на верифікованому commit `2026.10.16` (`9eec002df1cd109f8f104cd966a763daf9751489`), що гарантує ідентичне розв’язання залежностей на будь-якій машині.
- `dependencies` з явним `default-features: false` + переліком потрібних фіч (`fmt`, `tz-offset` для `spdlog`; `json1` для `sqlite3`): унеможливлює несподіване підтягування зайвих залежностей (напр. `icu` або `zlib` у `sqlite3`).
- `fmt` у прямому списку: робить транзитивну залежність явною та видимою при рев'ю.
- `overrides`: додатково фіксує точні `version` і `port-version` усіх 5 пакетів (як прямих, так і транзитивного `fmt`), виключаючи будь-який дрейф. (Примітка: у продакшн-збірці `gtest` не включається до інсталятора `stage_release.ps1`; за потреби його можна винести у `vcpkg` `features.tests` під час `LCC-001`.)
- **Qt `6.12.1` та `vcpkg`:** Qt не вноситься до `vcpkg.json` і підключається в `CMakePresets.json` через `CMAKE_PREFIX_PATH` (`C:/Qt/6.12.1/msvc2022_64`); корінь `vcpkg` (`VCPKG_ROOT`) у локальному середовищі — `C:\dev\vcpkg`.

---

## 3. Джерела GPU-телеметрії та матриця Windows API

### 3.1. Чітке розмежування DXGI, PDH GPU та NVIDIA NVML
`DXGI::QueryVideoMemoryInfo` **не є** загальним монітором завантаження чи температур GPU. Реальний розподіл метрик GPU у Windows 11 на рівні Standard User (`asInvoker`):

| Джерело | Конкретні API / Лічильники | Доступність (Вендори) | Що реально дає | Чого НЕ дає |
|---|---|---|---|---|
| **DXGI 1.4** (`dxgi.dll`) | `IDXGIFactory4`, `IDXGIAdapter3::GetDesc1`, `QueryVideoMemoryInfo` | Усі (NVIDIA, AMD, Intel) | Перелік адаптерів, назва, Vendor/Device ID, обсяг Dedicated/Shared VRAM, споживання VRAM **поточним процесом** та бюджет процесу | Загальне завантаження GPU %, глобальне споживання VRAM усіма процесами, температури, частоти, енергоспоживання, вентилятори |
| **Windows PDH GPU Counters** (`pdh.dll`) | `PdhAddEnglishCounterW`: `\GPU Engine(*)\Utilization Percentage`, `\GPU Adapter Memory(*)\Dedicated Usage`, `\GPU Adapter Memory(*)\Shared Usage` | Усі (NVIDIA, AMD, Intel з WDDM 2.0+) | Глобальна утилізація рушіїв GPU (3D/Compute/Video/Copy) в системі та глобальне зайняте Dedicated/Shared VRAM (агрегація по LUID адаптера) | Температури GPU/Hotspot, частоти ядра/пам'яті, Watt power, RPM/% вентиляторів, PCIe Link, P-State |
| **NVIDIA NVML** (`nvml.dll`) | Динамічне завантаження `LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)` | Тільки **NVIDIA** (із встановленим драйвером) | GPU/Mem load %, температура ядра °C, Graphics/Mem clocks (MHz), Power draw & limit (W), Fan speed (%), VRAM Used/Total, PCIe Gen/Width, P-State, версія драйвера | Дані для AMD/Intel GPU; Hotspot / Memory Junction temp (`RS-04` `[Потребує верифікації]`) |
| **Tier-1 Sensor Bridge** *(опційно)* | `legion-sensor-bridge.exe` (`LibreHardwareMonitorLib`) | Залежить від заліза та драйвера (`RS-01`) | Розширені температури/частоти/вентилятори AMD/Intel GPU, CPU package/cores, VRM, корпусні вентилятори | Недоступне при вимкненому сервісі; може блокуватися HVCI / античітами (`RS-01`) |

### 3.2. Повна матриця Windows API за модулями

| Модуль | Механізм Windows API / SDK | Привілеї | Примітки та обмеження |
|---|---|---|---|
| **Shell / Titlebar / Tray** | `DwmExtendFrameIntoClientArea`, `WM_NCCALCSIZE`, `WM_NCHITTEST` (`HTMAXBUTTON`), `Shell_NotifyIconW`, `SPI_GETCLIENTAREAANIMATION`, `WM_SETTINGCHANGE` | Standard User | Без `QtWidgets`; DPI awareness Per-Monitor V2 |
| **Dashboard / CPU / RAM / Net** | **PDH** (`PdhOpenQueryW`, `PdhAddEnglishCounterW`), `GlobalMemoryStatusEx`, `CallNtPowerInformation`, `GetSystemPowerStatus`, `GetLogicalProcessorInformationEx` | Standard User | `PdhAddEnglishCounterW` обов’язковий для незалежності від мови Windows |
| **RAM / Board / BIOS (SMBIOS)** | `GetSystemFirmwareTable('RSMB', ...)` (SMBIOS Type 0, 1, 2, 16, 17) | Standard User | **Обмеження SMBIOS Type 17:** містить статичні дані прошивки на момент завантаження BIOS (`Speed` — номінальний рейтинг модуля, `Configured Memory Speed` — налаштована BIOS швидкість у MT/s), **не є живим датчиком частоти**. Деякі OEM BIOS повертають `0`/`0xFFFF` або не заповнюють вольтаж (особливо для розпаяної LPDDR5/LPDDR5X); у таких випадках UI чесно показує `Невідомо (BIOS)` |
| **Storage / SMART** | `SetupAPI`, `CreateFileW`, `DeviceIoControl` (`IOCTL_STORAGE_QUERY_PROPERTY`) | `[Потребує верифікації]` `RS-03` | Необхідно перевірити точний перелік властивостей NVMe/SATA, доступних під `asInvoker` на Win11 22H2+ |
| **Process Manager** | `NtQuerySystemInformation(SystemProcessInformation)` або `CreateToolhelp32Snapshot`, `GetProcessMemoryInfo` (`PROCESS_MEMORY_COUNTERS_EX`), `GetProcessIoCounters`, `GetProcessTimes`, `WinVerifyTrust`, `IsProcessCritical` | Standard User (elevated дії → `legion-helper.exe`) | Асинхронний кеш `WinVerifyTrust` за `(exePath, lastWriteTime)` |
| **Optimizer — Startup** | Win32 Registry API (`StartupApproved\Run`), `SHGetKnownFolderPath`, Task Scheduler 2.0 COM (`ITaskService`) | `HKCU` Standard / `HKLM` Helper | Оборотне вимикання без видалення записів |
| **Optimizer — Cleaner & Storage** | `FindFirstFileExW` (`FIND_FIRST_EX_LARGE_FETCH`), `GetFinalPathNameByHandleW`, `IFileOperation` (`FOF_ALLOWUNDO`) | User paths Standard / `Windows\Temp` Helper | Обов'язкова фільтрація `FILE_ATTRIBUTE_REPARSE_POINT` та `FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS` |
| **Optimizer — Bloatware** | Uninstall Registry + WinRT `Windows.Management.Deployment.PackageManager` | Standard User (власні AppX) / UAC при системних деінсталяторах | Курована локальна база `resources/rules/bloatware_rules.json` |
| **App Launcher** | `RegisterHotKey` (`HWND_MESSAGE`), `IShellLinkW`, `SHGetFileInfoW`, Windows Search (`OLE DB` / `Search.CollatorDSO`) або локальний індекс | Standard User | Глобальний хоткей за замовчуванням `Ctrl+Shift+Space` (змінний); вбудований у вікно `Ctrl+K` |
| **Automation** | `PowrProf.dll` (`PowerSetActiveScheme`), **WASAPI / Core Audio**, `SendInput` (opt-in), Win32 Job Objects (`CreateJobObjectW`) для `pwsh.exe` / `powershell.exe` | Standard User | Перемикання дефолтного аудіопристрою (`IPolicyConfig`) винесено в `RS-09` `[Потребує верифікації]` |
| **Gaming HUD** | Окреме вікно з `WS_EX_TRANSPARENT \| WS_EX_TOOLWINDOW \| WS_EX_NOACTIVATE \| WS_EX_TOPMOST` | Standard User | Без DLL-ін'єкцій; призначено для Borderless Windowed |
| **Crash Reporting** | `SetUnhandledExceptionFilter` + `MiniDumpWriteDump` (`DbgHelp.dll`) | Standard User | Тільки локальне збереження в `%LOCALAPPDATA%\LegionControlCenter\crashes\` |

---

## 4. Опційні зовнішні інтеграції (Tier 1, Gaming ETW та OEM WMI)

| Інтеграція | Ліцензія | Архітектурне рішення та ліцензійна реальність | Статус |
|---|---|---|---|
| **LibreHardwareMonitor (`LibreHardwareMonitorLib`)** | **MPL-2.0** (+ ліцензія драйвера ядра `RS-01`) | Виноситься в окремий опційний **Windows Service** **`legion-sensor-bridge.exe` (.NET 8 LTS)**, що **не встановлюється і не запускається за замовчуванням**. Окремий процес не дає «абсолютної ліцензійної ізоляції» при спільному розповсюдженні: код `legion-ui.exe` залишається окремим Larger Work (MPL-2.0 §3.3), але при постачанні `legion-sensor-bridge.exe` / `LibreHardwareMonitorLib.dll` обов'язково виконуються вимоги **MPL-2.0**: повідомлення та текст MPL-2.0, доступ до вихідного коду `LibreHardwareMonitorLib` і модифікованих MPL-2.0 файлів, а також дотримання ліцензії драйвера ядра | `[Потребує верифікації]` `RS-01` |
| **Intel PresentMon (`PresentMonAPI2`)** | **MIT** | Опційний провайдер ETW FPS/Frametime для Gaming-сесій та HUD (`PresentMonProvider`) | `[Потребує верифікації]` `RS-02` |
| **Lenovo WMI (`LENOVO_GAMEZONE_DATA`)** | Системний WMI OEM | Опційний read-only адаптер для читання режимів/датчиків на сумісних пристроях Lenovo; повністю ігнорується на інших ПК | `[Потребує верифікації]` `RS-06` |

---

## 5. Шрифти, іконки та інструменти розробки (`RS-08` Verified)

### 5.1. Дизайн-асети та пакування
| Ресурс / Інструмент | Верифікована версія | Ліцензія | Офіційне джерело | Призначення |
|---|---|---|---|---|
| **Inter** | **`v4.1`** (`2024-11-16`) | **SIL OFL 1.1** | [rsms/inter v4.1](https://github.com/rsms/inter/releases/tag/v4.1) | Основний UI-шрифт (SHA-256 фіксується в `resources/PROVENANCE.md` у `LCC-004`) |
| **JetBrains Mono** | **`v2.304`** (`2023-01-14`) | **SIL OFL 1.1** | [JetBrainsMono v2.304](https://github.com/JetBrains/JetBrainsMono/releases/tag/v2.304) | Числові метрики, таблиці, графіки, логи (`tnum`) |
| **Lucide Icons** | **`1.87.0`** (`2026-12-03`) | **ISC** | [lucide 1.87.0](https://github.com/lucide-icons/lucide/releases/tag/1.87.0) | Усі векторні іконки UI (`1.5px` stroke, SHA-256 у `PROVENANCE.md`) |
| **Inno Setup** | **`7.1.1`** (`is-7_1_1`, `2026-10-28`; сумісно з `6.3+`) | Inno Setup License | [jrsoftware/issrc is-7_1_1](https://github.com/jrsoftware/issrc/releases/tag/is-7_1_1) | Створення інсталятора Windows 11 |

### 5.2. Інструменти розробки (Development Toolchain)
| Інструмент | Мінімальна / Встановлена й обрана версія | Офіційне джерело | Роль у збірці | Локальне середовище / Спосіб встановлення |
|---|---|---|---|---|
| **Visual Studio** | Мін: `VS 2022 17.10+` / Встановлено: **`Visual Studio Community 2026`** | [VS Release History](https://learn.microsoft.com/en-us/visualstudio/releases/2022/release-history) | IDE, Toolchain середовище (`vcvars64.bat`) | Workload `Desktop development with C++`; на машині використовується обраний toolset **MSVC v143** |
| **MSVC v143** | Мін: `14.40` (`_MSC_VER >= 1940`) / Обрано й перевірено: **`19.44.35230`** (toolset `14.44`) | [MSVC Compiler Versions](https://learn.microsoft.com/en-us/cpp/overview/compiler-versions?view=msvc-170) | Компілятор C++20 x64 (`cl.exe`, `link.exe`) | Ініціалізація: `vcvars64.bat -vcvars_ver=14.44`. *(Поруч у VS 2026 встановлено `MSVC v145` `19.52.37029`, але він **не використовується** для збереження ABI-сумісності з `Qt 6.12.1 msvc2022_64`.)* |
| **Windows 11 SDK** | Мін: `10.0.22621.0` / Встановлено: **`10.0.26100.0`** та **`10.0.28000.0`** | [Windows SDK Downloads](https://learn.microsoft.com/en-us/windows/apps/windows-sdk/downloads) | Системні заголовки Win32, DXGI, PDH, DWM, Job Objects | Компонент VS Installer (`10.0.26100.0` є цільовим baseline, обидва SDK наявні локально) |
| **CMake** | Мін: `3.28.0` / Встановлено й протестовано: **`3.31.12`** | [CMake v3.31.12](https://github.com/Kitware/CMake/releases/tag/v3.31.12) | Генератор системи збірки, `CMakePresets.json`, `ctest` | Встановлено і перевірено у тестовій збірці Qt Widgets + Ninja + MSVC v143 |
| **Ninja** | Мін: `1.11.0` / Встановлено й протестовано: **`1.13.2`** | [ninja v1.13.2](https://github.com/ninja-build/ninja/releases/tag/v1.13.2) | Швидкий паралельний build-runner для `CMakePresets` | Встановлено і перевірено у тестовій збірці Qt Widgets |
| **Git for Windows** | Мін: `2.40.0` *(новіша версія не є обов’язковою)* / Встановлено: **`2.46.1.windows.1`** | [Git for Windows](https://git-scm.com/downloads/win) | Контроль версій та робота `vcpkg` | Встановлена версія `2.46.1.windows.1` повністю задовольняє вимоги проєкту й `vcpkg` |
| **vcpkg** | Baseline **`9eec002df1cd109f8f104cd966a763daf9751489`** (`2026.10.16`); `vcpkg-tool` мін `2026-09-26` / Встановлено: **`2026-11-30-43a535d19973ad34883828ded8ccac274e6905ed`** | [microsoft/vcpkg](https://github.com/microsoft/vcpkg/releases/tag/2026.10.16), [vcpkg-tool](https://github.com/microsoft/vcpkg-tool/releases/tag/2026-11-30) | Manifest-менеджер C++20 пакетів (`x64-windows`) | Локальний корінь: **`C:\dev\vcpkg`** |

**Перевірені локальні шляхи та ініціалізація:**
- Директорія проєкту: `C:\Users\petrm\OneDrive\Desktop\LEGION CONTROL CENTER`
- Встановлення Qt 6.12.1 (`msvc2022_64`): `C:\Qt\6.12.1\msvc2022_64`
- Корінь vcpkg: `C:\dev\vcpkg`
- Команда ініціалізації середовища компілятора: `vcvars64.bat -vcvars_ver=14.44`

---

## 6. Відтворюваність збірки на MSVC v143 (VS 2022 / VS 2026)

1. Усі 5 пакетів `vcpkg` (`spdlog`, `fmt`, `nlohmann-json`, `sqlite3`, `gtest`) офіційно підтримують триплет `x64-windows` на MSVC v143 і не мають записів `fail`/`skip` у `scripts/ci.baseline.txt` на commit `9eec002df1cd109f8f104cd966a763daf9751489`.
2. **`Qt 6.12.1 LTS`** встановлено як офіційну prebuilt збірку `win64_msvc2022_64` (`C:\Qt\6.12.1\msvc2022_64`, динамічна CRT `/MD`, ABI-сумісна з `MSVC v143` і `x64-windows` vcpkg, який використовує `VCPKG_CRT_LINKAGE dynamic`).
3. Усі зовнішні завантаження асетів (`Inter v4.1`, `JetBrains Mono v2.304`, `Lucide 1.87.0`) фіксуються через SHA-256 у `resources/PROVENANCE.md` під час `LCC-004`.
4. **Результати перевірки середовища у `LCC-001` та залишкові перевірки (`LCC-003` / `LCC-004`):**
   - *Перевірено у `LCC-001`:* overlay-триплет `cmake/triplets/x64-windows.cmake` (`set(VCPKG_PLATFORM_TOOLSET v143)`) гарантує, що `vcpkg` збирає всі 5 пакетів (`fmt 12.2.0#1`, `gtest 1.18.0`, `nlohmann-json 3.12.0#2`, `spdlog 1.17.0#1`, `sqlite3 3.53.4#2`) під **`MSVC v143`** (`14.44.35207` / `19.44.35230.0`), а не `v145`; `CMakePresets.json` коректно працює з пробілами в шляху та тримає `binaryDir` поза OneDrive (`%LOCALAPPDATA%\LegionControlCenter\build\<preset>`); `find_package(Qt6 ...)` знаходить усі 10 компонентів включно з `QuickTest`.
   - *Перевірено у `LCC-003` / `LCC-004`:* `legion-ui.exe`, `test_single_instance.exe`, `test_svg_icon_provider.exe` та `tst_base_components.exe` лінкуються й працюють із `Qt6::Qml/Quick/QuickControls2/Svg/QuickTest`, рендерять через Direct3D 11 RHI та розгортаються через `windeployqt --qmldir` (`Qt6Svg.dll` присутня; `0` `Qt6Widgets.dll` і `0` заборонених GPLv3-модулів).

---

## 7. Розширений чеклист дотримання LGPLv3 (для Qt 6.12.1 LTS)

Динамічного лінкування через `windeployqt` **недостатньо** для повної відповідності LGPLv3. Перед публікацією будь-якої збірки обов’язково виконуються всі 7 пунктів:
1. **Динамічне лінкування Qt:** Усі модулі Qt 6 постачаються як окремі `.dll` (`windeployqt --qmldir`), щоб користувач міг перезібрати або підмінити версію Qt 6.12.1 DLL.
2. **Повний текст ліцензій (GPLv3 + LGPLv3):** Оскільки LGPLv3 оформлено як набір додаткових дозволів поверх GPLv3, у файлі `THIRD_PARTY_NOTICES.txt` (поруч із `legion-ui.exe`) та у Settings → About/Licenses обов'язково постачаються **повні тексти і GPLv3, і LGPLv3**, а також повідомлення про авторські права Qt Project та всіх залежностей (`MIT`, `BSD-3-Clause`, `ISC`, `SIL OFL 1.1`, і `MPL-2.0`, якщо включено `legion-sensor-bridge.exe`).
3. **Доступність вихідного коду Qt (Complete Corresponding Source — CCS):** Надається або архів точного вихідного коду `Qt 6.12.1` ([single source](https://download.qt.io/official_releases/qt/6.12/6.12.1/single/)) разом із описом конфігурації/прапорців збірки та патчів, або письмова пропозиція (Written Offer, чинна не менше 3 років) згідно з LGPLv3 §4(d).
4. **Дозвіл на відлагодження користувацьких модифікацій (LGPLv3 §4):** У EULA прямо дозволяється модифікація та реверс-інжиніринг продукту **в обсязі, необхідному для налагодження змін, внесених користувачем у LGPLv3-бібліотеки Qt**.
5. **Сумісність перевірок цілісності з підміною Qt DLL:** IPC-перевірка `WinVerifyTrust` у `legion-helper.exe` верифікує виключно PE-образ `legion-ui.exe` / `legion-helper.exe`, не блокуючи заміну користувачем Qt `.dll`.
6. **Відсутність копіювання коду Qt:** Заборонено копіювати фрагменти `.cpp` або приватних заголовків Qt у `src/`.
7. **Автоматичний аудит бандлу (`verify_lgpl_bundle.ps1`):** CI та релізний скрипт падають з помилкою, якщо у staging-папці виявлено `Qt6Charts*`, `Qt6Graphs*`, `Qt6WebEngine*`, `Qt6Quick3D*` або `Qt5Compat*`.

---

## 8. Реєстр дослідницьких питань (`RS-01` – `RS-09`)

Усі пункти зі статусом `[Потребує верифікації]` не вважаються вирішеними до практичного спайку перед відповідним етапом:

| ID | Питання | Причина | Що саме потрібно перевірити | Офіційні джерела | Які завдання блокує | Критерій завершення / Статус |
|---|---|---|---|---|---|---|
| **`RS-01`** | Драйвер ядра LibreHardwareMonitor (`PawnIO` vs `WinRing0`), HVCI та античіти `[Потребує верифікації]` | `WinRing0` має відомі CVE та блокується Defender/HVCI й античітами | Актуальний драйвер ядра, поведінка при Win11 HVCI, вплив на античіти, ліцензія драйвера + MPL-2.0 | Репозиторій LibreHardwareMonitor, PawnIO, Microsoft HVCI / Driver Blocklist Docs (`docs/research/RS-01-driver-compatibility.md`) | `LCC-014` *(PARTIAL — BLOCKED BY RS-01)* | **`UNVERIFIED`** — `WinRing0`: **`VERIFIED INCOMPATIBLE`** (`CVE-2020-14979`, Defender/HVCI/античіти, видалений у LHM `0.9.5`/`0.9.6`); `PawnIO`: **`UNVERIFIED`** (підтверджене блокування FACEIT AC, GPL-2.0-or-later, неперевірений Win11 HVCI на цільовому залізі). Opt-In `install`/`start` заблоковано |
| **`RS-02`** | Intel PresentMon (`PresentMonAPI2`) інтеграція та права без UAC | Отримання FPS/Frametime через ETW без UAC та без DLL-ін’єкцій | Необхідність `Performance Log Users`, CMake інтеграція SDK, MIT-рерозповсюдження | Intel PresentMon / PresentMonAPI2, Microsoft ETW Docs | `LCC-026` *(розблоковано)* | **`VERIFIED (DECIDED)`** — затверджено опційне динамічне завантаження `PresentMonAPI2.dll` через clean-room C ABI без пакування пропрієтарних/SDK бінарників і без вимоги UAC + явна перевірка прав (`Performance Log Users` `S-1-5-32-559` та статусу сервісу PresentMon); за відсутності runtime або прав — чиста деградація у `Unavailable` (`NaN` FPS/1% low/frametime) без порушення запису `game_sessions` (див. Розділ 8.2) |
| **`RS-03`** | Права доступу для NVMe/SATA SMART температур без UAC `[Потребує верифікації]` | Драйвери Win11 по-різному обмежують `DeviceIoControl` для Standard User | Поведінка `IOCTL_STORAGE_QUERY_PROPERTY` на NVMe і SATA без прав адміна | Microsoft Docs (`winioctl.h`, `STORAGE_PROPERTY_ID`) | `LCC-012` | Перевірена матриця полів диска під `asInvoker` на Win11 22H2+ (`UNVERIFIED`) |
| **`RS-04`** | Ліцензія `nvml.h`, мінімальні ABI-оголошення та метрики NVML (зокрема Hotspot) `[Потребує верифікації]` | EULA NVIDIA SDK vs власні C-оголошення; різна підтримка Hotspot на RTX | Умови EULA щодо `nvml.h`, доступність `nvmlDeviceGetFieldValues` | NVIDIA NVML API Reference & NVIDIA EULA | `LCC-010` | Затверджений спосіб оголошення символів `nvml.dll` та список надійних метрик (`UNVERIFIED`) |
| **`RS-05`** | Win11 Frameless Window: `QWindowKit` vs власний `QAbstractNativeEventFilter` | `FramelessWindowHint` ламає Snap Layouts і тіні; потрібна сумісність з D3D11 та Multi-DPI | Поведінка `QWindowKit` на `Qt 6.12.1` (`100%`/`150%`, `2560×1440`) проти власного Win32 фільтра | Qt 6.12 Docs, `QWindowKit` repo (`1.5.0`/`main`), Microsoft DWM Docs | `LCC-003` | **`VERIFIED (DECIDED)`** — обрано власний `QAbstractNativeEventFilter` (`DwmTitlebar`, без Qt Private API); прототип на `Qt 6.12.1` D3D11 + 2 моніторах (`100%` / `175%` DPI) підтвердив `HTMAXBUTTON`, `WM_NCCALCSIZE`, `WM_DPICHANGED`, `PassThrough` DPR (`docs/RS-05-FRAMELESS-WINDOW-RESEARCH.md`); візуальна перевірка Snap Layouts flyout і `150%` винесена в ручний QA `TESTING.md` |
| **`RS-06`** | Read-only схема Lenovo WMI (`LENOVO_GAMEZONE_DATA`) `[Потребує верифікації]` | Опційне читання без конфліктів і затримок на не-Lenovo ПК | Схема `root\WMI` на моделях 2023–2026 та відсутність затримок на інших ПК | Офіційні специфікації WMI / тест на пристрої Lenovo | `LCC-012` | Підтверджена read-only схема або винесення в post-v1.0 плагін (`UNVERIFIED`) |
| **`RS-07`** | Комерційні умови HWiNFO Shared Memory та Everything SDK `[Потребує верифікації]` | Власні ліцензійні обмеження для сторонніх SDK у пост-релізних плагінах | Ліцензійні умови HWiNFO SDK та Everything SDK | Офіційні ліцензії авторів SDK | Post-v1.0 | Письмовий висновок про допустимість (`UNVERIFIED`) |
| **`RS-08`** | Фіксація `vcpkg.json` `builtin-baseline`, точних версій пакетів (`spdlog`, `fmt`, `nlohmann-json`, `sqlite3`, `gtest`), `Qt 6.12.1` та toolchain | Заборонено `latest`; потрібна відтворюваність збірки і актуальна безпека на MSVC v143 (`x64-windows`) перед `LCC-001` | Commit SHA baseline, порт-версії, взаємодія `spdlog`+`fmt`, комплект `Qt 6.12.1 win64_msvc2022_64`, ліцензії 10 компонентів (+ `QuickTest`) та CVE-статус | GitHub `microsoft/vcpkg` `2026.10.16`, `doc.qt.io/qt-6.12`, `download.qt.io`, `qt.io/pricing`, Microsoft Learn | **`LCC-001`** *(розблоковано на рівні спеки)* | **`VERIFIED (DONE)`** — SHA `9eec002df1cd109f8f104cd966a763daf9751489` (`2026-10-17`), **`Qt 6.12.1 LTS`**, усі 5 пакетів і локальний toolchain (`VS Community 2026`, `MSVC v143 19.44.35230`, `CMake 3.31.12`, `Ninja 1.13.2`, `Git 2.46.1.windows.1`, `vcpkg` `C:\dev\vcpkg`, `Qt` `C:\Qt\6.12.1\msvc2022_64`, smoke-тест Qt Widgets) зафіксовані; CMake QML/Quick/`QuickTest` та `vcpkg` install перевіряються в `LCC-001`/`LCC-003` |
| **`RS-09`** | Програмна зміна дефолтного аудіопристрою Win11 (`IPolicyConfig` vs WASAPI volume-only) `[Потребує верифікації]` | `IPolicyConfig` не є офіційно задокументованим публічним API | Наявність публічного Win11 SDK API або обмеження v1.0 документованим `IAudioEndpointVolume` | Microsoft Docs (Windows Core Audio / WASAPI) | `LCC-023`, `LCC-025` | Підтверджене рішення щодо audio device switch vs volume/mute (`UNVERIFIED`) |

### 8.2. Результати `RS-02` (`VERIFIED (DECIDED)`): Опційний Intel PresentMon (`PresentMonAPI2.dll`) та деградація без UAC

- **Архітектурне та ліцензійне рішення:**
  - Проєкт **не пакує** бінарники чи SDK-заголовки Intel PresentMon у репозиторій або інсталятор.
  - Інтеграція реалізується через **опційне динамічне завантаження `PresentMonAPI2.dll`** (`LoadLibraryExW` виключно з `LOAD_LIBRARY_SEARCH_SYSTEM32` або довірених абсолютних шляхів `%ProgramFiles%\Intel\PresentMon\`, без пошуку в поточній директорії) та мінімальні **clean-room C ABI** оголошення у `PresentMonWin32Adapter`.
  - Основний функціонал додатку працює виключно під `asInvoker` (**без вимоги UAC**).
- **Перевірка доступності та прав ETW (без ескалації):**
  1. Наявність `PresentMonAPI2.dll` та відкриття клієнтської сесії (`pmOpenSession`).
  2. Перевірка статусу сервісу `Intel PresentMon Service` / `PresentMonService` (`OpenSCManagerW` + `QueryServiceStatusEx`, read-only).
  3. Перевірка членства токена користувача у вбудованій групі `Performance Log Users` (`WinBuiltinPerfLoggingUsersSid` / `S-1-5-32-559`) через `CheckTokenMembership` (або наявності прав доступу на рівні сесії PresentMon).
- **Правило чистої деградації (`Graceful Degradation`):**
  - Якщо `PresentMonAPI2.dll` відсутня (`DllMissing`), сервіс PresentMon не встановлений/зупинений (`ServiceNotRunning`) або користувач не має прав `Performance Log Users` (`AccessDenied`), `PresentMonWin32Adapter` / `PresentMonProvider` **ніколи не кидає помилку в UI та не викликає UAC**, а переходить у стан `Unavailable` (`NaN` для FPS, 1% low FPS, avg/p99 frametime; у JSON `metrics_summary_json` зберігається `null`).
  - Запис ігрових сесій (`game_sessions` у SQLite: тривалість, UTC-мітки, активний профіль, середні та пікові CPU/GPU °C / % / MHz, RAM) та відновлення ігрових профілів (`LCC-025`) працюють на 100% незалежно від наявності PresentMon.
- **Локальний live-зонд середовища розробки:**
  - `PresentMonAPI2.dll`: відсутня (`System32`, `%ProgramFiles%\Intel\PresentMon\`).
  - Служба `PresentMon*`: відсутня (`SERVICE=NONE`).
  - Група `Performance Log Users` (`S-1-5-32-559`): поточний користувач не входить (`IN_PERF_LOG_USERS=NO`).
  - Усі сценарії C ABI (відсутня DLL, зупинений сервіс, `AccessDenied`, валідний потік FPS/frametime, чистий `shutdown`) покриті детермінованими unit-тестами з mock C ABI таблицею; live-зонд у `test_game_sessions.cpp` коректно пропускається через `GTEST_SKIP()`, доки на тестовій машині не встановлено Intel PresentMon (жива перевірка на реальному PresentMon сервісі винесена в ручне QA `UNVERIFIED`).
