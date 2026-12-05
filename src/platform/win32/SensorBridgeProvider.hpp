#pragma once

#include "lcc/contracts/ISensorProvider.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace lcc::platform::win32 {

/// Configuration and read-only IPC transport seam for SensorBridgeProvider.
struct SensorBridgeConfig {
    static constexpr const char* kDefaultPipeName = R"(\\.\pipe\LegionSensorBridge_v1)";
    static constexpr uint32_t kMaxFrameBytes = 262144u; // 256 KiB hard ceiling
    static constexpr std::chrono::milliseconds kDefaultTimeout{1000};

    std::string pipeName{kDefaultPipeName};
    std::chrono::milliseconds timeout{kDefaultTimeout};

    /// Optional injectable transport for deterministic unit tests (receives read-only
    /// request JSON, returns raw framed UTF-8 JSON response or Error).
    std::function<Result<std::string>(std::string_view requestJson, std::chrono::milliseconds timeout, std::stop_token stopToken)>
        customTransport;

    /// Optional availability probe for deterministic unit tests.
    std::function<bool()> customAvailabilityProbe;
};

/// Opt-In disclosure & RS-01 safety gate metadata for LegionSensorBridge.
struct SensorBridgeOptInInfo {
    bool rs01Verified{false};
    bool optInUnlocked{false};
    std::string statusLabel{"Not Installed (Opt-In — Blocked by RS-01)"};
    std::string warningSummary{
        "Optional Tier-1 Windows Service (legion-sensor-bridge.exe, LibreHardwareMonitorLib, MPL-2.0). "
        "Requires a kernel-mode hardware driver (PawnIO/WinRing0) which may conflict with Windows 11 HVCI "
        "(Memory Integrity), Windows Defender, and kernel-level anti-cheats. Installation and activation "
        "remain locked until Research Spike RS-01 verifies a safe driver configuration."};
};

/// Read-only C++ client for the optional Tier-1 Windows Service (`LegionSensorBridge`)
/// communicating over `\\.\pipe\LegionSensorBridge_v1`.
///
/// Safety guarantees:
/// - Never installs, starts, or modifies drivers/services.
/// - Sends strictly read-only `{"op":"snapshot","version":1}` requests.
/// - Enforces 256 KiB payload ceiling, timeouts, and `std::stop_token`.
/// - Missing, crashed, or timed-out Bridge never blocks or crashes `legion-ui.exe`.
/// - Unavailable or non-finite sensor readings are returned as `SensorAvailability::Unavailable`
///   with `NaN` (never fabricated zeros).
class SensorBridgeProvider final : public ISensorProvider {
public:
    explicit SensorBridgeProvider(SensorBridgeConfig config = {});
    ~SensorBridgeProvider() override;

    SensorBridgeProvider(const SensorBridgeProvider&) = delete;
    SensorBridgeProvider& operator=(const SensorBridgeProvider&) = delete;

    // ISensorProvider
    [[nodiscard]] std::string id() const override;
    [[nodiscard]] PrivilegeTier tier() const override;
    [[nodiscard]] bool isAvailable() const override;
    Result<std::vector<SensorDescriptor>> enumerateSensors() override;
    Result<std::vector<SensorSample>> sample(std::stop_token stopToken) override;

    /// Returns static Opt-In disclosure & RS-01 lock state.
    [[nodiscard]] static SensorBridgeOptInInfo optInInfo();

    /// Parses and validates a read-only JSON snapshot payload from the Bridge.
    [[nodiscard]] static Result<std::pair<std::vector<SensorDescriptor>, std::vector<SensorSample>>>
    parseSnapshotPayload(std::string_view payloadJson);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lcc::platform::win32
