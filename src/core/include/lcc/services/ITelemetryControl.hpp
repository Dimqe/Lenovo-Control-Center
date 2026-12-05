#pragma once

#include "lcc/contracts/Result.hpp"

#include <chrono>

namespace lcc {

/// Telemetry polling profiles controlling sample cadence across app lifecycle states.
enum class TelemetryPollingProfile {
    Active,       // 1000 ms (1 Hz) — foreground window active
    GamingHud,    // 500 ms (2 Hz)  — gaming HUD / overlay active
    Background,   // 2000 ms (0.5 Hz) — window unfocused / background
    TrayLowRate,  // 10000 ms (0.1 Hz) — minimized to tray with low-rate sampling
    TrayPaused    // 0 ms — minimized to tray with polling suspended
};

/// Returns the canonical polling interval for a given profile (0 ms for TrayPaused).
[[nodiscard]] constexpr std::chrono::milliseconds telemetryProfileInterval(
    TelemetryPollingProfile profile) noexcept {
    switch (profile) {
    case TelemetryPollingProfile::Active:
        return std::chrono::milliseconds{1000};
    case TelemetryPollingProfile::GamingHud:
        return std::chrono::milliseconds{500};
    case TelemetryPollingProfile::Background:
        return std::chrono::milliseconds{2000};
    case TelemetryPollingProfile::TrayLowRate:
        return std::chrono::milliseconds{10000};
    case TelemetryPollingProfile::TrayPaused:
        return std::chrono::milliseconds{0};
    }
    return std::chrono::milliseconds{1000};
}

/// Service-level lifecycle and polling-profile control contract for TelemetryHub.
/// Intentionally separated from frozen ITelemetryHub in src/core/include/lcc/contracts/.
class ITelemetryControl {
public:
    virtual ~ITelemetryControl() = default;

    /// Starts background polling for all registered providers. Idempotent.
    virtual Result<void> start() = 0;

    /// Stops all background polling threads cleanly (< 50 ms target). Idempotent.
    virtual void stop() = 0;

    /// Returns true if the telemetry hub polling threads are currently running.
    [[nodiscard]] virtual bool isRunning() const noexcept = 0;

    /// Changes the active polling profile and immediately wakes waiting polling threads (< 1 ms).
    virtual void setProfile(TelemetryPollingProfile profile) = 0;

    /// Returns the currently active polling profile.
    [[nodiscard]] virtual TelemetryPollingProfile profile() const noexcept = 0;

    /// Returns the effective polling interval for the current profile (0 ms when TrayPaused).
    [[nodiscard]] virtual std::chrono::milliseconds currentInterval() const noexcept = 0;
};

} // namespace lcc
