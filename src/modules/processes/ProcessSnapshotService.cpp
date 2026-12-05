#include "ProcessSnapshotService.hpp"

#include <utility>

namespace lcc::processes {

ProcessSnapshotService::ProcessSnapshotService(
    std::shared_ptr<IProcessAdapter> adapter,
    ProtectedProcessGuard guard,
    TrustLookupFn trustLookup)
    : adapter_(std::move(adapter))
    , guard_(std::move(guard))
    , trustLookup_(std::move(trustLookup)) {}

Result<std::vector<ProcessInfo>> ProcessSnapshotService::captureSnapshot() const {
    if (!adapter_) {
        return Result<std::vector<ProcessInfo>>::err(Error{
            ErrorCode::InternalError,
            "Process adapter is not configured.",
            0,
            "ProcessSnapshotService::adapter_ is null"});
    }

    auto res = adapter_->enumerateProcesses();
    if (!res.hasValue()) {
        return res;
    }

    auto list = std::move(res).value();
    for (auto& proc : list) {
        proc.isProtectedCritical = guard_.isProtected(proc);
        if (trustLookup_ && !proc.executablePath.empty()) {
            const auto trust = trustLookup_(proc.executablePath);
            proc.signature = trust.status;
            if (!trust.publisher.empty()) {
                proc.publisher = trust.publisher;
            }
        }
    }

    return Result<std::vector<ProcessInfo>>::ok(std::move(list));
}

Result<ProcessInfo> ProcessSnapshotService::findLiveProcess(uint32_t pid) const {
    auto snapRes = adapter_->enumerateProcesses();
    if (!snapRes.hasValue()) {
        return Result<ProcessInfo>::err(snapRes.error());
    }
    for (auto& proc : snapRes.value()) {
        if (proc.pid == pid) {
            proc.isProtectedCritical = guard_.isProtected(proc);
            return Result<ProcessInfo>::ok(std::move(proc));
        }
    }
    return Result<ProcessInfo>::err(Error{
        ErrorCode::NotFound,
        "Target process no longer exists.",
        0,
        "Process not found in live snapshot"});
}

Result<void> ProcessSnapshotService::terminateProcess(
    uint32_t pid,
    uint64_t creationTimeFileTime,
    bool gracefulFirst) {
    if (!adapter_) {
        return Result<void>::err(Error{
            ErrorCode::InternalError, "Process adapter is null.", 0, "null adapter"});
    }

    auto liveRes = findLiveProcess(pid);
    if (!liveRes.hasValue()) {
        return Result<void>::err(liveRes.error());
    }

    auto validRes = guard_.validateMutationTarget(liveRes.value(), pid, creationTimeFileTime);
    if (!validRes.hasValue()) {
        return validRes;
    }

    return adapter_->terminateProcess(pid, creationTimeFileTime, gracefulFirst);
}

Result<void> ProcessSnapshotService::setPriorityClass(
    uint32_t pid,
    uint64_t creationTimeFileTime,
    ProcessPriority priority) {
    if (!adapter_) {
        return Result<void>::err(Error{
            ErrorCode::InternalError, "Process adapter is null.", 0, "null adapter"});
    }

    auto liveRes = findLiveProcess(pid);
    if (!liveRes.hasValue()) {
        return Result<void>::err(liveRes.error());
    }

    auto validRes = guard_.validateMutationTarget(liveRes.value(), pid, creationTimeFileTime);
    if (!validRes.hasValue()) {
        return validRes;
    }

    return adapter_->setPriorityClass(pid, creationTimeFileTime, priority);
}

} // namespace lcc::processes
