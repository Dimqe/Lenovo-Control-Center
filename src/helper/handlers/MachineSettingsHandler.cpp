#include "MachineSettingsHandler.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <limits>
#include <variant>

namespace lcc::helper {

namespace {

using json = nlohmann::json;

Result<const optimizer::CuratedSettingDefinition*> validateCuratedHklmSetting(
    std::string_view settingId,
    const char* context) {
    if (!optimizer::isValidCuratedSettingId(settingId) ||
        optimizer::isForbiddenSecuritySettingTarget(settingId)) {
        return Result<const optimizer::CuratedSettingDefinition*>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Setting ID is invalid or targets a protected Windows security feature.",
            .win32Error = 0,
            .context = context,
        });
    }

    const auto* def = optimizer::findCuratedSetting(settingId);
    if (def == nullptr) {
        return Result<const optimizer::CuratedSettingDefinition*>::err(Error{
            .code = ErrorCode::IpcUnauthorizedCommand,
            .message = "Setting ID is not in the curated machine-setting whitelist.",
            .win32Error = 0,
            .context = context,
        });
    }

    if (def->scope != optimizer::SettingScope::LocalMachine) {
        return Result<const optimizer::CuratedSettingDefinition*>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "HKCU user settings must not be routed through elevated legion-helper.exe.",
            .win32Error = 0,
            .context = context,
        });
    }

    if (optimizer::isForbiddenSecuritySettingTarget(def->registrySubKey) ||
        optimizer::isForbiddenSecuritySettingTarget(def->registryValueName)) {
        return Result<const optimizer::CuratedSettingDefinition*>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Resolved registry target is forbidden by security policy.",
            .win32Error = 0,
            .context = context,
        });
    }

    return Result<const optimizer::CuratedSettingDefinition*>::ok(def);
}

Result<uint32_t> extractValidatedSettingDword(
    const lcc::ipc::SettingPrimitiveValue& primitive,
    const optimizer::CuratedSettingDefinition& def,
    const char* context) {
    const auto* intVal = std::get_if<int64_t>(&primitive);
    if (intVal == nullptr) {
        return Result<uint32_t>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Curated machine setting requires an integer DWORD value.",
            .win32Error = 0,
            .context = context,
        });
    }
    if (*intVal < 0 || *intVal > static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) {
        return Result<uint32_t>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Machine setting value is outside uint32_t DWORD range.",
            .win32Error = 0,
            .context = context,
        });
    }
    if (*intVal != def.recommendedValue && *intVal != def.defaultValue) {
        return Result<uint32_t>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Machine setting value is outside curated allowed values.",
            .win32Error = 0,
            .context = context,
        });
    }
    return Result<uint32_t>::ok(static_cast<uint32_t>(*intVal));
}

} // namespace

MachineSettingsApplyHandler::MachineSettingsApplyHandler(
    std::shared_ptr<optimizer::IWindowsSettingsAdapter> adapter)
    : adapter_(std::move(adapter)) {}

PrivilegedCommand MachineSettingsApplyHandler::supportedCommand() const noexcept {
    return PrivilegedCommand::SettingsApplyMachineSetting;
}

Result<std::string> MachineSettingsApplyHandler::execute(const lcc::ipc::ValidatedCommand& command) {
    if (!adapter_) {
        return Result<std::string>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Helper settings adapter is not configured.",
            .win32Error = 0,
            .context = "helper.settings.apply.adapter",
        });
    }
    if (command.command != PrivilegedCommand::SettingsApplyMachineSetting) {
        return Result<std::string>::err(Error{
            .code = ErrorCode::IpcUnauthorizedCommand,
            .message = "Unexpected command routed to MachineSettingsApplyHandler.",
            .win32Error = 0,
            .context = "helper.settings.apply.command",
        });
    }

    const auto* params = std::get_if<ipc::SettingsApplyMachineSettingParams>(&command.params);
    if (params == nullptr) {
        return Result<std::string>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Malformed SettingsApplyMachineSetting parameters.",
            .win32Error = 0,
            .context = "helper.settings.apply.params",
        });
    }

    auto defRes = validateCuratedHklmSetting(params->settingId, "helper.settings.apply.whitelist");
    if (!defRes) {
        return Result<std::string>::err(defRes.error());
    }
    const auto* def = defRes.value();

    auto valRes = extractValidatedSettingDword(params->value, *def, "helper.settings.apply.value");
    if (!valRes) {
        return Result<std::string>::err(valRes.error());
    }

    auto writeRes = adapter_->writeDword(
        optimizer::SettingScope::LocalMachine,
        def->registrySubKey,
        def->registryValueName,
        valRes.value());
    if (!writeRes) {
        return Result<std::string>::err(writeRes.error());
    }

    json payload = {
        {"ok", true},
        {"settingId", def->id},
        {"appliedValue", valRes.value()},
        {"requiresReboot", def->requiresReboot},
    };
    return Result<std::string>::ok(payload.dump());
}

MachineSettingsRollbackHandler::MachineSettingsRollbackHandler(
    std::shared_ptr<optimizer::IWindowsSettingsAdapter> adapter)
    : adapter_(std::move(adapter)) {}

PrivilegedCommand MachineSettingsRollbackHandler::supportedCommand() const noexcept {
    return PrivilegedCommand::SettingsRollbackMachineSetting;
}

Result<std::string> MachineSettingsRollbackHandler::execute(const lcc::ipc::ValidatedCommand& command) {
    if (!adapter_) {
        return Result<std::string>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Helper settings adapter is not configured.",
            .win32Error = 0,
            .context = "helper.settings.rollback.adapter",
        });
    }
    if (command.command != PrivilegedCommand::SettingsRollbackMachineSetting) {
        return Result<std::string>::err(Error{
            .code = ErrorCode::IpcUnauthorizedCommand,
            .message = "Unexpected command routed to MachineSettingsRollbackHandler.",
            .win32Error = 0,
            .context = "helper.settings.rollback.command",
        });
    }

    const auto* params = std::get_if<ipc::SettingsRollbackMachineSettingParams>(&command.params);
    if (params == nullptr) {
        return Result<std::string>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Malformed SettingsRollbackMachineSetting parameters.",
            .win32Error = 0,
            .context = "helper.settings.rollback.params",
        });
    }

    auto defRes = validateCuratedHklmSetting(params->settingId, "helper.settings.rollback.whitelist");
    if (!defRes) {
        return Result<std::string>::err(defRes.error());
    }
    const auto* def = defRes.value();

    const auto* expectedInt = std::get_if<int64_t>(&params->expectedCurrentValue);
    const auto* restoreInt = std::get_if<int64_t>(&params->restoreValue);
    if (expectedInt == nullptr || restoreInt == nullptr ||
        *restoreInt < 0 || *restoreInt > static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) {
        return Result<std::string>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Rollback expected/restore values must be valid DWORD integers.",
            .win32Error = 0,
            .context = "helper.settings.rollback.values",
        });
    }

    if (!params->overwriteConfirmed) {
        auto liveRes = adapter_->readDword(
            optimizer::SettingScope::LocalMachine,
            def->registrySubKey,
            def->registryValueName);
        if (!liveRes) {
            return Result<std::string>::err(liveRes.error());
        }
        if (!liveRes.value().exists || static_cast<int64_t>(liveRes.value().value) != *expectedInt) {
            return Result<std::string>::err(Error{
                .code = ErrorCode::RollbackConflict,
                .message = "Machine setting was modified outside Legion Control Center prior to rollback.",
                .win32Error = 0,
                .context = "helper.settings.rollback.conflict",
            });
        }
    }

    auto writeRes = adapter_->writeDword(
        optimizer::SettingScope::LocalMachine,
        def->registrySubKey,
        def->registryValueName,
        static_cast<uint32_t>(*restoreInt));
    if (!writeRes) {
        return Result<std::string>::err(writeRes.error());
    }

    json payload = {
        {"ok", true},
        {"settingId", def->id},
        {"restoredValue", static_cast<uint32_t>(*restoreInt)},
        {"overwriteConfirmed", params->overwriteConfirmed},
    };
    return Result<std::string>::ok(payload.dump());
}

} // namespace lcc::helper
