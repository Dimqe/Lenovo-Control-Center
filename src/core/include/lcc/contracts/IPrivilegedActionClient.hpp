#pragma once

#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace lcc {

/// Strictly typed allowlist of the 7 privileged commands supported by
/// legion-helper.exe (ARCHITECTURE.md §6.1 / SECURITY.md §3).
/// Wire-format values are append-only; legion-helper.exe MUST still perform
/// independent server-side allowlist and parameter validation and never trust
/// client-side typing alone.
enum class PrivilegedCommand : int32_t {
    StartupSetHklmEnabled = 0,
    CleanerPurgeWindowsTemp = 1,
    ProcessTerminateElevated = 2,
    ProcessSetPriorityElevated = 3,
    SettingsApplyMachineSetting = 4,
    SettingsRollbackMachineSetting = 5,
    SensorBridgeManageService = 6
};

/// Returns the canonical UTF-8 wire command name for a PrivilegedCommand,
/// or an empty string_view if the enum value is out of range.
[[nodiscard]] constexpr std::string_view privilegedCommandWireName(PrivilegedCommand command) noexcept {
    switch (command) {
        case PrivilegedCommand::StartupSetHklmEnabled:
            return "startup.set_hklm_enabled";
        case PrivilegedCommand::CleanerPurgeWindowsTemp:
            return "cleaner.purge_windows_temp";
        case PrivilegedCommand::ProcessTerminateElevated:
            return "process.terminate_elevated";
        case PrivilegedCommand::ProcessSetPriorityElevated:
            return "process.set_priority_elevated";
        case PrivilegedCommand::SettingsApplyMachineSetting:
            return "settings.apply_machine_setting";
        case PrivilegedCommand::SettingsRollbackMachineSetting:
            return "settings.rollback_machine_setting";
        case PrivilegedCommand::SensorBridgeManageService:
            return "sensor_bridge.manage_service";
    }
    return {};
}

/// High-level client contract for invoking on-demand elevated helper operations.
///
/// Security & threading guarantees:
/// - execute() is a blocking IPC/UAC operation and MUST NEVER be called on the
///   UI thread.
/// - Mutating commands MUST NEVER be retried automatically (risk of duplicate
///   execution).
/// - All JSON payloads and returned strings are UTF-8 encoded.
/// - Before calling execute(), callers must persist a write-ahead Pending entry
///   in IAuditRepository and finalize it on completion or helper crash.
class IPrivilegedActionClient {
public:
    virtual ~IPrivilegedActionClient() = default;
    virtual Result<std::string> execute(PrivilegedCommand command, std::string_view paramsJson) = 0;
    virtual bool isHelperActive() const = 0;
    virtual void shutdown() = 0;
};

} // namespace lcc
