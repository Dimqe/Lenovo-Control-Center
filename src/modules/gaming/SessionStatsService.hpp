#pragma once

#include "PresentMonProvider.hpp"
#include "lcc/contracts/GamingTypes.hpp"
#include "lcc/contracts/ITelemetryHub.hpp"
#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct sqlite3;

namespace lcc::gaming {

/// Single telemetry + optional frame-metric observation recorded during an active game session.
struct SessionTelemetrySample {
    int64_t utcTimestampMs{0};
    std::optional<double> cpuPercent;
    std::optional<double> cpuTempC;
    std::optional<double> cpuClockMhz;
    std::optional<double> gpuPercent;
    std::optional<double> gpuTempC;
    std::optional<double> gpuClockMhz;
    std::optional<double> ramUsedGb;
    std::optional<double> fps;         // Populated only when PresentMon is available
    std::optional<double> frametimeMs; // Populated only when PresentMon is available
};

/// Computed per-session summary persisted into `game_sessions.metrics_summary_json`.
/// Unavailable metrics are represented as `NaN` in C++ and serialized as JSON `null`.
struct SessionMetricsSummary {
    std::string profileId;
    uint64_t telemetrySampleCount{0};

    double avgCpuPercent{std::numeric_limits<double>::quiet_NaN()};
    double avgCpuTempC{std::numeric_limits<double>::quiet_NaN()};
    double maxCpuTempC{std::numeric_limits<double>::quiet_NaN()};
    double avgCpuClockMhz{std::numeric_limits<double>::quiet_NaN()};

    double avgGpuPercent{std::numeric_limits<double>::quiet_NaN()};
    double avgGpuTempC{std::numeric_limits<double>::quiet_NaN()};
    double maxGpuTempC{std::numeric_limits<double>::quiet_NaN()};
    double avgGpuClockMhz{std::numeric_limits<double>::quiet_NaN()};
    double avgRamUsedGb{std::numeric_limits<double>::quiet_NaN()};

    bool fpsAvailable{false};
    uint64_t frameSampleCount{0};
    double avgFps{std::numeric_limits<double>::quiet_NaN()};
    double onePercentLowFps{std::numeric_limits<double>::quiet_NaN()};
    double avgFrametimeMs{std::numeric_limits<double>::quiet_NaN()};
    double p99FrametimeMs{std::numeric_limits<double>::quiet_NaN()};
    std::string presentMonStatus{"unavailable"};
};

/// Persisted row in `game_sessions` (matching `lcc.db` schema from `LCC-002`).
struct GameSessionRecord {
    int64_t id{0};
    std::string gameId;
    std::string gameTitle;
    int64_t startedUtcMs{0};
    std::optional<int64_t> endedUtcMs;
    int64_t durationSeconds{0};
    bool interrupted{false};
    SessionMetricsSummary summary;
};

/// Aggregated analytics summary for a single game across all persisted sessions.
struct GameAnalyticsSummary {
    std::string gameId;
    std::string gameTitle;
    uint64_t sessionCount{0};
    uint64_t interruptedSessionCount{0};
    int64_t totalPlaytimeSeconds{0};
    int64_t lastPlayedUtcMs{0};

    double avgFps{std::numeric_limits<double>::quiet_NaN()};
    double onePercentLowFps{std::numeric_limits<double>::quiet_NaN()};
    double avgFrametimeMs{std::numeric_limits<double>::quiet_NaN()};
    double p99FrametimeMs{std::numeric_limits<double>::quiet_NaN()};

    double avgCpuTempC{std::numeric_limits<double>::quiet_NaN()};
    double avgGpuTempC{std::numeric_limits<double>::quiet_NaN()};
    double avgCpuPercent{std::numeric_limits<double>::quiet_NaN()};
    double avgGpuPercent{std::numeric_limits<double>::quiet_NaN()};
};

/// Global aggregated analytics summary across all played games.
struct GlobalAnalyticsSummary {
    uint64_t totalGamesPlayed{0};
    uint64_t totalSessions{0};
    uint64_t interruptedSessions{0};
    int64_t totalPlaytimeSeconds{0};
    int64_t lastPlayedUtcMs{0};

    double avgFps{std::numeric_limits<double>::quiet_NaN()};
    double onePercentLowFps{std::numeric_limits<double>::quiet_NaN()};
    double avgFrametimeMs{std::numeric_limits<double>::quiet_NaN()};
    double p99FrametimeMs{std::numeric_limits<double>::quiet_NaN()};

    double avgCpuTempC{std::numeric_limits<double>::quiet_NaN()};
    double avgGpuTempC{std::numeric_limits<double>::quiet_NaN()};
    double avgCpuPercent{std::numeric_limits<double>::quiet_NaN()};
    double avgGpuPercent{std::numeric_limits<double>::quiet_NaN()};

    std::vector<GameAnalyticsSummary> perGame;
};

/// Pure Layer 3 persistence contract for `game_sessions`.
class IGameSessionRepository {
public:
    virtual ~IGameSessionRepository() = default;

    [[nodiscard]] virtual Result<int64_t> insertSessionStart(
        std::string_view gameId,
        std::string_view gameTitle,
        int64_t startedUtcMs,
        const SessionMetricsSummary& initialSummary) = 0;

    [[nodiscard]] virtual Result<void> updateSessionProgress(
        int64_t sessionId,
        int64_t durationSeconds,
        const SessionMetricsSummary& summary) = 0;

    [[nodiscard]] virtual Result<void> finalizeSession(
        int64_t sessionId,
        int64_t endedUtcMs,
        int64_t durationSeconds,
        bool interrupted,
        const SessionMetricsSummary& summary) = 0;

    [[nodiscard]] virtual Result<size_t> closeInterruptedSessions(int64_t fallbackEndedUtcMs) = 0;

    [[nodiscard]] virtual Result<std::vector<GameSessionRecord>> querySessions(
        size_t limit,
        std::optional<std::string_view> gameIdFilter = std::nullopt) const = 0;

    [[nodiscard]] virtual Result<std::optional<GameSessionRecord>> findById(int64_t sessionId) const = 0;
};

/// SQLite-backed repository for `game_sessions` sharing the WAL `lcc.db` schema (`LCC-002`).
/// Uses 100% parameterized prepared statements; MUST NOT be called on the UI thread.
class SqliteGameSessionRepository final : public IGameSessionRepository {
public:
    explicit SqliteGameSessionRepository(std::filesystem::path dbPath);
    ~SqliteGameSessionRepository() override;

    SqliteGameSessionRepository(const SqliteGameSessionRepository&) = delete;
    SqliteGameSessionRepository& operator=(const SqliteGameSessionRepository&) = delete;

    [[nodiscard]] Result<void> open();
    void close() noexcept;

    [[nodiscard]] Result<int64_t> insertSessionStart(
        std::string_view gameId,
        std::string_view gameTitle,
        int64_t startedUtcMs,
        const SessionMetricsSummary& initialSummary) override;

    [[nodiscard]] Result<void> updateSessionProgress(
        int64_t sessionId,
        int64_t durationSeconds,
        const SessionMetricsSummary& summary) override;

    [[nodiscard]] Result<void> finalizeSession(
        int64_t sessionId,
        int64_t endedUtcMs,
        int64_t durationSeconds,
        bool interrupted,
        const SessionMetricsSummary& summary) override;

    [[nodiscard]] Result<size_t> closeInterruptedSessions(int64_t fallbackEndedUtcMs) override;

    [[nodiscard]] Result<std::vector<GameSessionRecord>> querySessions(
        size_t limit,
        std::optional<std::string_view> gameIdFilter = std::nullopt) const override;

    [[nodiscard]] Result<std::optional<GameSessionRecord>> findById(int64_t sessionId) const override;

    [[nodiscard]] static std::string serializeMetricsSummaryJson(const SessionMetricsSummary& summary);
    [[nodiscard]] static SessionMetricsSummary deserializeMetricsSummaryJson(std::string_view jsonText);

private:
    Result<void> openUnlocked();
    void closeUnlocked() noexcept;

    std::filesystem::path dbPath_;
    mutable std::mutex mutex_;
    ::sqlite3* db_{nullptr};
};

/// Pure frametime/FPS percentile result helper (also unit-testable directly).
struct FramePercentileStats {
    bool valid{false};
    uint64_t frameCount{0};
    double avgFps{std::numeric_limits<double>::quiet_NaN()};
    double onePercentLowFps{std::numeric_limits<double>::quiet_NaN()};
    double avgFrametimeMs{std::numeric_limits<double>::quiet_NaN()};
    double p99FrametimeMs{std::numeric_limits<double>::quiet_NaN()};
};

/// Layer 3 Gaming Session Analytics & Stats Service (`LCC-026`).
///
/// Responsibilities:
/// - Tracks active gaming sessions from start to exit/crash/shutdown.
/// - Aggregates CPU/GPU/RAM telemetry + optional PresentMon FPS/1% low/frametime percentiles.
/// - Persists live and finalized sessions in SQLite `game_sessions` (never failing if
///   PresentMon is missing or lacks `Performance Log Users` privileges).
/// - Closes unfinished sessions (`interrupted = true`) upon startup crash recovery.
/// - Computes per-game and global analytics summaries for `LCC-027` Gaming Hub UI.
class GameSessionAnalytics final {
public:
    static constexpr size_t kMaxStoredFrametimesPerSession = 20000u;

    explicit GameSessionAnalytics(
        std::shared_ptr<IGameSessionRepository> repository,
        std::shared_ptr<PresentMonProvider> presentMon = nullptr,
        std::function<int64_t()> utcClockMsProvider = {});

    ~GameSessionAnalytics() = default;

    GameSessionAnalytics(const GameSessionAnalytics&) = delete;
    GameSessionAnalytics& operator=(const GameSessionAnalytics&) = delete;

    /// Pure deterministic calculation of average FPS, 1% low FPS, avg frametime, and
    /// 99th-percentile frametime from positive frame durations (in milliseconds).
    [[nodiscard]] static FramePercentileStats computeFramePercentiles(
        const std::vector<double>& frametimesMs);

    /// Starts recording a new gaming session in SQLite and attaches optional PresentMon
    /// tracking for `rootPid`. Missing PresentMon never fails session start.
    [[nodiscard]] Result<int64_t> beginSession(
        const GameEntry& game,
        uint32_t rootPid,
        std::string_view profileId,
        int64_t startedUtcMs = 0);

    /// Records a telemetry observation for an active game session.
    void recordTelemetrySample(std::string_view gameId, const SessionTelemetrySample& sample);

    /// Records one or more PresentMon frame observations for an active game session.
    void recordFrameMetrics(std::string_view gameId, const std::vector<PresentMonFrameMetrics>& frames);

    /// Polls `telemetryHub` (if non-null) and optional `PresentMonProvider` for all active
    /// game sessions, updating accumulators and persisting incremental progress to SQLite.
    void pollActiveSessions(const ITelemetryHub* telemetryHub = nullptr);

    /// Finalizes a single active game session and persists final aggregated summary.
    [[nodiscard]] Result<GameSessionRecord> endSession(
        std::string_view gameId,
        int64_t endedUtcMs = 0,
        bool interrupted = false);

    /// Finalizes all currently active sessions cleanly (manual stop / app shutdown).
    [[nodiscard]] Result<std::vector<GameSessionRecord>> endAllActiveSessions(
        int64_t endedUtcMs = 0,
        bool interrupted = false);

    /// Closes any unfinished `game_sessions` rows left behind after a crash or reboot.
    [[nodiscard]] Result<size_t> recoverInterruptedSessions(int64_t fallbackEndedUtcMs = 0);

    /// Queries recent persisted sessions (optionally filtered by `gameId`).
    [[nodiscard]] Result<std::vector<GameSessionRecord>> recentSessions(
        size_t limit = 50u,
        std::optional<std::string_view> gameIdFilter = std::nullopt) const;

    /// Computes aggregated analytics for a specific game across persisted sessions.
    [[nodiscard]] Result<GameAnalyticsSummary> computePerGameSummary(std::string_view gameId) const;

    /// Computes global and per-game aggregated analytics across all persisted sessions.
    [[nodiscard]] Result<GlobalAnalyticsSummary> computeGlobalSummary() const;

    [[nodiscard]] bool hasActiveSession(std::string_view gameId) const;
    [[nodiscard]] size_t activeSessionCount() const;
    [[nodiscard]] PresentMonStatus presentMonStatus() const;

private:
    struct RunningMetric {
        double sum{0.0};
        double maxVal{-std::numeric_limits<double>::infinity()};
        uint64_t count{0};

        void add(double v) noexcept;
        [[nodiscard]] double average() const noexcept;
        [[nodiscard]] double maximum() const noexcept;
    };

    struct ActiveSessionState {
        int64_t sessionId{0};
        GameEntry game;
        uint32_t rootPid{0};
        std::string profileId;
        int64_t startedUtcMs{0};
        int64_t lastSampleUtcMs{0};

        uint64_t telemetrySampleCount{0};
        RunningMetric cpuPercent;
        RunningMetric cpuTempC;
        RunningMetric cpuClockMhz;
        RunningMetric gpuPercent;
        RunningMetric gpuTempC;
        RunningMetric gpuClockMhz;
        RunningMetric ramUsedGb;

        std::vector<double> frametimesMs;
        size_t nextRingSlot{0};
        uint64_t totalFramesObserved{0};
        std::string presentMonStatus{"unavailable"};
    };

    [[nodiscard]] int64_t nowUtcMs() const;
    [[nodiscard]] static SessionMetricsSummary buildSummaryLocked(const ActiveSessionState& st);
    static void appendFrametimeLocked(ActiveSessionState& st, double frametimeMs);
    static GameAnalyticsSummary aggregateRecordsForGame(
        std::string_view gameId,
        const std::vector<GameSessionRecord>& records);

    std::shared_ptr<IGameSessionRepository> repository_;
    std::shared_ptr<PresentMonProvider> presentMon_;
    std::function<int64_t()> utcClockMsProvider_;

    mutable std::mutex mutex_;
    std::unordered_map<std::string, ActiveSessionState> activeSessions_;
};

/// Alias matching TASKS.md `LCC-026` naming (`SessionStatsService`).
using SessionStatsService = GameSessionAnalytics;

} // namespace lcc::gaming
