#include "ProcessControlHandler.hpp"

#include <nlohmann/json.hpp>

#include <utility>

namespace lcc::helper {

namespace {

[[nodiscard]] ProcessPriority mapAllowedPriority(lcc::ipc::AllowedProcessPriority p) noexcept {
    switch (p) {
        case lcc::ipc::AllowedProcessPriority::Idle: return ProcessPriority::Idle;
        case lcc::ipc::AllowedProcessPriority::BelowNormal: return ProcessPriority::BelowNormal;
        case lcc::ipc::AllowedProcessPriority::AboveNormal: return ProcessPriority::AboveNormal;
        case lcc::ipc::AllowedProcessPriority::High: return ProcessPriority::High;
        case lcc::ipc::AllowedProcessPriority::Normal:
        default:
            return ProcessPriority::Normal;
    }
}

} // namespace

ProcessControlHandler::ProcessControlHandler(
    PrivilegedCommand handledCommand,
    std::shared_ptr<processes::ProcessSnapshotService> service)
    : handledCommand_(handledCommand)
    , service_(std::move(service)) {}

PrivilegedCommand ProcessControlHandler::supportedCommand() const noexcept {
    return handledCommand_;
}

Result<std::string> ProcessControlHandler::execute(const lcc::ipc::ValidatedCommand& command) {
    if (command.command != handledCommand_) {
        return Result<std::string>::err(Error{
            ErrorCode::IpcUnauthorizedCommand,
            "Command does not match ProcessControlHandler.",
            0,
            "Unexpected PrivilegedCommand"});
    }

    if (!service_) {
        return Result<std::string>::err(Error{
            ErrorCode::InternalError,
            "ProcessSnapshotService is not configured in helper.",
            0,
            "null ProcessSnapshotService"});
    }

    if (handledCommand_ == PrivilegedCommand::ProcessTerminateElevated) {
        const auto* params = std::get_if<lcc::ipc::ProcessTerminateElevatedParams>(&command.params);
        if (params == nullptr) {
            return Result<std::string>::err(Error{
                ErrorCode::InvalidArgument,
                "Invalid parameter variant for process.terminate_elevated.",
                0,
                "Expected ProcessTerminateElevatedParams"});
        }

        auto res = service_->terminateProcess(
            params->pid, params->creationTimeFileTime, params->gracefulFirst);
        if (!res.hasValue()) {
            return Result<std::string>::err(res.error());
        }

        nlohmann::json resp{
            {"pid", params->pid},
            {"action", "terminated"}
        };
        return Result<std::string>::ok(resp.dump());
    }

    if (handledCommand_ == PrivilegedCommand::ProcessSetPriorityElevated) {
        const auto* params = std::get_if<lcc::ipc::ProcessSetPriorityElevatedParams>(&command.params);
        if (params == nullptr) {
            return Result<std::string>::err(Error{
                ErrorCode::InvalidArgument,
                "Invalid parameter variant for process.set_priority_elevated.",
                0,
                "Expected ProcessSetPriorityElevatedParams"});
        }

        auto res = service_->setPriorityClass(
            params->pid, params->creationTimeFileTime, mapAllowedPriority(params->priority));
        if (!res.hasValue()) {
            return Result<std::string>::err(res.error());
        }

        nlohmann::json resp{
            {"pid", params->pid},
            {"action", "priority_updated"},
            {"priority", static_cast<int>(params->priority)}
        };
        return Result<std::string>::ok(resp.dump());
    }

    return Result<std::string>::err(Error{
        ErrorCode::IpcUnauthorizedCommand,
        "ProcessControlHandler does not handle this command.",
        0,
        "Unsupported command"});
}

} // namespace lcc::helper
