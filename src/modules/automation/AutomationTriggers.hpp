#pragma once

#include "AutomationInterfaces.hpp"
#include "HotkeyManager.hpp"
#include "lcc/contracts/IAutomationTrigger.hpp"
#include "lcc/contracts/IProcessAdapter.hpp"
#include "lcc/contracts/ITelemetryHub.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>

namespace lcc::automation {

/// Shared anti-recursion guard preventing opt-in SendInput macros from re-triggering
/// Automation hotkeys in an infinite loop (TASKS.md LCC-023).
class MacroRecursionGuard final {
public:
    explicit MacroRecursionGuard(std::chrono::milliseconds postMacroCooldown = std::chrono::milliseconds{150});

    class Scope final {
    public:
        explicit Scope(MacroRecursionGuard& guard) noexcept;
        ~Scope() noexcept;
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

    private:
        MacroRecursionGuard& guard_;
    };

    [[nodiscard]] Scope enter() noexcept { return Scope(*this); }

    /// Returns true while a macro is actively executing OR within the post-macro cooldown window.
    [[nodiscard]] bool isSuppressed() const noexcept;

private:
    friend class Scope;
    void beginScope() noexcept;
    void endScope() noexcept;

    std::chrono::milliseconds cooldown_;
    std::atomic<uint32_t> activeDepth_{0};
    std::atomic<int64_t> suppressUntilSteadyNs_{0};
};

// ============================================================================
// 1. HotkeyTrigger (suppresses triggers while MacroRecursionGuard is active)
// ============================================================================

class HotkeyTrigger final : public IAutomationTrigger {
public:
    HotkeyTrigger(
        std::string ruleId,
        std::string hotkeySpec,
        std::shared_ptr<launcher::IHotkeyBackend> hotkeyBackend,
        std::shared_ptr<MacroRecursionGuard> recursionGuard = nullptr);

    ~HotkeyTrigger() override;

    [[nodiscard]] std::string triggerType() const override { return "hotkey"; }
    [[nodiscard]] Result<void> start(std::function<void(const TriggerEvent&)> onFire) override;
    void stop() override;

    [[nodiscard]] uint64_t suppressedCount() const noexcept {
        return suppressedCount_.load(std::memory_order_acquire);
    }

private:
    std::string ruleId_;
    std::string hotkeySpec_;
    std::unique_ptr<launcher::HotkeyManager> hotkeyManager_;
    std::shared_ptr<MacroRecursionGuard> recursionGuard_;

    mutable std::mutex mutex_;
    std::function<void(const TriggerEvent&)> onFire_;
    std::atomic<bool> active_{false};
    std::atomic<uint64_t> suppressedCount_{0};
};

// ============================================================================
// 2. ProcessTrigger (watches process start / exit with debounce)
// ============================================================================

enum class ProcessTriggerMode { OnStart, OnExit };

struct ProcessTriggerConfig {
    std::string ruleId;
    std::string targetProcessName; // Case-insensitive executable basename, e.g. "notepad.exe"
    ProcessTriggerMode mode{ProcessTriggerMode::OnStart};
    std::chrono::milliseconds pollInterval{500};
    std::chrono::milliseconds debounce{250};
};

class ProcessTrigger final : public IAutomationTrigger {
public:
    ProcessTrigger(
        ProcessTriggerConfig config,
        std::shared_ptr<IProcessAdapter> processAdapter);

    ~ProcessTrigger() override;

    [[nodiscard]] std::string triggerType() const override { return "process"; }
    [[nodiscard]] Result<void> start(std::function<void(const TriggerEvent&)> onFire) override;
    void stop() override;

private:
    void workerLoop(std::stop_token stopToken);

    ProcessTriggerConfig config_;
    std::shared_ptr<IProcessAdapter> processAdapter_;

    mutable std::mutex mutex_;
    std::condition_variable_any cv_;
    std::function<void(const TriggerEvent&)> onFire_;
    std::atomic<bool> active_{false};
    std::jthread worker_;
};

// ============================================================================
// 3. PowerTrigger (watches AC <-> Battery transitions with debounce)
// ============================================================================

struct PowerTriggerConfig {
    std::string ruleId;
    PowerLineState targetState{PowerLineState::AcPluggedIn};
    std::chrono::milliseconds pollInterval{1000};
    std::chrono::milliseconds debounce{250};
};

class PowerTrigger final : public IAutomationTrigger {
public:
    PowerTrigger(
        PowerTriggerConfig config,
        std::shared_ptr<IPowerSourceMonitor> monitor);

    ~PowerTrigger() override;

    [[nodiscard]] std::string triggerType() const override { return "power"; }
    [[nodiscard]] Result<void> start(std::function<void(const TriggerEvent&)> onFire) override;
    void stop() override;

private:
    void workerLoop(std::stop_token stopToken);

    PowerTriggerConfig config_;
    std::shared_ptr<IPowerSourceMonitor> monitor_;

    mutable std::mutex mutex_;
    std::condition_variable_any cv_;
    std::function<void(const TriggerEvent&)> onFire_;
    std::atomic<bool> active_{false};
    std::jthread worker_;
};

// ============================================================================
// 4. SensorThresholdTrigger (hysteresis + debounce over ITelemetryHub)
// ============================================================================

enum class ThresholdDirection { AboveOrEqual, BelowOrEqual };

struct SensorThresholdConfig {
    std::string ruleId;
    std::string sensorId;
    ThresholdDirection direction{ThresholdDirection::AboveOrEqual};
    double triggerThreshold{85.0};
    double resetThreshold{75.0};
    std::chrono::milliseconds debounce{2000};
};

class SensorThresholdTrigger final : public IAutomationTrigger {
public:
    SensorThresholdTrigger(
        SensorThresholdConfig config,
        std::shared_ptr<ITelemetryHub> telemetryHub);

    ~SensorThresholdTrigger() override;

    [[nodiscard]] std::string triggerType() const override { return "sensor_threshold"; }
    [[nodiscard]] Result<void> start(std::function<void(const TriggerEvent&)> onFire) override;
    void stop() override;

    /// Deterministic sample evaluation helper (exposed for unit tests & hub subscription).
    void evaluateSamples(const std::vector<SensorSample>& samples);

private:
    SensorThresholdConfig config_;
    std::shared_ptr<ITelemetryHub> telemetryHub_;

    mutable std::mutex mutex_;
    std::function<void(const TriggerEvent&)> onFire_;
    uint64_t subscriptionId_{0};
    bool active_{false};
    bool armed_{true};
    bool pendingDebounce_{false};
    int64_t pendingSinceMonotonicNs_{0};
};

} // namespace lcc::automation
