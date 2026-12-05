#include "StartupHandler.hpp"

#include <nlohmann/json.hpp>

#include <variant>

namespace lcc::helper {

namespace {

using json = nlohmann::json;

std::optional<optimizer::StartupLocation> mapIpcScope(ipc::StartupScope scope) noexcept {
    switch (scope) {
        case ipc::StartupScope::HklmRun:
            return optimizer::StartupLocation::HklmRun;
        case ipc::StartupScope::HklmRunOnce:
            return optimizer::StartupLocation::HklmRunOnce;
        case ipc::StartupScope::CommonStartup:
            return optimizer::StartupLocation::CommonStartupFolder;
        case ipc::StartupScope::ScheduledTask:
            return optimizer::StartupLocation::ScheduledTask;
    }
    return std::nullopt;
}

} // namespace

StartupHandler::StartupHandler(std::shared_ptr<optimizer::IStartupAdapter> adapter)
    : adapter_(std::move(adapter)) {}

PrivilegedCommand StartupHandler::supportedCommand() const noexcept {
    return PrivilegedCommand::StartupSetHklmEnabled;
}

Result<std::string> StartupHandler::execute(const lcc::ipc::ValidatedCommand& command) {
    if (!adapter_) {
        return Result<std::string>::err(Error{
            ErrorCode::InvalidArgument,
            "Helper startup adapter is not configured",
            0,
            "helper.startup.adapter"});
    }
    if (command.command != PrivilegedCommand::StartupSetHklmEnabled) {
        return Result<std::string>::err(Error{
            ErrorCode::IpcUnauthorizedCommand,
            "Unexpected command routed to StartupHandler",
            0,
            "helper.startup.command"});
    }
    const auto* params = std::get_if<ipc::StartupSetHklmEnabledParams>(&command.params);
    if (params == nullptr) {
        return Result<std::string>::err(Error{
            ErrorCode::InvalidArgument,
            "Malformed StartupSetHklmEnabled parameters",
            0,
            "helper.startup.params"});
    }

    // Independent Helper-side entryName validation (never trust UI)
    if (!optimizer::isValidStartupEntryName(params->entryName)) {
        return Result<std::string>::err(Error{
            ErrorCode::InvalidArgument,
            "Invalid startup entry name",
            0,
            "helper.startup.entry_name"});
    }

    const auto location = mapIpcScope(params->scope);
    if (!location.has_value()) {
        return Result<std::string>::err(Error{
            ErrorCode::InvalidArgument,
            "Unsupported startup scope",
            0,
            "helper.startup.scope"});
    }

    // Reject RunOnce (no reversible StartupApproved mechanism)
    if (*location == optimizer::StartupLocation::HklmRunOnce) {
        return Result<std::string>::err(Error{
            ErrorCode::ProtectedTarget,
            "HKLM RunOnce entries cannot be toggled reversibly via StartupApproved",
            0,
            "helper.startup.run_once"});
    }

    // Reject protected Windows security startup entries (SECURITY.md §6)
    if (optimizer::isProtectedSecurityStartupEntry(*location, params->entryName)) {
        return Result<std::string>::err(Error{
            ErrorCode::ProtectedTarget,
            "Refusing to modify protected Windows security startup entry",
            0,
            "helper.startup.protected"});
    }

    // Re-read live entry on elevated Helper side to confirm target exists and format is valid
    auto liveRes = adapter_->readEntry(*location, params->entryName);
    if (!liveRes.hasValue()) {
        return Result<std::string>::err(liveRes.error());
    }
    optimizer::StartupEntry live = std::move(liveRes).value();
    optimizer::StartupService::applyPolicy(live);

    if (!live.canToggle) {
        return Result<std::string>::err(Error{
            ErrorCode::ProtectedTarget,
            live.readOnlyReason.empty() ? "Target startup entry is read-only" : live.readOnlyReason,
            0,
            "helper.startup.read_only"});
    }

    Result<void> opRes = Result<void>::ok();
    if (*location == optimizer::StartupLocation::ScheduledTask) {
        opRes = adapter_->setScheduledTaskEnabled(params->entryName, params->enabled);
    } else {
        const auto nextBytes = optimizer::buildToggledApprovalBytes(
            live.rawApprovalBytes,
            params->enabled,
            adapter_->currentUtcFileTime());
        opRes = adapter_->writeStartupApproved(*location, params->entryName, nextBytes);
    }

    if (!opRes.hasValue()) {
        return Result<std::string>::err(opRes.error());
    }

    json resp;
    resp["ok"] = true;
    resp["entryName"] = params->entryName;
    resp["enabled"] = params->enabled;
    return Result<std::string>::ok(resp.dump());
}

} // namespace lcc::helper
