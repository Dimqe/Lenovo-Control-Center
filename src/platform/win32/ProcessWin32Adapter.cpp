#include "ProcessWin32Adapter.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lcc::platform::win32 {

namespace {

[[nodiscard]] std::string wideToUtf8(const wchar_t* wstr, int len = -1) {
    if (wstr == nullptr || (len == 0) || (len < 0 && *wstr == L'\0')) {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, len, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    const size_t outLen = (len < 0) ? static_cast<size_t>(needed - 1) : static_cast<size_t>(needed);
    std::string out(outLen, '\0');
    (void)WideCharToMultiByte(CP_UTF8, 0, wstr, len, out.data(), needed, nullptr, nullptr);
    return out;
}

[[nodiscard]] uint64_t fileTimeToU64(const FILETIME& ft) noexcept {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32u) | static_cast<uint64_t>(ft.dwLowDateTime);
}

[[nodiscard]] ProcessPriority win32PriorityToEnum(DWORD cls) noexcept {
    switch (cls) {
        case IDLE_PRIORITY_CLASS: return ProcessPriority::Idle;
        case BELOW_NORMAL_PRIORITY_CLASS: return ProcessPriority::BelowNormal;
        case ABOVE_NORMAL_PRIORITY_CLASS: return ProcessPriority::AboveNormal;
        case HIGH_PRIORITY_CLASS: return ProcessPriority::High;
        case NORMAL_PRIORITY_CLASS:
        default:
            return ProcessPriority::Normal;
    }
}

[[nodiscard]] DWORD enumToWin32Priority(ProcessPriority p) noexcept {
    switch (p) {
        case ProcessPriority::Idle: return IDLE_PRIORITY_CLASS;
        case ProcessPriority::BelowNormal: return BELOW_NORMAL_PRIORITY_CLASS;
        case ProcessPriority::AboveNormal: return ABOVE_NORMAL_PRIORITY_CLASS;
        case ProcessPriority::High: return HIGH_PRIORITY_CLASS;
        case ProcessPriority::Normal:
        default:
            return NORMAL_PRIORITY_CLASS;
    }
}

[[nodiscard]] std::vector<uint8_t> queryCurrentUserSid() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return {};
    }
    DWORD size = 0;
    (void)GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<uint8_t> sidCopy;
    if (size > 0) {
        std::vector<uint8_t> buf(size);
        if (GetTokenInformation(token, TokenUser, buf.data(), size, &size)) {
            const auto* tu = reinterpret_cast<const TOKEN_USER*>(buf.data());
            if (tu->User.Sid != nullptr && IsValidSid(tu->User.Sid)) {
                const DWORD sidLen = GetLengthSid(tu->User.Sid);
                sidCopy.resize(sidLen);
                (void)CopySid(sidLen, sidCopy.data(), tu->User.Sid);
            }
        }
    }
    CloseHandle(token);
    return sidCopy;
}

struct HandleGuard {
    HANDLE h{nullptr};
    ~HandleGuard() {
        if (h != nullptr && h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
    }
};

} // namespace

struct ProcessWin32Adapter::Impl {
    struct PrevSample {
        uint64_t creationTime{0};
        uint64_t cpuTime100Ns{0};
        uint64_t readBytes{0};
        uint64_t writeBytes{0};
    };

    explicit Impl(processes::ProtectedProcessGuard g)
        : guard(std::move(g))
        , currentUserSid(queryCurrentUserSid()) {
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        logicalCpus = std::max<uint32_t>(1u, static_cast<uint32_t>(si.dwNumberOfProcessors));
    }

    processes::ProtectedProcessGuard guard;
    std::vector<uint8_t> currentUserSid;
    uint32_t logicalCpus{1};

    std::mutex deltaMutex;
    std::chrono::steady_clock::time_point lastSampleTime{};
    bool hasLastSample{false};
    std::unordered_map<uint32_t, PrevSample> prevSamples;
};

ProcessWin32Adapter::ProcessWin32Adapter(processes::ProtectedProcessGuard guard)
    : impl_(std::make_unique<Impl>(std::move(guard))) {}

ProcessWin32Adapter::~ProcessWin32Adapter() = default;

Result<std::vector<ProcessInfo>> ProcessWin32Adapter::enumerateProcesses() {
    HandleGuard snap{CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)};
    if (snap.h == INVALID_HANDLE_VALUE || snap.h == nullptr) {
        const DWORD err = GetLastError();
        return Result<std::vector<ProcessInfo>>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to capture process snapshot.",
            static_cast<uint32_t>(err),
            "CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS) failed"});
    }

    const auto now = std::chrono::steady_clock::now();
    double elapsedSec = 0.0;
    std::unordered_map<uint32_t, Impl::PrevSample> nextPrev;

    std::scoped_lock lock(impl_->deltaMutex);
    if (impl_->hasLastSample) {
        elapsedSec = std::chrono::duration<double>(now - impl_->lastSampleTime).count();
    }

    std::vector<ProcessInfo> result;
    result.reserve(320);

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(PROCESSENTRY32W);
    if (!Process32FirstW(snap.h, &entry)) {
        const DWORD err = GetLastError();
        return Result<std::vector<ProcessInfo>>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to enumerate first process.",
            static_cast<uint32_t>(err),
            "Process32FirstW failed"});
    }

    wchar_t pathBuf[1024]{};

    do {
        ProcessInfo info;
        info.pid = static_cast<uint32_t>(entry.th32ProcessID);
        info.parentPid = static_cast<uint32_t>(entry.th32ParentProcessID);
        info.name = wideToUtf8(entry.szExeFile);

        DWORD sessionId = 0;
        if (ProcessIdToSessionId(entry.th32ProcessID, &sessionId)) {
            info.sessionId = static_cast<uint32_t>(sessionId);
        }

        if (info.pid != 0 && info.pid != 4) {
            HandleGuard hProc{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID)};
            if (hProc.h != nullptr) {
                // Creation & CPU times
                FILETIME ftCreate{}, ftExit{}, ftKernel{}, ftUser{};
                uint64_t cpu100Ns = 0;
                if (GetProcessTimes(hProc.h, &ftCreate, &ftExit, &ftKernel, &ftUser)) {
                    info.creationTimeFileTime = fileTimeToU64(ftCreate);
                    cpu100Ns = fileTimeToU64(ftKernel) + fileTimeToU64(ftUser);
                }

                // Executable path
                DWORD pathLen = static_cast<DWORD>(std::size(pathBuf));
                if (QueryFullProcessImageNameW(hProc.h, 0, pathBuf, &pathLen)) {
                    info.executablePath = wideToUtf8(pathBuf, static_cast<int>(pathLen));
                }

                // Private working set / memory
                PROCESS_MEMORY_COUNTERS_EX pmc{};
                pmc.cb = sizeof(pmc);
                if (K32GetProcessMemoryInfo(hProc.h, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
                    info.privateWorkingSetBytes = static_cast<uint64_t>(
                        pmc.PrivateUsage > 0 ? pmc.PrivateUsage : pmc.WorkingSetSize);
                }

                // I/O counters
                IO_COUNTERS io{};
                uint64_t readTotal = 0;
                uint64_t writeTotal = 0;
                if (GetProcessIoCounters(hProc.h, &io)) {
                    readTotal = static_cast<uint64_t>(io.ReadTransferCount);
                    writeTotal = static_cast<uint64_t>(io.WriteTransferCount);
                }

                // Priority class
                const DWORD prio = GetPriorityClass(hProc.h);
                if (prio != 0) {
                    info.priority = win32PriorityToEnum(prio);
                }

                // OS Critical process flag
                BOOL isCritical = FALSE;
                if (IsProcessCritical(hProc.h, &isCritical) && isCritical) {
                    info.isProtectedCritical = true;
                }

                // Token owner & elevation
                HANDLE hToken = nullptr;
                if (OpenProcessToken(hProc.h, TOKEN_QUERY, &hToken)) {
                    HandleGuard tokGuard{hToken};
                    TOKEN_ELEVATION elev{};
                    DWORD elevLen = sizeof(elev);
                    if (GetTokenInformation(hToken, TokenElevation, &elev, sizeof(elev), &elevLen)) {
                        info.elevated = (elev.TokenIsElevated != 0);
                    }
                    if (!impl_->currentUserSid.empty()) {
                        DWORD userSize = 0;
                        (void)GetTokenInformation(hToken, TokenUser, nullptr, 0, &userSize);
                        if (userSize > 0 && userSize <= 512) {
                            uint8_t userBuf[512]{};
                            if (GetTokenInformation(hToken, TokenUser, userBuf, userSize, &userSize)) {
                                const auto* tu = reinterpret_cast<const TOKEN_USER*>(userBuf);
                                if (tu->User.Sid != nullptr
                                    && EqualSid(tu->User.Sid, const_cast<uint8_t*>(impl_->currentUserSid.data()))) {
                                    info.ownedByCurrentUser = true;
                                }
                            }
                        }
                    }
                }

                // Delta CPU % and Disk I/O bytes/s
                if (elapsedSec > 0.05) {
                    const auto prevIt = impl_->prevSamples.find(info.pid);
                    if (prevIt != impl_->prevSamples.end()
                        && prevIt->second.creationTime == info.creationTimeFileTime) {
                        if (cpu100Ns >= prevIt->second.cpuTime100Ns) {
                            const double cpuSec = static_cast<double>(cpu100Ns - prevIt->second.cpuTime100Ns) * 1e-7;
                            info.cpuPercent = std::clamp(
                                (cpuSec / (elapsedSec * static_cast<double>(impl_->logicalCpus))) * 100.0,
                                0.0,
                                100.0);
                        }
                        if (readTotal >= prevIt->second.readBytes) {
                            info.diskReadBytesPerSec = static_cast<uint64_t>(
                                static_cast<double>(readTotal - prevIt->second.readBytes) / elapsedSec);
                        }
                        if (writeTotal >= prevIt->second.writeBytes) {
                            info.diskWriteBytesPerSec = static_cast<uint64_t>(
                                static_cast<double>(writeTotal - prevIt->second.writeBytes) / elapsedSec);
                        }
                    }
                }

                nextPrev[info.pid] = Impl::PrevSample{
                    info.creationTimeFileTime, cpu100Ns, readTotal, writeTotal};
            }
        }

        info.isProtectedCritical = impl_->guard.isProtected(info);
        result.push_back(std::move(info));
    } while (Process32NextW(snap.h, &entry));

    impl_->prevSamples = std::move(nextPrev);
    impl_->lastSampleTime = now;
    impl_->hasLastSample = true;

    return Result<std::vector<ProcessInfo>>::ok(std::move(result));
}

Result<void> ProcessWin32Adapter::terminateProcess(
    uint32_t pid,
    uint64_t creationTimeFileTime,
    bool /*gracefulFirst*/) {
    if (pid == 0 || creationTimeFileTime == 0) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument, "Invalid PID or creation time.", 0, "terminateProcess"});
    }

    HandleGuard hProc{OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)};
    if (hProc.h == nullptr) {
        const DWORD err = GetLastError();
        return Result<void>::err(Error{
            (err == ERROR_ACCESS_DENIED) ? ErrorCode::ElevationRequired : ErrorCode::NotFound,
            (err == ERROR_ACCESS_DENIED)
                ? "Insufficient privileges to terminate target process."
                : "Target process could not be opened.",
            static_cast<uint32_t>(err),
            "OpenProcess(PROCESS_TERMINATE) failed"});
    }

    FILETIME ftCreate{}, ftExit{}, ftKernel{}, ftUser{};
    if (!GetProcessTimes(hProc.h, &ftCreate, &ftExit, &ftKernel, &ftUser)
        || fileTimeToU64(ftCreate) != creationTimeFileTime) {
        return Result<void>::err(Error{
            ErrorCode::StaleTarget,
            "Target process identity changed (PID reuse prevented).",
            0,
            "CreationTime mismatch on opened handle"});
    }

    BOOL isCritical = FALSE;
    (void)IsProcessCritical(hProc.h, &isCritical);
    wchar_t pathBuf[1024]{};
    DWORD pathLen = static_cast<DWORD>(std::size(pathBuf));
    std::string imageName;
    if (QueryFullProcessImageNameW(hProc.h, 0, pathBuf, &pathLen)) {
        imageName = wideToUtf8(pathBuf, static_cast<int>(pathLen));
    }

    if (impl_->guard.isProtectedByIdentity(pid, imageName, isCritical != FALSE)) {
        return Result<void>::err(Error{
            ErrorCode::ProtectedTarget,
            "Termination blocked: target is a protected critical process.",
            0,
            "ProtectedProcessGuard blocked TerminateProcess"});
    }

    if (!TerminateProcess(hProc.h, 1)) {
        const DWORD err = GetLastError();
        return Result<void>::err(Error{
            (err == ERROR_ACCESS_DENIED) ? ErrorCode::AccessDenied : ErrorCode::SystemApiFailed,
            "TerminateProcess failed.",
            static_cast<uint32_t>(err),
            "Win32 TerminateProcess failed"});
    }

    return Result<void>::ok();
}

Result<void> ProcessWin32Adapter::setPriorityClass(
    uint32_t pid,
    uint64_t creationTimeFileTime,
    ProcessPriority priority) {
    if (pid == 0 || creationTimeFileTime == 0) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument, "Invalid PID or creation time.", 0, "setPriorityClass"});
    }

    HandleGuard hProc{OpenProcess(PROCESS_SET_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)};
    if (hProc.h == nullptr) {
        const DWORD err = GetLastError();
        return Result<void>::err(Error{
            (err == ERROR_ACCESS_DENIED) ? ErrorCode::ElevationRequired : ErrorCode::NotFound,
            (err == ERROR_ACCESS_DENIED)
                ? "Insufficient privileges to change process priority."
                : "Target process could not be opened.",
            static_cast<uint32_t>(err),
            "OpenProcess(PROCESS_SET_INFORMATION) failed"});
    }

    FILETIME ftCreate{}, ftExit{}, ftKernel{}, ftUser{};
    if (!GetProcessTimes(hProc.h, &ftCreate, &ftExit, &ftKernel, &ftUser)
        || fileTimeToU64(ftCreate) != creationTimeFileTime) {
        return Result<void>::err(Error{
            ErrorCode::StaleTarget,
            "Target process identity changed (PID reuse prevented).",
            0,
            "CreationTime mismatch on opened handle"});
    }

    BOOL isCritical = FALSE;
    (void)IsProcessCritical(hProc.h, &isCritical);
    wchar_t pathBuf[1024]{};
    DWORD pathLen = static_cast<DWORD>(std::size(pathBuf));
    std::string imageName;
    if (QueryFullProcessImageNameW(hProc.h, 0, pathBuf, &pathLen)) {
        imageName = wideToUtf8(pathBuf, static_cast<int>(pathLen));
    }

    if (impl_->guard.isProtectedByIdentity(pid, imageName, isCritical != FALSE)) {
        return Result<void>::err(Error{
            ErrorCode::ProtectedTarget,
            "Priority change blocked: target is a protected critical process.",
            0,
            "ProtectedProcessGuard blocked SetPriorityClass"});
    }

    if (!SetPriorityClass(hProc.h, enumToWin32Priority(priority))) {
        const DWORD err = GetLastError();
        return Result<void>::err(Error{
            (err == ERROR_ACCESS_DENIED) ? ErrorCode::AccessDenied : ErrorCode::SystemApiFailed,
            "SetPriorityClass failed.",
            static_cast<uint32_t>(err),
            "Win32 SetPriorityClass failed"});
    }

    return Result<void>::ok();
}

} // namespace lcc::platform::win32
