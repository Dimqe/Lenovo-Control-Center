#pragma once

#include "lcc/contracts/ProcessTypes.hpp"
#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <vector>

namespace lcc {

/// Platform adapter contract for process inspection and lifecycle control.
///
/// Threading & safety:
/// - All methods perform blocking OS calls and MUST NOT be called on the UI thread.
/// - terminateProcess() and setPriorityClass() MUST verify (pid, creationTimeFileTime)
///   and ProtectedProcessGuard before acting to prevent PID reuse races.
class IProcessAdapter {
public:
    virtual ~IProcessAdapter() = default;
    virtual Result<std::vector<ProcessInfo>> enumerateProcesses() = 0;
    virtual Result<void> terminateProcess(uint32_t pid, uint64_t creationTimeFileTime, bool gracefulFirst) = 0;
    virtual Result<void> setPriorityClass(uint32_t pid, uint64_t creationTimeFileTime, ProcessPriority priority) = 0;
};

} // namespace lcc
