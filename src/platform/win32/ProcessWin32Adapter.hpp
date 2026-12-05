#pragma once

#include "ProtectedProcessGuard.hpp"
#include "lcc/contracts/IProcessAdapter.hpp"

#include <memory>

namespace lcc::platform::win32 {

/// Win32 Standard-User process enumerator & guarded process controller.
/// Uses CreateToolhelp32Snapshot + OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION)
/// for fast (< 25 ms) snapshots, CPU/IO deltas, IsProcessCritical, and strict
/// (PID + CreationTime) verification prior to terminate/priority mutations.
class ProcessWin32Adapter final : public IProcessAdapter {
public:
    explicit ProcessWin32Adapter(
        processes::ProtectedProcessGuard guard = processes::ProtectedProcessGuard(0));
    ~ProcessWin32Adapter() override;

    ProcessWin32Adapter(const ProcessWin32Adapter&) = delete;
    ProcessWin32Adapter& operator=(const ProcessWin32Adapter&) = delete;

    // IProcessAdapter
    Result<std::vector<ProcessInfo>> enumerateProcesses() override;
    Result<void> terminateProcess(
        uint32_t pid,
        uint64_t creationTimeFileTime,
        bool gracefulFirst) override;
    Result<void> setPriorityClass(
        uint32_t pid,
        uint64_t creationTimeFileTime,
        ProcessPriority priority) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lcc::platform::win32
