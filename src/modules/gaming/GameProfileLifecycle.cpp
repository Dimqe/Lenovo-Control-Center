#include "GameProfileLifecycle.hpp"

#include "AutomationActions.hpp"
#include "lcc/services/Logger.hpp"

#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <system_error>
#include <utility>

namespace lcc::gaming {

namespace {

std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

bool isValidGuidFormat(std::string_view guid) noexcept {
    if (guid.size() != 38u || guid.front() != '{' || guid.back() != '}') {
        return false;
    }
    for (size_t i = 1u; i < 37u; ++i) {
        if (i == 9u || i == 14u || i == 19u || i == 24u) {
            if (guid[i] != '-') {
                return false;
            }
        } else if (!std::isxdigit(static_cast<unsigned char>(guid[i]))) {
            return false;
        }
    }
    return true;
}

std::string sessionStateToSql(SnapshotSessionState state) {
    switch (state) {
        case SnapshotSessionState::Active:       return "active";
        case SnapshotSessionState::Restored:     return "restored";
        case SnapshotSessionState::SystemReboot: return "system_reboot";
        case SnapshotSessionState::Failed:       return "failed";
    }
    return "failed";
}

SnapshotSessionState sessionStateFromSql(std::string_view text) noexcept {
    if (text == "active") return SnapshotSessionState::Active;
    if (text == "restored") return SnapshotSessionState::Restored;
    if (text == "system_reboot") return SnapshotSessionState::SystemReboot;
    return SnapshotSessionState::Failed;
}

std::string priorityToString(ProcessPriority p) {
    switch (p) {
        case ProcessPriority::Idle:        return "idle";
        case ProcessPriority::BelowNormal: return "below_normal";
        case ProcessPriority::Normal:      return "normal";
        case ProcessPriority::AboveNormal: return "above_normal";
        case ProcessPriority::High:        return "high";
    }
    return "normal";
}

std::optional<ProcessPriority> priorityFromString(std::string_view s) noexcept {
    const std::string low = toLowerAscii(s);
    if (low == "idle") return ProcessPriority::Idle;
    if (low == "below_normal") return ProcessPriority::BelowNormal;
    if (low == "normal") return ProcessPriority::Normal;
    if (low == "above_normal") return ProcessPriority::AboveNormal;
    if (low == "high") return ProcessPriority::High;
    return std::nullopt;
}

std::string flowToString(automation::AudioDataFlow f) {
    return (f == automation::AudioDataFlow::Capture) ? "capture" : "render";
}

automation::AudioDataFlow flowFromString(std::string_view s) noexcept {
    return (toLowerAscii(s) == "capture")
        ? automation::AudioDataFlow::Capture
        : automation::AudioDataFlow::Render;
}

std::string roleToString(automation::AudioEndpointRole r) {
    switch (r) {
        case automation::AudioEndpointRole::Console:        return "console";
        case automation::AudioEndpointRole::Multimedia:     return "multimedia";
        case automation::AudioEndpointRole::Communications: return "communications";
    }
    return "console";
}

automation::AudioEndpointRole roleFromString(std::string_view s) noexcept {
    const std::string low = toLowerAscii(s);
    if (low == "multimedia") return automation::AudioEndpointRole::Multimedia;
    if (low == "communications") return automation::AudioEndpointRole::Communications;
    return automation::AudioEndpointRole::Console;
}

nlohmann::json serializeSnapshotValues(const SnapshotSettingValues& v) {
    nlohmann::json j = nlohmann::json::object();
    if (v.powerPlanGuid.has_value()) {
        j["powerPlanGuid"] = *v.powerPlanGuid;
    }
    if (v.audio.has_value()) {
        j["audio"] = nlohmann::json{
            {"deviceId", v.audio->deviceId},
            {"flow", flowToString(v.audio->flow)},
            {"role", roleToString(v.audio->role)},
            {"volumeScalar", v.audio->volumeScalar},
            {"muted", v.audio->muted},
        };
    }
    if (!v.processPriorities.empty()) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& pp : v.processPriorities) {
            arr.push_back(nlohmann::json{
                {"gameId", pp.gameId},
                {"pid", pp.pid},
                {"creationTimeFileTime", pp.creationTimeFileTime},
                {"capturedPriority", priorityToString(pp.capturedPriority)},
                {"appliedPriority", priorityToString(pp.appliedPriority)},
            });
        }
        j["processPriorities"] = std::move(arr);
    }
    return j;
}

SnapshotSettingValues deserializeSnapshotValues(std::string_view jsonText) {
    SnapshotSettingValues out;
    if (jsonText.empty()) {
        return out;
    }
    try {
        const auto j = nlohmann::json::parse(jsonText);
        if (!j.is_object()) {
            return out;
        }
        if (j.contains("powerPlanGuid") && j["powerPlanGuid"].is_string()) {
            out.powerPlanGuid = j["powerPlanGuid"].get<std::string>();
        }
        if (j.contains("audio") && j["audio"].is_object()) {
            const auto& a = j["audio"];
            AudioSnapshotValue audio;
            audio.deviceId = a.value("deviceId", std::string{});
            audio.flow = flowFromString(a.value("flow", std::string{"render"}));
            audio.role = roleFromString(a.value("role", std::string{"console"}));
            audio.volumeScalar = a.value("volumeScalar", 0.0f);
            audio.muted = a.value("muted", false);
            out.audio = std::move(audio);
        }
        if (j.contains("processPriorities") && j["processPriorities"].is_array()) {
            for (const auto& item : j["processPriorities"]) {
                if (!item.is_object()) {
                    continue;
                }
                TrackedProcessPriorityState st;
                st.gameId = item.value("gameId", std::string{});
                st.pid = item.value("pid", uint32_t{0});
                st.creationTimeFileTime = item.value("creationTimeFileTime", uint64_t{0});
                st.capturedPriority = priorityFromString(item.value("capturedPriority", std::string{"normal"}))
                    .value_or(ProcessPriority::Normal);
                st.appliedPriority = priorityFromString(item.value("appliedPriority", std::string{"normal"}))
                    .value_or(ProcessPriority::Normal);
                if (st.pid != 0u) {
                    out.processPriorities.push_back(std::move(st));
                }
            }
        }
    } catch (...) {
        // Resilient best-effort parse
    }
    return out;
}

std::vector<std::string> deserializeStringArray(std::string_view jsonText) {
    std::vector<std::string> out;
    if (jsonText.empty()) {
        return out;
    }
    try {
        const auto j = nlohmann::json::parse(jsonText);
        if (j.is_array()) {
            for (const auto& el : j) {
                if (el.is_string()) {
                    out.push_back(el.get<std::string>());
                }
            }
        }
    } catch (...) {
    }
    return out;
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
            .message = "SQLite gaming snapshot operation failed: " + detail,
            .win32Error = 0,
            .context = context,
        });
    }
    return Result<void>::ok();
}

bool audioMatchesApplied(
    const automation::AudioEndpointState& live,
    const AudioSnapshotValue& applied) noexcept {
    const float diff = std::fabs(live.volumeScalar - applied.volumeScalar);
    return diff <= automation::kAudioVolumeVerifyEpsilon && live.muted == applied.muted;
}

} // namespace

// ============================================================================
// SqlitePreGameSnapshotStore
// ============================================================================

SqlitePreGameSnapshotStore::SqlitePreGameSnapshotStore(std::filesystem::path dbPath)
    : dbPath_(std::move(dbPath)) {}

SqlitePreGameSnapshotStore::~SqlitePreGameSnapshotStore() {
    close();
}

Result<void> SqlitePreGameSnapshotStore::open() {
    std::lock_guard<std::mutex> lock(mutex_);
    return openUnlocked();
}

void SqlitePreGameSnapshotStore::close() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    closeUnlocked();
}

void SqlitePreGameSnapshotStore::closeUnlocked() noexcept {
    if (db_ != nullptr) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
}

Result<void> SqlitePreGameSnapshotStore::openUnlocked() {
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
            .message = "Failed to open SQLite pre_game_snapshot database.",
            .win32Error = 0,
            .context = "SqlitePreGameSnapshotStore::open",
        });
    }

    sqlite3_busy_timeout(db_, 5000);

    if (auto res = execSql(
            db_,
            "PRAGMA foreign_keys = ON; PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL;",
            "SqlitePreGameSnapshotStore::pragma");
        !res) {
        closeUnlocked();
        return res;
    }

    static constexpr const char* kSchemaSql =
        "CREATE TABLE IF NOT EXISTS pre_game_snapshot ("
        "  id                   INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  session_state        TEXT    NOT NULL CHECK ("
        "      session_state IN ('active', 'restored', 'system_reboot', 'failed')"
        "  ),"
        "  system_boot_time     INTEGER NOT NULL,"
        "  created_utc_ms       INTEGER NOT NULL,"
        "  updated_utc_ms       INTEGER NOT NULL,"
        "  captured_values_json TEXT    NOT NULL,"
        "  applied_values_json  TEXT    NOT NULL,"
        "  active_game_ids_json TEXT    NOT NULL DEFAULT '[]'"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_pre_game_snapshot_state "
        "ON pre_game_snapshot (session_state);"
        "CREATE TABLE IF NOT EXISTS game_sessions ("
        "  id                   INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  game_id              TEXT    NOT NULL,"
        "  game_title           TEXT    NOT NULL,"
        "  started_utc_ms       INTEGER NOT NULL,"
        "  ended_utc_ms         INTEGER,"
        "  duration_seconds     INTEGER NOT NULL DEFAULT 0,"
        "  interrupted          INTEGER NOT NULL DEFAULT 0 CHECK (interrupted IN (0, 1)),"
        "  metrics_summary_json TEXT    NOT NULL DEFAULT '{}'"
        ");";

    if (auto res = execSql(db_, kSchemaSql, "SqlitePreGameSnapshotStore::schema"); !res) {
        closeUnlocked();
        return res;
    }

    return Result<void>::ok();
}

Result<int64_t> SqlitePreGameSnapshotStore::insertActiveSnapshot(const PreGameSnapshotRecord& record) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto res = openUnlocked(); !res) {
        return Result<int64_t>::err(std::move(res).error());
    }

    static constexpr const char* kSql =
        "INSERT INTO pre_game_snapshot ("
        "  session_state, system_boot_time, created_utc_ms, updated_utc_ms,"
        "  captured_values_json, applied_values_json, active_game_ids_json"
        ") VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7);";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, kSql, -1, &stmt, nullptr) != SQLITE_OK || !stmt) {
        return Result<int64_t>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to prepare insertActiveSnapshot: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqlitePreGameSnapshotStore::insertActiveSnapshot",
        });
    }

    const std::string stateStr = sessionStateToSql(record.state);
    const std::string capturedStr = serializeSnapshotValues(record.capturedValues).dump();
    const std::string appliedStr = serializeSnapshotValues(record.appliedValues).dump();
    const std::string gameIdsStr = nlohmann::json(record.activeGameIds).dump();

    sqlite3_bind_text(stmt, 1, stateStr.c_str(), static_cast<int>(stateStr.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, record.systemBootTimeMs);
    sqlite3_bind_int64(stmt, 3, record.createdUtcMs);
    sqlite3_bind_int64(stmt, 4, record.updatedUtcMs);
    sqlite3_bind_text(stmt, 5, capturedStr.c_str(), static_cast<int>(capturedStr.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, appliedStr.c_str(), static_cast<int>(appliedStr.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, gameIdsStr.c_str(), static_cast<int>(gameIdsStr.size()), SQLITE_TRANSIENT);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE) {
        return Result<int64_t>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to insert pre_game_snapshot: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqlitePreGameSnapshotStore::insertActiveSnapshot",
        });
    }

    return Result<int64_t>::ok(sqlite3_last_insert_rowid(db_));
}

Result<void> SqlitePreGameSnapshotStore::updateSnapshot(const PreGameSnapshotRecord& record) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto res = openUnlocked(); !res) {
        return res;
    }

    static constexpr const char* kSql =
        "UPDATE pre_game_snapshot SET "
        "  session_state = ?1,"
        "  updated_utc_ms = ?2,"
        "  captured_values_json = ?3,"
        "  applied_values_json = ?4,"
        "  active_game_ids_json = ?5 "
        "WHERE id = ?6;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, kSql, -1, &stmt, nullptr) != SQLITE_OK || !stmt) {
        return Result<void>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to prepare updateSnapshot: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqlitePreGameSnapshotStore::updateSnapshot",
        });
    }

    const std::string stateStr = sessionStateToSql(record.state);
    const std::string capturedStr = serializeSnapshotValues(record.capturedValues).dump();
    const std::string appliedStr = serializeSnapshotValues(record.appliedValues).dump();
    const std::string gameIdsStr = nlohmann::json(record.activeGameIds).dump();

    sqlite3_bind_text(stmt, 1, stateStr.c_str(), static_cast<int>(stateStr.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, record.updatedUtcMs);
    sqlite3_bind_text(stmt, 3, capturedStr.c_str(), static_cast<int>(capturedStr.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, appliedStr.c_str(), static_cast<int>(appliedStr.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, gameIdsStr.c_str(), static_cast<int>(gameIdsStr.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 6, record.id);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE) {
        return Result<void>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to update pre_game_snapshot: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqlitePreGameSnapshotStore::updateSnapshot",
        });
    }
    return Result<void>::ok();
}

Result<void> SqlitePreGameSnapshotStore::markSnapshotState(
    int64_t snapshotId,
    SnapshotSessionState newState,
    int64_t updatedUtcMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto res = openUnlocked(); !res) {
        return res;
    }

    static constexpr const char* kSql =
        "UPDATE pre_game_snapshot SET session_state = ?1, updated_utc_ms = ?2 WHERE id = ?3;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, kSql, -1, &stmt, nullptr) != SQLITE_OK || !stmt) {
        return Result<void>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to prepare markSnapshotState: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqlitePreGameSnapshotStore::markSnapshotState",
        });
    }

    const std::string stateStr = sessionStateToSql(newState);
    sqlite3_bind_text(stmt, 1, stateStr.c_str(), static_cast<int>(stateStr.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, updatedUtcMs);
    sqlite3_bind_int64(stmt, 3, snapshotId);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE) {
        return Result<void>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to update snapshot state: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqlitePreGameSnapshotStore::markSnapshotState",
        });
    }
    return Result<void>::ok();
}

Result<std::vector<PreGameSnapshotRecord>> SqlitePreGameSnapshotStore::findActiveSnapshots() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_ == nullptr) {
        // Lazy open (mutable mutex + const method)
        auto* self = const_cast<SqlitePreGameSnapshotStore*>(this);
        if (auto res = self->openUnlocked(); !res) {
            return Result<std::vector<PreGameSnapshotRecord>>::err(std::move(res).error());
        }
    }

    static constexpr const char* kSql =
        "SELECT id, session_state, system_boot_time, created_utc_ms, updated_utc_ms,"
        "       captured_values_json, applied_values_json, active_game_ids_json "
        "FROM pre_game_snapshot "
        "WHERE session_state = 'active' "
        "ORDER BY id ASC;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, kSql, -1, &stmt, nullptr) != SQLITE_OK || !stmt) {
        return Result<std::vector<PreGameSnapshotRecord>>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to prepare findActiveSnapshots: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqlitePreGameSnapshotStore::findActiveSnapshots",
        });
    }

    auto readText = [](sqlite3_stmt* s, int col) -> std::string {
        const unsigned char* p = sqlite3_column_text(s, col);
        const int n = sqlite3_column_bytes(s, col);
        if (!p || n <= 0) {
            return {};
        }
        return std::string(reinterpret_cast<const char*>(p), static_cast<size_t>(n));
    };

    std::vector<PreGameSnapshotRecord> rows;
    while (true) {
        const int rc = sqlite3_step(stmt);
        if (rc == SQLITE_ROW) {
            PreGameSnapshotRecord rec;
            rec.id = sqlite3_column_int64(stmt, 0);
            rec.state = sessionStateFromSql(readText(stmt, 1));
            rec.systemBootTimeMs = sqlite3_column_int64(stmt, 2);
            rec.createdUtcMs = sqlite3_column_int64(stmt, 3);
            rec.updatedUtcMs = sqlite3_column_int64(stmt, 4);
            rec.capturedValues = deserializeSnapshotValues(readText(stmt, 5));
            rec.appliedValues = deserializeSnapshotValues(readText(stmt, 6));
            rec.activeGameIds = deserializeStringArray(readText(stmt, 7));
            rows.push_back(std::move(rec));
        } else if (rc == SQLITE_DONE) {
            break;
        } else {
            sqlite3_finalize(stmt);
            return Result<std::vector<PreGameSnapshotRecord>>::err(Error{
                .code = ErrorCode::StorageError,
                .message = std::string("Failed to query active snapshots: ") + sqlite3_errmsg(db_),
                .win32Error = 0,
                .context = "SqlitePreGameSnapshotStore::findActiveSnapshots",
            });
        }
    }

    sqlite3_finalize(stmt);
    return Result<std::vector<PreGameSnapshotRecord>>::ok(std::move(rows));
}

Result<size_t> SqlitePreGameSnapshotStore::closeInterruptedGameSessions(int64_t fallbackEndedUtcMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto res = openUnlocked(); !res) {
        return Result<size_t>::err(std::move(res).error());
    }

    static constexpr const char* kSql =
        "UPDATE game_sessions SET "
        "  ended_utc_ms = CASE WHEN ?1 > started_utc_ms THEN ?1 ELSE started_utc_ms END,"
        "  duration_seconds = CASE WHEN ?1 > started_utc_ms THEN (?1 - started_utc_ms) / 1000 ELSE 0 END,"
        "  interrupted = 1 "
        "WHERE ended_utc_ms IS NULL;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, kSql, -1, &stmt, nullptr) != SQLITE_OK || !stmt) {
        return Result<size_t>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to prepare closeInterruptedGameSessions: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqlitePreGameSnapshotStore::closeInterruptedGameSessions",
        });
    }

    sqlite3_bind_int64(stmt, 1, fallbackEndedUtcMs);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE) {
        return Result<size_t>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to close interrupted game sessions: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqlitePreGameSnapshotStore::closeInterruptedGameSessions",
        });
    }

    const int changed = sqlite3_changes(db_);
    return Result<size_t>::ok(changed > 0 ? static_cast<size_t>(changed) : 0u);
}

// ============================================================================
// GameProfileLifecycle
// ============================================================================

GameProfileLifecycle::GameProfileLifecycle(GameProfileLifecycleDependencies deps)
    : deps_(std::move(deps)) {}

Result<void> GameProfileLifecycle::validateProfileConfig(const GamingProfileConfig& profile) {
    if (profile.profileId.empty()) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Gaming profile must have a non-empty profileId.",
            .win32Error = 0,
            .context = "GameProfileLifecycle::validateProfileConfig",
        });
    }
    if (profile.powerPlanGuid.has_value() && !isValidGuidFormat(*profile.powerPlanGuid)) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Invalid powerPlanGuid format in gaming profile.",
            .win32Error = 0,
            .context = "GameProfileLifecycle::validateProfileConfig",
        });
    }
    if (profile.audioVolumeScalar.has_value()) {
        const float v = *profile.audioVolumeScalar;
        if (!std::isfinite(v) || v < 0.0f || v > 1.0f) {
            return Result<void>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "audioVolumeScalar must be finite and within [0.0, 1.0].",
                .win32Error = 0,
                .context = "GameProfileLifecycle::validateProfileConfig",
            });
        }
    }
    if (!std::isfinite(profile.hud.opacity) || profile.hud.opacity < 0.1 || profile.hud.opacity > 1.0) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "HUD opacity must be within [0.1, 1.0].",
            .win32Error = 0,
            .context = "GameProfileLifecycle::validateProfileConfig",
        });
    }
    return Result<void>::ok();
}

Result<GamingProfileConfig> GameProfileLifecycle::parseProfileConfigJson(std::string_view jsonText) {
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(jsonText);
    } catch (const std::exception& ex) {
        return Result<GamingProfileConfig>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = std::string("Invalid gaming profile JSON: ") + ex.what(),
            .win32Error = 0,
            .context = "GameProfileLifecycle::parseProfileConfigJson",
        });
    }

    if (!j.is_object()) {
        return Result<GamingProfileConfig>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Gaming profile JSON root must be an object.",
            .win32Error = 0,
            .context = "GameProfileLifecycle::parseProfileConfigJson",
        });
    }

    // Strict RS-09 VERIFIED (DECIDED) guard: reject any default audio device switching fields.
    static constexpr std::array<const char*, 6> kForbiddenRs09Keys = {
        "defaultAudioDevice",
        "defaultAudioDeviceId",
        "setDefaultDevice",
        "setDefaultAudioDevice",
        "audioDefaultDevice",
        "policyConfigDeviceId",
    };
    for (const char* forbiddenKey : kForbiddenRs09Keys) {
        if (j.contains(forbiddenKey)) {
            return Result<GamingProfileConfig>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = std::string("Default audio device switching ('") + forbiddenKey +
                           "') is forbidden in v1.0 per RS-09 VERIFIED (DECIDED). Use public WASAPI volume/mute only.",
                .win32Error = 0,
                .context = "GameProfileLifecycle::parseProfileConfigJson(RS-09)",
            });
        }
    }

    GamingProfileConfig cfg;
    cfg.profileId = j.value("profileId", std::string{});
    cfg.name = j.value("name", cfg.profileId);

    if (j.contains("powerPlanGuid") && j["powerPlanGuid"].is_string()) {
        const std::string g = toLowerAscii(j["powerPlanGuid"].get<std::string>());
        if (!g.empty()) {
            cfg.powerPlanGuid = g;
        }
    }

    cfg.audioDeviceId = j.value("audioDeviceId", std::string{});
    cfg.audioFlow = flowFromString(j.value("audioFlow", std::string{"render"}));
    cfg.audioRole = roleFromString(j.value("audioRole", std::string{"console"}));

    if (j.contains("audioVolumeScalar") && j["audioVolumeScalar"].is_number()) {
        cfg.audioVolumeScalar = j["audioVolumeScalar"].get<float>();
    }
    if (j.contains("audioMuted") && j["audioMuted"].is_boolean()) {
        cfg.audioMuted = j["audioMuted"].get<bool>();
    }
    if (j.contains("gameProcessPriority") && j["gameProcessPriority"].is_string()) {
        const auto parsedPrio = priorityFromString(j["gameProcessPriority"].get<std::string>());
        if (!parsedPrio.has_value()) {
            return Result<GamingProfileConfig>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Unsupported or forbidden gameProcessPriority (Realtime is excluded).",
                .win32Error = 0,
                .context = "GameProfileLifecycle::parseProfileConfigJson",
            });
        }
        cfg.gameProcessPriority = *parsedPrio;
    }

    if (j.contains("hud") && j["hud"].is_object()) {
        const auto& h = j["hud"];
        cfg.hud.enabled = h.value("enabled", false);
        cfg.hud.opacity = h.value("opacity", 0.85);
        cfg.hud.showCpu = h.value("showCpu", true);
        cfg.hud.showGpu = h.value("showGpu", true);
        cfg.hud.showRam = h.value("showRam", true);
        cfg.hud.showFps = h.value("showFps", false);
        cfg.hud.showSessionTimer = h.value("showSessionTimer", true);
    }

    if (auto validRes = validateProfileConfig(cfg); !validRes) {
        return Result<GamingProfileConfig>::err(std::move(validRes).error());
    }

    return Result<GamingProfileConfig>::ok(std::move(cfg));
}

Result<void> GameProfileLifecycle::registerProfile(GamingProfileConfig profile) {
    if (auto res = validateProfileConfig(profile); !res) {
        return res;
    }
    if (profile.powerPlanGuid.has_value()) {
        profile.powerPlanGuid = toLowerAscii(*profile.powerPlanGuid);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    profiles_[profile.profileId] = std::move(profile);
    return Result<void>::ok();
}

void GameProfileLifecycle::setDefaultProfile(GamingProfileConfig profile) {
    if (profile.powerPlanGuid.has_value()) {
        profile.powerPlanGuid = toLowerAscii(*profile.powerPlanGuid);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    defaultProfile_ = std::move(profile);
}

std::optional<GamingProfileConfig> GameProfileLifecycle::profileForGame(const GameEntry& game) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!game.profileId.empty()) {
        if (auto it = profiles_.find(game.profileId); it != profiles_.end()) {
            return it->second;
        }
    }
    if (auto it = profiles_.find(game.id); it != profiles_.end()) {
        return it->second;
    }
    return defaultProfile_;
}

int64_t GameProfileLifecycle::nowUtcMs() const {
    if (deps_.utcClockMsProvider) {
        return deps_.utcClockMsProvider();
    }
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

int64_t GameProfileLifecycle::currentBootTimeUtcMs() const {
    if (deps_.bootTimeUtcMsProvider) {
        return deps_.bootTimeUtcMsProvider();
    }
    const auto nowMs = nowUtcMs();
    const auto uptimeMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    return nowMs - uptimeMs;
}

void GameProfileLifecycle::recordAuditBestEffort(
    std::string_view action,
    std::string_view target,
    std::string_view previousJson,
    std::string_view newJson,
    AuditResult status,
    std::string_view errorMsg) const {
    if (!deps_.auditRepository) {
        return;
    }
    AuditEntry entry;
    entry.timestampUtcMs = nowUtcMs();
    entry.module = "gaming";
    entry.action = std::string(action);
    entry.target = std::string(target);
    entry.previousStateJson = std::string(previousJson);
    entry.newStateJson = std::string(newJson);
    entry.elevated = false;
    entry.reversible = false;
    entry.resultStatus = AuditResult::Pending;
    auto idRes = deps_.auditRepository->append(entry);
    if (idRes) {
        (void)deps_.auditRepository->updateResult(idRes.value(), status, errorMsg);
    }
}

void GameProfileLifecycle::notifyHud(bool enabled, const HudConfig& config) const {
    if (deps_.onHudStateChanged) {
        deps_.onHudStateChanged(enabled, config);
    }
}

Result<void> GameProfileLifecycle::ensureBaselineCapturedLocked(
    const GamingProfileConfig& profile,
    SnapshotSettingValues& capturedValues) const {
    // Capture Power Plan baseline ONLY if not yet captured (0 -> 1 invariant).
    if (profile.powerPlanGuid.has_value() && !capturedValues.powerPlanGuid.has_value() &&
        deps_.powerPlanAdapter) {
        auto activeRes = deps_.powerPlanAdapter->activePowerPlanGuid();
        if (!activeRes) {
            return Result<void>::err(std::move(activeRes).error());
        }
        capturedValues.powerPlanGuid = toLowerAscii(activeRes.value());
    }

    // Capture public WASAPI audio baseline ONLY if not yet captured (RS-09).
    if ((profile.audioVolumeScalar.has_value() || profile.audioMuted.has_value()) &&
        !capturedValues.audio.has_value() && deps_.audioAdapter) {
        auto stateRes = deps_.audioAdapter->readEndpointState(
            profile.audioDeviceId, profile.audioFlow, profile.audioRole);
        if (!stateRes) {
            return Result<void>::err(std::move(stateRes).error());
        }
        AudioSnapshotValue snap;
        snap.deviceId = stateRes.value().deviceId;
        snap.flow = profile.audioFlow;
        snap.role = profile.audioRole;
        snap.volumeScalar = stateRes.value().volumeScalar;
        snap.muted = stateRes.value().muted;
        capturedValues.audio = std::move(snap);
    }

    return Result<void>::ok();
}

Result<void> GameProfileLifecycle::applyPersistentProfileLocked(
    const GamingProfileConfig& profile,
    bool checkVerifyFirstAgainstPreviousApplied,
    SnapshotSettingValues& appliedValues,
    std::vector<std::string>& warnings) {
    // 1. Power Plan
    if (profile.powerPlanGuid.has_value() && deps_.powerPlanAdapter) {
        const std::string targetGuid = toLowerAscii(*profile.powerPlanGuid);
        bool skipDueToManualOverride = false;
        if (checkVerifyFirstAgainstPreviousApplied && appliedValues.powerPlanGuid.has_value()) {
            auto liveRes = deps_.powerPlanAdapter->activePowerPlanGuid();
            if (liveRes && toLowerAscii(liveRes.value()) != toLowerAscii(*appliedValues.powerPlanGuid)) {
                skipDueToManualOverride = true;
                warnings.push_back("Skipped power plan switch because user manually changed power plan during gameplay.");
            }
        }
        if (!skipDueToManualOverride) {
            auto setRes = deps_.powerPlanAdapter->setActivePowerPlan(targetGuid);
            if (!setRes) {
                return setRes;
            }
            appliedValues.powerPlanGuid = targetGuid;
        }
    }

    // 2. Public WASAPI Audio Volume / Mute (RS-09 VERIFIED DECIDED — zero IPolicyConfig)
    if ((profile.audioVolumeScalar.has_value() || profile.audioMuted.has_value()) && deps_.audioAdapter) {
        bool skipDueToManualOverride = false;
        if (checkVerifyFirstAgainstPreviousApplied && appliedValues.audio.has_value()) {
            auto liveRes = deps_.audioAdapter->readEndpointState(
                appliedValues.audio->deviceId,
                appliedValues.audio->flow,
                appliedValues.audio->role);
            if (liveRes && !audioMatchesApplied(liveRes.value(), *appliedValues.audio)) {
                skipDueToManualOverride = true;
                warnings.push_back("Skipped WASAPI audio switch because user manually changed volume/mute during gameplay.");
            }
        }
        if (!skipDueToManualOverride) {
            auto applyRes = deps_.audioAdapter->applyEndpointState(
                profile.audioDeviceId,
                profile.audioFlow,
                profile.audioRole,
                profile.audioVolumeScalar,
                profile.audioMuted);
            if (!applyRes) {
                return Result<void>::err(std::move(applyRes).error());
            }
            AudioSnapshotValue applied;
            applied.deviceId = applyRes.value().deviceId;
            applied.flow = profile.audioFlow;
            applied.role = profile.audioRole;
            applied.volumeScalar = applyRes.value().volumeScalar;
            applied.muted = applyRes.value().muted;
            appliedValues.audio = std::move(applied);
        }
    }

    return Result<void>::ok();
}

void GameProfileLifecycle::applyGameProcessPriorityLocked(
    ActiveGameFrame& frame,
    SnapshotSettingValues& capturedValues,
    SnapshotSettingValues& appliedValues,
    std::vector<std::string>& warnings) {
    if (!frame.profile.gameProcessPriority.has_value() || !deps_.processAdapter || frame.rootPid == 0u) {
        return;
    }

    auto enumRes = deps_.processAdapter->enumerateProcesses();
    if (!enumRes) {
        warnings.push_back("Unable to inspect process before priority boost: " + enumRes.error().message);
        return;
    }

    const ProcessInfo* targetProc = nullptr;
    for (const auto& p : enumRes.value()) {
        if (p.pid == frame.rootPid) {
            targetProc = &p;
            break;
        }
    }
    if (!targetProc) {
        warnings.push_back("Game process exited before priority boost could be applied.");
        return;
    }

    // Strict (PID + CreationTime) & ProtectedProcessGuard enforcement
    auto guardRes = deps_.processGuard.validateMutationTarget(
        *targetProc, frame.rootPid, frame.rootCreationTimeFileTime);
    if (!guardRes) {
        warnings.push_back("Refused process priority mutation: " + guardRes.error().message);
        return;
    }

    const ProcessPriority capturedPrio = targetProc->priority;
    const ProcessPriority desiredPrio = *frame.profile.gameProcessPriority;

    auto setRes = deps_.processAdapter->setPriorityClass(
        frame.rootPid, frame.rootCreationTimeFileTime, desiredPrio);
    if (!setRes) {
        warnings.push_back("Failed to apply game process priority: " + setRes.error().message);
        return;
    }

    TrackedProcessPriorityState st;
    st.gameId = frame.game.id;
    st.pid = frame.rootPid;
    st.creationTimeFileTime = frame.rootCreationTimeFileTime;
    st.capturedPriority = capturedPrio;
    st.appliedPriority = desiredPrio;

    frame.priorityState = st;
    capturedValues.processPriorities.push_back(st);
    appliedValues.processPriorities.push_back(st);
}

void GameProfileLifecycle::restoreSingleProcessPriorityLocked(
    const TrackedProcessPriorityState& procState,
    bool rebootDetected,
    RecoveryReport& report) {
    if (rebootDetected) {
        ++report.processPrioritiesSkippedReboot;
        return;
    }
    if (!deps_.processAdapter || procState.pid == 0u) {
        ++report.processPrioritiesSkippedStaleOrDead;
        return;
    }

    auto enumRes = deps_.processAdapter->enumerateProcesses();
    if (!enumRes) {
        ++report.processPrioritiesSkippedStaleOrDead;
        report.warnings.push_back("Process enumeration failed during priority restore: " + enumRes.error().message);
        return;
    }

    const ProcessInfo* liveProc = nullptr;
    for (const auto& p : enumRes.value()) {
        if (p.pid == procState.pid) {
            liveProc = &p;
            break;
        }
    }
    if (!liveProc) {
        // Game already exited or crashed — normal for Scenarios 1/2/6
        ++report.processPrioritiesSkippedStaleOrDead;
        return;
    }

    // Strict (PID + CreationTime) & ProtectedProcessGuard verification against PID reuse
    auto guardRes = deps_.processGuard.validateMutationTarget(
        *liveProc, procState.pid, procState.creationTimeFileTime);
    if (!guardRes) {
        ++report.processPrioritiesSkippedStaleOrDead;
        report.warnings.push_back("Skipped priority restore (stale PID / protected): " + guardRes.error().message);
        return;
    }

    // VerifyFirst: only restore if live priority still equals appliedPriority
    if (liveProc->priority != procState.appliedPriority) {
        ++report.processPrioritiesSkippedManualOverride;
        report.warnings.push_back("Skipped process priority restore because user changed priority manually.");
        return;
    }

    auto setRes = deps_.processAdapter->setPriorityClass(
        procState.pid, procState.creationTimeFileTime, procState.capturedPriority);
    if (!setRes) {
        if (setRes.error().code == ErrorCode::StaleTarget || setRes.error().code == ErrorCode::NotFound) {
            ++report.processPrioritiesSkippedStaleOrDead;
        } else {
            report.warnings.push_back("Failed to restore process priority: " + setRes.error().message);
        }
        return;
    }

    ++report.processPrioritiesRestored;
}

RecoveryReport GameProfileLifecycle::restoreSnapshotLocked(
    const PreGameSnapshotRecord& snapshot,
    bool rebootDetected) {
    RecoveryReport report;
    report.recoveredAny = true;
    report.rebootDetected = rebootDetected;

    // 1. Restore Power Plan (VerifyFirst: live == appliedValue)
    if (snapshot.capturedValues.powerPlanGuid.has_value() &&
        snapshot.appliedValues.powerPlanGuid.has_value() &&
        deps_.powerPlanAdapter) {
        auto liveRes = deps_.powerPlanAdapter->activePowerPlanGuid();
        if (!liveRes) {
            report.warnings.push_back("Failed to query live power plan during restore: " + liveRes.error().message);
        } else {
            const std::string liveGuid = toLowerAscii(liveRes.value());
            const std::string appliedGuid = toLowerAscii(*snapshot.appliedValues.powerPlanGuid);
            const std::string capturedGuid = toLowerAscii(*snapshot.capturedValues.powerPlanGuid);

            if (liveGuid == appliedGuid) {
                if (liveGuid != capturedGuid) {
                    auto setRes = deps_.powerPlanAdapter->setActivePowerPlan(capturedGuid);
                    if (setRes) {
                        report.powerPlanRestored = true;
                    } else {
                        report.warnings.push_back("Failed to restore power plan: " + setRes.error().message);
                    }
                } else {
                    report.powerPlanRestored = true;
                }
            } else {
                // Scenario 5: user manually changed power plan during gameplay — preserve user choice!
                report.powerPlanSkippedManualOverride = true;
                report.warnings.push_back(
                    "Preserved manual user power plan change (" + liveGuid + " != applied " + appliedGuid + ").");
            }
        }
    }

    // 2. Restore Public WASAPI Audio Volume / Mute (RS-09, VerifyFirst: live == appliedValue)
    if (snapshot.capturedValues.audio.has_value() &&
        snapshot.appliedValues.audio.has_value() &&
        deps_.audioAdapter) {
        const auto& capturedAudio = *snapshot.capturedValues.audio;
        const auto& appliedAudio = *snapshot.appliedValues.audio;

        auto liveRes = deps_.audioAdapter->readEndpointState(
            appliedAudio.deviceId, appliedAudio.flow, appliedAudio.role);
        if (!liveRes) {
            report.warnings.push_back("Failed to query live WASAPI endpoint during restore: " + liveRes.error().message);
        } else if (audioMatchesApplied(liveRes.value(), appliedAudio)) {
            auto applyRes = deps_.audioAdapter->applyEndpointState(
                capturedAudio.deviceId,
                capturedAudio.flow,
                capturedAudio.role,
                capturedAudio.volumeScalar,
                capturedAudio.muted);
            if (applyRes) {
                report.audioRestored = true;
            } else {
                report.warnings.push_back("Failed to restore WASAPI audio state: " + applyRes.error().message);
            }
        } else {
            // Scenario 5: user manually adjusted volume or mute during gameplay — preserve user choice!
            report.audioSkippedManualOverride = true;
            report.warnings.push_back("Preserved manual user WASAPI volume/mute change made during gameplay.");
        }
    }

    // 3. Restore Process Priorities (skipped completely on reboot; VerifyFirst + PID+CreationTime otherwise)
    for (const auto& procState : snapshot.appliedValues.processPriorities) {
        restoreSingleProcessPriorityLocked(procState, rebootDetected, report);
    }

    report.finalSnapshotState = rebootDetected
        ? SnapshotSessionState::SystemReboot
        : SnapshotSessionState::Restored;

    if (deps_.snapshotStore && snapshot.id > 0) {
        auto markRes = deps_.snapshotStore->markSnapshotState(
            snapshot.id, *report.finalSnapshotState, nowUtcMs());
        if (!markRes) {
            report.warnings.push_back("Failed to mark snapshot terminal state: " + markRes.error().message);
            report.finalSnapshotState = SnapshotSessionState::Failed;
        }
    }

    return report;
}

Result<RecoveryReport> GameProfileLifecycle::recoverOnStartup() {
    std::lock_guard<std::mutex> lock(mutex_);

    RecoveryReport combined;
    if (!deps_.snapshotStore) {
        return Result<RecoveryReport>::ok(combined);
    }

    auto activeRes = deps_.snapshotStore->findActiveSnapshots();
    if (!activeRes) {
        return Result<RecoveryReport>::err(std::move(activeRes).error());
    }

    const int64_t bootNow = currentBootTimeUtcMs();
    int64_t latestKnownTimestampMs = nowUtcMs();

    for (const auto& snap : activeRes.value()) {
        const int64_t bootDelta = std::llabs(bootNow - snap.systemBootTimeMs);
        const bool rebootDetected = (bootDelta > kBootTimeJitterToleranceMs);

        if (snap.updatedUtcMs > 0) {
            latestKnownTimestampMs = snap.updatedUtcMs;
        }

        RecoveryReport itemReport = restoreSnapshotLocked(snap, rebootDetected);

        combined.recoveredAny = true;
        combined.rebootDetected = combined.rebootDetected || itemReport.rebootDetected;
        combined.finalSnapshotState = itemReport.finalSnapshotState;
        combined.powerPlanRestored = combined.powerPlanRestored || itemReport.powerPlanRestored;
        combined.powerPlanSkippedManualOverride =
            combined.powerPlanSkippedManualOverride || itemReport.powerPlanSkippedManualOverride;
        combined.audioRestored = combined.audioRestored || itemReport.audioRestored;
        combined.audioSkippedManualOverride =
            combined.audioSkippedManualOverride || itemReport.audioSkippedManualOverride;
        combined.processPrioritiesRestored += itemReport.processPrioritiesRestored;
        combined.processPrioritiesSkippedStaleOrDead += itemReport.processPrioritiesSkippedStaleOrDead;
        combined.processPrioritiesSkippedReboot += itemReport.processPrioritiesSkippedReboot;
        combined.processPrioritiesSkippedManualOverride += itemReport.processPrioritiesSkippedManualOverride;
        combined.warnings.insert(
            combined.warnings.end(),
            itemReport.warnings.begin(),
            itemReport.warnings.end());

        const std::string prevJson = serializeSnapshotValues(snap.appliedValues).dump();
        const std::string newJson = serializeSnapshotValues(snap.capturedValues).dump();
        recordAuditBestEffort(
            rebootDetected ? "gaming.reboot_recovery" : "gaming.crash_recovery",
            "pre_game_snapshot:" + std::to_string(snap.id),
            prevJson,
            newJson,
            rebootDetected ? AuditResult::SystemReboot : AuditResult::Success,
            rebootDetected ? "Recovered persistent settings after Windows reboot" : "");
    }

    // Scenario 6: close any unfinished `game_sessions` rows with `interrupted = 1`
    Result<size_t> closedRes = deps_.sessionAnalytics
        ? deps_.sessionAnalytics->recoverInterruptedSessions(latestKnownTimestampMs)
        : deps_.snapshotStore->closeInterruptedGameSessions(latestKnownTimestampMs);
    if (closedRes) {
        combined.interruptedSessionsClosed = closedRes.value();
        if (combined.interruptedSessionsClosed > 0u) {
            combined.recoveredAny = true;
        }
    } else {
        combined.warnings.push_back(
            "Failed to close interrupted game_sessions: " + closedRes.error().message);
    }

    lastRecoveryReport_ = combined;
    return Result<RecoveryReport>::ok(std::move(combined));
}

Result<void> GameProfileLifecycle::onGameEvent(const GameSessionEvent& event) {
    std::optional<std::pair<bool, HudConfig>> hudNotification;
    struct AnalyticsAction {
        enum class Kind { None, Begin, End } kind{Kind::None};
        GameEntry game;
        uint32_t rootPid{0};
        std::string profileId;
        int64_t utcMs{0};
    } analyticsAction;
    Result<void> outcome = Result<void>::ok();

    {
        std::lock_guard<std::mutex> lock(mutex_);

        if (event.type == GameSessionEventType::Started) {
            // Avoid duplicate stack frame for the same already-active game ID
            auto existingIt = std::find_if(
                sessionStack_.begin(),
                sessionStack_.end(),
                [&](const ActiveGameFrame& f) { return f.game.id == event.game.id; });
            if (existingIt != sessionStack_.end()) {
                existingIt->rootPid = event.rootPid;
                existingIt->rootCreationTimeFileTime = event.creationTimeFileTime;
                return Result<void>::ok();
            }

            // Resolve profile for this game (personal -> gameId -> default)
            std::optional<GamingProfileConfig> resolvedProfile;
            if (!event.game.profileId.empty()) {
                if (auto it = profiles_.find(event.game.profileId); it != profiles_.end()) {
                    resolvedProfile = it->second;
                }
            }
            if (!resolvedProfile.has_value()) {
                if (auto it = profiles_.find(event.game.id); it != profiles_.end()) {
                    resolvedProfile = it->second;
                }
            }
            if (!resolvedProfile.has_value()) {
                resolvedProfile = defaultProfile_;
            }
            if (!resolvedProfile.has_value()) {
                // No gaming profile configured: still record session analytics if attached
                if (deps_.sessionAnalytics) {
                    analyticsAction.kind = AnalyticsAction::Kind::Begin;
                    analyticsAction.game = event.game;
                    analyticsAction.rootPid = event.rootPid;
                    analyticsAction.profileId.clear();
                    analyticsAction.utcMs = (event.utcTimestampMs > 0) ? event.utcTimestampMs : nowUtcMs();
                }
            } else {

            const GamingProfileConfig& profile = *resolvedProfile;
            const bool isFirstGame = sessionStack_.empty();

            if (isFirstGame) {
                // Transition 0 -> 1: capture desktop baseline and persist write-ahead snapshot BEFORE applying!
                PreGameSnapshotRecord snap;
                snap.state = SnapshotSessionState::Active;
                snap.systemBootTimeMs = currentBootTimeUtcMs();
                snap.createdUtcMs = nowUtcMs();
                snap.updatedUtcMs = snap.createdUtcMs;
                snap.activeGameIds = {event.game.id};

                if (auto capRes = ensureBaselineCapturedLocked(profile, snap.capturedValues); !capRes) {
                    return capRes;
                }

                // Write-ahead persistence BEFORE OS mutations!
                if (deps_.snapshotStore) {
                    auto idRes = deps_.snapshotStore->insertActiveSnapshot(snap);
                    if (!idRes) {
                        return Result<void>::err(std::move(idRes).error());
                    }
                    snap.id = idRes.value();
                }

                ActiveGameFrame frame;
                frame.game = event.game;
                frame.rootPid = event.rootPid;
                frame.rootCreationTimeFileTime = event.creationTimeFileTime;
                frame.profile = profile;

                std::vector<std::string> warnings;
                if (auto applyRes = applyPersistentProfileLocked(profile, false, snap.appliedValues, warnings);
                    !applyRes) {
                    // Roll back snapshot state to failed if initial apply failed
                    if (deps_.snapshotStore && snap.id > 0) {
                        (void)deps_.snapshotStore->markSnapshotState(snap.id, SnapshotSessionState::Failed, nowUtcMs());
                    }
                    return applyRes;
                }

                applyGameProcessPriorityLocked(frame, snap.capturedValues, snap.appliedValues, warnings);

                snap.updatedUtcMs = nowUtcMs();
                if (deps_.snapshotStore && snap.id > 0) {
                    auto updRes = deps_.snapshotStore->updateSnapshot(snap);
                    if (!updRes) {
                        return updRes;
                    }
                }

                sessionStack_.push_back(std::move(frame));
                activeSnapshot_ = std::move(snap);
                effectiveProfile_ = profile;

                recordAuditBestEffort(
                    "gaming.profile_activate",
                    event.game.id,
                    serializeSnapshotValues(activeSnapshot_->capturedValues).dump(),
                    serializeSnapshotValues(activeSnapshot_->appliedValues).dump(),
                    AuditResult::Success,
                    "");

                if (profile.hud.enabled) {
                    hudNotification = std::make_pair(true, profile.hud);
                }
            } else {
                // Transition N -> N+1 (Simultaneous games / Ref-Counted Stack — Scenario 4):
                // Preserve original captured desktop baseline; capture any newly-touched category only.
                PreGameSnapshotRecord& snap = *activeSnapshot_;
                if (auto capRes = ensureBaselineCapturedLocked(profile, snap.capturedValues); !capRes) {
                    return capRes;
                }

                ActiveGameFrame frame;
                frame.game = event.game;
                frame.rootPid = event.rootPid;
                frame.rootCreationTimeFileTime = event.creationTimeFileTime;
                frame.profile = profile;

                std::vector<std::string> warnings;
                if (auto applyRes = applyPersistentProfileLocked(profile, true, snap.appliedValues, warnings);
                    !applyRes) {
                    return applyRes;
                }

                applyGameProcessPriorityLocked(frame, snap.capturedValues, snap.appliedValues, warnings);

                sessionStack_.push_back(std::move(frame));
                snap.activeGameIds.push_back(event.game.id);
                snap.updatedUtcMs = nowUtcMs();
                effectiveProfile_ = profile;

                if (deps_.snapshotStore && snap.id > 0) {
                    auto updRes = deps_.snapshotStore->updateSnapshot(snap);
                    if (!updRes) {
                        return updRes;
                    }
                }

                hudNotification = std::make_pair(profile.hud.enabled, profile.hud);
            }

            if (deps_.sessionAnalytics) {
                analyticsAction.kind = AnalyticsAction::Kind::Begin;
                analyticsAction.game = event.game;
                analyticsAction.rootPid = event.rootPid;
                analyticsAction.profileId = profile.profileId;
                analyticsAction.utcMs = (event.utcTimestampMs > 0) ? event.utcTimestampMs : nowUtcMs();
            }
            } // end resolvedProfile
        } else {
            // GameSessionEventType::Exited
            if (deps_.sessionAnalytics) {
                analyticsAction.kind = AnalyticsAction::Kind::End;
                analyticsAction.game = event.game;
                analyticsAction.utcMs = (event.utcTimestampMs > 0) ? event.utcTimestampMs : nowUtcMs();
            }

            auto it = std::find_if(
                sessionStack_.begin(),
                sessionStack_.end(),
                [&](const ActiveGameFrame& f) { return f.game.id == event.game.id; });
            if (it != sessionStack_.end()) {
                const ActiveGameFrame exitedFrame = *it;
                sessionStack_.erase(it);

                if (sessionStack_.empty()) {
                    // Transition 1 -> 0: full VerifyFirst restoration to desktop baseline!
                    if (activeSnapshot_.has_value()) {
                        const PreGameSnapshotRecord snap = *activeSnapshot_;
                        RecoveryReport report = restoreSnapshotLocked(snap, false);
                        lastRecoveryReport_ = report;

                        recordAuditBestEffort(
                            "gaming.profile_restore",
                            event.game.id,
                            serializeSnapshotValues(snap.appliedValues).dump(),
                            serializeSnapshotValues(snap.capturedValues).dump(),
                            AuditResult::Success,
                            "");
                    }
                    activeSnapshot_.reset();
                    effectiveProfile_.reset();
                    hudNotification = std::make_pair(false, HudConfig{});
                } else {
                    // Transition N -> N-1 (N >= 2): DO NOT restore desktop yet; keep ref-counted stack active!
                    // Restore exited game's process priority if somehow still alive, and re-apply top game's profile.
                    PreGameSnapshotRecord& snap = *activeSnapshot_;
                    if (exitedFrame.priorityState.has_value()) {
                        RecoveryReport tmpReport;
                        restoreSingleProcessPriorityLocked(*exitedFrame.priorityState, false, tmpReport);
                        auto& list = snap.appliedValues.processPriorities;
                        list.erase(
                            std::remove_if(list.begin(), list.end(), [&](const TrackedProcessPriorityState& s) {
                                return s.gameId == exitedFrame.game.id;
                            }),
                            list.end());
                    }

                    snap.activeGameIds.clear();
                    for (const auto& f : sessionStack_) {
                        snap.activeGameIds.push_back(f.game.id);
                    }

                    const GamingProfileConfig& topProfile = sessionStack_.back().profile;
                    std::vector<std::string> warnings;
                    (void)applyPersistentProfileLocked(topProfile, true, snap.appliedValues, warnings);
                    effectiveProfile_ = topProfile;
                    snap.updatedUtcMs = nowUtcMs();

                    if (deps_.snapshotStore && snap.id > 0) {
                        (void)deps_.snapshotStore->updateSnapshot(snap);
                    }

                    hudNotification = std::make_pair(topProfile.hud.enabled, topProfile.hud);
                }
            }
        }
    }

    // Best-effort session analytics lifecycle outside internal mutex (never breaks profile lifecycle)
    if (deps_.sessionAnalytics) {
        if (analyticsAction.kind == AnalyticsAction::Kind::Begin) {
            (void)deps_.sessionAnalytics->beginSession(
                analyticsAction.game,
                analyticsAction.rootPid,
                analyticsAction.profileId,
                analyticsAction.utcMs);
            if (deps_.telemetryHub) {
                deps_.sessionAnalytics->pollActiveSessions(deps_.telemetryHub.get());
            }
        } else if (analyticsAction.kind == AnalyticsAction::Kind::End &&
                   deps_.sessionAnalytics->hasActiveSession(analyticsAction.game.id)) {
            if (deps_.telemetryHub) {
                deps_.sessionAnalytics->pollActiveSessions(deps_.telemetryHub.get());
            }
            (void)deps_.sessionAnalytics->endSession(analyticsAction.game.id, analyticsAction.utcMs, false);
        }
    }

    if (hudNotification.has_value()) {
        notifyHud(hudNotification->first, hudNotification->second);
    }

    return outcome;
}

Result<void> GameProfileLifecycle::switchActiveProfile(const GamingProfileConfig& newProfile) {
    if (auto validRes = validateProfileConfig(newProfile); !validRes) {
        return validRes;
    }

    std::optional<std::pair<bool, HudConfig>> hudNotification;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (sessionStack_.empty() || !activeSnapshot_.has_value()) {
            return Result<void>::err(Error{
                .code = ErrorCode::NotFound,
                .message = "No active gaming session to switch profile for.",
                .win32Error = 0,
                .context = "GameProfileLifecycle::switchActiveProfile",
            });
        }

        GamingProfileConfig normalized = newProfile;
        if (normalized.powerPlanGuid.has_value()) {
            normalized.powerPlanGuid = toLowerAscii(*normalized.powerPlanGuid);
        }

        PreGameSnapshotRecord& snap = *activeSnapshot_;
        // Preserve original pre-game desktop captured values; capture newly touched categories if needed.
        if (auto capRes = ensureBaselineCapturedLocked(normalized, snap.capturedValues); !capRes) {
            return capRes;
        }

        std::vector<std::string> warnings;
        if (auto applyRes = applyPersistentProfileLocked(normalized, true, snap.appliedValues, warnings);
            !applyRes) {
            return applyRes;
        }

        // Update top active frame's priority if requested
        ActiveGameFrame& topFrame = sessionStack_.back();
        topFrame.profile = normalized;
        if (normalized.gameProcessPriority.has_value() && deps_.processAdapter && topFrame.rootPid != 0u) {
            auto enumRes = deps_.processAdapter->enumerateProcesses();
            if (enumRes) {
                for (const auto& p : enumRes.value()) {
                    if (p.pid == topFrame.rootPid) {
                        if (deps_.processGuard.validateMutationTarget(
                                p, topFrame.rootPid, topFrame.rootCreationTimeFileTime)) {
                            if (deps_.processAdapter->setPriorityClass(
                                    topFrame.rootPid, topFrame.rootCreationTimeFileTime, *normalized.gameProcessPriority)) {
                                if (topFrame.priorityState.has_value()) {
                                    topFrame.priorityState->appliedPriority = *normalized.gameProcessPriority;
                                    for (auto& pp : snap.appliedValues.processPriorities) {
                                        if (pp.gameId == topFrame.game.id) {
                                            pp.appliedPriority = *normalized.gameProcessPriority;
                                        }
                                    }
                                } else {
                                    TrackedProcessPriorityState st;
                                    st.gameId = topFrame.game.id;
                                    st.pid = topFrame.rootPid;
                                    st.creationTimeFileTime = topFrame.rootCreationTimeFileTime;
                                    st.capturedPriority = p.priority;
                                    st.appliedPriority = *normalized.gameProcessPriority;
                                    topFrame.priorityState = st;
                                    snap.capturedValues.processPriorities.push_back(st);
                                    snap.appliedValues.processPriorities.push_back(st);
                                }
                            }
                        }
                        break;
                    }
                }
            }
        }

        effectiveProfile_ = normalized;
        snap.updatedUtcMs = nowUtcMs();

        if (deps_.snapshotStore && snap.id > 0) {
            auto updRes = deps_.snapshotStore->updateSnapshot(snap);
            if (!updRes) {
                return updRes;
            }
        }

        recordAuditBestEffort(
            "gaming.profile_switch",
            normalized.profileId,
            serializeSnapshotValues(snap.capturedValues).dump(),
            serializeSnapshotValues(snap.appliedValues).dump(),
            AuditResult::Success,
            "");

        hudNotification = std::make_pair(normalized.hud.enabled, normalized.hud);
    }

    if (hudNotification.has_value()) {
        notifyHud(hudNotification->first, hudNotification->second);
    }
    return Result<void>::ok();
}

Result<RecoveryReport> GameProfileLifecycle::deactivateActiveProfile() {
    RecoveryReport report;
    bool shouldHideHud = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (activeSnapshot_.has_value()) {
            const PreGameSnapshotRecord snap = *activeSnapshot_;
            report = restoreSnapshotLocked(snap, false);
            lastRecoveryReport_ = report;

            recordAuditBestEffort(
                "gaming.profile_deactivate",
                "manual_deactivation",
                serializeSnapshotValues(snap.appliedValues).dump(),
                serializeSnapshotValues(snap.capturedValues).dump(),
                AuditResult::Success,
                "");

            activeSnapshot_.reset();
            shouldHideHud = true;
        }
        sessionStack_.clear();
        effectiveProfile_.reset();
    }

    if (deps_.sessionAnalytics && deps_.sessionAnalytics->activeSessionCount() > 0u) {
        (void)deps_.sessionAnalytics->endAllActiveSessions(nowUtcMs(), false);
    }

    if (shouldHideHud) {
        notifyHud(false, HudConfig{});
    }
    return Result<RecoveryReport>::ok(std::move(report));
}

Result<RecoveryReport> GameProfileLifecycle::shutdown() {
    RecoveryReport report;
    bool shouldHideHud = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (activeSnapshot_.has_value()) {
            const PreGameSnapshotRecord snap = *activeSnapshot_;
            report = restoreSnapshotLocked(snap, false);
            lastRecoveryReport_ = report;

            recordAuditBestEffort(
                "gaming.shutdown_restore",
                "app_clean_shutdown",
                serializeSnapshotValues(snap.appliedValues).dump(),
                serializeSnapshotValues(snap.capturedValues).dump(),
                AuditResult::Success,
                "");

            activeSnapshot_.reset();
            shouldHideHud = true;
        }
        sessionStack_.clear();
        effectiveProfile_.reset();
    }

    if (deps_.sessionAnalytics && deps_.sessionAnalytics->activeSessionCount() > 0u) {
        (void)deps_.sessionAnalytics->endAllActiveSessions(nowUtcMs(), false);
    }

    if (shouldHideHud) {
        notifyHud(false, HudConfig{});
    }
    return Result<RecoveryReport>::ok(std::move(report));
}

void GameProfileLifecycle::sampleActiveSessions() {
    if (deps_.sessionAnalytics) {
        deps_.sessionAnalytics->pollActiveSessions(deps_.telemetryHub.get());
    }
}

bool GameProfileLifecycle::isProfileActive() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return !sessionStack_.empty() && activeSnapshot_.has_value();
}

size_t GameProfileLifecycle::activeGameCount() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return sessionStack_.size();
}

std::vector<std::string> GameProfileLifecycle::activeGameIds() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> ids;
    ids.reserve(sessionStack_.size());
    for (const auto& f : sessionStack_) {
        ids.push_back(f.game.id);
    }
    return ids;
}

std::optional<GamingProfileConfig> GameProfileLifecycle::currentEffectiveProfile() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return effectiveProfile_;
}

RecoveryReport GameProfileLifecycle::lastRecoveryReport() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lastRecoveryReport_;
}

} // namespace lcc::gaming
