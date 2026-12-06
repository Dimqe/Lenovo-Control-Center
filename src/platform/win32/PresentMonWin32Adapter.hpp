#pragma once

#include "PresentMonProvider.hpp"

#include <cstdint>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <unordered_set>

namespace lcc::platform::win32 {

/// Clean-room C ABI status codes compatible with Intel `PresentMonAPI2.dll` (RS-02).
enum class PmStatus : int32_t {
    Success = 0,
    BadArgument = 1,
    BadHandle = 2,
    ServiceError = 3,
    InvalidEtlFile = 4,
    DataLoss = 5,
    NoData = 6,
    InvalidPid = 7,
    StreamAlreadyExists = 8,
    UnableToCreateNsm = 9,
    InvalidAdapterId = 10,
    OutOfRange = 11,
    InsufficientBuffer = 12,
    PipeError = 13,
    SessionNotOpen = 14,
    MiddlewareMissingPath = 15,
    MiddlewareMissingEndpoint = 16,
    MiddlewareVersionMismatch = 17,
    MiddlewareInvalidData = 18,
    MiddlewareServiceMismatch = 19,
    MiddlewareMissing = 20,
    InsufficientPrivileges = 21,
    ServiceNotRunning = 22,
    Failure = 100
};

using PmSessionHandle = void*;

/// Clean-room POD frame record returned by the mockable / dynamically resolved PresentMon poll hook.
struct PmFrameRecord {
    double fps{std::numeric_limits<double>::quiet_NaN()};
    double frametimeMs{std::numeric_limits<double>::quiet_NaN()};
    double cpuBusyMs{std::numeric_limits<double>::quiet_NaN()};
    double gpuBusyMs{std::numeric_limits<double>::quiet_NaN()};
    int64_t monotonicTimestampNs{0};
    int64_t utcTimestampMs{0};
};

/// Mockable clean-room C ABI function table for `PresentMonAPI2.dll` (RS-02).
/// Zero SDK headers or binaries are bundled in the repository.
struct PresentMonApiTable {
    using PmOpenSessionFn = PmStatus(__cdecl*)(PmSessionHandle* outHandle);
    using PmCloseSessionFn = PmStatus(__cdecl*)(PmSessionHandle handle);
    using PmStartTrackingProcessFn = PmStatus(__cdecl*)(PmSessionHandle handle, uint32_t pid);
    using PmStopTrackingProcessFn = PmStatus(__cdecl*)(PmSessionHandle handle, uint32_t pid);
    using PmPollFrameMetricsFn = PmStatus(__cdecl*)(
        PmSessionHandle handle,
        uint32_t pid,
        PmFrameRecord* outFrames,
        uint32_t maxFrames,
        uint32_t* outCount);

    PmOpenSessionFn pmOpenSession{nullptr};
    PmCloseSessionFn pmCloseSession{nullptr};
    PmStartTrackingProcessFn pmStartTrackingProcess{nullptr};
    PmStopTrackingProcessFn pmStopTrackingProcess{nullptr};
    PmPollFrameMetricsFn pmPollFrameMetrics{nullptr};

    [[nodiscard]] bool isValid() const noexcept {
        return pmOpenSession != nullptr &&
               pmCloseSession != nullptr &&
               pmStartTrackingProcess != nullptr &&
               pmStopTrackingProcess != nullptr &&
               pmPollFrameMetrics != nullptr;
    }
};

/// Injectable environment hooks allowing deterministic unit tests of every PresentMon
/// scenario (missing DLL, service stopped, missing Performance Log Users, live frames,
/// clean shutdown) without requiring Intel PresentMon to be installed.
struct PresentMonEnvironmentHooks {
    std::function<bool()> checkPerfLogUsersPrivilege;
    std::function<bool()> checkServiceRunning;
    std::function<std::optional<PresentMonApiTable>()> loadApiTable;
    std::function<void()> unloadApiTable;
};

/// Layer 4 Optional Intel PresentMon Win32 Adapter (`PresentMonAPI2.dll` clean-room C ABI).
///
/// Guarantees (RS-02 VERIFIED DECIDED):
/// - Dynamically loads `PresentMonAPI2.dll` strictly from System32 or trusted
///   `%ProgramFiles%\Intel\PresentMon\` absolute paths (never CWD).
/// - Checks `Performance Log Users` (`WinBuiltinPerfLoggingUsersSid` / `S-1-5-32-559`)
///   and `Intel PresentMon Service` status under `asInvoker` (zero UAC).
/// - Cleanly degrades to `Unavailable` when DLL, service, or ETW permissions are missing.
/// - Public header contains zero `<windows.h>`.
class PresentMonWin32Adapter final : public gaming::IPresentMonAdapter {
public:
    explicit PresentMonWin32Adapter(PresentMonEnvironmentHooks hooks = {});
    ~PresentMonWin32Adapter() override;

    PresentMonWin32Adapter(const PresentMonWin32Adapter&) = delete;
    PresentMonWin32Adapter& operator=(const PresentMonWin32Adapter&) = delete;

    // gaming::IPresentMonAdapter
    [[nodiscard]] gaming::PresentMonStatus probeAvailability() const override;
    [[nodiscard]] Result<void> startTrackingProcess(uint32_t pid) override;
    [[nodiscard]] Result<std::vector<gaming::PresentMonFrameMetrics>> pollFrameMetrics(uint32_t pid) override;
    void stopTrackingProcess(uint32_t pid) override;
    void shutdown() override;

    /// Real Win32 read-only token check for `Performance Log Users` (`S-1-5-32-559`) or Administrators.
    [[nodiscard]] static bool querySystemPerfLogUsersMembership() noexcept;

    /// Real Win32 read-only SCM check for `Intel PresentMon Service` / `PresentMonService`.
    [[nodiscard]] static bool querySystemPresentMonServiceRunning() noexcept;

private:
    bool ensureApiLoadedLocked() const;
    gaming::PresentMonStatus probeLocked() const;
    Result<void> ensureSessionOpenLocked();
    void closeSessionAndUnloadLocked() noexcept;

    PresentMonEnvironmentHooks hooks_;

    mutable std::mutex mutex_;
    mutable void* nativeDllModule_{nullptr}; // HMODULE cast to void* to avoid <windows.h> in header
    mutable bool loadAttempted_{false};
    mutable std::optional<PresentMonApiTable> api_;
    mutable PmSessionHandle session_{nullptr};
    std::unordered_set<uint32_t> trackedPids_;
};

} // namespace lcc::platform::win32
