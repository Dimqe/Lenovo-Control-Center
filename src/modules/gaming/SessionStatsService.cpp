#include "SessionStatsService.hpp"

#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <system_error>
#include <unordered_map>
#include <utility>

namespace lcc::gaming {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

nlohmann::json finiteOrNull(double value) {
    if (std::isfinite(value)) {
        return nlohmann::json(value);
    }
    return nlohmann::json(nullptr);
}

double readFiniteOrNaN(const nlohmann::json& j, const char* key) {
    if (!j.contains(key) || j[key].is_null() || !j[key].is_number()) {
        return kNaN;
    }
    const double v = j[key].get<double>();
    return std::isfinite(v) ? v : kNaN;
}

Result<void> execSql(sqlite3* db, const char* sql, const char* context) {
    char* errMsg = nullptr;
    const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        std::string detail = (errMsg != nullptr) ? errMsg : sqlite3_errmsg(db);
        if (errMsg != nullptr) {
            sqlite3_free(errMsg);
        }
        return Result<void>::err(Error{
            .code = ErrorCode::StorageError,
            .message = "SQLite game_sessions operation failed: " + detail,
            .win32Error = 0,
            .context = context,
        });
    }
    return Result<void>::ok();
}

std::optional<double> readUsableSensor(const ITelemetryHub& hub, std::string_view sensorId) {
    auto sample = hub.latest(sensorId);
    if (!sample.has_value()) {
        return std::nullopt;
    }
    if (sample->status != SensorAvailability::Available && sample->status != SensorAvailability::Stale) {
        return std::nullopt;
    }
    if (!std::isfinite(sample->value)) {
        return std::nullopt;
    }
    return sample->value;
}

struct WeightedAverage {
    double weightedSum{0.0};
    double totalWeight{0.0};

    void add(double value, double weight) noexcept {
        if (std::isfinite(value) && weight > 0.0) {
            weightedSum += value * weight;
            totalWeight += weight;
        }
    }

    [[nodiscard]] double result() const noexcept {
        return (totalWeight > 0.0) ? (weightedSum / totalWeight) : kNaN;
    }
};

} // namespace

// ============================================================================
// SqliteGameSessionRepository
// ============================================================================

std::string SqliteGameSessionRepository::serializeMetricsSummaryJson(const SessionMetricsSummary& s) {
    nlohmann::json j = {
        {"profileId", s.profileId},
        {"telemetrySampleCount", s.telemetrySampleCount},
        {"avgCpuPercent", finiteOrNull(s.avgCpuPercent)},
        {"avgCpuTempC", finiteOrNull(s.avgCpuTempC)},
        {"maxCpuTempC", finiteOrNull(s.maxCpuTempC)},
        {"avgCpuClockMhz", finiteOrNull(s.avgCpuClockMhz)},
        {"avgGpuPercent", finiteOrNull(s.avgGpuPercent)},
        {"avgGpuTempC", finiteOrNull(s.avgGpuTempC)},
        {"maxGpuTempC", finiteOrNull(s.maxGpuTempC)},
        {"avgGpuClockMhz", finiteOrNull(s.avgGpuClockMhz)},
        {"avgRamUsedGb", finiteOrNull(s.avgRamUsedGb)},
        {"fpsAvailable", s.fpsAvailable},
        {"frameSampleCount", s.frameSampleCount},
        {"avgFps", finiteOrNull(s.avgFps)},
        {"onePercentLowFps", finiteOrNull(s.onePercentLowFps)},
        {"avgFrametimeMs", finiteOrNull(s.avgFrametimeMs)},
        {"p99FrametimeMs", finiteOrNull(s.p99FrametimeMs)},
        {"presentMonStatus", s.presentMonStatus},
    };
    return j.dump();
}

SessionMetricsSummary SqliteGameSessionRepository::deserializeMetricsSummaryJson(std::string_view jsonText) {
    SessionMetricsSummary s;
    if (jsonText.empty()) {
        return s;
    }
    try {
        const auto j = nlohmann::json::parse(jsonText);
        if (!j.is_object()) {
            return s;
        }
        s.profileId = j.value("profileId", std::string{});
        s.telemetrySampleCount = j.value("telemetrySampleCount", uint64_t{0});
        s.avgCpuPercent = readFiniteOrNaN(j, "avgCpuPercent");
        s.avgCpuTempC = readFiniteOrNaN(j, "avgCpuTempC");
        s.maxCpuTempC = readFiniteOrNaN(j, "maxCpuTempC");
        s.avgCpuClockMhz = readFiniteOrNaN(j, "avgCpuClockMhz");
        s.avgGpuPercent = readFiniteOrNaN(j, "avgGpuPercent");
        s.avgGpuTempC = readFiniteOrNaN(j, "avgGpuTempC");
        s.maxGpuTempC = readFiniteOrNaN(j, "maxGpuTempC");
        s.avgGpuClockMhz = readFiniteOrNaN(j, "avgGpuClockMhz");
        s.avgRamUsedGb = readFiniteOrNaN(j, "avgRamUsedGb");
        s.fpsAvailable = j.value("fpsAvailable", false);
        s.frameSampleCount = j.value("frameSampleCount", uint64_t{0});
        s.avgFps = readFiniteOrNaN(j, "avgFps");
        s.onePercentLowFps = readFiniteOrNaN(j, "onePercentLowFps");
        s.avgFrametimeMs = readFiniteOrNaN(j, "avgFrametimeMs");
        s.p99FrametimeMs = readFiniteOrNaN(j, "p99FrametimeMs");
        s.presentMonStatus = j.value("presentMonStatus", std::string{"unavailable"});
    } catch (...) {
        // Resilient best-effort parse
    }
    return s;
}

SqliteGameSessionRepository::SqliteGameSessionRepository(std::filesystem::path dbPath)
    : dbPath_(std::move(dbPath)) {}

SqliteGameSessionRepository::~SqliteGameSessionRepository() {
    close();
}

Result<void> SqliteGameSessionRepository::open() {
    std::lock_guard<std::mutex> lock(mutex_);
    return openUnlocked();
}

void SqliteGameSessionRepository::close() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    closeUnlocked();
}

void SqliteGameSessionRepository::closeUnlocked() noexcept {
    if (db_ != nullptr) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
}

Result<void> SqliteGameSessionRepository::openUnlocked() {
    if (db_ != nullptr) {
        return Result<void>::ok();
    }

    std::error_code ec;
    if (dbPath_.has_parent_path()) {
        std::filesystem::create_directories(dbPath_.parent_path(), ec);
    }

    const std::u8string u8 = dbPath_.u8string();
    const std::string pathUtf8(reinterpret_cast<const char*>(u8.data()), u8.size());

    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
    const int rc = sqlite3_open_v2(pathUtf8.c_str(), &db_, flags, nullptr);
    if (rc != SQLITE_OK || db_ == nullptr) {
        closeUnlocked();
        return Result<void>::err(Error{
            .code = ErrorCode::StorageError,
            .message = "Failed to open SQLite game_sessions database.",
            .win32Error = 0,
            .context = "SqliteGameSessionRepository::open",
        });
    }

    sqlite3_busy_timeout(db_, 5000);

    if (auto res = execSql(
            db_,
            "PRAGMA foreign_keys = ON; PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL;",
            "SqliteGameSessionRepository::pragma");
        !res) {
        closeUnlocked();
        return res;
    }

    static constexpr const char* kSchemaSql =
        "CREATE TABLE IF NOT EXISTS game_sessions ("
        "  id                   INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  game_id              TEXT    NOT NULL,"
        "  game_title           TEXT    NOT NULL,"
        "  started_utc_ms       INTEGER NOT NULL,"
        "  ended_utc_ms         INTEGER,"
        "  duration_seconds     INTEGER NOT NULL DEFAULT 0,"
        "  interrupted          INTEGER NOT NULL DEFAULT 0 CHECK (interrupted IN (0, 1)),"
        "  metrics_summary_json TEXT    NOT NULL DEFAULT '{}'"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_game_sessions_started "
        "ON game_sessions (started_utc_ms DESC, id DESC);";

    if (auto res = execSql(db_, kSchemaSql, "SqliteGameSessionRepository::schema"); !res) {
        closeUnlocked();
        return res;
    }

    return Result<void>::ok();
}

Result<int64_t> SqliteGameSessionRepository::insertSessionStart(
    std::string_view gameId,
    std::string_view gameTitle,
    int64_t startedUtcMs,
    const SessionMetricsSummary& initialSummary) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto res = openUnlocked(); !res) {
        return Result<int64_t>::err(std::move(res).error());
    }

    static constexpr const char* kSql =
        "INSERT INTO game_sessions ("
        "  game_id, game_title, started_utc_ms, ended_utc_ms, duration_seconds, interrupted, metrics_summary_json"
        ") VALUES (?1, ?2, ?3, NULL, 0, 0, ?4);";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, kSql, -1, &stmt, nullptr) != SQLITE_OK || !stmt) {
        return Result<int64_t>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to prepare insertSessionStart: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqliteGameSessionRepository::insertSessionStart",
        });
    }

    const std::string summaryJson = serializeMetricsSummaryJson(initialSummary);
    sqlite3_bind_text(stmt, 1, gameId.data(), static_cast<int>(gameId.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, gameTitle.data(), static_cast<int>(gameTitle.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, startedUtcMs);
    sqlite3_bind_text(stmt, 4, summaryJson.c_str(), static_cast<int>(summaryJson.size()), SQLITE_TRANSIENT);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE) {
        return Result<int64_t>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to insert game session: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqliteGameSessionRepository::insertSessionStart",
        });
    }
    return Result<int64_t>::ok(sqlite3_last_insert_rowid(db_));
}

Result<void> SqliteGameSessionRepository::updateSessionProgress(
    int64_t sessionId,
    int64_t durationSeconds,
    const SessionMetricsSummary& summary) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto res = openUnlocked(); !res) {
        return res;
    }

    static constexpr const char* kSql =
        "UPDATE game_sessions SET duration_seconds = ?1, metrics_summary_json = ?2 WHERE id = ?3;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, kSql, -1, &stmt, nullptr) != SQLITE_OK || !stmt) {
        return Result<void>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to prepare updateSessionProgress: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqliteGameSessionRepository::updateSessionProgress",
        });
    }

    const std::string summaryJson = serializeMetricsSummaryJson(summary);
    sqlite3_bind_int64(stmt, 1, durationSeconds < 0 ? 0 : durationSeconds);
    sqlite3_bind_text(stmt, 2, summaryJson.c_str(), static_cast<int>(summaryJson.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, sessionId);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE) {
        return Result<void>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to update session progress: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqliteGameSessionRepository::updateSessionProgress",
        });
    }
    return Result<void>::ok();
}

Result<void> SqliteGameSessionRepository::finalizeSession(
    int64_t sessionId,
    int64_t endedUtcMs,
    int64_t durationSeconds,
    bool interrupted,
    const SessionMetricsSummary& summary) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto res = openUnlocked(); !res) {
        return res;
    }

    static constexpr const char* kSql =
        "UPDATE game_sessions SET "
        "  ended_utc_ms = ?1,"
        "  duration_seconds = ?2,"
        "  interrupted = ?3,"
        "  metrics_summary_json = ?4 "
        "WHERE id = ?5;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, kSql, -1, &stmt, nullptr) != SQLITE_OK || !stmt) {
        return Result<void>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to prepare finalizeSession: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqliteGameSessionRepository::finalizeSession",
        });
    }

    const std::string summaryJson = serializeMetricsSummaryJson(summary);
    sqlite3_bind_int64(stmt, 1, endedUtcMs);
    sqlite3_bind_int64(stmt, 2, durationSeconds < 0 ? 0 : durationSeconds);
    sqlite3_bind_int(stmt, 3, interrupted ? 1 : 0);
    sqlite3_bind_text(stmt, 4, summaryJson.c_str(), static_cast<int>(summaryJson.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 5, sessionId);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE) {
        return Result<void>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to finalize game session: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqliteGameSessionRepository::finalizeSession",
        });
    }
    return Result<void>::ok();
}

Result<size_t> SqliteGameSessionRepository::closeInterruptedSessions(int64_t fallbackEndedUtcMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto res = openUnlocked(); !res) {
        return Result<size_t>::err(std::move(res).error());
    }

    static constexpr const char* kSql =
        "UPDATE game_sessions SET "
        "  ended_utc_ms = CASE WHEN ?1 > started_utc_ms THEN ?1 ELSE started_utc_ms END,"
        "  duration_seconds = CASE "
        "    WHEN duration_seconds > 0 THEN duration_seconds "
        "    WHEN ?1 > started_utc_ms THEN (?1 - started_utc_ms) / 1000 "
        "    ELSE 0 END,"
        "  interrupted = 1 "
        "WHERE ended_utc_ms IS NULL;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, kSql, -1, &stmt, nullptr) != SQLITE_OK || !stmt) {
        return Result<size_t>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to prepare closeInterruptedSessions: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqliteGameSessionRepository::closeInterruptedSessions",
        });
    }

    sqlite3_bind_int64(stmt, 1, fallbackEndedUtcMs);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE) {
        return Result<size_t>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to close interrupted sessions: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqliteGameSessionRepository::closeInterruptedSessions",
        });
    }

    const int changed = sqlite3_changes(db_);
    return Result<size_t>::ok(changed > 0 ? static_cast<size_t>(changed) : 0u);
}

namespace {

GameSessionRecord readSessionRow(sqlite3_stmt* stmt) {
    auto readText = [](sqlite3_stmt* s, int col) -> std::string {
        const unsigned char* p = sqlite3_column_text(s, col);
        const int n = sqlite3_column_bytes(s, col);
        if (!p || n <= 0) {
            return {};
        }
        return std::string(reinterpret_cast<const char*>(p), static_cast<size_t>(n));
    };

    GameSessionRecord rec;
    rec.id = sqlite3_column_int64(stmt, 0);
    rec.gameId = readText(stmt, 1);
    rec.gameTitle = readText(stmt, 2);
    rec.startedUtcMs = sqlite3_column_int64(stmt, 3);
    if (sqlite3_column_type(stmt, 4) != SQLITE_NULL) {
        rec.endedUtcMs = sqlite3_column_int64(stmt, 4);
    }
    rec.durationSeconds = sqlite3_column_int64(stmt, 5);
    rec.interrupted = (sqlite3_column_int(stmt, 6) != 0);
    rec.summary = SqliteGameSessionRepository::deserializeMetricsSummaryJson(readText(stmt, 7));
    return rec;
}

} // namespace

Result<std::vector<GameSessionRecord>> SqliteGameSessionRepository::querySessions(
    size_t limit,
    std::optional<std::string_view> gameIdFilter) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_ == nullptr) {
        auto* self = const_cast<SqliteGameSessionRepository*>(this);
        if (auto res = self->openUnlocked(); !res) {
            return Result<std::vector<GameSessionRecord>>::err(std::move(res).error());
        }
    }

    const char* sql = gameIdFilter.has_value()
        ? "SELECT id, game_id, game_title, started_utc_ms, ended_utc_ms, duration_seconds, interrupted, metrics_summary_json "
          "FROM game_sessions WHERE game_id = ?1 ORDER BY started_utc_ms DESC, id DESC LIMIT ?2;"
        : "SELECT id, game_id, game_title, started_utc_ms, ended_utc_ms, duration_seconds, interrupted, metrics_summary_json "
          "FROM game_sessions ORDER BY started_utc_ms DESC, id DESC LIMIT ?1;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK || !stmt) {
        return Result<std::vector<GameSessionRecord>>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to prepare querySessions: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqliteGameSessionRepository::querySessions",
        });
    }

    const int64_t effectiveLimit = (limit == 0u) ? 100000 : static_cast<int64_t>(limit);
    if (gameIdFilter.has_value()) {
        sqlite3_bind_text(stmt, 1, gameIdFilter->data(), static_cast<int>(gameIdFilter->size()), SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 2, effectiveLimit);
    } else {
        sqlite3_bind_int64(stmt, 1, effectiveLimit);
    }

    std::vector<GameSessionRecord> rows;
    while (true) {
        const int rc = sqlite3_step(stmt);
        if (rc == SQLITE_ROW) {
            rows.push_back(readSessionRow(stmt));
        } else if (rc == SQLITE_DONE) {
            break;
        } else {
            sqlite3_finalize(stmt);
            return Result<std::vector<GameSessionRecord>>::err(Error{
                .code = ErrorCode::StorageError,
                .message = std::string("Failed to step querySessions: ") + sqlite3_errmsg(db_),
                .win32Error = 0,
                .context = "SqliteGameSessionRepository::querySessions",
            });
        }
    }

    sqlite3_finalize(stmt);
    return Result<std::vector<GameSessionRecord>>::ok(std::move(rows));
}

Result<std::optional<GameSessionRecord>> SqliteGameSessionRepository::findById(int64_t sessionId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_ == nullptr) {
        auto* self = const_cast<SqliteGameSessionRepository*>(this);
        if (auto res = self->openUnlocked(); !res) {
            return Result<std::optional<GameSessionRecord>>::err(std::move(res).error());
        }
    }

    static constexpr const char* kSql =
        "SELECT id, game_id, game_title, started_utc_ms, ended_utc_ms, duration_seconds, interrupted, metrics_summary_json "
        "FROM game_sessions WHERE id = ?1;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, kSql, -1, &stmt, nullptr) != SQLITE_OK || !stmt) {
        return Result<std::optional<GameSessionRecord>>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to prepare findById: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqliteGameSessionRepository::findById",
        });
    }

    sqlite3_bind_int64(stmt, 1, sessionId);
    const int rc = sqlite3_step(stmt);
    std::optional<GameSessionRecord> result;
    if (rc == SQLITE_ROW) {
        result = readSessionRow(stmt);
    } else if (rc != SQLITE_DONE) {
        sqlite3_finalize(stmt);
        return Result<std::optional<GameSessionRecord>>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to find session by id: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqliteGameSessionRepository::findById",
        });
    }

    sqlite3_finalize(stmt);
    return Result<std::optional<GameSessionRecord>>::ok(std::move(result));
}

// ============================================================================
// GameSessionAnalytics (SessionStatsService)
// ============================================================================

void GameSessionAnalytics::RunningMetric::add(double v) noexcept {
    if (!std::isfinite(v)) {
        return;
    }
    sum += v;
    if (count == 0u || v > maxVal) {
        maxVal = v;
    }
    ++count;
}

double GameSessionAnalytics::RunningMetric::average() const noexcept {
    return (count > 0u) ? (sum / static_cast<double>(count)) : kNaN;
}

double GameSessionAnalytics::RunningMetric::maximum() const noexcept {
    return (count > 0u) ? maxVal : kNaN;
}

FramePercentileStats GameSessionAnalytics::computeFramePercentiles(
    const std::vector<double>& frametimesMs) {
    FramePercentileStats out;
    std::vector<double> valid;
    valid.reserve(frametimesMs.size());
    double sumMs = 0.0;

    for (double ft : frametimesMs) {
        if (std::isfinite(ft) && ft > 0.0) {
            valid.push_back(ft);
            sumMs += ft;
        }
    }

    if (valid.empty()) {
        return out;
    }

    std::sort(valid.begin(), valid.end());
    const size_t n = valid.size();
    const double avgMs = sumMs / static_cast<double>(n);

    // 99th percentile frametime (upper 1% tail threshold)
    const size_t p99Idx = std::min(
        n - 1u,
        static_cast<size_t>(std::floor(0.99 * static_cast<double>(n))));
    const double p99Ms = valid[p99Idx];

    // 1% low FPS = 1000 / mean(slowest 1% of frames)
    const size_t tailCount = std::max<size_t>(1u, n / 100u);
    double tailSumMs = 0.0;
    for (size_t i = n - tailCount; i < n; ++i) {
        tailSumMs += valid[i];
    }
    const double tailAvgMs = tailSumMs / static_cast<double>(tailCount);

    out.valid = true;
    out.frameCount = n;
    out.avgFrametimeMs = avgMs;
    out.avgFps = 1000.0 / avgMs;
    out.p99FrametimeMs = p99Ms;
    out.onePercentLowFps = 1000.0 / tailAvgMs;
    return out;
}

GameSessionAnalytics::GameSessionAnalytics(
    std::shared_ptr<IGameSessionRepository> repository,
    std::shared_ptr<PresentMonProvider> presentMon,
    std::function<int64_t()> utcClockMsProvider)
    : repository_(std::move(repository))
    , presentMon_(std::move(presentMon))
    , utcClockMsProvider_(std::move(utcClockMsProvider)) {}

int64_t GameSessionAnalytics::nowUtcMs() const {
    if (utcClockMsProvider_) {
        return utcClockMsProvider_();
    }
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

void GameSessionAnalytics::appendFrametimeLocked(ActiveSessionState& st, double frametimeMs) {
    if (!std::isfinite(frametimeMs) || frametimeMs <= 0.0) {
        return;
    }
    ++st.totalFramesObserved;
    if (st.frametimesMs.size() < kMaxStoredFrametimesPerSession) {
        st.frametimesMs.push_back(frametimeMs);
    } else {
        st.frametimesMs[st.nextRingSlot] = frametimeMs;
        st.nextRingSlot = (st.nextRingSlot + 1u) % kMaxStoredFrametimesPerSession;
    }
}

SessionMetricsSummary GameSessionAnalytics::buildSummaryLocked(const ActiveSessionState& st) {
    SessionMetricsSummary s;
    s.profileId = st.profileId;
    s.telemetrySampleCount = st.telemetrySampleCount;
    s.avgCpuPercent = st.cpuPercent.average();
    s.avgCpuTempC = st.cpuTempC.average();
    s.maxCpuTempC = st.cpuTempC.maximum();
    s.avgCpuClockMhz = st.cpuClockMhz.average();
    s.avgGpuPercent = st.gpuPercent.average();
    s.avgGpuTempC = st.gpuTempC.average();
    s.maxGpuTempC = st.gpuTempC.maximum();
    s.avgGpuClockMhz = st.gpuClockMhz.average();
    s.avgRamUsedGb = st.ramUsedGb.average();
    s.presentMonStatus = st.presentMonStatus;

    const auto pct = computeFramePercentiles(st.frametimesMs);
    if (pct.valid) {
        s.fpsAvailable = true;
        s.frameSampleCount = st.totalFramesObserved;
        s.avgFps = pct.avgFps;
        s.onePercentLowFps = pct.onePercentLowFps;
        s.avgFrametimeMs = pct.avgFrametimeMs;
        s.p99FrametimeMs = pct.p99FrametimeMs;
    } else {
        s.fpsAvailable = false;
        s.frameSampleCount = 0u;
        s.avgFps = kNaN;
        s.onePercentLowFps = kNaN;
        s.avgFrametimeMs = kNaN;
        s.p99FrametimeMs = kNaN;
    }
    return s;
}

Result<int64_t> GameSessionAnalytics::beginSession(
    const GameEntry& game,
    uint32_t rootPid,
    std::string_view profileId,
    int64_t startedUtcMs) {
    if (game.id.empty()) {
        return Result<int64_t>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Cannot begin game session with empty game id.",
            .win32Error = 0,
            .context = "GameSessionAnalytics::beginSession",
        });
    }

    const int64_t startTs = (startedUtcMs > 0) ? startedUtcMs : nowUtcMs();

    // Optional PresentMon tracking: failure / unavailability NEVER blocks session start!
    std::string pmStatusStr = "unavailable";
    if (presentMon_) {
        if (rootPid != 0u) {
            (void)presentMon_->beginTrackingPid(rootPid);
        }
        pmStatusStr = presentMonAvailabilityToString(presentMon_->status().availability);
    }

    ActiveSessionState st;
    st.game = game;
    st.rootPid = rootPid;
    st.profileId = std::string(profileId);
    st.startedUtcMs = startTs;
    st.lastSampleUtcMs = startTs;
    st.presentMonStatus = std::move(pmStatusStr);

    const SessionMetricsSummary initialSummary = buildSummaryLocked(st);

    int64_t sessionId = 0;
    if (repository_) {
        auto idRes = repository_->insertSessionStart(
            game.id,
            game.title.empty() ? game.id : game.title,
            startTs,
            initialSummary);
        if (!idRes) {
            return Result<int64_t>::err(std::move(idRes).error());
        }
        sessionId = idRes.value();
    }
    st.sessionId = sessionId;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        activeSessions_[game.id] = std::move(st);
    }

    return Result<int64_t>::ok(sessionId);
}

void GameSessionAnalytics::recordTelemetrySample(
    std::string_view gameId,
    const SessionTelemetrySample& sample) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = activeSessions_.find(std::string(gameId));
    if (it == activeSessions_.end()) {
        return;
    }

    ActiveSessionState& st = it->second;
    ++st.telemetrySampleCount;
    if (sample.utcTimestampMs > st.lastSampleUtcMs) {
        st.lastSampleUtcMs = sample.utcTimestampMs;
    }

    if (sample.cpuPercent.has_value()) st.cpuPercent.add(*sample.cpuPercent);
    if (sample.cpuTempC.has_value()) st.cpuTempC.add(*sample.cpuTempC);
    if (sample.cpuClockMhz.has_value()) st.cpuClockMhz.add(*sample.cpuClockMhz);
    if (sample.gpuPercent.has_value()) st.gpuPercent.add(*sample.gpuPercent);
    if (sample.gpuTempC.has_value()) st.gpuTempC.add(*sample.gpuTempC);
    if (sample.gpuClockMhz.has_value()) st.gpuClockMhz.add(*sample.gpuClockMhz);
    if (sample.ramUsedGb.has_value()) st.ramUsedGb.add(*sample.ramUsedGb);

    if (sample.frametimeMs.has_value() && std::isfinite(*sample.frametimeMs) && *sample.frametimeMs > 0.0) {
        appendFrametimeLocked(st, *sample.frametimeMs);
    } else if (sample.fps.has_value() && std::isfinite(*sample.fps) && *sample.fps > 0.0) {
        appendFrametimeLocked(st, 1000.0 / *sample.fps);
    }
}

void GameSessionAnalytics::recordFrameMetrics(
    std::string_view gameId,
    const std::vector<PresentMonFrameMetrics>& frames) {
    if (frames.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = activeSessions_.find(std::string(gameId));
    if (it == activeSessions_.end()) {
        return;
    }

    ActiveSessionState& st = it->second;
    for (const auto& f : frames) {
        if (!f.valid) {
            continue;
        }
        if (std::isfinite(f.frametimeMs) && f.frametimeMs > 0.0) {
            appendFrametimeLocked(st, f.frametimeMs);
        } else if (std::isfinite(f.fps) && f.fps > 0.0) {
            appendFrametimeLocked(st, 1000.0 / f.fps);
        }
        if (f.utcTimestampMs > st.lastSampleUtcMs) {
            st.lastSampleUtcMs = f.utcTimestampMs;
        }
    }
}

void GameSessionAnalytics::pollActiveSessions(const ITelemetryHub* telemetryHub) {
    const int64_t nowMs = nowUtcMs();

    // Capture a shared telemetry snapshot from ITelemetryHub outside our mutex
    std::optional<SessionTelemetrySample> hubSample;
    if (telemetryHub != nullptr) {
        SessionTelemetrySample s;
        s.utcTimestampMs = nowMs;
        s.cpuPercent = readUsableSensor(*telemetryHub, "cpu.pdh.utilization");
        s.cpuClockMhz = readUsableSensor(*telemetryHub, "cpu.ntpower.current_mhz");
        s.cpuTempC = readUsableSensor(*telemetryHub, "cpu.bridge.package_temp");
        if (!s.cpuTempC.has_value()) {
            s.cpuTempC = readUsableSensor(*telemetryHub, "cpu.temp");
        }
        s.gpuPercent = readUsableSensor(*telemetryHub, "gpu.nvml.0.utilization.gpu");
        if (!s.gpuPercent.has_value()) {
            s.gpuPercent = readUsableSensor(*telemetryHub, "gpu.pdh.utilization");
        }
        s.gpuTempC = readUsableSensor(*telemetryHub, "gpu.nvml.0.temp");
        s.gpuClockMhz = readUsableSensor(*telemetryHub, "gpu.nvml.0.clock.graphics");
        if (auto ramMb = readUsableSensor(*telemetryHub, "memory.winapi.used_mb")) {
            s.ramUsedGb = *ramMb / 1024.0;
        }
        hubSample = s;
    }

    struct PollTarget {
        std::string gameId;
        uint32_t rootPid{0};
    };
    std::vector<PollTarget> targets;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        targets.reserve(activeSessions_.size());
        for (const auto& [gid, st] : activeSessions_) {
            targets.push_back(PollTarget{gid, st.rootPid});
        }
    }

    struct ProgressUpdate {
        int64_t sessionId{0};
        int64_t durationSeconds{0};
        SessionMetricsSummary summary;
    };
    std::vector<ProgressUpdate> updates;

    for (const auto& t : targets) {
        std::vector<PresentMonFrameMetrics> frames;
        std::string pmStatusStr;
        if (presentMon_) {
            if (t.rootPid != 0u) {
                frames = presentMon_->pollFrames(t.rootPid);
            }
            pmStatusStr = presentMonAvailabilityToString(presentMon_->status().availability);
        }

        std::lock_guard<std::mutex> lock(mutex_);
        auto it = activeSessions_.find(t.gameId);
        if (it == activeSessions_.end()) {
            continue;
        }
        ActiveSessionState& st = it->second;
        if (!pmStatusStr.empty()) {
            st.presentMonStatus = pmStatusStr;
        }

        if (hubSample.has_value()) {
            ++st.telemetrySampleCount;
            if (hubSample->utcTimestampMs > st.lastSampleUtcMs) {
                st.lastSampleUtcMs = hubSample->utcTimestampMs;
            }
            if (hubSample->cpuPercent.has_value()) st.cpuPercent.add(*hubSample->cpuPercent);
            if (hubSample->cpuTempC.has_value()) st.cpuTempC.add(*hubSample->cpuTempC);
            if (hubSample->cpuClockMhz.has_value()) st.cpuClockMhz.add(*hubSample->cpuClockMhz);
            if (hubSample->gpuPercent.has_value()) st.gpuPercent.add(*hubSample->gpuPercent);
            if (hubSample->gpuTempC.has_value()) st.gpuTempC.add(*hubSample->gpuTempC);
            if (hubSample->gpuClockMhz.has_value()) st.gpuClockMhz.add(*hubSample->gpuClockMhz);
            if (hubSample->ramUsedGb.has_value()) st.ramUsedGb.add(*hubSample->ramUsedGb);
        }

        for (const auto& f : frames) {
            if (f.valid && std::isfinite(f.frametimeMs) && f.frametimeMs > 0.0) {
                appendFrametimeLocked(st, f.frametimeMs);
                if (f.utcTimestampMs > st.lastSampleUtcMs) {
                    st.lastSampleUtcMs = f.utcTimestampMs;
                }
            }
        }

        if (st.sessionId > 0) {
            const int64_t durSec = std::max<int64_t>(0, (nowMs - st.startedUtcMs) / 1000);
            updates.push_back(ProgressUpdate{st.sessionId, durSec, buildSummaryLocked(st)});
        }
    }

    if (repository_) {
        for (const auto& upd : updates) {
            (void)repository_->updateSessionProgress(upd.sessionId, upd.durationSeconds, upd.summary);
        }
    }
}

Result<GameSessionRecord> GameSessionAnalytics::endSession(
    std::string_view gameId,
    int64_t endedUtcMs,
    bool interrupted) {
    ActiveSessionState st;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = activeSessions_.find(std::string(gameId));
        if (it == activeSessions_.end()) {
            return Result<GameSessionRecord>::err(Error{
                .code = ErrorCode::NotFound,
                .message = "No active game session for gameId: " + std::string(gameId),
                .win32Error = 0,
                .context = "GameSessionAnalytics::endSession",
            });
        }
        st = std::move(it->second);
        activeSessions_.erase(it);
    }

    // Drain any final PresentMon frames before stopping PID tracking
    if (presentMon_ && st.rootPid != 0u) {
        const auto finalFrames = presentMon_->pollFrames(st.rootPid);
        for (const auto& f : finalFrames) {
            if (f.valid && std::isfinite(f.frametimeMs) && f.frametimeMs > 0.0) {
                appendFrametimeLocked(st, f.frametimeMs);
            }
        }
        presentMon_->endTrackingPid(st.rootPid);
        st.presentMonStatus = presentMonAvailabilityToString(presentMon_->status().availability);
    }

    const int64_t endTs = std::max(st.startedUtcMs, (endedUtcMs > 0) ? endedUtcMs : nowUtcMs());
    const int64_t durationSec = std::max<int64_t>(0, (endTs - st.startedUtcMs) / 1000);
    const SessionMetricsSummary finalSummary = buildSummaryLocked(st);

    if (repository_ && st.sessionId > 0) {
        auto finRes = repository_->finalizeSession(
            st.sessionId, endTs, durationSec, interrupted, finalSummary);
        if (!finRes) {
            return Result<GameSessionRecord>::err(std::move(finRes).error());
        }
    }

    GameSessionRecord rec;
    rec.id = st.sessionId;
    rec.gameId = st.game.id;
    rec.gameTitle = st.game.title.empty() ? st.game.id : st.game.title;
    rec.startedUtcMs = st.startedUtcMs;
    rec.endedUtcMs = endTs;
    rec.durationSeconds = durationSec;
    rec.interrupted = interrupted;
    rec.summary = finalSummary;
    return Result<GameSessionRecord>::ok(std::move(rec));
}

Result<std::vector<GameSessionRecord>> GameSessionAnalytics::endAllActiveSessions(
    int64_t endedUtcMs,
    bool interrupted) {
    std::vector<std::string> ids;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ids.reserve(activeSessions_.size());
        for (const auto& [gid, _] : activeSessions_) {
            ids.push_back(gid);
        }
    }

    std::vector<GameSessionRecord> finalized;
    finalized.reserve(ids.size());
    for (const auto& gid : ids) {
        auto res = endSession(gid, endedUtcMs, interrupted);
        if (res) {
            finalized.push_back(std::move(res).value());
        }
    }
    return Result<std::vector<GameSessionRecord>>::ok(std::move(finalized));
}

Result<size_t> GameSessionAnalytics::recoverInterruptedSessions(int64_t fallbackEndedUtcMs) {
    if (!repository_) {
        return Result<size_t>::ok(0u);
    }
    const int64_t endTs = (fallbackEndedUtcMs > 0) ? fallbackEndedUtcMs : nowUtcMs();
    return repository_->closeInterruptedSessions(endTs);
}

Result<std::vector<GameSessionRecord>> GameSessionAnalytics::recentSessions(
    size_t limit,
    std::optional<std::string_view> gameIdFilter) const {
    if (!repository_) {
        return Result<std::vector<GameSessionRecord>>::ok({});
    }
    return repository_->querySessions(limit, gameIdFilter);
}

GameAnalyticsSummary GameSessionAnalytics::aggregateRecordsForGame(
    std::string_view gameId,
    const std::vector<GameSessionRecord>& records) {
    GameAnalyticsSummary out;
    out.gameId = std::string(gameId);

    WeightedAverage fpsAvg;
    WeightedAverage low1Avg;
    WeightedAverage ftAvg;
    WeightedAverage p99Avg;
    WeightedAverage cpuTempAvg;
    WeightedAverage gpuTempAvg;
    WeightedAverage cpuLoadAvg;
    WeightedAverage gpuLoadAvg;

    for (const auto& rec : records) {
        if (out.gameTitle.empty() && !rec.gameTitle.empty()) {
            out.gameTitle = rec.gameTitle;
        }
        ++out.sessionCount;
        if (rec.interrupted) {
            ++out.interruptedSessionCount;
        }
        out.totalPlaytimeSeconds += std::max<int64_t>(0, rec.durationSeconds);
        const int64_t ts = rec.endedUtcMs.value_or(rec.startedUtcMs);
        if (ts > out.lastPlayedUtcMs) {
            out.lastPlayedUtcMs = ts;
        }

        const double durWeight = static_cast<double>(std::max<int64_t>(1, rec.durationSeconds));
        const double frameWeight = (rec.summary.frameSampleCount > 0u)
            ? static_cast<double>(rec.summary.frameSampleCount)
            : durWeight;

        if (rec.summary.fpsAvailable) {
            fpsAvg.add(rec.summary.avgFps, frameWeight);
            low1Avg.add(rec.summary.onePercentLowFps, frameWeight);
            ftAvg.add(rec.summary.avgFrametimeMs, frameWeight);
            p99Avg.add(rec.summary.p99FrametimeMs, frameWeight);
        }

        const double teleWeight = (rec.summary.telemetrySampleCount > 0u)
            ? static_cast<double>(rec.summary.telemetrySampleCount)
            : durWeight;
        cpuTempAvg.add(rec.summary.avgCpuTempC, teleWeight);
        gpuTempAvg.add(rec.summary.avgGpuTempC, teleWeight);
        cpuLoadAvg.add(rec.summary.avgCpuPercent, teleWeight);
        gpuLoadAvg.add(rec.summary.avgGpuPercent, teleWeight);
    }

    out.avgFps = fpsAvg.result();
    out.onePercentLowFps = low1Avg.result();
    out.avgFrametimeMs = ftAvg.result();
    out.p99FrametimeMs = p99Avg.result();
    out.avgCpuTempC = cpuTempAvg.result();
    out.avgGpuTempC = gpuTempAvg.result();
    out.avgCpuPercent = cpuLoadAvg.result();
    out.avgGpuPercent = gpuLoadAvg.result();
    return out;
}

Result<GameAnalyticsSummary> GameSessionAnalytics::computePerGameSummary(std::string_view gameId) const {
    if (!repository_) {
        GameAnalyticsSummary empty;
        empty.gameId = std::string(gameId);
        return Result<GameAnalyticsSummary>::ok(std::move(empty));
    }
    auto rowsRes = repository_->querySessions(0u, gameId);
    if (!rowsRes) {
        return Result<GameAnalyticsSummary>::err(std::move(rowsRes).error());
    }
    return Result<GameAnalyticsSummary>::ok(aggregateRecordsForGame(gameId, rowsRes.value()));
}

Result<GlobalAnalyticsSummary> GameSessionAnalytics::computeGlobalSummary() const {
    GlobalAnalyticsSummary global;
    if (!repository_) {
        return Result<GlobalAnalyticsSummary>::ok(std::move(global));
    }

    auto rowsRes = repository_->querySessions(0u, std::nullopt);
    if (!rowsRes) {
        return Result<GlobalAnalyticsSummary>::err(std::move(rowsRes).error());
    }

    std::unordered_map<std::string, std::vector<GameSessionRecord>> grouped;
    WeightedAverage fpsAvg;
    WeightedAverage low1Avg;
    WeightedAverage ftAvg;
    WeightedAverage p99Avg;
    WeightedAverage cpuTempAvg;
    WeightedAverage gpuTempAvg;
    WeightedAverage cpuLoadAvg;
    WeightedAverage gpuLoadAvg;

    for (const auto& rec : rowsRes.value()) {
        ++global.totalSessions;
        if (rec.interrupted) {
            ++global.interruptedSessions;
        }
        global.totalPlaytimeSeconds += std::max<int64_t>(0, rec.durationSeconds);
        const int64_t ts = rec.endedUtcMs.value_or(rec.startedUtcMs);
        if (ts > global.lastPlayedUtcMs) {
            global.lastPlayedUtcMs = ts;
        }

        const double durWeight = static_cast<double>(std::max<int64_t>(1, rec.durationSeconds));
        const double frameWeight = (rec.summary.frameSampleCount > 0u)
            ? static_cast<double>(rec.summary.frameSampleCount)
            : durWeight;
        if (rec.summary.fpsAvailable) {
            fpsAvg.add(rec.summary.avgFps, frameWeight);
            low1Avg.add(rec.summary.onePercentLowFps, frameWeight);
            ftAvg.add(rec.summary.avgFrametimeMs, frameWeight);
            p99Avg.add(rec.summary.p99FrametimeMs, frameWeight);
        }

        const double teleWeight = (rec.summary.telemetrySampleCount > 0u)
            ? static_cast<double>(rec.summary.telemetrySampleCount)
            : durWeight;
        cpuTempAvg.add(rec.summary.avgCpuTempC, teleWeight);
        gpuTempAvg.add(rec.summary.avgGpuTempC, teleWeight);
        cpuLoadAvg.add(rec.summary.avgCpuPercent, teleWeight);
        gpuLoadAvg.add(rec.summary.avgGpuPercent, teleWeight);

        grouped[rec.gameId].push_back(rec);
    }

    global.totalGamesPlayed = grouped.size();
    global.avgFps = fpsAvg.result();
    global.onePercentLowFps = low1Avg.result();
    global.avgFrametimeMs = ftAvg.result();
    global.p99FrametimeMs = p99Avg.result();
    global.avgCpuTempC = cpuTempAvg.result();
    global.avgGpuTempC = gpuTempAvg.result();
    global.avgCpuPercent = cpuLoadAvg.result();
    global.avgGpuPercent = gpuLoadAvg.result();

    global.perGame.reserve(grouped.size());
    for (const auto& [gid, recs] : grouped) {
        global.perGame.push_back(aggregateRecordsForGame(gid, recs));
    }

    std::sort(global.perGame.begin(), global.perGame.end(), [](const GameAnalyticsSummary& a, const GameAnalyticsSummary& b) {
        if (a.totalPlaytimeSeconds != b.totalPlaytimeSeconds) {
            return a.totalPlaytimeSeconds > b.totalPlaytimeSeconds;
        }
        return a.lastPlayedUtcMs > b.lastPlayedUtcMs;
    });

    return Result<GlobalAnalyticsSummary>::ok(std::move(global));
}

bool GameSessionAnalytics::hasActiveSession(std::string_view gameId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return activeSessions_.find(std::string(gameId)) != activeSessions_.end();
}

size_t GameSessionAnalytics::activeSessionCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return activeSessions_.size();
}

PresentMonStatus GameSessionAnalytics::presentMonStatus() const {
    if (!presentMon_) {
        PresentMonStatus s;
        s.availability = PresentMonAvailability::DllMissing;
        s.detail = "PresentMon provider not attached.";
        return s;
    }
    return presentMon_->status();
}

} // namespace lcc::gaming
