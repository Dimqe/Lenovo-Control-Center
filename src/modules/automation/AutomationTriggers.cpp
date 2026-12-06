#include "AutomationTriggers.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <utility>

namespace lcc::automation {

namespace {

int64_t steadyNowNs() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

} // namespace

// ============================================================================
// MacroRecursionGuard
// ============================================================================

MacroRecursionGuard::MacroRecursionGuard(std::chrono::milliseconds postMacroCooldown)
    : cooldown_(postMacroCooldown) {}

MacroRecursionGuard::Scope::Scope(MacroRecursionGuard& guard) noexcept
    : guard_(guard) {
    guard_.beginScope();
}

MacroRecursionGuard::Scope::~Scope() noexcept {
    guard_.endScope();
}

void MacroRecursionGuard::beginScope() noexcept {
    activeDepth_.fetch_add(1u, std::memory_order_acq_rel);
}

void MacroRecursionGuard::endScope() noexcept {
    const int64_t untilNs = steadyNowNs() +
        std::chrono::duration_cast<std::chrono::nanoseconds>(cooldown_).count();
    suppressUntilSteadyNs_.store(untilNs, std::memory_order_release);
    activeDepth_.fetch_sub(1u, std::memory_order_acq_rel);
}

bool MacroRecursionGuard::isSuppressed() const noexcept {
    if (activeDepth_.load(std::memory_order_acquire) > 0u) {
        return true;
    }
    const int64_t untilNs = suppressUntilSteadyNs_.load(std::memory_order_acquire);
    return untilNs > 0 && steadyNowNs() < untilNs;
}

// ============================================================================
// HotkeyTrigger
// ============================================================================

HotkeyTrigger::HotkeyTrigger(
    std::string ruleId,
    std::string hotkeySpec,
    std::shared_ptr<launcher::IHotkeyBackend> hotkeyBackend,
    std::shared_ptr<MacroRecursionGuard> recursionGuard)
    : ruleId_(std::move(ruleId))
    , hotkeySpec_(std::move(hotkeySpec))
    , hotkeyManager_(std::make_unique<launcher::HotkeyManager>(std::move(hotkeyBackend)))
    , recursionGuard_(std::move(recursionGuard)) {}

HotkeyTrigger::~HotkeyTrigger() {
    stop();
}

Result<void> HotkeyTrigger::start(std::function<void(const TriggerEvent&)> onFire) {
    if (!onFire) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "HotkeyTrigger requires a valid callback.",
            .win32Error = 0,
            .context = "HotkeyTrigger::start",
        });
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        onFire_ = std::move(onFire);
    }

    active_.store(true, std::memory_order_release);
    auto bindRes = hotkeyManager_->bindGlobalHotkey(hotkeySpec_, [this]() {
        if (!active_.load(std::memory_order_acquire)) {
            return;
        }
        if (recursionGuard_ && recursionGuard_->isSuppressed()) {
            suppressedCount_.fetch_add(1u, std::memory_order_acq_rel);
            return;
        }
        std::function<void(const TriggerEvent&)> cb;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            cb = onFire_;
        }
        if (cb && active_.load(std::memory_order_acquire)) {
            nlohmann::json payload = {{"hotkey", hotkeySpec_}};
            cb(TriggerEvent{
                .ruleId = ruleId_,
                .triggerType = "hotkey",
                .monotonicTimestampNs = steadyNowNs(),
                .payloadJson = payload.dump(),
            });
        }
    });

    if (!bindRes) {
        active_.store(false, std::memory_order_release);
        std::lock_guard<std::mutex> lock(mutex_);
        onFire_ = nullptr;
        return bindRes;
    }
    return Result<void>::ok();
}

void HotkeyTrigger::stop() {
    active_.store(false, std::memory_order_release);
    if (hotkeyManager_) {
        hotkeyManager_->unbindGlobalHotkey();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    onFire_ = nullptr;
}

// ============================================================================
// ProcessTrigger
// ============================================================================

ProcessTrigger::ProcessTrigger(
    ProcessTriggerConfig config,
    std::shared_ptr<IProcessAdapter> processAdapter)
    : config_(std::move(config))
    , processAdapter_(std::move(processAdapter)) {
    config_.targetProcessName = toLowerAscii(config_.targetProcessName);
}

ProcessTrigger::~ProcessTrigger() {
    stop();
}

Result<void> ProcessTrigger::start(std::function<void(const TriggerEvent&)> onFire) {
    if (!onFire || !processAdapter_ || config_.targetProcessName.empty()) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "ProcessTrigger requires callback, adapter, and target process name.",
            .win32Error = 0,
            .context = "ProcessTrigger::start",
        });
    }

    stop();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        onFire_ = std::move(onFire);
    }
    active_.store(true, std::memory_order_release);
    worker_ = std::jthread([this](std::stop_token st) { workerLoop(st); });
    return Result<void>::ok();
}

void ProcessTrigger::stop() {
    active_.store(false, std::memory_order_release);
    if (worker_.joinable()) {
        worker_.request_stop();
        cv_.notify_all();
        if (worker_.get_id() != std::this_thread::get_id()) {
            worker_.join();
        }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    onFire_ = nullptr;
}

void ProcessTrigger::workerLoop(std::stop_token stopToken) {
    bool initialized = false;
    bool wasRunning = false;
    int64_t lastFireNs = 0;

    while (!stopToken.stop_requested() && active_.load(std::memory_order_acquire)) {
        auto snap = processAdapter_->enumerateProcesses();
        if (snap) {
            bool isRunning = false;
            uint32_t matchedPid = 0;
            for (const auto& proc : snap.value()) {
                if (toLowerAscii(proc.name) == config_.targetProcessName) {
                    isRunning = true;
                    matchedPid = proc.pid;
                    break;
                }
            }

            if (initialized) {
                const bool shouldFire =
                    (config_.mode == ProcessTriggerMode::OnStart && !wasRunning && isRunning) ||
                    (config_.mode == ProcessTriggerMode::OnExit && wasRunning && !isRunning);

                const int64_t nowNs = steadyNowNs();
                const int64_t debounceNs =
                    std::chrono::duration_cast<std::chrono::nanoseconds>(config_.debounce).count();

                if (shouldFire && (lastFireNs == 0 || (nowNs - lastFireNs) >= debounceNs)) {
                    lastFireNs = nowNs;
                    std::function<void(const TriggerEvent&)> cb;
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        cb = onFire_;
                    }
                    if (cb && active_.load(std::memory_order_acquire)) {
                        nlohmann::json payload = {
                            {"processName", config_.targetProcessName},
                            {"mode", config_.mode == ProcessTriggerMode::OnStart ? "start" : "exit"},
                            {"pid", matchedPid},
                        };
                        cb(TriggerEvent{
                            .ruleId = config_.ruleId,
                            .triggerType = "process",
                            .monotonicTimestampNs = nowNs,
                            .payloadJson = payload.dump(),
                        });
                    }
                }
            }
            wasRunning = isRunning;
            initialized = true;
        }

        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait_for(lock, stopToken, config_.pollInterval, [&]() {
            return !active_.load(std::memory_order_acquire);
        });
    }
}

// ============================================================================
// PowerTrigger
// ============================================================================

PowerTrigger::PowerTrigger(
    PowerTriggerConfig config,
    std::shared_ptr<IPowerSourceMonitor> monitor)
    : config_(std::move(config))
    , monitor_(std::move(monitor)) {}

PowerTrigger::~PowerTrigger() {
    stop();
}

Result<void> PowerTrigger::start(std::function<void(const TriggerEvent&)> onFire) {
    if (!onFire || !monitor_ || config_.targetState == PowerLineState::Unknown) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "PowerTrigger requires callback, monitor, and valid target power state.",
            .win32Error = 0,
            .context = "PowerTrigger::start",
        });
    }

    stop();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        onFire_ = std::move(onFire);
    }
    active_.store(true, std::memory_order_release);
    worker_ = std::jthread([this](std::stop_token st) { workerLoop(st); });
    return Result<void>::ok();
}

void PowerTrigger::stop() {
    active_.store(false, std::memory_order_release);
    if (worker_.joinable()) {
        worker_.request_stop();
        cv_.notify_all();
        if (worker_.get_id() != std::this_thread::get_id()) {
            worker_.join();
        }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    onFire_ = nullptr;
}

void PowerTrigger::workerLoop(std::stop_token stopToken) {
    bool initialized = false;
    PowerLineState lastState = PowerLineState::Unknown;
    int64_t lastFireNs = 0;

    while (!stopToken.stop_requested() && active_.load(std::memory_order_acquire)) {
        auto stateRes = monitor_->readPowerLineState();
        if (stateRes && stateRes.value() != PowerLineState::Unknown) {
            const PowerLineState cur = stateRes.value();
            if (initialized && cur != lastState && cur == config_.targetState) {
                const int64_t nowNs = steadyNowNs();
                const int64_t debounceNs =
                    std::chrono::duration_cast<std::chrono::nanoseconds>(config_.debounce).count();
                if (lastFireNs == 0 || (nowNs - lastFireNs) >= debounceNs) {
                    lastFireNs = nowNs;
                    std::function<void(const TriggerEvent&)> cb;
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        cb = onFire_;
                    }
                    if (cb && active_.load(std::memory_order_acquire)) {
                        nlohmann::json payload = {
                            {"powerState", cur == PowerLineState::AcPluggedIn ? "ac" : "battery"},
                        };
                        cb(TriggerEvent{
                            .ruleId = config_.ruleId,
                            .triggerType = "power",
                            .monotonicTimestampNs = nowNs,
                            .payloadJson = payload.dump(),
                        });
                    }
                }
            }
            lastState = cur;
            initialized = true;
        }

        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait_for(lock, stopToken, config_.pollInterval, [&]() {
            return !active_.load(std::memory_order_acquire);
        });
    }
}

// ============================================================================
// SensorThresholdTrigger (hysteresis + debounce)
// ============================================================================

SensorThresholdTrigger::SensorThresholdTrigger(
    SensorThresholdConfig config,
    std::shared_ptr<ITelemetryHub> telemetryHub)
    : config_(std::move(config))
    , telemetryHub_(std::move(telemetryHub)) {}

SensorThresholdTrigger::~SensorThresholdTrigger() {
    stop();
}

Result<void> SensorThresholdTrigger::start(std::function<void(const TriggerEvent&)> onFire) {
    if (!onFire || config_.sensorId.empty()) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "SensorThresholdTrigger requires callback and sensorId.",
            .win32Error = 0,
            .context = "SensorThresholdTrigger::start",
        });
    }

    // Validate hysteresis ordering so trigger & reset thresholds cannot invert silently
    if (config_.direction == ThresholdDirection::AboveOrEqual &&
        config_.resetThreshold > config_.triggerThreshold) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "For AboveOrEqual, resetThreshold must be <= triggerThreshold.",
            .win32Error = 0,
            .context = "SensorThresholdTrigger::start",
        });
    }
    if (config_.direction == ThresholdDirection::BelowOrEqual &&
        config_.resetThreshold < config_.triggerThreshold) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "For BelowOrEqual, resetThreshold must be >= triggerThreshold.",
            .win32Error = 0,
            .context = "SensorThresholdTrigger::start",
        });
    }

    stop();

    uint64_t subId = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        onFire_ = std::move(onFire);
        active_ = true;
        armed_ = true;
        pendingDebounce_ = false;
        pendingSinceMonotonicNs_ = 0;
    }

    if (telemetryHub_) {
        subId = telemetryHub_->subscribe([this](const std::vector<SensorSample>& samples) {
            evaluateSamples(samples);
        });
        std::lock_guard<std::mutex> lock(mutex_);
        subscriptionId_ = subId;
    }

    return Result<void>::ok();
}

void SensorThresholdTrigger::stop() {
    uint64_t subId = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        active_ = false;
        onFire_ = nullptr;
        subId = subscriptionId_;
        subscriptionId_ = 0;
    }
    if (telemetryHub_ && subId != 0u) {
        telemetryHub_->unsubscribe(subId);
    }
}

void SensorThresholdTrigger::evaluateSamples(const std::vector<SensorSample>& samples) {
    for (const auto& s : samples) {
        if (s.sensorId != config_.sensorId) {
            continue;
        }
        if (s.status != SensorAvailability::Available) {
            // Ignore stale or read-error telemetry so bad reads never spuriously fire rules
            continue;
        }

        const bool crossesTrigger =
            (config_.direction == ThresholdDirection::AboveOrEqual)
                ? (s.value >= config_.triggerThreshold)
                : (s.value <= config_.triggerThreshold);

        const bool crossesReset =
            (config_.direction == ThresholdDirection::AboveOrEqual)
                ? (s.value <= config_.resetThreshold)
                : (s.value >= config_.resetThreshold);

        const int64_t sampleNs = (s.monotonicTimestampNs > 0) ? s.monotonicTimestampNs : steadyNowNs();
        const int64_t debounceNs =
            std::chrono::duration_cast<std::chrono::nanoseconds>(config_.debounce).count();

        std::function<void(const TriggerEvent&)> fireCb;
        TriggerEvent ev{};
        bool shouldFire = false;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!active_) {
                return;
            }

            if (!armed_) {
                // Hysteresis wait until reading cleanly returns past resetThreshold
                if (crossesReset) {
                    armed_ = true;
                    pendingDebounce_ = false;
                    pendingSinceMonotonicNs_ = 0;
                }
                continue;
            }

            if (!crossesTrigger) {
                pendingDebounce_ = false;
                pendingSinceMonotonicNs_ = 0;
                continue;
            }

            if (!pendingDebounce_) {
                pendingDebounce_ = true;
                pendingSinceMonotonicNs_ = sampleNs;
            }

            if ((sampleNs - pendingSinceMonotonicNs_) >= debounceNs) {
                armed_ = false;
                pendingDebounce_ = false;
                pendingSinceMonotonicNs_ = 0;
                fireCb = onFire_;
                shouldFire = (fireCb != nullptr);
                nlohmann::json payload = {
                    {"sensorId", s.sensorId},
                    {"value", s.value},
                    {"triggerThreshold", config_.triggerThreshold},
                    {"resetThreshold", config_.resetThreshold},
                };
                ev = TriggerEvent{
                    .ruleId = config_.ruleId,
                    .triggerType = "sensor_threshold",
                    .monotonicTimestampNs = sampleNs,
                    .payloadJson = payload.dump(),
                };
            }
        }

        if (shouldFire && fireCb) {
            fireCb(ev);
        }
    }
}

} // namespace lcc::automation
