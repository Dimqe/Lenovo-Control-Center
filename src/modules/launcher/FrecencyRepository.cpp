#include "FrecencyRepository.hpp"

#include <sqlite3.h>

#include <chrono>
#include <system_error>
#include <utility>
#include <vector>

namespace lcc::launcher {

namespace {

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
            .message = "SQLite frecency operation failed: " + detail,
            .win32Error = 0,
            .context = context,
        });
    }
    return Result<void>::ok();
}

} // namespace

SqliteFrecencyStore::SqliteFrecencyStore(std::filesystem::path dbPath)
    : dbPath_(std::move(dbPath)) {}

SqliteFrecencyStore::~SqliteFrecencyStore() {
    close();
}

Result<void> SqliteFrecencyStore::open() {
    std::lock_guard<std::mutex> lock(mutex_);
    return openUnlocked();
}

void SqliteFrecencyStore::close() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    closeUnlocked();
}

void SqliteFrecencyStore::closeUnlocked() noexcept {
    if (db_ != nullptr) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
}

Result<void> SqliteFrecencyStore::openUnlocked() {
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
    int rc = sqlite3_open_v2(pathUtf8.c_str(), &db_, flags, nullptr);
    if (rc != SQLITE_OK || db_ == nullptr) {
        closeUnlocked();
        return Result<void>::err(Error{
            .code = ErrorCode::StorageError,
            .message = "Failed to open SQLite frecency database.",
            .win32Error = 0,
            .context = "SqliteFrecencyStore::open",
        });
    }

    sqlite3_busy_timeout(db_, 5000);

    // Quick integrity probe — quarantine corrupt DB if needed.
    auto walRes = execSql(db_, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;", "SqliteFrecencyStore::pragma");
    if (!walRes) {
        closeUnlocked();
        // Quarantine corrupt DB + sidecars and recreate cleanly.
        const auto bakPath = std::filesystem::path(dbPath_.wstring() + L".corrupt.bak");
        std::filesystem::remove(bakPath, ec);
        std::filesystem::rename(dbPath_, bakPath, ec);
        std::filesystem::remove(std::filesystem::path(dbPath_.wstring() + L"-wal"), ec);
        std::filesystem::remove(std::filesystem::path(dbPath_.wstring() + L"-shm"), ec);

        rc = sqlite3_open_v2(pathUtf8.c_str(), &db_, flags, nullptr);
        if (rc != SQLITE_OK || db_ == nullptr) {
            closeUnlocked();
            return Result<void>::err(Error{
                .code = ErrorCode::StorageError,
                .message = "Failed to recreate SQLite frecency database after corruption.",
                .win32Error = 0,
                .context = "SqliteFrecencyStore::recreate",
            });
        }
        sqlite3_busy_timeout(db_, 5000);
        if (auto retryWal = execSql(db_, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;", "SqliteFrecencyStore::pragma_retry");
            !retryWal) {
            closeUnlocked();
            return retryWal;
        }
    }

    static constexpr const char* kSchemaSql =
        "CREATE TABLE IF NOT EXISTS launcher_frecency ("
        "  item_id              TEXT    PRIMARY KEY,"
        "  launch_count         INTEGER NOT NULL DEFAULT 0,"
        "  last_launched_utc_ms INTEGER NOT NULL DEFAULT 0,"
        "  frecency_score       REAL    NOT NULL DEFAULT 0.0"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_launcher_frecency_score "
        "ON launcher_frecency (frecency_score DESC);";

    if (auto schemaRes = execSql(db_, kSchemaSql, "SqliteFrecencyStore::schema"); !schemaRes) {
        closeUnlocked();
        return schemaRes;
    }

    return Result<void>::ok();
}

Result<std::unordered_map<std::string, FrecencyRecord>> SqliteFrecencyStore::loadAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto openRes = openUnlocked(); !openRes) {
        return Result<std::unordered_map<std::string, FrecencyRecord>>::err(openRes.error());
    }

    static constexpr const char* kSql =
        "SELECT item_id, launch_count, last_launched_utc_ms, frecency_score "
        "FROM launcher_frecency;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, kSql, -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<std::unordered_map<std::string, FrecencyRecord>>::err(Error{
            .code = ErrorCode::StorageError,
            .message = std::string("Failed to prepare frecency query: ") + sqlite3_errmsg(db_),
            .win32Error = 0,
            .context = "SqliteFrecencyStore::loadAll",
        });
    }

    std::unordered_map<std::string, FrecencyRecord> records;
    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const unsigned char* idPtr = sqlite3_column_text(stmt, 0);
        const int idBytes = sqlite3_column_bytes(stmt, 0);
        if (idPtr == nullptr || idBytes <= 0) {
            continue;
        }
        FrecencyRecord rec;
        rec.itemId.assign(reinterpret_cast<const char*>(idPtr), static_cast<size_t>(idBytes));
        rec.launchCount = sqlite3_column_int64(stmt, 1);
        rec.lastLaunchedUtcMs = sqlite3_column_int64(stmt, 2);
        // Recompute time-decayed frecency relative to current wall-clock time.
        rec.frecencyScore = computeFrecencyScore(rec.launchCount, rec.lastLaunchedUtcMs, nowMs);
        records.emplace(rec.itemId, std::move(rec));
    }

    sqlite3_finalize(stmt);
    return Result<std::unordered_map<std::string, FrecencyRecord>>::ok(std::move(records));
}

Result<FrecencyRecord> SqliteFrecencyStore::recordLaunch(
    std::string_view itemId,
    int64_t launchedUtcMs) {
    if (itemId.empty() || itemId.size() > 512u) {
        return Result<FrecencyRecord>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Invalid launcher item ID for frecency update.",
            .win32Error = 0,
            .context = "SqliteFrecencyStore::recordLaunch",
        });
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (auto openRes = openUnlocked(); !openRes) {
        return Result<FrecencyRecord>::err(openRes.error());
    }

    int64_t existingCount = 0;
    {
        static constexpr const char* kSelectSql =
            "SELECT launch_count FROM launcher_frecency WHERE item_id = ?1;";
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, kSelectSql, -1, &stmt, nullptr) != SQLITE_OK) {
            return Result<FrecencyRecord>::err(Error{
                .code = ErrorCode::StorageError,
                .message = "Failed to query existing frecency record.",
                .win32Error = 0,
                .context = "SqliteFrecencyStore::recordLaunch.select",
            });
        }
        sqlite3_bind_text(stmt, 1, itemId.data(), static_cast<int>(itemId.size()), SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            existingCount = sqlite3_column_int64(stmt, 0);
        }
        sqlite3_finalize(stmt);
    }

    const int64_t newCount = existingCount + 1;
    const double newScore = computeFrecencyScore(newCount, launchedUtcMs, launchedUtcMs);

    static constexpr const char* kUpsertSql =
        "INSERT INTO launcher_frecency (item_id, launch_count, last_launched_utc_ms, frecency_score) "
        "VALUES (?1, ?2, ?3, ?4) "
        "ON CONFLICT(item_id) DO UPDATE SET "
        "  launch_count = excluded.launch_count,"
        "  last_launched_utc_ms = excluded.last_launched_utc_ms,"
        "  frecency_score = excluded.frecency_score;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, kUpsertSql, -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<FrecencyRecord>::err(Error{
            .code = ErrorCode::StorageError,
            .message = "Failed to prepare frecency upsert statement.",
            .win32Error = 0,
            .context = "SqliteFrecencyStore::recordLaunch.upsert",
        });
    }
    sqlite3_bind_text(stmt, 1, itemId.data(), static_cast<int>(itemId.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, newCount);
    sqlite3_bind_int64(stmt, 3, launchedUtcMs);
    sqlite3_bind_double(stmt, 4, newScore);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return Result<FrecencyRecord>::err(Error{
            .code = ErrorCode::StorageError,
            .message = "Failed to persist launcher frecency update.",
            .win32Error = 0,
            .context = "SqliteFrecencyStore::recordLaunch.step",
        });
    }

    return Result<FrecencyRecord>::ok(FrecencyRecord{
        .itemId = std::string(itemId),
        .launchCount = newCount,
        .lastLaunchedUtcMs = launchedUtcMs,
        .frecencyScore = newScore,
    });
}

Result<void> SqliteFrecencyStore::pruneMissing(
    const std::unordered_map<std::string, bool>& validItemIds) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto openRes = openUnlocked(); !openRes) {
        return openRes;
    }

    std::vector<std::string> staleIds;
    {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, "SELECT item_id FROM launcher_frecency;", -1, &stmt, nullptr) != SQLITE_OK) {
            return Result<void>::err(Error{
                .code = ErrorCode::StorageError,
                .message = "Failed to list frecency IDs for pruning.",
                .win32Error = 0,
                .context = "SqliteFrecencyStore::pruneMissing",
            });
        }
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* idPtr = sqlite3_column_text(stmt, 0);
            const int idBytes = sqlite3_column_bytes(stmt, 0);
            if (idPtr != nullptr && idBytes > 0) {
                std::string id(reinterpret_cast<const char*>(idPtr), static_cast<size_t>(idBytes));
                if (!validItemIds.contains(id)) {
                    staleIds.push_back(std::move(id));
                }
            }
        }
        sqlite3_finalize(stmt);
    }

    if (staleIds.empty()) {
        return Result<void>::ok();
    }

    sqlite3_stmt* delStmt = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM launcher_frecency WHERE item_id = ?1;", -1, &delStmt, nullptr) != SQLITE_OK) {
        return Result<void>::err(Error{
            .code = ErrorCode::StorageError,
            .message = "Failed to prepare frecency delete statement.",
            .win32Error = 0,
            .context = "SqliteFrecencyStore::pruneMissing.del",
        });
    }

    for (const auto& id : staleIds) {
        sqlite3_reset(delStmt);
        sqlite3_clear_bindings(delStmt);
        sqlite3_bind_text(delStmt, 1, id.data(), static_cast<int>(id.size()), SQLITE_TRANSIENT);
        (void)sqlite3_step(delStmt);
    }
    sqlite3_finalize(delStmt);
    return Result<void>::ok();
}

} // namespace lcc::launcher
