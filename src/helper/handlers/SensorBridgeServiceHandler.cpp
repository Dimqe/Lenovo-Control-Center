#include "SensorBridgeServiceHandler.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <utility>

namespace lcc::helper {

namespace {

[[nodiscard]] std::string stateToString(BridgeServiceState s) {
    switch (s) {
        case BridgeServiceState::NotInstalled: return "not_installed";
        case BridgeServiceState::Stopped: return "stopped";
        case BridgeServiceState::Running: return "running";
        case BridgeServiceState::Unknown:
        default: return "unknown";
    }
}

BridgeServiceControlBackend createDefaultBackend() {
    BridgeServiceControlBackend b;
    b.queryStatus = []() {
        return Result<BridgeServiceState>::ok(BridgeServiceState::NotInstalled);
    };
    b.stopService = []() {
        return Result<void>::ok();
    };
    b.uninstallService = []() {
        return Result<void>::ok();
    };
    return b;
}

} // namespace

SensorBridgeServiceHandler::SensorBridgeServiceHandler(BridgeServiceControlBackend backend)
    : backend_(backend.queryStatus ? std::move(backend) : createDefaultBackend()) {}

PrivilegedCommand SensorBridgeServiceHandler::supportedCommand() const noexcept {
    return PrivilegedCommand::SensorBridgeManageService;
}

Result<std::string> SensorBridgeServiceHandler::execute(const lcc::ipc::ValidatedCommand& command) {
    if (command.command != PrivilegedCommand::SensorBridgeManageService) {
        return Result<std::string>::err(Error{
            ErrorCode::IpcUnauthorizedCommand,
            "Command does not match SensorBridgeServiceHandler.",
            0,
            "Unexpected PrivilegedCommand"});
    }

    const auto* params = std::get_if<lcc::ipc::SensorBridgeManageServiceParams>(&command.params);
    if (params == nullptr) {
        return Result<std::string>::err(Error{
            ErrorCode::InvalidArgument,
            "Invalid typed parameter variant for sensor_bridge.manage_service.",
            0,
            "Expected SensorBridgeManageServiceParams"});
    }

    switch (params->operation) {
        case lcc::ipc::SensorBridgeOperation::Install:
        case lcc::ipc::SensorBridgeOperation::Start:
            // Hard RS-01 safety gate: never install or start kernel-driver bridge until RS-01 is VERIFIED.
            return Result<std::string>::err(Error{
                ErrorCode::UnsupportedHardware,
                "LegionSensorBridge Opt-In installation/startup is locked until Research Spike RS-01 verifies HVCI, Defender, and anti-cheat safety.",
                0,
                "Blocked by unverified Research Spike RS-01"});

        case lcc::ipc::SensorBridgeOperation::Query: {
            auto st = backend_.queryStatus();
            if (!st.hasValue()) {
                return Result<std::string>::err(st.error());
            }
            nlohmann::json resp{
                {"serviceName", kServiceName},
                {"state", stateToString(st.value())},
                {"rs01Verified", false},
                {"optInUnlocked", isRs01InstallUnlocked()}
            };
            return Result<std::string>::ok(resp.dump());
        }

        case lcc::ipc::SensorBridgeOperation::Stop: {
            if (!backend_.stopService) {
                return Result<std::string>::err(Error{
                    ErrorCode::InternalError, "Stop backend unavailable.", 0, "null stopService"});
            }
            auto res = backend_.stopService();
            if (!res.hasValue()) {
                return Result<std::string>::err(res.error());
            }
            nlohmann::json resp{
                {"serviceName", kServiceName},
                {"action", "stop"},
                {"state", "stopped"}
            };
            return Result<std::string>::ok(resp.dump());
        }

        case lcc::ipc::SensorBridgeOperation::Uninstall: {
            if (!backend_.uninstallService) {
                return Result<std::string>::err(Error{
                    ErrorCode::InternalError, "Uninstall backend unavailable.", 0, "null uninstallService"});
            }
            auto res = backend_.uninstallService();
            if (!res.hasValue()) {
                return Result<std::string>::err(res.error());
            }
            nlohmann::json resp{
                {"serviceName", kServiceName},
                {"action", "uninstall"},
                {"state", "not_installed"}
            };
            return Result<std::string>::ok(resp.dump());
        }
    }

    return Result<std::string>::err(Error{
        ErrorCode::InvalidArgument,
        "Unsupported operation for sensor_bridge.manage_service.",
        0,
        "Operation not in allowlist"});
}

} // namespace lcc::helper
