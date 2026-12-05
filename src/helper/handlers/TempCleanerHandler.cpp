#include "TempCleanerHandler.hpp"

#include <nlohmann/json.hpp>

#include <stop_token>
#include <variant>

namespace lcc::helper {

namespace {

using json = nlohmann::json;

} // namespace

TempCleanerHandler::TempCleanerHandler(std::shared_ptr<optimizer::ITempCleanerAdapter> adapter)
    : adapter_(std::move(adapter)) {}

PrivilegedCommand TempCleanerHandler::supportedCommand() const noexcept {
    return PrivilegedCommand::CleanerPurgeWindowsTemp;
}

Result<std::string> TempCleanerHandler::execute(const lcc::ipc::ValidatedCommand& command) {
    if (!adapter_) {
        return Result<std::string>::err(Error{
            ErrorCode::InvalidArgument,
            "Helper temp cleaner adapter is not configured",
            0,
            "helper.cleaner.adapter"});
    }
    if (command.command != PrivilegedCommand::CleanerPurgeWindowsTemp) {
        return Result<std::string>::err(Error{
            ErrorCode::IpcUnauthorizedCommand,
            "Unexpected command routed to TempCleanerHandler",
            0,
            "helper.cleaner.command"});
    }

    const auto* params = std::get_if<ipc::CleanerPurgeWindowsTempParams>(&command.params);
    if (params == nullptr) {
        return Result<std::string>::err(Error{
            ErrorCode::InvalidArgument,
            "Malformed CleanerPurgeWindowsTemp parameters",
            0,
            "helper.cleaner.params"});
    }

    // Independent Helper-side age range validation (never trust UI)
    if (params->minAgeHours < optimizer::CleanerService::kMinAgeHoursFloor
        || params->minAgeHours > optimizer::CleanerService::kMaxAgeHoursCeiling) {
        return Result<std::string>::err(Error{
            ErrorCode::InvalidArgument,
            "minAgeHours must be between 24 and 8760",
            0,
            "helper.cleaner.age_range"});
    }

    // Adapter computes canonical %SystemRoot%\Temp internally; arbitrary paths are impossible.
    auto res = adapter_->purgeWindowsTemp(params->minAgeHours, params->dryRun, std::stop_token{});
    if (!res.hasValue()) {
        return Result<std::string>::err(res.error());
    }

    const auto& r = res.value();
    json payload;
    payload["ok"] = true;
    payload["dryRun"] = r.dryRun;
    payload["candidateCount"] = r.candidateCount;
    payload["candidateBytes"] = r.candidateBytes;
    payload["deletedCount"] = r.deletedCount;
    payload["deletedBytes"] = r.deletedBytes;
    payload["lockedSkippedCount"] = r.lockedSkippedCount;
    payload["skippedReparseCount"] = r.skippedReparseCount;
    payload["skippedRecentCount"] = r.skippedRecentCount;
    payload["partialSuccess"] = r.partialSuccess;
    return Result<std::string>::ok(payload.dump());
}

} // namespace lcc::helper
