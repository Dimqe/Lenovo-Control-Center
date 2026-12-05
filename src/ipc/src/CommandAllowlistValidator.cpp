#include "lcc/ipc/CommandAllowlistValidator.hpp"
#include "lcc/ipc/IpcProtocol.hpp"

#include <nlohmann/json.hpp>

#include <initializer_list>
#include <limits>
#include <string>
#include <string_view>

namespace lcc::ipc {

namespace {

using json = nlohmann::json;

Error makeInvalidArg(std::string message, std::string context) {
    return Error{ErrorCode::InvalidArgument, std::move(message), 0, std::move(context)};
}

bool containsControlOrNull(std::string_view s) noexcept {
    for (unsigned char c : s) {
        if (c < 0x20u || c == 0x7Fu) {
            return true;
        }
    }
    return false;
}

bool isValidRegistryEntryName(std::string_view name) noexcept {
    if (name.empty() || name.size() > 255 || containsControlOrNull(name)) {
        return false;
    }
    if (name.find('\\') != std::string_view::npos || name.find('/') != std::string_view::npos) {
        return false;
    }
    if (name.find("..") != std::string_view::npos) {
        return false;
    }
    return true;
}

bool isValidCuratedSettingId(std::string_view id) noexcept {
    if (id.empty() || id.size() > 64) {
        return false;
    }
    auto isAlphaNum = [](char c) noexcept {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    };
    if (!isAlphaNum(id.front())) {
        return false;
    }
    for (char c : id) {
        if (!isAlphaNum(c) && c != '.' && c != '_' && c != '-') {
            return false;
        }
    }
    if (id.find("..") != std::string_view::npos) {
        return false;
    }
    return true;
}

Result<void> ensureOnlyAllowedKeys(
    const json& obj,
    std::initializer_list<std::string_view> allowedKeys,
    const char* context) {
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        bool allowed = false;
        for (std::string_view key : allowedKeys) {
            if (it.key() == key) {
                allowed = true;
                break;
            }
        }
        if (!allowed) {
            return Result<void>::err(makeInvalidArg(
                "Unexpected parameter field in privileged command payload",
                context));
        }
    }
    return Result<void>::ok();
}

Result<SettingPrimitiveValue> parseSettingPrimitive(const json& val, const char* context) {
    if (val.is_boolean()) {
        return Result<SettingPrimitiveValue>::ok(val.get<bool>());
    }
    if (val.is_number_integer()) {
        return Result<SettingPrimitiveValue>::ok(val.get<int64_t>());
    }
    if (val.is_string()) {
        std::string s = val.get<std::string>();
        if (s.size() > 256 || containsControlOrNull(s)) {
            return Result<SettingPrimitiveValue>::err(makeInvalidArg(
                "Setting string value exceeds length limit or contains control characters",
                context));
        }
        return Result<SettingPrimitiveValue>::ok(std::move(s));
    }
    return Result<SettingPrimitiveValue>::err(makeInvalidArg(
        "Setting value must be a boolean, integer, or string primitive",
        context));
}

Result<ValidatedCommandParams> validateStartupSetHklmEnabled(const json& obj) {
    if (auto keysRes = ensureOnlyAllowedKeys(obj, {"entryName", "scope", "enabled"}, "ipc.allowlist.startup.keys");
        !keysRes.hasValue()) {
        return Result<ValidatedCommandParams>::err(keysRes.error());
    }
    if (!obj.contains("entryName") || !obj["entryName"].is_string()
        || !obj.contains("scope") || !obj["scope"].is_string()
        || !obj.contains("enabled") || !obj["enabled"].is_boolean()) {
        return Result<ValidatedCommandParams>::err(makeInvalidArg(
            "Missing or invalid parameters for startup.set_hklm_enabled",
            "ipc.allowlist.startup.fields"));
    }

    const std::string entryName = obj["entryName"].get<std::string>();
    if (!isValidRegistryEntryName(entryName)) {
        return Result<ValidatedCommandParams>::err(makeInvalidArg(
            "Invalid startup entryName",
            "ipc.allowlist.startup.entry_name"));
    }

    const std::string scopeStr = obj["scope"].get<std::string>();
    StartupScope scope = StartupScope::HklmRun;
    if (scopeStr == "hklm_run") {
        scope = StartupScope::HklmRun;
    } else if (scopeStr == "hklm_run_once") {
        scope = StartupScope::HklmRunOnce;
    } else if (scopeStr == "common_startup") {
        scope = StartupScope::CommonStartup;
    } else if (scopeStr == "scheduled_task") {
        scope = StartupScope::ScheduledTask;
    } else {
        return Result<ValidatedCommandParams>::err(makeInvalidArg(
            "Unsupported startup scope value",
            "ipc.allowlist.startup.scope"));
    }

    return Result<ValidatedCommandParams>::ok(StartupSetHklmEnabledParams{
        entryName,
        scope,
        obj["enabled"].get<bool>(),
    });
}

Result<ValidatedCommandParams> validateCleanerPurgeWindowsTemp(const json& obj) {
    // Helper computes canonical %SystemRoot%\Temp internally; arbitrary path params are rejected.
    if (auto keysRes = ensureOnlyAllowedKeys(obj, {"minAgeHours", "dryRun"}, "ipc.allowlist.cleaner.keys");
        !keysRes.hasValue()) {
        return Result<ValidatedCommandParams>::err(keysRes.error());
    }
    if (!obj.contains("minAgeHours") || !obj["minAgeHours"].is_number_unsigned()
        || !obj.contains("dryRun") || !obj["dryRun"].is_boolean()) {
        return Result<ValidatedCommandParams>::err(makeInvalidArg(
            "Missing or invalid parameters for cleaner.purge_windows_temp",
            "ipc.allowlist.cleaner.fields"));
    }

    const uint64_t ageHours = obj["minAgeHours"].get<uint64_t>();
    if (ageHours < 24u || ageHours > 8760u) {
        return Result<ValidatedCommandParams>::err(makeInvalidArg(
            "minAgeHours must be between 24 and 8760",
            "ipc.allowlist.cleaner.age_range"));
    }

    return Result<ValidatedCommandParams>::ok(CleanerPurgeWindowsTempParams{
        static_cast<uint32_t>(ageHours),
        obj["dryRun"].get<bool>(),
    });
}

Result<ValidatedCommandParams> validateProcessTerminateElevated(const json& obj) {
    if (auto keysRes = ensureOnlyAllowedKeys(obj, {"pid", "creationTimeFileTime", "gracefulFirst"}, "ipc.allowlist.proc_term.keys");
        !keysRes.hasValue()) {
        return Result<ValidatedCommandParams>::err(keysRes.error());
    }
    if (!obj.contains("pid") || !obj["pid"].is_number_unsigned()
        || !obj.contains("creationTimeFileTime") || !obj["creationTimeFileTime"].is_number_unsigned()
        || !obj.contains("gracefulFirst") || !obj["gracefulFirst"].is_boolean()) {
        return Result<ValidatedCommandParams>::err(makeInvalidArg(
            "Missing or invalid parameters for process.terminate_elevated",
            "ipc.allowlist.proc_term.fields"));
    }

    const uint64_t rawPid = obj["pid"].get<uint64_t>();
    const uint64_t creationTime = obj["creationTimeFileTime"].get<uint64_t>();
    if (rawPid == 0u || rawPid > std::numeric_limits<uint32_t>::max() || creationTime == 0u) {
        return Result<ValidatedCommandParams>::err(makeInvalidArg(
            "Invalid pid or zero creationTimeFileTime",
            "ipc.allowlist.proc_term.identity"));
    }

    return Result<ValidatedCommandParams>::ok(ProcessTerminateElevatedParams{
        static_cast<uint32_t>(rawPid),
        creationTime,
        obj["gracefulFirst"].get<bool>(),
    });
}

Result<ValidatedCommandParams> validateProcessSetPriorityElevated(const json& obj) {
    if (auto keysRes = ensureOnlyAllowedKeys(obj, {"pid", "creationTimeFileTime", "priority"}, "ipc.allowlist.proc_prio.keys");
        !keysRes.hasValue()) {
        return Result<ValidatedCommandParams>::err(keysRes.error());
    }
    if (!obj.contains("pid") || !obj["pid"].is_number_unsigned()
        || !obj.contains("creationTimeFileTime") || !obj["creationTimeFileTime"].is_number_unsigned()
        || !obj.contains("priority") || !obj["priority"].is_string()) {
        return Result<ValidatedCommandParams>::err(makeInvalidArg(
            "Missing or invalid parameters for process.set_priority_elevated",
            "ipc.allowlist.proc_prio.fields"));
    }

    const uint64_t rawPid = obj["pid"].get<uint64_t>();
    const uint64_t creationTime = obj["creationTimeFileTime"].get<uint64_t>();
    if (rawPid == 0u || rawPid > std::numeric_limits<uint32_t>::max() || creationTime == 0u) {
        return Result<ValidatedCommandParams>::err(makeInvalidArg(
            "Invalid pid or zero creationTimeFileTime",
            "ipc.allowlist.proc_prio.identity"));
    }

    const std::string prioStr = obj["priority"].get<std::string>();
    AllowedProcessPriority prio = AllowedProcessPriority::Normal;
    if (prioStr == "idle") {
        prio = AllowedProcessPriority::Idle;
    } else if (prioStr == "below_normal") {
        prio = AllowedProcessPriority::BelowNormal;
    } else if (prioStr == "normal") {
        prio = AllowedProcessPriority::Normal;
    } else if (prioStr == "above_normal") {
        prio = AllowedProcessPriority::AboveNormal;
    } else if (prioStr == "high") {
        prio = AllowedProcessPriority::High;
    } else {
        return Result<ValidatedCommandParams>::err(makeInvalidArg(
            "Priority value is forbidden or unsupported (Realtime is blocked)",
            "ipc.allowlist.proc_prio.priority"));
    }

    return Result<ValidatedCommandParams>::ok(ProcessSetPriorityElevatedParams{
        static_cast<uint32_t>(rawPid),
        creationTime,
        prio,
    });
}

Result<ValidatedCommandParams> validateSettingsApplyMachineSetting(const json& obj) {
    if (auto keysRes = ensureOnlyAllowedKeys(obj, {"settingId", "value"}, "ipc.allowlist.settings_apply.keys");
        !keysRes.hasValue()) {
        return Result<ValidatedCommandParams>::err(keysRes.error());
    }
    if (!obj.contains("settingId") || !obj["settingId"].is_string() || !obj.contains("value")) {
        return Result<ValidatedCommandParams>::err(makeInvalidArg(
            "Missing or invalid parameters for settings.apply_machine_setting",
            "ipc.allowlist.settings_apply.fields"));
    }

    const std::string settingId = obj["settingId"].get<std::string>();
    if (!isValidCuratedSettingId(settingId)) {
        return Result<ValidatedCommandParams>::err(makeInvalidArg(
            "Invalid curated settingId",
            "ipc.allowlist.settings_apply.id"));
    }

    auto valRes = parseSettingPrimitive(obj["value"], "ipc.allowlist.settings_apply.value");
    if (!valRes.hasValue()) {
        return Result<ValidatedCommandParams>::err(valRes.error());
    }

    return Result<ValidatedCommandParams>::ok(SettingsApplyMachineSettingParams{
        settingId,
        std::move(valRes.value()),
    });
}

Result<ValidatedCommandParams> validateSettingsRollbackMachineSetting(const json& obj) {
    if (auto keysRes = ensureOnlyAllowedKeys(
            obj,
            {"settingId", "expectedCurrentValue", "restoreValue", "overwriteConfirmed"},
            "ipc.allowlist.settings_rollback.keys");
        !keysRes.hasValue()) {
        return Result<ValidatedCommandParams>::err(keysRes.error());
    }
    if (!obj.contains("settingId") || !obj["settingId"].is_string()
        || !obj.contains("expectedCurrentValue")
        || !obj.contains("restoreValue")
        || !obj.contains("overwriteConfirmed") || !obj["overwriteConfirmed"].is_boolean()) {
        return Result<ValidatedCommandParams>::err(makeInvalidArg(
            "Missing or invalid parameters for settings.rollback_machine_setting",
            "ipc.allowlist.settings_rollback.fields"));
    }

    const std::string settingId = obj["settingId"].get<std::string>();
    if (!isValidCuratedSettingId(settingId)) {
        return Result<ValidatedCommandParams>::err(makeInvalidArg(
            "Invalid curated settingId",
            "ipc.allowlist.settings_rollback.id"));
    }

    auto expectedRes = parseSettingPrimitive(
        obj["expectedCurrentValue"], "ipc.allowlist.settings_rollback.expected");
    if (!expectedRes.hasValue()) {
        return Result<ValidatedCommandParams>::err(expectedRes.error());
    }

    auto restoreRes = parseSettingPrimitive(
        obj["restoreValue"], "ipc.allowlist.settings_rollback.restore");
    if (!restoreRes.hasValue()) {
        return Result<ValidatedCommandParams>::err(restoreRes.error());
    }

    return Result<ValidatedCommandParams>::ok(SettingsRollbackMachineSettingParams{
        settingId,
        std::move(expectedRes.value()),
        std::move(restoreRes.value()),
        obj["overwriteConfirmed"].get<bool>(),
    });
}

Result<ValidatedCommandParams> validateSensorBridgeManageService(const json& obj) {
    if (auto keysRes = ensureOnlyAllowedKeys(obj, {"operation"}, "ipc.allowlist.sensor_bridge.keys");
        !keysRes.hasValue()) {
        return Result<ValidatedCommandParams>::err(keysRes.error());
    }
    if (!obj.contains("operation") || !obj["operation"].is_string()) {
        return Result<ValidatedCommandParams>::err(makeInvalidArg(
            "Missing or invalid operation for sensor_bridge.manage_service",
            "ipc.allowlist.sensor_bridge.fields"));
    }

    const std::string opStr = obj["operation"].get<std::string>();
    SensorBridgeOperation op = SensorBridgeOperation::Query;
    if (opStr == "install") {
        op = SensorBridgeOperation::Install;
    } else if (opStr == "uninstall") {
        op = SensorBridgeOperation::Uninstall;
    } else if (opStr == "start") {
        op = SensorBridgeOperation::Start;
    } else if (opStr == "stop") {
        op = SensorBridgeOperation::Stop;
    } else if (opStr == "query") {
        op = SensorBridgeOperation::Query;
    } else {
        return Result<ValidatedCommandParams>::err(makeInvalidArg(
            "Unsupported sensor_bridge service operation",
            "ipc.allowlist.sensor_bridge.operation"));
    }

    return Result<ValidatedCommandParams>::ok(SensorBridgeManageServiceParams{op});
}

} // namespace

Result<PrivilegedCommand> CommandAllowlistValidator::parseCommandName(std::string_view wireName) {
    static constexpr PrivilegedCommand kAllCommands[] = {
        PrivilegedCommand::StartupSetHklmEnabled,
        PrivilegedCommand::CleanerPurgeWindowsTemp,
        PrivilegedCommand::ProcessTerminateElevated,
        PrivilegedCommand::ProcessSetPriorityElevated,
        PrivilegedCommand::SettingsApplyMachineSetting,
        PrivilegedCommand::SettingsRollbackMachineSetting,
        PrivilegedCommand::SensorBridgeManageService,
    };

    for (PrivilegedCommand cmd : kAllCommands) {
        if (privilegedCommandWireName(cmd) == wireName) {
            return Result<PrivilegedCommand>::ok(cmd);
        }
    }

    return Result<PrivilegedCommand>::err(Error{
        ErrorCode::IpcUnauthorizedCommand,
        "Command is not in the helper allowlist",
        0,
        "ipc.allowlist.unauthorized_command",
    });
}

Result<ValidatedCommand> CommandAllowlistValidator::validate(
    std::string_view commandWireName,
    std::string_view paramsJson) {
    auto cmdRes = parseCommandName(commandWireName);
    if (!cmdRes.hasValue()) {
        return Result<ValidatedCommand>::err(cmdRes.error());
    }

    if (paramsJson.empty() || paramsJson.size() > kMaxFrameBytes) {
        return Result<ValidatedCommand>::err(makeInvalidArg(
            "Command paramsJson is empty or exceeds frame limit",
            "ipc.allowlist.params_size"));
    }

    const json parsed = json::parse(paramsJson.begin(), paramsJson.end(), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return Result<ValidatedCommand>::err(makeInvalidArg(
            "Command params must be a valid JSON object",
            "ipc.allowlist.params_not_object"));
    }

    Result<ValidatedCommandParams> paramsRes = Result<ValidatedCommandParams>::err(
        makeInvalidArg("Unhandled command", "ipc.allowlist.unhandled"));

    switch (cmdRes.value()) {
        case PrivilegedCommand::StartupSetHklmEnabled:
            paramsRes = validateStartupSetHklmEnabled(parsed);
            break;
        case PrivilegedCommand::CleanerPurgeWindowsTemp:
            paramsRes = validateCleanerPurgeWindowsTemp(parsed);
            break;
        case PrivilegedCommand::ProcessTerminateElevated:
            paramsRes = validateProcessTerminateElevated(parsed);
            break;
        case PrivilegedCommand::ProcessSetPriorityElevated:
            paramsRes = validateProcessSetPriorityElevated(parsed);
            break;
        case PrivilegedCommand::SettingsApplyMachineSetting:
            paramsRes = validateSettingsApplyMachineSetting(parsed);
            break;
        case PrivilegedCommand::SettingsRollbackMachineSetting:
            paramsRes = validateSettingsRollbackMachineSetting(parsed);
            break;
        case PrivilegedCommand::SensorBridgeManageService:
            paramsRes = validateSensorBridgeManageService(parsed);
            break;
    }

    if (!paramsRes.hasValue()) {
        return Result<ValidatedCommand>::err(paramsRes.error());
    }

    return Result<ValidatedCommand>::ok(ValidatedCommand{
        cmdRes.value(),
        std::string(privilegedCommandWireName(cmdRes.value())),
        std::move(paramsRes.value()),
    });
}

} // namespace lcc::ipc
