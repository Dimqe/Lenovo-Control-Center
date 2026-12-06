#include "PresentMonWin32Adapter.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace lcc::platform::win32 {

namespace {

int64_t steadyNowNs() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

int64_t utcNowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

bool checkWellKnownSidMembership(WELL_KNOWN_SID_TYPE sidType) noexcept {
    BYTE sidBuffer[SECURITY_MAX_SID_SIZE]{};
    DWORD sidSize = sizeof(sidBuffer);
    if (::CreateWellKnownSid(sidType, nullptr, sidBuffer, &sidSize) == FALSE) {
        return false;
    }
    BOOL isMember = FALSE;
    if (::CheckTokenMembership(nullptr, sidBuffer, &isMember) == FALSE) {
        return false;
    }
    return isMember != FALSE;
}

bool querySingleServiceRunning(SC_HANDLE scm, const wchar_t* serviceName) noexcept {
    SC_HANDLE svc = ::OpenServiceW(scm, serviceName, SERVICE_QUERY_STATUS);
    if (!svc) {
        return false;
    }
    SERVICE_STATUS_PROCESS status{};
    DWORD bytesNeeded = 0;
    const BOOL ok = ::QueryServiceStatusEx(
        svc,
        SC_STATUS_PROCESS_INFO,
        reinterpret_cast<LPBYTE>(&status),
        sizeof(status),
        &bytesNeeded);
    ::CloseServiceHandle(svc);
    return ok != FALSE && status.dwCurrentState == SERVICE_RUNNING;
}

/// Fallback no-data poll trampoline when `PresentMonAPI2.dll` is loaded from disk
/// without a separate frame-poll shim (dynamic query metrics are resolved cleanly without
/// requiring bundled PresentMon SDK headers).
PmStatus __cdecl defaultNoDataPollShim(
    PmSessionHandle /*handle*/,
    uint32_t /*pid*/,
    PmFrameRecord* /*outFrames*/,
    uint32_t /*maxFrames*/,
    uint32_t* outCount) {
    if (outCount != nullptr) {
        *outCount = 0u;
    }
    return PmStatus::NoData;
}

std::vector<std::filesystem::path> trustedPresentMonDllCandidates() {
    std::vector<std::filesystem::path> paths;
    wchar_t* progFiles = nullptr;
    size_t len = 0;
    if (_wdupenv_s(&progFiles, &len, L"ProgramFiles") == 0 && progFiles != nullptr) {
        const std::filesystem::path base(progFiles);
        std::free(progFiles);
        paths.push_back(base / L"Intel" / L"PresentMon" / L"PresentMonAPI2.dll");
        paths.push_back(base / L"Intel" / L"PresentMon" / L"PresentMonService" / L"PresentMonAPI2.dll");
    }
    return paths;
}

HMODULE loadTrustedPresentMonDll() noexcept {
    // 1. System32 only (never untrusted current working directory)
    if (HMODULE mod = ::LoadLibraryExW(L"PresentMonAPI2.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        mod != nullptr) {
        return mod;
    }

    // 2. Trusted absolute Intel PresentMon installation paths under %ProgramFiles%
    for (const auto& candidate : trustedPresentMonDllCandidates()) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(candidate, ec)) {
            continue;
        }
        if (HMODULE mod = ::LoadLibraryExW(
                candidate.c_str(),
                nullptr,
                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
            mod != nullptr) {
            return mod;
        }
    }
    return nullptr;
}

Error mapPmStatusError(PmStatus status, std::string_view context) {
    switch (status) {
        case PmStatus::InsufficientPrivileges:
            return Error{
                .code = ErrorCode::AccessDenied,
                .message = "PresentMon ETW access denied (user must belong to Performance Log Users).",
                .win32Error = static_cast<uint32_t>(status),
                .context = std::string(context),
            };
        case PmStatus::ServiceNotRunning:
        case PmStatus::MiddlewareMissing:
        case PmStatus::MiddlewareMissingEndpoint:
            return Error{
                .code = ErrorCode::NotFound,
                .message = "Intel PresentMon Service is not running.",
                .win32Error = static_cast<uint32_t>(status),
                .context = std::string(context),
            };
        case PmStatus::InvalidPid:
        case PmStatus::BadArgument:
            return Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Invalid PID or argument passed to PresentMon API.",
                .win32Error = static_cast<uint32_t>(status),
                .context = std::string(context),
            };
        default:
            return Error{
                .code = ErrorCode::SystemApiFailed,
                .message = "PresentMon API call failed with status " + std::to_string(static_cast<int32_t>(status)),
                .win32Error = static_cast<uint32_t>(status),
                .context = std::string(context),
            };
    }
}

} // namespace

bool PresentMonWin32Adapter::querySystemPerfLogUsersMembership() noexcept {
    // WinBuiltinPerfLoggingUsersSid == S-1-5-32-559 ("Performance Log Users")
    if (checkWellKnownSidMembership(WinBuiltinPerfLoggingUsersSid)) {
        return true;
    }
    // Administrators also hold ETW trace permissions when elevated
    return checkWellKnownSidMembership(WinBuiltinAdministratorsSid);
}

bool PresentMonWin32Adapter::querySystemPresentMonServiceRunning() noexcept {
    SC_HANDLE scm = ::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
        return false;
    }
    const bool running =
        querySingleServiceRunning(scm, L"Intel PresentMon Service") ||
        querySingleServiceRunning(scm, L"PresentMonService");
    ::CloseServiceHandle(scm);
    return running;
}

PresentMonWin32Adapter::PresentMonWin32Adapter(PresentMonEnvironmentHooks hooks)
    : hooks_(std::move(hooks)) {}

PresentMonWin32Adapter::~PresentMonWin32Adapter() {
    shutdown();
}

bool PresentMonWin32Adapter::ensureApiLoadedLocked() const {
    if (api_.has_value()) {
        return api_->isValid();
    }
    if (loadAttempted_) {
        return false;
    }
    loadAttempted_ = true;

    if (hooks_.loadApiTable) {
        auto injected = hooks_.loadApiTable();
        if (injected.has_value() && injected->isValid()) {
            api_ = std::move(injected);
            return true;
        }
        return false;
    }

    HMODULE mod = loadTrustedPresentMonDll();
    if (!mod) {
        return false;
    }

    PresentMonApiTable table;
    table.pmOpenSession = reinterpret_cast<PresentMonApiTable::PmOpenSessionFn>(
        ::GetProcAddress(mod, "pmOpenSession"));
    table.pmCloseSession = reinterpret_cast<PresentMonApiTable::PmCloseSessionFn>(
        ::GetProcAddress(mod, "pmCloseSession"));
    table.pmStartTrackingProcess = reinterpret_cast<PresentMonApiTable::PmStartTrackingProcessFn>(
        ::GetProcAddress(mod, "pmStartTrackingProcess"));
    table.pmStopTrackingProcess = reinterpret_cast<PresentMonApiTable::PmStopTrackingProcessFn>(
        ::GetProcAddress(mod, "pmStopTrackingProcess"));
    table.pmPollFrameMetrics = &defaultNoDataPollShim;

    if (!table.isValid()) {
        ::FreeLibrary(mod);
        return false;
    }

    nativeDllModule_ = static_cast<void*>(mod);
    api_ = table;
    return true;
}

gaming::PresentMonStatus PresentMonWin32Adapter::probeLocked() const {
    gaming::PresentMonStatus st;
    st.dllLoaded = ensureApiLoadedLocked();
    st.serviceRunning = hooks_.checkServiceRunning
        ? hooks_.checkServiceRunning()
        : querySystemPresentMonServiceRunning();
    st.hasPerfLogUsersPrivilege = hooks_.checkPerfLogUsersPrivilege
        ? hooks_.checkPerfLogUsersPrivilege()
        : querySystemPerfLogUsersMembership();

    if (!st.dllLoaded) {
        st.availability = gaming::PresentMonAvailability::DllMissing;
        st.detail = "PresentMonAPI2.dll not found in System32 or Intel PresentMon directory.";
        return st;
    }

    if (!st.serviceRunning) {
        st.availability = gaming::PresentMonAvailability::ServiceNotRunning;
        st.detail = "Intel PresentMon Service is not installed or not running.";
        return st;
    }

    if (!st.hasPerfLogUsersPrivilege) {
        st.availability = gaming::PresentMonAvailability::AccessDenied;
        st.detail = "User is not a member of 'Performance Log Users' (S-1-5-32-559).";
        return st;
    }

    st.availability = gaming::PresentMonAvailability::Available;
    st.detail = "PresentMonAPI2 ready.";
    return st;
}

gaming::PresentMonStatus PresentMonWin32Adapter::probeAvailability() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return probeLocked();
}

Result<void> PresentMonWin32Adapter::ensureSessionOpenLocked() {
    const auto st = probeLocked();
    if (st.availability != gaming::PresentMonAvailability::Available) {
        const ErrorCode ec = (st.availability == gaming::PresentMonAvailability::AccessDenied)
            ? ErrorCode::AccessDenied
            : ErrorCode::NotFound;
        return Result<void>::err(Error{
            .code = ec,
            .message = st.detail,
            .win32Error = 0,
            .context = "PresentMonWin32Adapter::ensureSessionOpenLocked",
        });
    }

    if (session_ != nullptr) {
        return Result<void>::ok();
    }

    PmSessionHandle handle = nullptr;
    const PmStatus rc = api_->pmOpenSession(&handle);
    if (rc != PmStatus::Success || handle == nullptr) {
        return Result<void>::err(mapPmStatusError(
            rc == PmStatus::Success ? PmStatus::Failure : rc,
            "PresentMonWin32Adapter::pmOpenSession"));
    }

    session_ = handle;
    return Result<void>::ok();
}

Result<void> PresentMonWin32Adapter::startTrackingProcess(uint32_t pid) {
    if (pid == 0u) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Cannot track PID 0 in PresentMon.",
            .win32Error = 0,
            .context = "PresentMonWin32Adapter::startTrackingProcess",
        });
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (auto openRes = ensureSessionOpenLocked(); !openRes) {
        return openRes;
    }

    if (trackedPids_.contains(pid)) {
        return Result<void>::ok();
    }

    const PmStatus rc = api_->pmStartTrackingProcess(session_, pid);
    if (rc != PmStatus::Success && rc != PmStatus::StreamAlreadyExists) {
        return Result<void>::err(mapPmStatusError(rc, "PresentMonWin32Adapter::pmStartTrackingProcess"));
    }

    trackedPids_.insert(pid);
    return Result<void>::ok();
}

Result<std::vector<gaming::PresentMonFrameMetrics>> PresentMonWin32Adapter::pollFrameMetrics(uint32_t pid) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!api_.has_value() || session_ == nullptr || !trackedPids_.contains(pid)) {
        return Result<std::vector<gaming::PresentMonFrameMetrics>>::ok({});
    }

    constexpr uint32_t kMaxBatch = 256u;
    std::array<PmFrameRecord, kMaxBatch> buffer{};
    uint32_t count = 0u;

    const PmStatus rc = api_->pmPollFrameMetrics(session_, pid, buffer.data(), kMaxBatch, &count);
    if (rc == PmStatus::NoData) {
        return Result<std::vector<gaming::PresentMonFrameMetrics>>::ok({});
    }
    if (rc != PmStatus::Success) {
        if (rc == PmStatus::ServiceNotRunning || rc == PmStatus::SessionNotOpen) {
            closeSessionAndUnloadLocked();
        }
        return Result<std::vector<gaming::PresentMonFrameMetrics>>::err(
            mapPmStatusError(rc, "PresentMonWin32Adapter::pmPollFrameMetrics"));
    }

    const uint32_t clampedCount = (count > kMaxBatch) ? kMaxBatch : count;
    const int64_t fallbackMono = steadyNowNs();
    const int64_t fallbackUtc = utcNowMs();

    std::vector<gaming::PresentMonFrameMetrics> out;
    out.reserve(clampedCount);
    for (uint32_t i = 0u; i < clampedCount; ++i) {
        const auto& rec = buffer[i];
        const bool hasFt = std::isfinite(rec.frametimeMs) && rec.frametimeMs > 0.0;
        const bool hasFps = std::isfinite(rec.fps) && rec.fps > 0.0;
        if (!hasFt && !hasFps) {
            continue;
        }
        gaming::PresentMonFrameMetrics m;
        m.targetPid = pid;
        m.frametimeMs = hasFt ? rec.frametimeMs : (1000.0 / rec.fps);
        m.fps = hasFps ? rec.fps : (1000.0 / rec.frametimeMs);
        m.cpuBusyMs = rec.cpuBusyMs;
        m.gpuBusyMs = rec.gpuBusyMs;
        m.monotonicTimestampNs = (rec.monotonicTimestampNs > 0) ? rec.monotonicTimestampNs : fallbackMono;
        m.utcTimestampMs = (rec.utcTimestampMs > 0) ? rec.utcTimestampMs : fallbackUtc;
        m.valid = true;
        out.push_back(std::move(m));
    }

    return Result<std::vector<gaming::PresentMonFrameMetrics>>::ok(std::move(out));
}

void PresentMonWin32Adapter::stopTrackingProcess(uint32_t pid) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (trackedPids_.erase(pid) > 0u && api_.has_value() && session_ != nullptr) {
        (void)api_->pmStopTrackingProcess(session_, pid);
    }
}

void PresentMonWin32Adapter::closeSessionAndUnloadLocked() noexcept {
    if (api_.has_value() && session_ != nullptr) {
        for (uint32_t pid : trackedPids_) {
            (void)api_->pmStopTrackingProcess(session_, pid);
        }
        (void)api_->pmCloseSession(session_);
    }
    trackedPids_.clear();
    session_ = nullptr;
    api_.reset();
    loadAttempted_ = false;

    if (hooks_.unloadApiTable) {
        hooks_.unloadApiTable();
    }
    if (nativeDllModule_ != nullptr) {
        ::FreeLibrary(static_cast<HMODULE>(nativeDllModule_));
        nativeDllModule_ = nullptr;
    }
}

void PresentMonWin32Adapter::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    closeSessionAndUnloadLocked();
}

} // namespace lcc::platform::win32
