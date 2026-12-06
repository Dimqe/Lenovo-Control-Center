#pragma once

#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace lcc::gaming {

/// Availability classification for optional Intel PresentMon ETW integration (RS-02 VERIFIED DECIDED).
enum class PresentMonAvailability {
    Available,
    DllMissing,
    ServiceNotRunning,
    AccessDenied, // Missing Performance Log Users (S-1-5-32-559) / ETW permissions
    SessionError
};

[[nodiscard]] std::string presentMonAvailabilityToString(PresentMonAvailability status);

struct PresentMonStatus {
    PresentMonAvailability availability{PresentMonAvailability::DllMissing};
    bool dllLoaded{false};
    bool serviceRunning{false};
    bool hasPerfLogUsersPrivilege{false};
    std::string detail;
};

struct PresentMonFrameMetrics {
    uint32_t targetPid{0};
    double fps{std::numeric_limits<double>::quiet_NaN()};
    double frametimeMs{std::numeric_limits<double>::quiet_NaN()};
    double cpuBusyMs{std::numeric_limits<double>::quiet_NaN()};
    double gpuBusyMs{std::numeric_limits<double>::quiet_NaN()};
    bool valid{false};
    int64_t monotonicTimestampNs{0};
    int64_t utcTimestampMs{0};
};

/// Pure Layer 3 contract for optional PresentMon FPS/frametime telemetry (RS-02).
///
/// Implementations live in Layer 4 (`PresentMonWin32Adapter`) and MUST:
/// - Never require UAC elevation or bundle proprietary/SDK binaries.
/// - Degrade cleanly without throwing or blocking UI if PresentMon is absent or
///   lacks `Performance Log Users` ETW permissions.
/// - Perform OS/DLL/ETW I/O strictly off the UI thread.
class IPresentMonAdapter {
public:
    virtual ~IPresentMonAdapter() = default;

    [[nodiscard]] virtual PresentMonStatus probeAvailability() const = 0;
    [[nodiscard]] virtual Result<void> startTrackingProcess(uint32_t pid) = 0;
    [[nodiscard]] virtual Result<std::vector<PresentMonFrameMetrics>> pollFrameMetrics(uint32_t pid) = 0;
    virtual void stopTrackingProcess(uint32_t pid) = 0;
    virtual void shutdown() = 0;
};

/// Isolated Layer 3 PresentMon provider wrapping `IPresentMonAdapter` (TASKS.md LCC-026).
///
/// Guarantees:
/// - Missing PresentMon DLL, stopped service, or missing ETW permissions degrade cleanly
///   to `Unavailable` (`NaN` FPS / frametime) and NEVER break session recording or profiles.
/// - Safe to construct with a null adapter (always reports `DllMissing` / `Unavailable`).
class PresentMonProvider final {
public:
    explicit PresentMonProvider(std::shared_ptr<IPresentMonAdapter> adapter = nullptr);
    ~PresentMonProvider();

    PresentMonProvider(const PresentMonProvider&) = delete;
    PresentMonProvider& operator=(const PresentMonProvider&) = delete;

    /// Returns current PresentMon availability status (cached or freshly probed).
    [[nodiscard]] PresentMonStatus status() const;

    /// Returns true only when PresentMon is currently available and authorized.
    [[nodiscard]] bool isAvailable() const;

    /// Best-effort start tracking `pid`. Returns `false` cleanly if PresentMon is unavailable
    /// or denied; never throws or blocks session creation.
    bool beginTrackingPid(uint32_t pid);

    /// Polls newly collected frame metrics for `pid`. Returns empty vector cleanly if
    /// PresentMon is unavailable or no new frames arrived.
    [[nodiscard]] std::vector<PresentMonFrameMetrics> pollFrames(uint32_t pid);

    /// Stops tracking `pid`. Idempotent.
    void endTrackingPid(uint32_t pid);

    /// Stops all tracked PIDs and shuts down the underlying adapter. Idempotent.
    void shutdown();

private:
    std::shared_ptr<IPresentMonAdapter> adapter_;
    mutable std::mutex mutex_;
    std::unordered_set<uint32_t> trackedPids_;
    mutable PresentMonStatus lastStatus_;
};

} // namespace lcc::gaming
