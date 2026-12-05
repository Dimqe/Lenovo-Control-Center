#pragma once

#include "HelperServer.hpp"

#include <functional>
#include <string>

namespace lcc::helper {

enum class BridgeServiceState {
    NotInstalled,
    Stopped,
    Running,
    Unknown
};

struct BridgeServiceControlBackend {
    std::function<Result<BridgeServiceState>()> queryStatus;
    std::function<Result<void>()> stopService;
    std::function<Result<void>()> uninstallService;
};

/// Allowlisted Helper command handler for `sensor_bridge.manage_service`.
///
/// Security & RS-01 policy:
/// - Server-side allowlist restricts `action` to: status, install, start, stop, uninstall.
/// - `install` and `start` are STRICTLY BLOCKED while Research Spike RS-01 is UNVERIFIED
///   (HVCI / Windows Defender / kernel anti-cheat safety not yet confirmed).
/// - `status`, `stop`, and `uninstall` allow safe inspection and cleanup of any pre-existing service.
class SensorBridgeServiceHandler final : public IHelperCommandHandler {
public:
    static constexpr const char* kServiceName = "LegionSensorBridge";

    explicit SensorBridgeServiceHandler(BridgeServiceControlBackend backend = {});

    [[nodiscard]] PrivilegedCommand supportedCommand() const noexcept override;
    [[nodiscard]] Result<std::string> execute(const lcc::ipc::ValidatedCommand& command) override;

    [[nodiscard]] static bool isRs01InstallUnlocked() noexcept { return false; }

private:
    BridgeServiceControlBackend backend_;
};

} // namespace lcc::helper
