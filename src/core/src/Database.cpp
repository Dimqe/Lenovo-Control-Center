#include "lcc/services/Database.hpp"
#include "lcc/services/Logger.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <system_error>
#include <utility>

namespace lcc {

namespace {

std::string pathToUtf8(const std::filesystem::path& path) {
    const auto u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

int64_t currentUtcMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

ErrorCode mapSqliteErrorCode(int rc) noexcept {
    const int baseRc = rc & 0xFF;
    switch (baseRc) {
        case SQLITE_BUSY:
        case SQLITE_LOCKED:
            return ErrorCode::Timeout;
        case SQLITE_PERM:
        case SQLITE_READONLY:
            return ErrorCode::AccessDenied;
        default:
            return ErrorCode::StorageError;
    }
}

bool isCorruptionError(int rc) noexcept {
    const int baseRc = rc & 0xFF;
    return baseRc == SQLITE_CORRUPT || baseRc == SQLITE_NOTADB;
}

Error makeSqliteError(std::string_view operation, sqlite3* db, int rc) {
    const int extRc = db ? sqlite3_extended_errcode(db) : rc;
    const char* rawMsg = (db && sqlite3_errmsg(db)) ? sqlite3_errmsg(db) : sqlite3_errstr(rc);
    const std::string detail = rawMsg ? std::string(rawMsg) : std::string("unknown SQLite error");

    std::string message(operation);
    message += ": ";
    message += detail;

    std::string context = "sqlite_rc=" + std::to_string(rc) +
                          " extended_rc=" + std::to_string(extRc) +
                          " detail=" + detail;

    return Error{
        mapSqliteErrorCode(extRc),
        std::move(message),
        0,
        std::move(context)
    };
}

/// RAII wrapper for sqlite3_stmt*.
class Statement {
public:
    Statement() noexcept = default;
    ~Statement() {
        finalize();
    }

    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    Statement(Statement&& other) noexcept
        : stmt_(std::exchange(other.stmt_, nullptr)) {}

    Statement& operator=(Statement&& other) noexcept {
        if (this != &other) {
            finalize();
            stmt_ = std::exchange(other.stmt_, nullptr);
        }
        return *this;
    }

    static Result<Statement> prepare(sqlite3* db, std::string_view sql) {
        sqlite3_stmt* raw = nullptr;
        const int rc = sqlite3_prepare_v2(
            db,
            sql.data(),
            static_cast<int>(sql.size()),
            &raw,
            nullptr);
        if (rc != SQLITE_OK) {
            return Result<Statement>::err(makeSqliteError("sqlite3_prepare_v2", db, rc));
        }
        return Result<Statement>::ok(Statement(raw));
    }

    int bindInt32(int index, int32_t value) {
        return sqlite3_bind_int(stmt_, index, value);
    }

    int bindInt64(int index, int64_t value) {
        return sqlite3_bind_int64(stmt_, index, value);
    }

    int bindText(int index, std::string_view value) {
        return sqlite3_bind_text(
            stmt_,
            index,
            value.data(),
            static_cast<int>(value.size()),
            SQLITE_TRANSIENT);
    }

    int step() {
        return sqlite3_step(stmt_);
    }

    [[nodiscard]] int32_t columnInt32(int col) const {
        return sqlite3_column_int(stmt_, col);
    }

    [[nodiscard]] int64_t columnInt64(int col) const {
        return sqlite3_column_int64(stmt_, col);
    }

    [[nodiscard]] std::string columnText(int col) const {
        const unsigned char* ptr = sqlite3_column_text(stmt_, col);
        const int bytes = sqlite3_column_bytes(stmt_, col);
        if (!ptr || bytes <= 0) {
            return {};
        }
        return std::string(reinterpret_cast<const char*>(ptr), static_cast<size_t>(bytes));
    }

    void finalize() noexcept {
        if (stmt_) {
            sqlite3_finalize(stmt_);
            stmt_ = nullptr;
        }
    }

private:
    explicit Statement(sqlite3_stmt* raw) noexcept : stmt_(raw) {}
    sqlite3_stmt* stmt_{nullptr};
};

Result<void> execStatement(sqlite3* db, std::string_view sql, std::string_view opName) {
    char* errMsg = nullptr;
    const std::string sqlCopy(sql);
    const int rc = sqlite3_exec(db, sqlCopy.c_str(), nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        std::string detail = errMsg ? std::string(errMsg) : std::string();
        if (errMsg) {
            sqlite3_free(errMsg);
        }
        Error err = makeSqliteError(opName, db, rc);
        if (!detail.empty() && err.context.find(detail) == std::string::npos) {
            err.context += " exec_err=" + detail;
        }
        return Result<void>::err(std::move(err));
    }
    return Result<void>::ok();
}

/// RAII transaction guard using BEGIN IMMEDIATE; rolls back automatically if uncommitted.
class TransactionGuard {
public:
    TransactionGuard(const TransactionGuard&) = delete;
    TransactionGuard& operator=(const TransactionGuard&) = delete;

    static Result<TransactionGuard> beginImmediate(sqlite3* db) {
        auto res = execStatement(db, "BEGIN IMMEDIATE;", "BEGIN IMMEDIATE");
        if (!res.hasValue()) {
            return Result<TransactionGuard>::err(std::move(res).error());
        }
        return Result<TransactionGuard>::ok(TransactionGuard(db));
    }

    TransactionGuard(TransactionGuard&& other) noexcept
        : db_(std::exchange(other.db_, nullptr))
        , active_(std::exchange(other.active_, false)) {}

    ~TransactionGuard() {
        if (active_ && db_) {
            (void)execStatement(db_, "ROLLBACK;", "ROLLBACK");
            active_ = false;
        }
    }

    Result<void> commit() {
        if (!active_ || !db_) {
            return Result<void>::err(Error{
                ErrorCode::InternalError,
                "TransactionGuard::commit called on inactive transaction",
                0,
                "TransactionGuard::commit"
            });
        }
        auto res = execStatement(db_, "COMMIT;", "COMMIT");
        if (res.hasValue()) {
            active_ = false;
        }
        return res;
    }

private:
    explicit TransactionGuard(sqlite3* db) noexcept : db_(db), active_(true) {}
    sqlite3* db_{nullptr};
    bool active_{false};
};

Result<std::string> querySingleText(sqlite3* db, std::string_view sql, std::string_view opName) {
    auto stmtRes = Statement::prepare(db, sql);
    if (!stmtRes.hasValue()) {
        return Result<std::string>::err(std::move(stmtRes).error());
    }
    auto stmt = std::move(stmtRes).value();
    const int rc = stmt.step();
    if (rc == SQLITE_ROW) {
        return Result<std::string>::ok(stmt.columnText(0));
    }
    if (rc == SQLITE_DONE) {
        return Result<std::string>::ok(std::string{});
    }
    return Result<std::string>::err(makeSqliteError(opName, db, rc));
}

Result<int32_t> querySingleInt32(sqlite3* db, std::string_view sql, std::string_view opName) {
    auto stmtRes = Statement::prepare(db, sql);
    if (!stmtRes.hasValue()) {
        return Result<int32_t>::err(std::move(stmtRes).error());
    }
    auto stmt = std::move(stmtRes).value();
    const int rc = stmt.step();
    if (rc == SQLITE_ROW) {
        return Result<int32_t>::ok(stmt.columnInt32(0));
    }
    if (rc == SQLITE_DONE) {
        return Result<int32_t>::ok(0);
    }
    return Result<int32_t>::err(makeSqliteError(opName, db, rc));
}

std::filesystem::path sidecarPath(const std::filesystem::path& base, const wchar_t* suffix) {
    auto result = base;
    result += suffix;
    return result;
}

std::string formatUtcTimestampForFilename() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto ms = duration_cast<milliseconds>(now.time_since_epoch()) % 1000;
    const std::time_t t = system_clock::to_time_t(now);

    std::tm utcTm{};
#if defined(_MSC_VER)
    gmtime_s(&utcTm, &t);
#else
    gmtime_r(&t, &utcTm);
#endif

    std::ostringstream oss;
    oss << std::put_time(&utcTm, "%Y%m%d_%H%M%S")
        << '_' << std::setw(3) << std::setfill('0') << ms.count();
    return oss.str();
}

void doRename(
    const detail::DatabaseFileOps& ops,
    const std::filesystem::path& from,
    const std::filesystem::path& to,
    std::error_code& ec) {
    ec.clear();
    if (ops.rename) {
        ops.rename(from, to, ec);
    } else {
        std::filesystem::rename(from, to, ec);
    }
}

bool doCreateDirectory(
    const detail::DatabaseFileOps& ops,
    const std::filesystem::path& dir,
    std::error_code& ec) {
    ec.clear();
    if (ops.createDirectory) {
        return ops.createDirectory(dir, ec);
    }
    return std::filesystem::create_directory(dir, ec);
}

/// Atomically reserves a unique quarantine directory using create_directory().
/// On NTFS, CreateDirectoryW atomically fails if the path already exists, preventing
/// TOCTOU overwrites of previous backups.
Result<std::filesystem::path> reserveUniqueQuarantineDirectory(
    const std::filesystem::path& dbPath,
    const detail::DatabaseFileOps& ops) {
    const std::string stamp = formatUtcTimestampForFilename();

    for (uint32_t attempt = 0; attempt < 10000; ++attempt) {
        std::filesystem::path candidate = dbPath;
        candidate += ".corrupt." + stamp;
        if (attempt > 0) {
            candidate += "." + std::to_string(attempt);
        }

        std::error_code ec;
        const bool created = doCreateDirectory(ops, candidate, ec);
        if (created && !ec) {
            return Result<std::filesystem::path>::ok(std::move(candidate));
        }

        // create_directory() returns false with !ec when directory already exists,
        // or sets file_exists / already_exists when a file collides with the name.
        if (!ec || ec == std::errc::file_exists) {
            continue;
        }

        return Result<std::filesystem::path>::err(Error{
            ErrorCode::StorageError,
            "Failed to create corrupt database quarantine directory",
            static_cast<uint32_t>(ec.value()),
            "candidate=" + pathToUtf8(candidate) + " detail=" + ec.message()
        });
    }

    return Result<std::filesystem::path>::err(Error{
        ErrorCode::StorageError,
        "Unable to reserve unique corrupt database quarantine directory",
        0,
        "reserveUniqueQuarantineDirectory exhausted attempts"
    });
}

/// Moves corrupt DB + associated -wal/-shm sidecars into an atomically reserved
/// quarantine directory. On partial transfer failure, rolls back already-moved
/// files in reverse order and reports any rollback failure without hiding errors
/// or deleting non-empty quarantine directories.
Result<std::filesystem::path> quarantineCorruptDatabase(
    const std::filesystem::path& dbPath,
    const detail::DatabaseFileOps& ops) {
    auto dirRes = reserveUniqueQuarantineDirectory(dbPath, ops);
    if (!dirRes.hasValue()) {
        return Result<std::filesystem::path>::err(std::move(dirRes).error());
    }
    const auto backupDir = std::move(dirRes).value();

    const auto mainName = dbPath.filename();
    const auto walSrc = sidecarPath(dbPath, L"-wal");
    const auto shmSrc = sidecarPath(dbPath, L"-shm");
    const auto mainDst = backupDir / mainName;
    const auto walDst = backupDir / walSrc.filename();
    const auto shmDst = backupDir / shmSrc.filename();

    bool movedMain = false;
    bool movedWal = false;

    auto rollbackMovedFiles = [&](std::string& contextOut) {
        bool allRolledBack = true;

        if (movedWal) {
            std::error_code rbEc;
            doRename(ops, walDst, walSrc, rbEc);
            if (rbEc) {
                allRolledBack = false;
                contextOut += " rollback_wal_failed=" + rbEc.message();
            } else {
                movedWal = false;
            }
        }

        if (movedMain) {
            std::error_code rbEc;
            doRename(ops, mainDst, dbPath, rbEc);
            if (rbEc) {
                allRolledBack = false;
                contextOut += " rollback_main_failed=" + rbEc.message();
            } else {
                movedMain = false;
            }
        }

        if (allRolledBack) {
            // Only remove the quarantine directory when rollback completely restored all files.
            // std::filesystem::remove() only removes an empty directory and never deletes files.
            std::error_code rmEc;
            std::filesystem::remove(backupDir, rmEc);
            contextOut += " rollback=succeeded";
        } else {
            contextOut += " rollback=incomplete backup_dir=" + pathToUtf8(backupDir);
        }
    };

    std::error_code ec;
    const bool mainExists = std::filesystem::exists(dbPath, ec);
    if (ec) {
        std::string ctx = "detail=" + ec.message();
        rollbackMovedFiles(ctx);
        return Result<std::filesystem::path>::err(Error{
            ErrorCode::StorageError,
            "Failed to inspect corrupt database file before quarantine",
            static_cast<uint32_t>(ec.value()),
            std::move(ctx)
        });
    }

    if (mainExists) {
        doRename(ops, dbPath, mainDst, ec);
        if (ec) {
            std::string ctx = "detail=" + ec.message();
            rollbackMovedFiles(ctx);
            return Result<std::filesystem::path>::err(Error{
                ErrorCode::StorageError,
                "Failed to back up corrupt database file",
                static_cast<uint32_t>(ec.value()),
                std::move(ctx)
            });
        }
        movedMain = true;
    }

    ec.clear();
    const bool walExists = std::filesystem::exists(walSrc, ec);
    if (ec) {
        std::string ctx = "detail=" + ec.message();
        rollbackMovedFiles(ctx);
        return Result<std::filesystem::path>::err(Error{
            ErrorCode::StorageError,
            "Failed to inspect corrupt WAL file",
            static_cast<uint32_t>(ec.value()),
            std::move(ctx)
        });
    }
    if (walExists) {
        doRename(ops, walSrc, walDst, ec);
        if (ec) {
            std::string ctx = "detail=" + ec.message();
            rollbackMovedFiles(ctx);
            return Result<std::filesystem::path>::err(Error{
                ErrorCode::StorageError,
                "Failed to preserve corrupt WAL sidecar file",
                static_cast<uint32_t>(ec.value()),
                std::move(ctx)
            });
        }
        movedWal = true;
    }

    ec.clear();
    const bool shmExists = std::filesystem::exists(shmSrc, ec);
    if (ec) {
        std::string ctx = "detail=" + ec.message();
        rollbackMovedFiles(ctx);
        return Result<std::filesystem::path>::err(Error{
            ErrorCode::StorageError,
            "Failed to inspect corrupt SHM file",
            static_cast<uint32_t>(ec.value()),
            std::move(ctx)
        });
    }
    if (shmExists) {
        doRename(ops, shmSrc, shmDst, ec);
        if (ec) {
            std::string ctx = "detail=" + ec.message();
            rollbackMovedFiles(ctx);
            return Result<std::filesystem::path>::err(Error{
                ErrorCode::StorageError,
                "Failed to preserve corrupt SHM sidecar file",
                static_cast<uint32_t>(ec.value()),
                std::move(ctx)
            });
        }
    }

    return Result<std::filesystem::path>::ok(backupDir);
}

struct OpenAttemptOutcome {
    Result<void> result;
    bool corruptDetected{false};
};

/// Validates pre-open filesystem invariants BEFORE sqlite3_open_v2():
/// 1. If main DB does not exist but orphaned -wal/-shm sidecars exist (e.g. after
///    an incomplete rollback), refuse to open/create a new DB over them.
/// 2. If main DB exists and is non-empty, verify the 100-byte size and 16-byte
///    SQLite 3 magic header read-only so SQLite cannot touch or unlink sidecars.
OpenAttemptOutcome probeExistingFileHeader(const std::filesystem::path& dbPath) {
    std::error_code ec;
    const bool exists = std::filesystem::exists(dbPath, ec);
    if (ec) {
        return {Result<void>::err(Error{
            ErrorCode::StorageError,
            "Failed to inspect database file before open",
            static_cast<uint32_t>(ec.value()),
            ec.message()
        }), false};
    }

    if (!exists) {
        const auto walPath = sidecarPath(dbPath, L"-wal");
        const auto shmPath = sidecarPath(dbPath, L"-shm");

        ec.clear();
        const bool walExists = std::filesystem::exists(walPath, ec);
        if (ec) {
            return {Result<void>::err(Error{
                ErrorCode::StorageError,
                "Failed to inspect WAL sidecar before open",
                static_cast<uint32_t>(ec.value()),
                ec.message()
            }), false};
        }

        ec.clear();
        const bool shmExists = std::filesystem::exists(shmPath, ec);
        if (ec) {
            return {Result<void>::err(Error{
                ErrorCode::StorageError,
                "Failed to inspect SHM sidecar before open",
                static_cast<uint32_t>(ec.value()),
                ec.message()
            }), false};
        }

        if (walExists || shmExists) {
            return {Result<void>::err(Error{
                ErrorCode::StorageError,
                "Orphaned WAL/SHM sidecar files exist without main database file; refusing to open to prevent data loss",
                0,
                std::string("orphaned_sidecar_files wal_exists=") + (walExists ? "true" : "false") +
                    " shm_exists=" + (shmExists ? "true" : "false")
            }), false};
        }

        return {Result<void>::ok(), false};
    }

    const auto fileSize = std::filesystem::file_size(dbPath, ec);
    if (ec) {
        return {Result<void>::err(Error{
            ErrorCode::StorageError,
            "Failed to inspect database file size",
            static_cast<uint32_t>(ec.value()),
            ec.message()
        }), false};
    }
    if (fileSize == 0) {
        // 0-byte file is a valid empty SQLite database.
        return {Result<void>::ok(), false};
    }

    constexpr char kSqliteMagic[16] = {
        'S', 'Q', 'L', 'i', 't', 'e', ' ', 'f',
        'o', 'r', 'm', 'a', 't', ' ', '3', '\0'
    };

    if (fileSize < 100) {
        return {Result<void>::err(Error{
            ErrorCode::StorageError,
            "Database file is truncated (smaller than 100-byte SQLite header)",
            0,
            "invalid_sqlite_header file_size=" + std::to_string(fileSize)
        }), true};
    }

    std::ifstream in(dbPath, std::ios::binary);
    if (!in.is_open()) {
        return {Result<void>::err(Error{
            ErrorCode::AccessDenied,
            "Failed to open existing database file for header check",
            0,
            "probeExistingFileHeader open failed"
        }), false};
    }

    std::array<char, 16> header{};
    in.read(header.data(), static_cast<std::streamsize>(header.size()));
    if (!in.good() || std::memcmp(header.data(), kSqliteMagic, sizeof(kSqliteMagic)) != 0) {
        return {Result<void>::err(Error{
            ErrorCode::StorageError,
            "Database file does not have a valid SQLite format 3 header",
            0,
            "invalid_sqlite_header"
        }), true};
    }

    return {Result<void>::ok(), false};
}

} // namespace

struct Database::Impl {
    mutable std::mutex mutex;
    std::filesystem::path dbPath;
    sqlite3* db{nullptr};
    std::atomic<bool> open{false};
    std::atomic<int32_t> schemaVersion{0};
    std::atomic<bool> recoveredFromCorrupt{false};
    std::filesystem::path lastCorruptBackupPath;
    detail::DatabaseFileOps fileOps;

    explicit Impl(std::filesystem::path path) : dbPath(std::move(path)) {}

    void closeLocked() noexcept {
        if (db) {
            // Best-effort WAL truncate checkpoint before closing.
            (void)sqlite3_wal_checkpoint_v2(db, nullptr, SQLITE_CHECKPOINT_TRUNCATE, nullptr, nullptr);
            (void)sqlite3_close_v2(db);
            db = nullptr;
        }
        open.store(false, std::memory_order_release);
    }

    Result<void> applySingleMigrationLocked(const SchemaMigration& m) {
        auto txRes = TransactionGuard::beginImmediate(db);
        if (!txRes.hasValue()) {
            return Result<void>::err(std::move(txRes).error());
        }
        auto tx = std::move(txRes).value();

        constexpr std::string_view kEnsureSchemaVersionSql =
            "CREATE TABLE IF NOT EXISTS schema_version ("
            "  version           INTEGER PRIMARY KEY,"
            "  applied_at_utc_ms INTEGER NOT NULL,"
            "  description       TEXT    NOT NULL"
            ");";
        if (auto res = execStatement(db, kEnsureSchemaVersionSql, "create schema_version"); !res.hasValue()) {
            return res;
        }

        for (std::string_view stmtSql : m.statements) {
            if (auto res = execStatement(db, stmtSql, "migration v" + std::to_string(m.version)); !res.hasValue()) {
                return res;
            }
        }

        auto insertVerStmtRes = Statement::prepare(
            db,
            "INSERT INTO schema_version (version, applied_at_utc_ms, description) VALUES (?1, ?2, ?3);");
        if (!insertVerStmtRes.hasValue()) {
            return Result<void>::err(std::move(insertVerStmtRes).error());
        }
        auto insertVerStmt = std::move(insertVerStmtRes).value();
        insertVerStmt.bindInt32(1, m.version);
        insertVerStmt.bindInt64(2, currentUtcMs());
        insertVerStmt.bindText(3, m.description);
        const int stepRc = insertVerStmt.step();
        if (stepRc != SQLITE_DONE) {
            return Result<void>::err(makeSqliteError("insert schema_version", db, stepRc));
        }
        insertVerStmt.finalize();

        const std::string setUserVerSql = "PRAGMA user_version = " + std::to_string(m.version) + ";";
        if (auto res = execStatement(db, setUserVerSql, "set PRAGMA user_version"); !res.hasValue()) {
            return res;
        }

        return tx.commit();
    }

    OpenAttemptOutcome openAttemptLocked(std::span<const SchemaMigration> migrations) {
        if (dbPath.empty()) {
            return {Result<void>::err(Error{
                ErrorCode::InvalidArgument,
                "Database path cannot be empty",
                0,
                "Database::open"
            }), false};
        }

        std::error_code ec;
        const auto parent = dbPath.parent_path();
        if (!parent.empty()) {
            std::filesystem::create_directories(parent, ec);
            if (ec) {
                return {Result<void>::err(Error{
                    ErrorCode::StorageError,
                    "Failed to create database directory",
                    static_cast<uint32_t>(ec.value()),
                    ec.message()
                }), false};
            }
        }

        if (auto probe = probeExistingFileHeader(dbPath); !probe.result.hasValue()) {
            return probe;
        }

        const std::string utf8Path = pathToUtf8(dbPath);
        sqlite3* rawDb = nullptr;
        const int openRc = sqlite3_open_v2(
            utf8Path.c_str(),
            &rawDb,
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
            nullptr);
        if (openRc != SQLITE_OK || !rawDb) {
            const bool corrupt = isCorruptionError(rawDb ? sqlite3_extended_errcode(rawDb) : openRc);
            Error err = makeSqliteError("sqlite3_open_v2", rawDb, openRc);
            if (rawDb) {
                sqlite3_close_v2(rawDb);
            }
            return {Result<void>::err(std::move(err)), corrupt};
        }

        db = rawDb;
        auto failAndClose = [&](Error err, bool corrupt) -> OpenAttemptOutcome {
            if (db) {
                sqlite3_close_v2(db);
                db = nullptr;
            }
            open.store(false, std::memory_order_release);
            return {Result<void>::err(std::move(err)), corrupt};
        };

        auto failWithCurrentDbRc = [&](Error err) -> OpenAttemptOutcome {
            const bool corrupt = db ? isCorruptionError(sqlite3_extended_errcode(db)) : false;
            return failAndClose(std::move(err), corrupt);
        };

        // 1. Configure busy timeout before any disk read/write.
        const int busyRc = sqlite3_busy_timeout(db, kDefaultBusyTimeoutMs);
        if (busyRc != SQLITE_OK) {
            return failAndClose(makeSqliteError("sqlite3_busy_timeout", db, busyRc), isCorruptionError(busyRc));
        }

        // 2. Integrity check immediately on open to detect corrupt pages before mutating DB.
        auto quickCheckRes = querySingleText(db, "PRAGMA quick_check(1);", "PRAGMA quick_check(1)");
        if (!quickCheckRes.hasValue()) {
            return failWithCurrentDbRc(std::move(quickCheckRes).error());
        }
        if (quickCheckRes.value() != "ok") {
            const std::string detail = quickCheckRes.value();
            return failAndClose(Error{
                ErrorCode::StorageError,
                "SQLite quick_check failed: " + detail,
                0,
                "quick_check_failed detail=" + detail
            }, true);
        }

        // 3. Apply required PRAGMAs.
        if (auto res = execStatement(db, "PRAGMA foreign_keys = ON;", "PRAGMA foreign_keys"); !res.hasValue()) {
            return failWithCurrentDbRc(std::move(res).error());
        }

        auto walRes = querySingleText(db, "PRAGMA journal_mode = WAL;", "PRAGMA journal_mode");
        if (!walRes.hasValue()) {
            return failWithCurrentDbRc(std::move(walRes).error());
        }

        if (auto res = execStatement(db, "PRAGMA synchronous = NORMAL;", "PRAGMA synchronous"); !res.hasValue()) {
            return failWithCurrentDbRc(std::move(res).error());
        }

        // 4. Inspect existing schema version (supports both schema_version table and PRAGMA user_version).
        auto userVerRes = querySingleInt32(db, "PRAGMA user_version;", "PRAGMA user_version");
        if (!userVerRes.hasValue()) {
            return failWithCurrentDbRc(std::move(userVerRes).error());
        }
        int32_t currentVer = userVerRes.value();

        auto hasSchemaTableRes = querySingleInt32(
            db,
            "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='schema_version';",
            "check schema_version table");
        if (!hasSchemaTableRes.hasValue()) {
            return failWithCurrentDbRc(std::move(hasSchemaTableRes).error());
        }
        if (hasSchemaTableRes.value() > 0) {
            auto tableVerRes = querySingleInt32(
                db,
                "SELECT COALESCE(MAX(version), 0) FROM schema_version;",
                "read schema_version");
            if (!tableVerRes.hasValue()) {
                return failWithCurrentDbRc(std::move(tableVerRes).error());
            }
            currentVer = std::max(currentVer, tableVerRes.value());
        }

        // 5. Determine maximum supported version and guard against future schemas.
        int32_t maxSupportedVersion = 0;
        for (const auto& m : migrations) {
            if (m.version <= 0) {
                return failAndClose(Error{
                    ErrorCode::InvalidArgument,
                    "Schema migration version must be positive",
                    0,
                    "Database::openWithMigrations"
                }, false);
            }
            maxSupportedVersion = std::max(maxSupportedVersion, m.version);
        }

        if (currentVer > maxSupportedVersion) {
            return failAndClose(Error{
                ErrorCode::StorageError,
                "Database schema version " + std::to_string(currentVer) +
                    " is newer than supported version " + std::to_string(maxSupportedVersion),
                0,
                "unsupported_future_schema current=" + std::to_string(currentVer) +
                    " supported=" + std::to_string(maxSupportedVersion)
            }, false);
        }

        // 6. Apply pending migrations in strictly ascending version order, each atomically.
        std::vector<const SchemaMigration*> pending;
        for (const auto& m : migrations) {
            if (m.version > currentVer) {
                pending.push_back(&m);
            }
        }
        std::sort(pending.begin(), pending.end(), [](const SchemaMigration* a, const SchemaMigration* b) {
            return a->version < b->version;
        });

        for (const SchemaMigration* m : pending) {
            if (auto migRes = applySingleMigrationLocked(*m); !migRes.hasValue()) {
                return failWithCurrentDbRc(std::move(migRes).error());
            }
            currentVer = m->version;
        }

        schemaVersion.store(currentVer, std::memory_order_release);
        open.store(true, std::memory_order_release);
        return {Result<void>::ok(), false};
    }
};

// --- Built-in Migrations ---

const std::vector<SchemaMigration>& Database::builtinMigrations() {
    static const std::vector<SchemaMigration> kMigrations = {
        SchemaMigration{
            1,
            "Initial LCC schema (audit_log, game_sessions, launcher_frecency, pre_game_snapshot)",
            {
                "CREATE TABLE IF NOT EXISTS audit_log ("
                "  id                  INTEGER PRIMARY KEY AUTOINCREMENT,"
                "  timestamp_utc_ms    INTEGER NOT NULL,"
                "  module              TEXT    NOT NULL,"
                "  action              TEXT    NOT NULL,"
                "  target              TEXT    NOT NULL,"
                "  previous_state_json TEXT    NOT NULL DEFAULT '',"
                "  new_state_json      TEXT    NOT NULL DEFAULT '',"
                "  elevated            INTEGER NOT NULL DEFAULT 0 CHECK (elevated IN (0, 1)),"
                "  reversible          INTEGER NOT NULL DEFAULT 0 CHECK (reversible IN (0, 1)),"
                "  rolled_back         INTEGER NOT NULL DEFAULT 0 CHECK (rolled_back IN (0, 1)),"
                "  result_status       TEXT    NOT NULL CHECK ("
                "      result_status IN ("
                "          'pending', 'success', 'partial_success',"
                "          'failed', 'cancelled', 'system_reboot'"
                "      )"
                "  ),"
                "  error_message       TEXT    NOT NULL DEFAULT ''"
                ");",

                "CREATE INDEX IF NOT EXISTS idx_audit_log_recent "
                "ON audit_log (timestamp_utc_ms DESC, id DESC);",

                "CREATE INDEX IF NOT EXISTS idx_audit_log_module_recent "
                "ON audit_log (module, timestamp_utc_ms DESC, id DESC);",

                "CREATE TABLE IF NOT EXISTS game_sessions ("
                "  id                   INTEGER PRIMARY KEY AUTOINCREMENT,"
                "  game_id              TEXT    NOT NULL,"
                "  game_title           TEXT    NOT NULL,"
                "  started_utc_ms       INTEGER NOT NULL,"
                "  ended_utc_ms         INTEGER,"
                "  duration_seconds     INTEGER NOT NULL DEFAULT 0,"
                "  interrupted          INTEGER NOT NULL DEFAULT 0 CHECK (interrupted IN (0, 1)),"
                "  metrics_summary_json TEXT    NOT NULL DEFAULT '{}'"
                ");",

                "CREATE INDEX IF NOT EXISTS idx_game_sessions_started "
                "ON game_sessions (started_utc_ms DESC, id DESC);",

                "CREATE TABLE IF NOT EXISTS launcher_frecency ("
                "  item_id              TEXT    PRIMARY KEY,"
                "  launch_count         INTEGER NOT NULL DEFAULT 0,"
                "  last_launched_utc_ms INTEGER NOT NULL DEFAULT 0,"
                "  frecency_score       REAL    NOT NULL DEFAULT 0.0"
                ");",

                "CREATE INDEX IF NOT EXISTS idx_launcher_frecency_score "
                "ON launcher_frecency (frecency_score DESC);",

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
                ");",

                "CREATE INDEX IF NOT EXISTS idx_pre_game_snapshot_state "
                "ON pre_game_snapshot (session_state);"
            }
        }
    };
    return kMigrations;
}

// --- Database public API ---

std::filesystem::path Database::defaultDatabasePath() {
#if defined(_MSC_VER)
    wchar_t* localAppDataRaw = nullptr;
    size_t len = 0;
    if (_wdupenv_s(&localAppDataRaw, &len, L"LOCALAPPDATA") == 0 && localAppDataRaw != nullptr) {
        std::filesystem::path dir(localAppDataRaw);
        std::free(localAppDataRaw);
        return dir / L"LegionControlCenter" / L"data" / L"lcc.db";
    }
#else
    if (const char* localAppData = std::getenv("LOCALAPPDATA"); localAppData != nullptr) {
        return std::filesystem::path(localAppData) / "LegionControlCenter" / "data" / "lcc.db";
    }
#endif
    return std::filesystem::temp_directory_path() / "LegionControlCenter" / "data" / "lcc.db";
}

Database::Database(std::filesystem::path dbPath)
    : impl_(std::make_unique<Impl>(std::move(dbPath))) {}

Database::~Database() {
    close();
}

Result<void> Database::open() {
    return openWithMigrations(builtinMigrations());
}

Result<void> Database::withLockedConnection(const std::function<Result<void>(::sqlite3*)>& fn) const {
    if (!impl_) {
        return Result<void>::err(Error{
            ErrorCode::StorageError,
            "Database is not initialized",
            0,
            "Database::withLockedConnection"
        });
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->db || !impl_->open.load(std::memory_order_acquire)) {
        return Result<void>::err(Error{
            ErrorCode::StorageError,
            "Database is not open",
            0,
            "Database::withLockedConnection"
        });
    }
    return fn(impl_->db);
}

void Database::setFileOpsForTesting(detail::DatabaseFileOps ops) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->fileOps = std::move(ops);
}

Result<void> Database::openWithMigrations(std::span<const SchemaMigration> migrations) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->open.load(std::memory_order_acquire)) {
        return Result<void>::ok();
    }

    impl_->recoveredFromCorrupt.store(false, std::memory_order_release);
    impl_->lastCorruptBackupPath.clear();

    auto firstAttempt = impl_->openAttemptLocked(migrations);
    if (firstAttempt.result.hasValue()) {
        return std::move(firstAttempt.result);
    }

    if (!firstAttempt.corruptDetected) {
        return std::move(firstAttempt.result);
    }

    const Error firstErr = firstAttempt.result.error();

    // Corrupt database detected: quarantine original DB + WAL/SHM into an atomically
    // reserved directory with rollback on partial transfer failure.
    auto quarantineRes = quarantineCorruptDatabase(impl_->dbPath, impl_->fileOps);
    if (!quarantineRes.hasValue()) {
        return Result<void>::err(std::move(quarantineRes).error());
    }
    const auto backupDir = std::move(quarantineRes).value();

    // Record quarantine backup path immediately after successful transfer (R2),
    // while keeping recoveredFromCorrupt == false until recreation completes.
    impl_->lastCorruptBackupPath = backupDir;

    if (auto log = Logger::get()) {
        log->warn(
            "Corrupt SQLite database detected ({}); quarantined to backup directory and recreating fresh schema",
            firstErr.context);
    }

    auto recreateAttempt = impl_->openAttemptLocked(migrations);
    if (!recreateAttempt.result.hasValue()) {
        Error err = std::move(recreateAttempt.result).error();
        if (!err.context.empty()) {
            err.context += " ";
        }
        err.context += "backup_path=" + pathToUtf8(backupDir);
        return Result<void>::err(std::move(err));
    }

    impl_->recoveredFromCorrupt.store(true, std::memory_order_release);
    return Result<void>::ok();
}

void Database::close() {
    if (!impl_) {
        return;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->closeLocked();
}

bool Database::isOpen() const noexcept {
    return impl_ && impl_->open.load(std::memory_order_acquire);
}

std::filesystem::path Database::databasePath() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->dbPath;
}

int32_t Database::schemaVersion() const noexcept {
    return impl_ ? impl_->schemaVersion.load(std::memory_order_acquire) : 0;
}

bool Database::recoveredFromCorrupt() const noexcept {
    return impl_ && impl_->recoveredFromCorrupt.load(std::memory_order_acquire);
}

std::filesystem::path Database::lastCorruptBackupPath() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->lastCorruptBackupPath;
}

Result<DatabaseStatus> Database::inspectStatus() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->db || !impl_->open.load(std::memory_order_acquire)) {
        return Result<DatabaseStatus>::err(Error{
            ErrorCode::StorageError,
            "Database is not open",
            0,
            "Database::inspectStatus"
        });
    }

    DatabaseStatus status;

    auto jmRes = querySingleText(impl_->db, "PRAGMA journal_mode;", "PRAGMA journal_mode");
    if (!jmRes.hasValue()) {
        return Result<DatabaseStatus>::err(std::move(jmRes).error());
    }
    status.journalMode = std::move(jmRes).value();

    auto syncRes = querySingleInt32(impl_->db, "PRAGMA synchronous;", "PRAGMA synchronous");
    if (!syncRes.hasValue()) {
        return Result<DatabaseStatus>::err(std::move(syncRes).error());
    }
    status.synchronous = syncRes.value();

    auto fkRes = querySingleInt32(impl_->db, "PRAGMA foreign_keys;", "PRAGMA foreign_keys");
    if (!fkRes.hasValue()) {
        return Result<DatabaseStatus>::err(std::move(fkRes).error());
    }
    status.foreignKeys = (fkRes.value() != 0);

    auto busyRes = querySingleInt32(impl_->db, "PRAGMA busy_timeout;", "PRAGMA busy_timeout");
    if (!busyRes.hasValue()) {
        return Result<DatabaseStatus>::err(std::move(busyRes).error());
    }
    status.busyTimeoutMs = busyRes.value();

    auto uvRes = querySingleInt32(impl_->db, "PRAGMA user_version;", "PRAGMA user_version");
    if (!uvRes.hasValue()) {
        return Result<DatabaseStatus>::err(std::move(uvRes).error());
    }
    status.userVersion = uvRes.value();

    auto svRes = querySingleInt32(
        impl_->db,
        "SELECT COALESCE(MAX(version), 0) FROM schema_version;",
        "read schema_version");
    if (!svRes.hasValue()) {
        return Result<DatabaseStatus>::err(std::move(svRes).error());
    }
    status.schemaVersion = svRes.value();

    auto tablesStmtRes = Statement::prepare(
        impl_->db,
        "SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%' ORDER BY name ASC;");
    if (!tablesStmtRes.hasValue()) {
        return Result<DatabaseStatus>::err(std::move(tablesStmtRes).error());
    }
    auto tablesStmt = std::move(tablesStmtRes).value();
    while (true) {
        const int rc = tablesStmt.step();
        if (rc == SQLITE_ROW) {
            status.tables.push_back(tablesStmt.columnText(0));
        } else if (rc == SQLITE_DONE) {
            break;
        } else {
            return Result<DatabaseStatus>::err(makeSqliteError("list tables", impl_->db, rc));
        }
    }

    return Result<DatabaseStatus>::ok(std::move(status));
}

} // namespace lcc
