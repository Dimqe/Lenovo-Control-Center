#pragma once

#include "lcc/contracts/IPrivilegedActionClient.hpp"
#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>

namespace lcc::ipc {

enum class StartupScope : uint8_t {
    HklmRun = 0,
    HklmRunOnce = 1,
    CommonStartup = 2,
    ScheduledTask = 3,
};

struct StartupSetHklmEnabledParams {
    std::string entryName;
    StartupScope scope{StartupScope::HklmRun};
    bool enabled{true};
};

struct CleanerPurgeWindowsTempParams {
    uint32_t minAgeHours{24};
    bool dryRun{true};
};

struct ProcessTerminateElevatedParams {
    uint32_t pid{0};
    uint64_t creationTimeFileTime{0};
    bool gracefulFirst{true};
};

enum class AllowedProcessPriority : uint8_t {
    Idle = 0,
    BelowNormal = 1,
    Normal = 2,
    AboveNormal = 3,
    High = 4, // Realtime is intentionally forbidden (SECURITY.md §5)
};

struct ProcessSetPriorityElevatedParams {
    uint32_t pid{0};
    uint64_t creationTimeFileTime{0};
    AllowedProcessPriority priority{AllowedProcessPriority::Normal};
};

using SettingPrimitiveValue = std::variant<bool, int64_t, std::string>;

struct SettingsApplyMachineSettingParams {
    std::string settingId;
    SettingPrimitiveValue value;
};

struct SettingsRollbackMachineSettingParams {
    std::string settingId;
    SettingPrimitiveValue expectedCurrentValue;
    SettingPrimitiveValue restoreValue;
    bool overwriteConfirmed{false};
};

enum class SensorBridgeOperation : uint8_t {
    Install = 0,
    Uninstall = 1,
    Start = 2,
    Stop = 3,
    Query = 4,
};

struct SensorBridgeManageServiceParams {
    SensorBridgeOperation operation{SensorBridgeOperation::Query};
};

using ValidatedCommandParams = std::variant<
    StartupSetHklmEnabledParams,
    CleanerPurgeWindowsTempParams,
    ProcessTerminateElevatedParams,
    ProcessSetPriorityElevatedParams,
    SettingsApplyMachineSettingParams,
    SettingsRollbackMachineSettingParams,
    SensorBridgeManageServiceParams>;

struct ValidatedCommand {
    PrivilegedCommand command{PrivilegedCommand::StartupSetHklmEnabled};
    std::string wireName;
    ValidatedCommandParams params;
};

/// Server-side independent allowlist & parameter-schema validator for the exact 7 frozen
/// PrivilegedCommand wire operations (ARCHITECTURE.md §6.1, SECURITY.md §3).
///
/// Error contract:
/// - Unknown command wire name -> ErrorCode::IpcUnauthorizedCommand
/// - Non-object params, malformed JSON, missing required field, unexpected field,
///   wrong JSON type, out-of-range value, or forbidden value -> ErrorCode::InvalidArgument
class CommandAllowlistValidator final {
public:
    /// Parses a wire command name strictly against the 7 frozen PrivilegedCommand values.
    [[nodiscard]] static Result<PrivilegedCommand> parseCommandName(std::string_view wireName);

    /// Validates both the command allowlist and the strict per-command JSON parameter schema.
    [[nodiscard]] static Result<ValidatedCommand> validate(
        std::string_view commandWireName,
        std::string_view paramsJson);
};

} // namespace lcc::ipc
