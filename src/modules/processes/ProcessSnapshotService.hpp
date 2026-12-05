#pragma once

#include "ProtectedProcessGuard.hpp"
#include "lcc/contracts/IProcessAdapter.hpp"
#include "lcc/contracts/ProcessTypes.hpp"
#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace lcc::processes {

struct TrustLookupResult {
    SignatureStatus status{SignatureStatus::Unknown};
    std::string publisher;
};

/// Layer 3 process snapshot & safe lifecycle coordinator.
/// Enriches snapshots with ProtectedProcessGuard and non-blocking TrustVerifierCache
/// lookups, and enforces (PID + CreationTime) + critical-process protection before
/// delegating mutations to IProcessAdapter.
class ProcessSnapshotService final {
public:
    using TrustLookupFn = std::function<TrustLookupResult(const std::string& executablePath)>;

    ProcessSnapshotService(
        std::shared_ptr<IProcessAdapter> adapter,
        ProtectedProcessGuard guard,
        TrustLookupFn trustLookup = {});

    [[nodiscard]] Result<std::vector<ProcessInfo>> captureSnapshot() const;

    [[nodiscard]] Result<void> terminateProcess(
        uint32_t pid,
        uint64_t creationTimeFileTime,
        bool gracefulFirst);

    [[nodiscard]] Result<void> setPriorityClass(
        uint32_t pid,
        uint64_t creationTimeFileTime,
        ProcessPriority priority);

    [[nodiscard]] const ProtectedProcessGuard& guard() const noexcept { return guard_; }

private:
    [[nodiscard]] Result<ProcessInfo> findLiveProcess(uint32_t pid) const;

    std::shared_ptr<IProcessAdapter> adapter_;
    ProtectedProcessGuard guard_;
    TrustLookupFn trustLookup_;
};

} // namespace lcc::processes
