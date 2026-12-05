# Legion Control Center — Технічна архітектура (`ARCHITECTURE.md`)

> **Призначення:** Єдине джерело істини щодо структури процесів, шарів коду, базових контрактів, міжпроцесної взаємодії, багатопоточності, логування, телеметрії та відновлення стану.  
> **Статус контрактів:** Інтерфейси у Розділі 4 наразі мають статус **Candidate** і **не заморожуються** до повного рев'ю та завершення `LCC-001`. Після завершення `LCC-001` каталоги `src/core/include/lcc/contracts/*.hpp` переходять у статус заморожених (див. [AGENTS.md](file:///c:/Users/petrm/OneDrive/Desktop/LEGION%20CONTROL%20CENTER/AGENTS.md)).

---

## 1. Мультипроцесна модель найменших привілеїв (3 процеси)

```mermaid
flowchart LR
    UI["legion-ui.exe\n(Standard User: asInvoker)\nQt 6 Quick UI + Core + Tier-0"]
    Helper["legion-helper.exe\n(On-Demand Elevated: runas UAC)\nAllowlisted Admin Operations"]
    Bridge["legion-sensor-bridge.exe\n(Optional Opt-In Windows Service)\nLibreHardwareMonitor (.NET 8, MPL-2.0)"]

    UI <-->|"Named Pipe + Strict DACL\n+ Mutual PID/Path/Cert Verify\n+ Pipe-Negotiated Session Token"| Helper
    UI <-->|"Read-Only Local Named Pipe\n(Not Installed by Default)"| Bridge
```

1. **`legion-ui.exe` (`asInvoker`, Standard User — основний процес):**
   - Запускається з правами звичайного користувача **завжди**.
   - Містить Qt 6 Quick UI, ViewModels, бізнес-логіку 7 модулів, локальне сховище (JSON + SQLite), Tier-0 телеметрію (PDH CPU/Disk/Net/GPU, GlobalMemoryStatusEx, DXGI 1.4, NVML, SMBIOS), керування користувацькими процесами, `HKCU` автозапуск, `%TEMP%` очищення, Storage Analyzer, App Launcher, Automation runtime та Gaming HUD.
2. **`legion-helper.exe` (On-Demand Elevated Worker):**
   - Запускається **лише за вимогою** через `ShellExecuteExW("runas")` після явного підтвердження користувачем операції у `LccConfirmDialog`.
   - Виконує виключно 7 allowlisted команд (Розділ 6), повторно валідує всі параметри на своїй стороні та автоматично завершується після idle-таймауту (`60 s`) або закриття UI.
3. **`legion-sensor-bridge.exe` (Опційний Opt-In Windows Service — див. Розділ 6.2 про вибір моделі):**
   - Єдина затверджена модель для v1.0: **Opt-In Windows Service (`LegionSensorBridge`, тип запуску `Manual` / `DemandStart` коли увімкнений, НЕ встановлюється за замовчуванням)**.
   - Ізолює `.NET 8` runtime, розширені Ring-0 сенсори (`LibreHardwareMonitorLib`) та збої драйверів ядра в Session 0. Про ліцензійні зобов'язання MPL-2.0 при дистрибуції цього компонента див. [DEPENDENCIES.md](file:///c:/Users/petrm/OneDrive/Desktop/LEGION%20CONTROL%20CENTER/DEPENDENCIES.md).

---

## 2. Внутрішня 4-шарова архітектура

```mermaid
flowchart TD
    L1["Layer 1: Presentation (src/ui/)\nQML Views, DesignSystem, Lcc* Controls, QSGGeometryNode Charts"]
    L2["Layer 2: Application (src/app/)\nViewModels, Models, LccSvgIconProvider, ActionCoordinatorBridge, TrayController"]
    L3["Layer 3: Domain & Services (src/core/, src/modules/)\nPure C++20 Services, TelemetryHub, RollbackEngine, Rules"]
    L4["Layer 4: Platform & Adapters (src/platform/win32/, src/ipc/, src/helper/)\nWinAPI, PDH, DXGI, NVML, SMBIOS, SQLite, Named Pipes"]

    L1 -->|"Signals / Properties / Q_INVOKABLE"| L2
    L2 -->|"Service Calls / DTOs"| L3
    L3 -->|"Abstract Contracts (Dependency Inversion)"| L4
```

### Правила залежностей між шарами
- **Layer 1 (`src/ui/`)**: Звертається лише до Layer 2 (`ViewModels`, `Theme.qml`, `image://lcc-icons/...`). Нуль прямих викликів Win32 чи доменних сервісів.
- **Layer 2 (`src/app/`)**: Зв'язує QML із Layer 3. Відповідає за coalesced-маршалинг у UI-потік (`Qt::QueuedConnection`), `QAbstractTableModel`/`QSortFilterProxyModel`, `LccSvgIconProvider`, координацію діалогів підтвердження.
- **Layer 3 (`src/core/`, `src/modules/<module>/`)**: Чистий **C++20 (`/std:c++20`)** без `QtQuick`/`QtGui` і без `<windows.h>`. Залежить лише від STL та базових заголовків `src/core/include/lcc/`.
- **Layer 4 (`src/platform/win32/`, `src/ipc/`, `src/helper/`)**: Інкапсулює Windows API, PDH, DXGI, NVML, SMBIOS, SQLite, Named Pipes. Обов'язкові `NOMINMAX`, `WIN32_LEAN_AND_MEAN`, `UNICODE`.

---

## 3. Планована структура репозиторію

> **Примітка:** До старту реалізації створюється виключно документація. Наведені директорії з'являться поетапно за [TASKS.md](file:///c:/Users/petrm/OneDrive/Desktop/LEGION%20CONTROL%20CENTER/TASKS.md).

```text
LEGION CONTROL CENTER/
├── cmake/
├── packaging/
│   ├── inno/
│   └── scripts/
├── resources/
│   ├── PROVENANCE.md               # Версії та SHA-256 хеші шрифтів і Lucide SVG
│   ├── fonts/                      # Inter, JetBrains Mono (SIL OFL 1.1)
│   ├── icons/lucide/               # Lucide SVG (ISC)
│   └── rules/
│       ├── bloatware_rules.json
│       └── protected_processes.json
├── services/
│   └── sensor-bridge/              # Опційний .NET 8 Windows Service (legion-sensor-bridge.exe)
├── src/
│   ├── core/
│   │   ├── include/lcc/
│   │   │   ├── contracts/          # ЗАМОРОЖЕНІ КОНТРАКТИ (після рев'ю LCC-001): Result, Error, DTOs, I* інтерфейси
│   │   │   └── services/           # Сервісні заголовки ядра: Database, EventBus, ActionCoordinator, RollbackEngine, Config, Logger, RingBuffer
│   │   └── src/
│   ├── ipc/                        # Protocol DTO, NamedPipeServer/Client, MutualSecurityVerifier
│   ├── platform/win32/             # WinApiTelemetry, NvmlGpuProvider, SmbiosReader, ProcessWin32, StartupWin32, ...
│   ├── modules/                    # dashboard, hardware, optimizer, automation, gaming, launcher, processes
│   ├── app/                        # legion-ui.exe, AppController, TrayController, LccSvgIconProvider, ViewModels, Models
│   ├── ui/
│   │   ├── charts/                 # LccLineChart, LccSparkline (QQuickItem + QSGGeometryNode)
│   │   └── qml/                    # DesignSystem/, Components/, Shell/, Pages/
│   └── helper/                     # legion-helper.exe, HelperServer, allowlisted handlers/
├── tests/
│   ├── fixtures/                   # Бінарні дампи SMBIOS, VDF/Epic маніфести
│   ├── mocks/                      # GMock реалізації контрактів
│   ├── unit/
│   ├── integration/
│   └── qml/
├── CMakeLists.txt
├── CMakePresets.json
└── vcpkg.json
```

---

## 4. Базові контракти ядра (Candidate — `src/core/include/lcc/contracts/`)

> **Стандарт мови:** Залишається **C++20 (`/std:c++20`)**. C++23 `std::expected` **не використовується**.  
> **Статус:** **Candidate** (підлягає остаточному замороженню після рев'ю `LCC-001`).

### 4.1. `Result<T, E>` та `Result<void, E>` (C++20)

```cpp
namespace lcc {

enum class ErrorCode : int32_t {
    None = 0,
    InvalidArgument = 1,
    NotFound = 2,
    AccessDenied = 3,
    ElevationRequired = 4,
    ElevationCancelled = 5,
    IpcConnectionFailed = 6,
    IpcSecurityViolation = 7,
    IpcUnauthorizedCommand = 8,
    SystemApiFailed = 9,
    ProtectedTarget = 10,
    StaleTarget = 11,        // Невідповідність (PID + CreationTime) або шлях змінився
    PartialFailure = 12,     // Частина пакетної операції виконана, інша — ні
    RollbackConflict = 13,   // Стан об'єкта був змінений поза LCC після операції
    ProviderTimeout = 14,    // Таймаут опитування конкретного провайдера телеметрії
    AlreadyRunning = 15,     // Повторний запуск операції, що вже виконується (lock)
    Timeout = 16,
    Cancelled = 17,
    StorageError = 18,
    UnsupportedHardware = 19,
    InternalError = 20
};

struct Error {
    ErrorCode code{ErrorCode::InternalError};
    std::string message;        // UTF-8 людиновиміряне повідомлення для UI
    uint32_t win32Error{0};     // GetLastError() або Win32/HRESULT код
    std::string context;        // UTF-8 технічний контекст для spdlog
};

template <typename T, typename E = Error>
class [[nodiscard]] Result {
public:
    static Result ok(T value) { return Result(std::move(value)); }
    static Result err(E error) { return Result(std::move(error)); }

    [[nodiscard]] bool hasValue() const noexcept { return std::holds_alternative<T>(storage_); }
    [[nodiscard]] explicit operator bool() const noexcept { return hasValue(); }

    [[nodiscard]] const T& value() const& { assert(hasValue()); return std::get<T>(storage_); }
    [[nodiscard]] T& value() & { assert(hasValue()); return std::get<T>(storage_); }
    [[nodiscard]] T value() && { assert(hasValue()); return std::get<T>(std::move(storage_)); }

    [[nodiscard]] const E& error() const& { assert(!hasValue()); return std::get<E>(storage_); }
    [[nodiscard]] E& error() & { assert(!hasValue()); return std::get<E>(storage_); }
    [[nodiscard]] E error() && { assert(!hasValue()); return std::get<E>(std::move(storage_)); }

    [[nodiscard]] T valueOr(T fallback) const {
        return hasValue() ? std::get<T>(storage_) : std::move(fallback);
    }

private:
    explicit Result(T value) : storage_(std::move(value)) {}
    explicit Result(E error) : storage_(std::move(error)) {}
    std::variant<T, E> storage_;
};

template <typename E>
class [[nodiscard]] Result<void, E> {
public:
    static Result ok() { return Result(); }
    static Result err(E error) { return Result(std::move(error)); }

    [[nodiscard]] bool hasValue() const noexcept { return std::holds_alternative<std::monostate>(storage_); }
    [[nodiscard]] explicit operator bool() const noexcept { return hasValue(); }

    [[nodiscard]] const E& error() const& { assert(!hasValue()); return std::get<E>(storage_); }
    [[nodiscard]] E& error() & { assert(!hasValue()); return std::get<E>(storage_); }
    [[nodiscard]] E error() && { assert(!hasValue()); return std::get<E>(std::move(storage_)); }

private:
    Result() : storage_(std::monostate{}) {}
    explicit Result(E error) : storage_(std::move(error)) {}
    std::variant<std::monostate, E> storage_;
};

} // namespace lcc
```

### 4.2. Повні DTO, Enum-и та Абстрактні Інтерфейси

```cpp
namespace lcc {

enum class PrivilegeTier { StandardUser, ElevatedHelper, OptionalSensorBridge };
enum class SensorCategory { Cpu, Gpu, Memory, Storage, Fan, Motherboard, Power, System };
enum class SensorAvailability { Available, Stale, ReadError, TimedOut, Unavailable };

struct SensorDescriptor {
    std::string id;              // Стабільний ID, напр. "gpu.nvml.0.temp"
    std::string name;
    SensorCategory category;
    std::string unit;            // "°C", "MHz", "%", "W", "RPM", "MB/s"
    PrivilegeTier sourceTier{PrivilegeTier::StandardUser};
    bool supportsHistory{true};
};

struct SensorSample {
    std::string sensorId;
    double value{0.0};
    int64_t monotonicTimestampNs{0}; // std::steady_clock для delta, stale & графіків
    int64_t utcTimestampMs{0};       // std::system_clock для логів та SQLite сесій
    SensorAvailability status{SensorAvailability::Available};
    ErrorCode errorCode{ErrorCode::None};
};

struct ProviderHealth {
    std::string providerId;
    bool available{false};
    bool circuitOpen{false};
    uint32_t consecutiveTimeouts{0};
    int64_t lastSuccessMonotonicNs{0};
    ErrorCode lastError{ErrorCode::None};
};

class ISensorProvider {
public:
    virtual ~ISensorProvider() = default;
    virtual std::string id() const = 0;
    virtual PrivilegeTier tier() const = 0;
    virtual bool isAvailable() const = 0;
    virtual Result<std::vector<SensorDescriptor>> enumerateSensors() = 0;
    virtual Result<std::vector<SensorSample>> sample(std::stop_token stopToken) = 0;
};

class ITelemetryHub {
public:
    virtual ~ITelemetryHub() = default;
    virtual void registerProvider(std::shared_ptr<ISensorProvider> provider) = 0;
    virtual std::vector<SensorDescriptor> listSensors() const = 0;
    virtual std::optional<SensorSample> latest(std::string_view sensorId) const = 0;
    virtual std::vector<SensorSample> history(std::string_view sensorId, size_t maxSamples) const = 0;
    virtual std::vector<ProviderHealth> providerHealth() const = 0;
    virtual uint64_t subscribe(std::function<void(const std::vector<SensorSample>&)> cb) = 0;
    virtual void unsubscribe(uint64_t subscriptionId) = 0;
};

// --- Audit & Rollback ---
enum class AuditResult : int32_t { Pending = 0, Success = 1, PartialSuccess = 2, Failed = 3, Cancelled = 4, SystemReboot = 5 };

struct AuditEntry {
    int64_t id{0};
    int64_t timestampUtcMs{0};
    std::string module;          // "optimizer", "processes", "automation", "gaming"
    std::string action;          // "startup.disable", "process.terminate", "setting.apply"
    std::string target;
    std::string previousStateJson;
    std::string newStateJson;
    bool elevated{false};
    bool reversible{false};
    bool rolledBack{false};
    AuditResult resultStatus{AuditResult::Pending};
    std::string errorMessage;
};

class IAuditRepository {
public:
    virtual ~IAuditRepository() = default;
    virtual Result<int64_t> append(const AuditEntry& entry) = 0;
    virtual Result<void> updateResult(int64_t auditId, AuditResult status, std::string_view errorMessage) = 0;
    virtual Result<std::vector<AuditEntry>> queryRecent(size_t limit, std::optional<std::string_view> moduleFilter) = 0;
    virtual Result<std::optional<AuditEntry>> findById(int64_t auditId) = 0;
    virtual Result<void> markRolledBack(int64_t auditId) = 0;
};

enum class RollbackMode : int32_t { VerifyFirst = 0, OverwriteConfirmed = 1 };

class IRollbackHandler {
public:
    virtual ~IRollbackHandler() = default;
    virtual std::string supportedAction() const = 0;
    virtual Result<void> verifyCanRollback(const AuditEntry& entry) const = 0;
    virtual Result<void> rollback(const AuditEntry& entry, RollbackMode mode) = 0;
};

// --- IPC & Privileged Actions ---
enum class PrivilegedCommand : int32_t {
    StartupSetHklmEnabled = 0,
    CleanerPurgeWindowsTemp = 1,
    ProcessTerminateElevated = 2,
    ProcessSetPriorityElevated = 3,
    SettingsApplyMachineSetting = 4,
    SettingsRollbackMachineSetting = 5,
    SensorBridgeManageService = 6
};

class IIpcChannel {
public:
    static constexpr size_t kMaxFrameBytes = 262144;
    virtual ~IIpcChannel() = default;
    virtual Result<void> connect(std::chrono::milliseconds timeout) = 0;
    virtual Result<std::string> sendRequest(std::string_view jsonPayload, std::chrono::milliseconds timeout) = 0;
    virtual void close() = 0;
};

class IPrivilegedActionClient {
public:
    virtual ~IPrivilegedActionClient() = default;
    virtual Result<std::string> execute(PrivilegedCommand command, std::string_view paramsJson) = 0;
    virtual bool isHelperActive() const = 0;
    virtual void shutdown() = 0;
};

// --- Process Manager ---
enum class ProcessPriority { Idle, BelowNormal, Normal, AboveNormal, High }; // Realtime навмисно виключено
enum class SignatureStatus { Unknown, ValidTrusted, Unsigned, InvalidOrUntrusted, VerificationError };

struct ProcessInfo {
    uint32_t pid{0};
    uint32_t parentPid{0};
    uint32_t sessionId{0};
    uint64_t creationTimeFileTime{0}; // Захист від PID Reuse Race
    std::string name;
    std::string executablePath;       // Порожньо якщо недоступно через PPL/права
    std::string commandLine;
    std::string publisher;
    double cpuPercent{0.0};
    uint64_t privateWorkingSetBytes{0};
    uint64_t diskReadBytesPerSec{0};
    uint64_t diskWriteBytesPerSec{0};
    ProcessPriority priority{ProcessPriority::Normal};
    SignatureStatus signature{SignatureStatus::Unknown};
    bool ownedByCurrentUser{false};
    bool elevated{false};
    bool isProtectedCritical{false};
};

class IProcessAdapter {
public:
    virtual ~IProcessAdapter() = default;
    virtual Result<std::vector<ProcessInfo>> enumerateProcesses() = 0;
    virtual Result<void> terminateProcess(uint32_t pid, uint64_t creationTimeFileTime, bool gracefulFirst) = 0;
    virtual Result<void> setPriorityClass(uint32_t pid, uint64_t creationTimeFileTime, ProcessPriority priority) = 0;
};

// --- App Launcher ---
enum class LauncherItemKind { Application, File, LccCommand, CustomCommand };

struct LauncherItem {
    std::string id;
    LauncherItemKind kind{LauncherItemKind::Application};
    std::string title;
    std::string subtitle;        // Шлях, опис команди або категорія
    std::string executableOrUri; // Шлях .exe/.lnk/файлу або ID внутрішньої дії
    std::string arguments;
    std::string iconCacheKey;
    double frecencyScore{0.0};
    bool supportsElevation{false};
};

class ILauncherProvider {
public:
    virtual ~ILauncherProvider() = default;
    virtual std::string providerId() const = 0;
    virtual Result<std::vector<LauncherItem>> collectItems(std::stop_token stopToken) = 0;
    virtual Result<void> executeItem(const LauncherItem& item, bool runElevated) = 0;
};

// --- Automation ---
struct TriggerEvent {
    std::string ruleId;
    std::string triggerType;     // "hotkey", "process", "power", "sensor_threshold", "manual"
    int64_t monotonicTimestampNs{0};
    std::string payloadJson;
};

enum class ActionRiskLevel { Safe, Caution, Destructive };

struct ActionDiffItem {
    std::string target;
    std::string oldValue;
    std::string newValue;
};

struct ActionPreview {
    std::string title;
    std::string summary;
    ActionRiskLevel risk{ActionRiskLevel::Safe};
    bool requiresElevation{false};
    bool reversible{false};
    std::vector<ActionDiffItem> diffs;
};

struct ActionConfig {
    std::string actionId;
    std::string actionType;      // "power_plan", "audio_volume", "launch_app", "close_app", "toast", "macro", "powershell"
    std::string paramsJson;
    uint32_t timeoutMs{30000};
    std::string approvedContentSha256; // 64-символьний hex SHA-256 схваленого контенту; порожньо = не схвалено; скидається при імпорті
};

class IAutomationTrigger {
public:
    virtual ~IAutomationTrigger() = default;
    virtual std::string triggerType() const = 0;
    virtual Result<void> start(std::function<void(const TriggerEvent&)> onFire) = 0;
    virtual void stop() = 0;
};

class IAutomationAction {
public:
    virtual ~IAutomationAction() = default;
    virtual std::string actionType() const = 0;
    virtual Result<ActionPreview> preview(const ActionConfig& cfg) const = 0;
    virtual Result<void> execute(const ActionConfig& cfg, std::stop_token stopToken) = 0;
};

// --- Gaming & Overlay ---
enum class GameSource { Steam, Epic, XboxStore, Manual };

struct GameEntry {
    std::string id;
    std::string title;
    GameSource source{GameSource::Manual};
    std::string installDir;
    std::vector<std::string> executablePaths; // Підтримка декількох бінарників / лаунчера
    std::string profileId;                    // "" або ID персонального профілю
};

enum class GameSessionEventType { Started, Exited };

struct GameSessionEvent {
    GameEntry game;
    GameSessionEventType type{GameSessionEventType::Started};
    uint32_t rootPid{0};
    uint64_t creationTimeFileTime{0};
    int64_t utcTimestampMs{0};
};

enum class HudPosition { TopLeft, TopRight, BottomLeft, BottomRight };

struct HudConfig {
    bool enabled{false};
    HudPosition position{HudPosition::TopLeft};
    double opacity{0.85};
    bool showCpu{true};
    bool showGpu{true};
    bool showRam{true};
    bool showFps{false};
    bool showSessionTimer{true};
};

struct HudMetricsSnapshot {
    double cpuPercent{0.0};
    double cpuTempC{0.0};
    bool cpuTempValid{false};
    double gpuPercent{0.0};
    double gpuTempC{0.0};
    bool gpuTempValid{false};
    uint32_t gpuClockMhz{0};
    double ramUsedGb{0.0};
    double fps{0.0};
    bool fpsValid{false};
    int64_t sessionElapsedSeconds{0};
};

class IGameDetector {
public:
    virtual ~IGameDetector() = default;
    virtual Result<std::vector<GameEntry>> discoverInstalledGames() = 0;
    virtual Result<void> startWatching(std::function<void(const GameSessionEvent&)> cb) = 0;
    virtual void stopWatching() = 0;
};

class IGameOverlayHost {
public:
    virtual ~IGameOverlayHost() = default;
    virtual Result<void> show(const HudConfig& config) = 0;
    virtual void updateMetrics(const HudMetricsSnapshot& snapshot) = 0;
    virtual void hide() = 0;
    virtual bool isVisible() const = 0;
};

} // namespace lcc
```

### 4.3. Ownership, Thread Affinity та Життєвий цикл контрактів
- **Ownership:** Сервіси володіють адаптерами/провайдерами через `std::shared_ptr`; зовнішній `AppController` тримає сервіси та керує порядком зупинки. Керування життєвим циклом і профілями частоти опитування телеметрії (`ITelemetryControl`) винесено як окремий сервісний інтерфейс у `src/core/include/lcc/services/` на етапі `LCC-009` (відкладено за межі замороженого `ITelemetryHub`).
- **Thread Affinity, UTF-8 & Callbacks:** Усі `std::string` у контрактах (включно зі шляхами) мають кодування **UTF-8**. Колбеки `ITelemetryHub::subscribe`, `IAutomationTrigger::start`, `IGameDetector::startWatching` викликаються **поза будь-якими внутрішніми м'ютексами** на робочих потоках; після повернення з `unsubscribe()`/`stop()`/`stopWatching()` жоден колбек не виконується і не буде викликаний знову, а виклик `unsubscribe()`/`stop()` зсередини колбека не призводить до deadlock. `IGameOverlayHost` має thread affinity до GUI-потоку вікна; `IAuditRepository`, `IRollbackHandler`, `IIpcChannel`, `IPrivilegedActionClient`, `IProcessAdapter`, `ILauncherProvider`, `IAutomationAction` виконують блокуючі виклики виключно поза UI-потоком.
- **Порядок завершення:** `GameProfileLifecycle::shutdown()` (відновлення стану) → `AutomationEngine::stop()` → `GameDetector::stopWatching()` → `TelemetryHub::stop()` → `BackgroundTaskPool::shutdown()` → `PrivilegedActionClient::shutdown()` → `Database::close()` → вихід із `QGuiApplication`.

---

## 5. Багатопоточність, Скасування та Захист від гонок даних

1. **Володіння потоками (`std::jthread`):** Усі фонові потоки (`TelemetryWorker`, `WatcherThread`, `BackgroundTaskPool` воркери) є об'єктами `std::jthread`, інкапсульованими у відповідних сервісах і знищуваними під час явного `shutdown()` до руйнування `QGuiApplication`.
2. **Миттєве скасування (`std::stop_token` + `std::condition_variable_any`):**
   - Жодних сирих `std::this_thread::sleep_for` на інтервали опитування. Потік спить через `cv.wait_for(lock, stopToken, interval, pred)`, що гарантує прокидання за `< 1 ms` при зміні профілю частоти або виході.
3. **Коалесцентний маршалинг у UI-потік:**
   - Worker-потоки **ніколи** не звертаються до QML-об'єктів напряму.
   - ViewModel зберігає останній незмінний snapshot під коротким `std::mutex` та виставляє атомарний прапорець `pendingUiUpdate_.exchange(true)`. Лише при переході `false -> true` планується `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`, що повністю виключає переповнення черги подій Qt при сплесках.
4. **Захист від гонок даних:**
   - Спільні реєстри сенсорів/буферів захищені `std::shared_mutex`; DTO передаються за значенням або `std::shared_ptr<const Snapshot>`.
5. **Обробка задач, що не реагують на `stop_token`:**
   - Дочірні процеси (`PowerShellJobRunner`) завжди прикріплюються до **Win32 Job Object** із `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` + примусовим `TerminateJobObject` по таймауту.
   - Повільні/завислі системні або IPC провайдери (`WMI`, `SensorBridge`, мережеві/IOCTL виклики) запускаються в ізольованих слотах із watchdog-таймаутом (`1500 ms`) і перемикачем **Circuit Breaker** (3 таймаути підряд → вимкнення провайдера на 30 с).
   - Під час виходу з програми діє жорсткий бюджет очікування `3000 ms`; якщо сторонній/ОС-виклик застряг на рівні ядра, потік фіксується в `spdlog` та від’єднується (`detach` як останній аварійний захід при виході процесу), не блокуючи закриття додатку назавжди.

---

## 6. Міжпроцесна взаємодія (IPC), Безпека та `legion-sensor-bridge.exe`

### 6.1. Протокол та автентифікація `legion-ui.exe` ↔ `legion-helper.exe` (Zero Secrets in CLI!)

**Категорична заборона:** Секрети, токени сесії або ключі шифрування **НІКОЛИ** не передаються через аргументи командного рядка (`CreateProcess`/`ShellExecuteEx` argv видно будь-якому процесу сесії через `NtQueryInformationProcess`).

Замість цього використовується **взаємна автентифікація через ядро ОС + переговори всередині захищеного каналу**:
1. **Запуск:** `legion-ui.exe` генерує випадковий не-секретний ідентифікатор каналу `pipeId` (UUID) і передає лише `--pipe-id=<uuid>` при виклику `ShellExecuteExW("runas", "<InstallDir>\\legion-helper.exe", ...)`.
2. **Створення Named Pipe (на стороні Helper):**
   - `legion-helper.exe` створює **єдиний екземпляр** каналу (`maxInstances = 1`, `FILE_FLAG_FIRST_PIPE_INSTANCE`) з ім'ям `\\.\pipe\LegionControlCenter_v1_<sessionId>_<pipeId>`.
   - Призначається явний `SECURITY_ATTRIBUTES` (DACL): `GENERIC_READ | GENERIC_WRITE` дозволено **лише** SID користувача, який запустив UI, `BUILTIN\Administrators` та `NT AUTHORITY\SYSTEM`. Для `Everyone`/`Users` доступ закритий.
3. **Взаємна перевірка ідентичності процесів:**
   - **Helper перевіряє клієнта:** `GetNamedPipeClientProcessId` → перевірка тієї ж Windows Session (`ProcessIdToSessionId`) → перевірка збігу User SID токена → перевірка канонічного шляху (`GetFinalPathNameByHandleW` == `<InstallDir>\legion-ui.exe`) → перевірка підпису (`WinVerifyTrust` + закріплений SHA-256 thumbprint сертифіката видавця).
   - **UI перевіряє сервер:** `GetNamedPipeServerProcessId` → перевірка канонічного шляху (`<InstallDir>\legion-helper.exe`) → перевірка, що токен сервера реально elevated (`TokenElevation`) → перевірка `WinVerifyTrust` + thumbprint.
4. **Політика Debug vs Release автентифікації:**
   - У **Release** перевірка `WinVerifyTrust` + thumbprint є **жорстко обов’язковою** і не може бути вимкнена жодним конфігом чи прапором середовища.
   - У **Debug** для локальної розробки без сертифіката дозволяється опція CMake `LCC_ALLOW_UNSIGNED_IPC_DEV=ON` (яка викликає фатальну помилку CMake при спробі увімкнути в Release і все одно перевіряє User SID + шлях бінарника у директорії збірки).
5. **Токен сесії та захист від replay:**
   - Одразу після взаємної перевірки Helper генерує 128-бітний `sessionToken` (`BCryptGenRandom`) і передає його **всередині вже захищеного Named Pipe** в кадрі `handshake.ack`.
   - Кожен наступний запит JSON-RPC зобов’язаний містити `sessionToken`, монотонно зростаючий `requestId` та одноразовий `nonce` запиту; повторне використання чи стрибок назад негайно розриває канал (`IpcSecurityViolation`).
6. **Ліміти, таймаути та обробка збоїв:**
   - **Розмір кадру:** 4-байтовий `uint32_t` префікс + максимум **`262 144` байт (256 KB)** UTF-8 JSON. Більші кадри миттєво відхиляються до виділення пам'яті.
   - **Таймаути:** Підключення після UAC — `30 000 ms`; стандартний запит — `15 000 ms`; `cleaner.purge_windows_temp` — `60 000 ms`; idle-вихід Helper — `60 s`.
   - **Політика повторних запитів (Retries):** Заборонено сліпо повторювати мутуючі команди (ризик подвійного виконання). Допускається максимум 1 повтор лише для ідемпотентних запитів стану при транзієнтному `ERROR_PIPE_BUSY`.
   - **Валідація на стороні Helper:** Helper **ніколи не довіряє** превалідації з UI — повторно перевіряє allowlist (`7` дозволених команд), JSON-схему, `ProtectedProcessGuard`, `(PID + CreationTime)`, канонічні шляхи `GetFinalPathNameByHandleW` і відсутність reparse points.
   - **Аварійне завершення Helper:** `legion-ui.exe` моніторить handle процесу Helper (`WaitForSingleObject` / `ERROR_BROKEN_PIPE`); при раптовому падінні pending-операція позначається в `AuditLog` як `failed` із текстом про аварійне завершення, стан IPC скидається, UI сповіщає користувача.

**Allowlist команд Helper (єдині 7 дозволених операцій):**
`startup.set_hklm_enabled`, `cleaner.purge_windows_temp`, `process.terminate_elevated`, `process.set_priority_elevated`, `settings.apply_machine_setting`, `settings.rollback_machine_setting`, `sensor_bridge.manage_service`.

### 6.2. Модель `legion-sensor-bridge.exe` для v1.0 (Однозначний вибір)

Для v1.0 обирається **єдина модель: Opt-In Windows Service (`LegionSensorBridge`)**, що:
- **Не встановлюється і не запускається за замовчуванням.**
- Встановлюється та вмикається (`SERVICE_DEMAND_START` / `Manual`) лише через UAC (`legion-helper.exe`) після явного підтвердження користувачем екрана ризиків HVCI/Anti-Cheat/MPL-2.0.
- При старті `legion-ui.exe` (якщо користувач увімкнув опцію в налаштуваннях) сервіс запускається без повторного UAC (або через наданий при інсталяції сервісу DACL `SERVICE_START` для `Authenticated Users`, що не дає підвищення прав клієнту!) та зупиняється при закритті LCC.
- **Причини вибору саме Windows Service:**
  1. *UX:* усуває повторний UAC-запит при кожному запуску Windows/LCC (на відміну від звичайного on-demand процесу).
  2. *Безпека:* працює ізольовано в Session 0 з обмеженим read-only Named Pipe (`\\.\pipe\LegionSensorBridge_v1`, тільки читання сенсорів, без жодних команд запису).
  3. *Підтримка:* одна модель для тестування, життєвого циклу та деінсталятора.

---

## 7. Декомпозиція частот телеметрії та ізоляція провайдерів

Три контури частот повністю розділені:

| Контур | Частота / Режим | Принцип роботи |
|---|---|---|
| **1. Збір показників (Collection)** | Dashboard активний: **`1000 ms` (`1 Hz`)**<br>Gaming HUD активний: **`500 ms` (`2 Hz`)**<br>Інші вкладки: **`2000 ms` (`0.5 Hz`)**<br>Згорнуто в трей (без HUD/сенсорних тригерів): **пауза** (або `10 000 ms` лише для активного температурного тригера) | Кожен `ISensorProvider` має власний ізольований слот опитування + watchdog таймаут `1500 ms` |
| **2. Оновлення ViewModel (Batch)** | Не частіше **`1 Hz`** (Dashboard) / **`2 Hz`** (HUD) | Один coalesced-батч за тік у UI-потік (`QueuedConnection`) |
| **3. Рендеринг графіків (Scene Graph)** | **Event-driven** (лише при новому семплі) + **`60 fps`** при русі курсора по crosshair | Нульове навантаження GPU у стані спокою |

- **Обробка застарілих і збійних даних:** Якщо `nowMonotonicNs - sample.monotonicTimestampNs > 3 * currentPollingIntervalNs`, `ITelemetryHub` позначає сенсор як `SensorAvailability::Stale` (UI показує приглушене значення + індикатор стану, а не «заморожену» нібито живу цифру). Помилка чи зависання одного провайдера (`WMI`, `SensorBridge`) **ніколи не блокує** інші (`WinApiTelemetryProvider`, `NvmlGpuProvider`).

---

## 8. Обов’язкові правила Optimizer та Rollback

1. **Dry-Run:** Кожне очищення та пакетне застосування налаштувань спершу формує звіт сканування без модифікації диска чи реєстру.
2. **Diff Preview:** Кожна операція формує `ActionPreview` (`Ціль`, `Було -> Стане`, розмір/кількість файлів) для `LccConfirmDialog`.
3. **Allowlist шляхів:** Обидва боки (UI і Helper) перевіряють канонічний шлях (`GetFinalPathNameByHandleW`) на належність строго до дозволених кореневих каталогів.
4. **Захист від Reparse Points & Cloud Recall:** Обов'язкове ігнорування `FILE_ATTRIBUTE_REPARSE_POINT` (junctions, symlinks) та відмова від примусової гідратації хмарних файлів (`FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS`).
5. **Захист від повторного виконання (Concurrency Lock):** `CleanerService`, `StorageAnalyzerService` і `SettingsEngine` тримають per-operation mutex/active flag; паралельний запуск тієї ж мутуючої операції повертає `ErrorCode::AlreadyRunning`.
6. **Перевірка стану перед Rollback:** `IRollbackHandler::verifyCanRollback()` порівнює **фактичний поточний стан** реєстру/завдання з `newStateJson`. Якщо користувач змінив ключ вручну після LCC — повертається `ErrorCode::RollbackConflict` і діалог вимагає явного підтвердження перезапису.
7. **Часткове виконання (`PartialFailure`):** При пакетному очищенні або застосуванні групи параметрів кожен об'єкт обробляється атомарно; заблоковані файли фіксуються в масиві пропусків зі статусом `partial_success` в `AuditEntry`, не зриваючи роботу.
8. **Універсальний аудит:** Кожна підтверджена, скасована (включно з UAC Cancel), невдала або відкочена системна операція записується в `audit_log`.

---

## 9. Відновлення ігрових профілів (Gaming Recovery — 6 обов’язкових сценаріїв)

1. **Аварійне завершення UI:** Перед застосуванням ігрового профілю `pre_game_snapshot` фіксується у SQLite `lcc.db` (з `WAL` + `synchronous=NORMAL`, `applied_values_json`, `system_boot_time`, `session_state='active'`). При наступному запуску `legion-ui.exe` незакритий snapshot автоматично виявляється і відновлюється.
2. **Перезавантаження Windows під час гри:** Snapshot зберігає `SystemBootTime` (`GetTickCount64` / `NtQuerySystemInformation(SystemTimeOfDayInformation)`). Якщо при старті LCC зафіксовано новий `BootTime`, старі PID-дії (пріоритети неіснуючих процесів) пропускаються, відновлюються лише персистентні налаштування (напр. схема живлення, аудіо), а сесія позначається статусом `system_reboot`.
3. **Дочірні процеси гри та лаунчери (anti-false-exit):** `GameEntry` підтримує список `executablePaths` і відстеження дерева процесів (`parentPid` + `installDir` matching). Якщо проміжний лаунчер гри закрився, а дочірній ігровий бінарник стартував протягом **grace-періоду `10 секунд`**, профіль **не скидається** передчасно.
4. **Декілька одночасних ігор:** Використовується стек активних сесій із лічильником посилань (Ref-Counted Session Stack). `pre_game_snapshot` знімається лише при переході `0 -> 1` активної гри, а повне відновлення відбувається лише при переході `1 -> 0`.
5. **Ручна зміна налаштувань користувачем під час гри:** Для кожного зміненого параметра (напр. план живлення чи гучність) зберігається `capturedValue` і `appliedValue`. При виході з гри система перевіряє live-значення: якщо воно **дорівнює** `appliedValue` — відновлюється `capturedValue`; якщо користувач сам перемкнув його вручну під час гри — вибір користувача **не перезаписується** (записується в лог сесії).
6. **Відновлення незавершеної статистики сесії:** Незакритий запис у `game_sessions` при краші закривається з останнім відомим timestamp семплів та поміткою `interrupted = true`.

---

## 10. Логування, Конфігурація та Збірка

- **Логування (`spdlog`):** `%LOCALAPPDATA%\LegionControlCenter\logs\legion-ui.log` та `legion-helper.log` (ротація 5 MB × 5 файлів). Секрети, токени IPC та вміст змінних середовища в логи не пишуться.
- **Конфігурація:** `%LOCALAPPDATA%\LegionControlCenter\config.json` (атомарний запис через `.tmp` + `MoveFileExW` + `schemaVersion`), `profiles/automation.json`, `profiles/gaming.json`, `data/lcc.db`.
- **Збірка та деплой:** C++20 (`/std:c++20`, обраний компілятор `MSVC v143` `19.44.35230` під Visual Studio Community 2026 / VS 2022+, `vcvars64.bat -vcvars_ver=14.44`, `/W4`, `/utf-8`, `/permissive-`), CMake `3.28+` (протестовано `3.31.12`) + `Ninja 1.13.2`, `CMakePresets.json`, `vcpkg.json` (`C:\dev\vcpkg`, `builtin-baseline` `9eec002df1cd109f8f104cd966a763daf9751489` — `2026.10.16`, triplet `x64-windows`: `spdlog 1.17.0#1`, `fmt 12.2.0#1`, `nlohmann-json 3.12.0#2`, `sqlite3 3.53.4#2`, `gtest 1.18.0`), **Qt `6.12.1 LTS`** (`C:\Qt\6.12.1\msvc2022_64`, kit `win64_msvc2022_64`, динамічні LGPLv3 DLL через `windeployqt`), `Inno Setup 7.1.1` (`6.3+`), обов’язковий Code Signing для Release-бінарників.
