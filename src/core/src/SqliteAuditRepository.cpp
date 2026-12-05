#include "lcc/services/SqliteAuditRepository.hpp"
#include "lcc/services/Logger.hpp"

#include <sqlite3.h>

#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace lcc {

namespace {

std::optional<std::string_view> auditResultToDbString(AuditResult status) noexcept {
    switch (status) {
        case AuditResult::Pending:
            return "pending";
        case AuditResult::Success:
            return "success";
        case AuditResult::PartialSuccess:
            return "partial_success";
        case AuditResult::Failed:
            return "failed";
        case AuditResult::Cancelled:
            return "cancelled";
        case AuditResult::SystemReboot:
            return "system_reboot";
    }
    return std::nullopt;
}

std::optional<AuditResult> auditResultFromDbString(std::string_view text) noexcept {
    if (text == "pending") {
        return AuditResult::Pending;
    }
    if (text == "success") {
        return AuditResult::Success;
    }
    if (text == "partial_success") {
        return AuditResult::PartialSuccess;
    }
    if (text == "failed") {
        return AuditResult::Failed;
    }
    if (text == "cancelled") {
        return AuditResult::Cancelled;
    }
    if (text == "system_reboot") {
        return AuditResult::SystemReboot;
    }
    return std::nullopt;
}

bool isTerminalAuditResult(AuditResult status) noexcept {
    switch (status) {
        case AuditResult::Success:
        case AuditResult::PartialSuccess:
        case AuditResult::Failed:
        case AuditResult::Cancelled:
        case AuditResult::SystemReboot:
            return true;
        case AuditResult::Pending:
            return false;
    }
    return false;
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

Error makeSqliteError(
    std::string_view operation,
    sqlite3* db,
    int rc,
    std::optional<ErrorCode> overrideCode = std::nullopt) {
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
        overrideCode.value_or(mapSqliteErrorCode(extRc)),
        std::move(message),
        0,
        std::move(context)
    };
}

/// RAII wrapper for sqlite3_stmt* with checked parameter binding and column decoding.
class Statement {
public:
    Statement() noexcept = default;
    ~Statement() {
        finalize();
    }

    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    Statement(Statement&& other) noexcept
        : db_(std::exchange(other.db_, nullptr))
        , stmt_(std::exchange(other.stmt_, nullptr)) {}

    Statement& operator=(Statement&& other) noexcept {
        if (this != &other) {
            finalize();
            db_ = std::exchange(other.db_, nullptr);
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
        return Result<Statement>::ok(Statement(db, raw));
    }

    Result<void> bindInt32(int index, int32_t value) {
        const int rc = sqlite3_bind_int(stmt_, index, value);
        if (rc != SQLITE_OK) {
            return Result<void>::err(makeSqliteError("sqlite3_bind_int", db_, rc));
        }
        return Result<void>::ok();
    }

    Result<void> bindInt64(int index, int64_t value) {
        const int rc = sqlite3_bind_int64(stmt_, index, value);
        if (rc != SQLITE_OK) {
            return Result<void>::err(makeSqliteError("sqlite3_bind_int64", db_, rc));
        }
        return Result<void>::ok();
    }

    Result<void> bindText(int index, std::string_view value) {
        if (value.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
            return Result<void>::err(Error{
                ErrorCode::InvalidArgument,
                "Text parameter exceeds maximum SQLite bind length",
                0,
                "sqlite3_bind_text size_overflow"
            });
        }
        const char* ptr = value.empty() ? "" : value.data();
        const int rc = sqlite3_bind_text(
            stmt_,
            index,
            ptr,
            static_cast<int>(value.size()),
            SQLITE_TRANSIENT);
        if (rc != SQLITE_OK) {
            return Result<void>::err(makeSqliteError("sqlite3_bind_text", db_, rc));
        }
        return Result<void>::ok();
    }

    int step() {
        return sqlite3_step(stmt_);
    }

    [[nodiscard]] int columnType(int col) const {
        return sqlite3_column_type(stmt_, col);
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
        db_ = nullptr;
    }

private:
    Statement(sqlite3* db, sqlite3_stmt* raw) noexcept : db_(db), stmt_(raw) {}
    sqlite3* db_{nullptr};
    sqlite3_stmt* stmt_{nullptr};
};

Result<void> execControlStatement(sqlite3* db, std::string_view sql, std::string_view opName) {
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

/// RAII transaction guard using BEGIN IMMEDIATE; automatically rolls back on error/scope exit.
class TransactionGuard {
public:
    TransactionGuard(const TransactionGuard&) = delete;
    TransactionGuard& operator=(const TransactionGuard&) = delete;

    static Result<TransactionGuard> beginImmediate(sqlite3* db) {
        auto res = execControlStatement(db, "BEGIN IMMEDIATE;", "BEGIN IMMEDIATE");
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
            (void)execControlStatement(db_, "ROLLBACK;", "ROLLBACK");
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
        auto res = execControlStatement(db_, "COMMIT;", "COMMIT");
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

Result<bool> decodeStrictBoolColumn(const Statement& stmt, int col, std::string_view columnName) {
    if (stmt.columnType(col) != SQLITE_INTEGER) {
        return Result<bool>::err(Error{
            ErrorCode::StorageError,
            "Corrupt audit_log row: non-integer boolean column",
            0,
            std::string("column=") + std::string(columnName)
        });
    }
    const int64_t val = stmt.columnInt64(col);
    if (val != 0 && val != 1) {
        return Result<bool>::err(Error{
            ErrorCode::StorageError,
            "Corrupt audit_log row: boolean column out of {0,1} range",
            0,
            std::string("column=") + std::string(columnName) + " value=" + std::to_string(val)
        });
    }
    return Result<bool>::ok(val == 1);
}

Result<std::string> decodeRequiredTextColumn(const Statement& stmt, int col, std::string_view columnName) {
    if (stmt.columnType(col) != SQLITE_TEXT) {
        return Result<std::string>::err(Error{
            ErrorCode::StorageError,
            "Corrupt audit_log row: required text column is missing or non-text",
            0,
            std::string("column=") + std::string(columnName)
        });
    }
    std::string text = stmt.columnText(col);
    if (text.empty()) {
        return Result<std::string>::err(Error{
            ErrorCode::StorageError,
            "Corrupt audit_log row: required text column is empty",
            0,
            std::string("column=") + std::string(columnName)
        });
    }
    return Result<std::string>::ok(std::move(text));
}

Result<std::string> decodeOptionalTextColumn(const Statement& stmt, int col, std::string_view columnName) {
    const int type = stmt.columnType(col);
    if (type == SQLITE_NULL) {
        return Result<std::string>::ok(std::string{});
    }
    if (type != SQLITE_TEXT) {
        return Result<std::string>::err(Error{
            ErrorCode::StorageError,
            "Corrupt audit_log row: unexpected column type for optional text field",
            0,
            std::string("column=") + std::string(columnName) + " sqlite_type=" + std::to_string(type)
        });
    }
    return Result<std::string>::ok(stmt.columnText(col));
}

/// Decodes a full 12-column audit_log SELECT row with strict validation.
/// Returns StorageError on any type mismatch or unrecognized enum value so partially
/// decoded or corrupt records are never returned as success.
Result<AuditEntry> decodeAuditRow(const Statement& stmt) {
    if (stmt.columnType(0) != SQLITE_INTEGER) {
        return Result<AuditEntry>::err(Error{
            ErrorCode::StorageError,
            "Corrupt audit_log row: non-integer id column",
            0,
            "column=id"
        });
    }
    const int64_t id = stmt.columnInt64(0);
    if (id <= 0) {
        return Result<AuditEntry>::err(Error{
            ErrorCode::StorageError,
            "Corrupt audit_log row: id must be positive",
            0,
            "column=id value=" + std::to_string(id)
        });
    }

    if (stmt.columnType(1) != SQLITE_INTEGER) {
        return Result<AuditEntry>::err(Error{
            ErrorCode::StorageError,
            "Corrupt audit_log row: non-integer timestamp_utc_ms column",
            0,
            "column=timestamp_utc_ms"
        });
    }

    auto moduleRes = decodeRequiredTextColumn(stmt, 2, "module");
    if (!moduleRes.hasValue()) {
        return Result<AuditEntry>::err(std::move(moduleRes).error());
    }
    auto actionRes = decodeRequiredTextColumn(stmt, 3, "action");
    if (!actionRes.hasValue()) {
        return Result<AuditEntry>::err(std::move(actionRes).error());
    }
    auto targetRes = decodeOptionalTextColumn(stmt, 4, "target");
    if (!targetRes.hasValue()) {
        return Result<AuditEntry>::err(std::move(targetRes).error());
    }
    auto prevJsonRes = decodeOptionalTextColumn(stmt, 5, "previous_state_json");
    if (!prevJsonRes.hasValue()) {
        return Result<AuditEntry>::err(std::move(prevJsonRes).error());
    }
    auto newJsonRes = decodeOptionalTextColumn(stmt, 6, "new_state_json");
    if (!newJsonRes.hasValue()) {
        return Result<AuditEntry>::err(std::move(newJsonRes).error());
    }
    auto elevatedRes = decodeStrictBoolColumn(stmt, 7, "elevated");
    if (!elevatedRes.hasValue()) {
        return Result<AuditEntry>::err(std::move(elevatedRes).error());
    }
    auto reversibleRes = decodeStrictBoolColumn(stmt, 8, "reversible");
    if (!reversibleRes.hasValue()) {
        return Result<AuditEntry>::err(std::move(reversibleRes).error());
    }
    auto rolledBackRes = decodeStrictBoolColumn(stmt, 9, "rolled_back");
    if (!rolledBackRes.hasValue()) {
        return Result<AuditEntry>::err(std::move(rolledBackRes).error());
    }
    auto statusTextRes = decodeRequiredTextColumn(stmt, 10, "result_status");
    if (!statusTextRes.hasValue()) {
        return Result<AuditEntry>::err(std::move(statusTextRes).error());
    }
    const auto parsedStatus = auditResultFromDbString(statusTextRes.value());
    if (!parsedStatus.has_value()) {
        return Result<AuditEntry>::err(Error{
            ErrorCode::StorageError,
            "Corrupt audit_log row: unrecognized result_status value",
            0,
            "column=result_status value=" + statusTextRes.value()
        });
    }
    auto errorMsgRes = decodeOptionalTextColumn(stmt, 11, "error_message");
    if (!errorMsgRes.hasValue()) {
        return Result<AuditEntry>::err(std::move(errorMsgRes).error());
    }

    AuditEntry entry;
    entry.id = id;
    entry.timestampUtcMs = stmt.columnInt64(1);
    entry.module = std::move(moduleRes).value();
    entry.action = std::move(actionRes).value();
    entry.target = std::move(targetRes).value();
    entry.previousStateJson = std::move(prevJsonRes).value();
    entry.newStateJson = std::move(newJsonRes).value();
    entry.elevated = elevatedRes.value();
    entry.reversible = reversibleRes.value();
    entry.rolledBack = rolledBackRes.value();
    entry.resultStatus = parsedStatus.value();
    entry.errorMessage = std::move(errorMsgRes).value();
    return Result<AuditEntry>::ok(std::move(entry));
}

constexpr std::string_view kSelectAuditColumns =
    "SELECT id, timestamp_utc_ms, module, action, target, "
    "       previous_state_json, new_state_json, "
    "       elevated, reversible, rolled_back, result_status, error_message "
    "  FROM audit_log ";

} // namespace

SqliteAuditRepository::SqliteAuditRepository(std::shared_ptr<Database> database)
    : database_(std::move(database)) {}

Result<int64_t> SqliteAuditRepository::append(const AuditEntry& entry) {
    if (!database_) {
        return Result<int64_t>::err(Error{
            ErrorCode::InvalidArgument,
            "Database handle cannot be null",
            0,
            "SqliteAuditRepository::append"
        });
    }
    if (entry.id < 0) {
        return Result<int64_t>::err(Error{
            ErrorCode::InvalidArgument,
            "Audit entry id cannot be negative",
            0,
            "SqliteAuditRepository::append id=" + std::to_string(entry.id)
        });
    }
    if (entry.module.empty()) {
        return Result<int64_t>::err(Error{
            ErrorCode::InvalidArgument,
            "Audit entry module cannot be empty",
            0,
            "SqliteAuditRepository::append"
        });
    }
    if (entry.action.empty()) {
        return Result<int64_t>::err(Error{
            ErrorCode::InvalidArgument,
            "Audit entry action cannot be empty",
            0,
            "SqliteAuditRepository::append"
        });
    }
    if (entry.resultStatus != AuditResult::Pending) {
        return Result<int64_t>::err(Error{
            ErrorCode::InvalidArgument,
            "Write-ahead audit entries must be appended with AuditResult::Pending",
            0,
            "SqliteAuditRepository::append status=" + std::to_string(static_cast<int32_t>(entry.resultStatus))
        });
    }
    if (entry.rolledBack) {
        return Result<int64_t>::err(Error{
            ErrorCode::InvalidArgument,
            "New pending audit entry cannot be marked rolledBack on append",
            0,
            "SqliteAuditRepository::append rolled_back=true"
        });
    }

    const auto statusText = auditResultToDbString(AuditResult::Pending);
    int64_t insertedId = 0;

    auto opRes = database_->withLockedConnection([&](::sqlite3* db) -> Result<void> {
        auto txRes = TransactionGuard::beginImmediate(db);
        if (!txRes.hasValue()) {
            return Result<void>::err(std::move(txRes).error());
        }
        auto tx = std::move(txRes).value();

        const bool hasExplicitId = entry.id > 0;
        constexpr std::string_view kInsertAutoIdSql =
            "INSERT INTO audit_log ("
            "  timestamp_utc_ms, module, action, target,"
            "  previous_state_json, new_state_json,"
            "  elevated, reversible, rolled_back, result_status, error_message"
            ") VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11);";
        constexpr std::string_view kInsertExplicitIdSql =
            "INSERT INTO audit_log ("
            "  timestamp_utc_ms, module, action, target,"
            "  previous_state_json, new_state_json,"
            "  elevated, reversible, rolled_back, result_status, error_message, id"
            ") VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12);";

        auto stmtRes = Statement::prepare(db, hasExplicitId ? kInsertExplicitIdSql : kInsertAutoIdSql);
        if (!stmtRes.hasValue()) {
            return Result<void>::err(std::move(stmtRes).error());
        }
        auto stmt = std::move(stmtRes).value();

        if (auto r = stmt.bindInt64(1, entry.timestampUtcMs); !r.hasValue()) { return r; }
        if (auto r = stmt.bindText(2, entry.module); !r.hasValue()) { return r; }
        if (auto r = stmt.bindText(3, entry.action); !r.hasValue()) { return r; }
        if (auto r = stmt.bindText(4, entry.target); !r.hasValue()) { return r; }
        if (auto r = stmt.bindText(5, entry.previousStateJson); !r.hasValue()) { return r; }
        if (auto r = stmt.bindText(6, entry.newStateJson); !r.hasValue()) { return r; }
        if (auto r = stmt.bindInt32(7, entry.elevated ? 1 : 0); !r.hasValue()) { return r; }
        if (auto r = stmt.bindInt32(8, entry.reversible ? 1 : 0); !r.hasValue()) { return r; }
        if (auto r = stmt.bindInt32(9, 0); !r.hasValue()) { return r; }
        if (auto r = stmt.bindText(10, statusText.value()); !r.hasValue()) { return r; }
        if (auto r = stmt.bindText(11, entry.errorMessage); !r.hasValue()) { return r; }
        if (hasExplicitId) {
            if (auto r = stmt.bindInt64(12, entry.id); !r.hasValue()) { return r; }
        }

        const int rc = stmt.step();
        if (rc != SQLITE_DONE) {
            const int extRc = sqlite3_extended_errcode(db);
            const bool isDuplicateKey =
                (extRc == SQLITE_CONSTRAINT_PRIMARYKEY || extRc == SQLITE_CONSTRAINT_UNIQUE);
            Error err = makeSqliteError(
                "SqliteAuditRepository::append",
                db,
                rc,
                isDuplicateKey ? std::optional<ErrorCode>(ErrorCode::InvalidArgument) : std::nullopt);
            if (auto log = Logger::get()) {
                log->warn("Audit append failed: {}", err.context);
            }
            return Result<void>::err(std::move(err));
        }
        stmt.finalize();

        insertedId = hasExplicitId ? entry.id : sqlite3_last_insert_rowid(db);
        return tx.commit();
    });

    if (!opRes.hasValue()) {
        return Result<int64_t>::err(std::move(opRes).error());
    }
    return Result<int64_t>::ok(insertedId);
}

Result<void> SqliteAuditRepository::updateResult(
    int64_t auditId,
    AuditResult status,
    std::string_view errorMessage) {
    if (!database_) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Database handle cannot be null",
            0,
            "SqliteAuditRepository::updateResult"
        });
    }
    if (auditId <= 0) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Audit entry id must be positive",
            0,
            "SqliteAuditRepository::updateResult audit_id=" + std::to_string(auditId)
        });
    }
    if (!isTerminalAuditResult(status)) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Audit entry can only transition from Pending to a valid terminal AuditResult",
            0,
            "SqliteAuditRepository::updateResult audit_id=" + std::to_string(auditId) +
                " status=" + std::to_string(static_cast<int32_t>(status))
        });
    }

    const auto targetStatusText = auditResultToDbString(status);
    if (!targetStatusText.has_value()) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Unrecognized AuditResult value",
            0,
            "SqliteAuditRepository::updateResult"
        });
    }

    return database_->withLockedConnection([&](::sqlite3* db) -> Result<void> {
        auto txRes = TransactionGuard::beginImmediate(db);
        if (!txRes.hasValue()) {
            return Result<void>::err(std::move(txRes).error());
        }
        auto tx = std::move(txRes).value();

        // 1. Inspect current status atomically inside the write transaction.
        auto selectStmtRes = Statement::prepare(
            db,
            "SELECT result_status FROM audit_log WHERE id = ?1;");
        if (!selectStmtRes.hasValue()) {
            return Result<void>::err(std::move(selectStmtRes).error());
        }
        auto selectStmt = std::move(selectStmtRes).value();
        if (auto r = selectStmt.bindInt64(1, auditId); !r.hasValue()) { return r; }

        const int selectRc = selectStmt.step();
        if (selectRc == SQLITE_DONE) {
            return Result<void>::err(Error{
                ErrorCode::NotFound,
                "Audit entry not found",
                0,
                "SqliteAuditRepository::updateResult audit_id=" + std::to_string(auditId)
            });
        }
        if (selectRc != SQLITE_ROW) {
            return Result<void>::err(makeSqliteError("SqliteAuditRepository::updateResult(select)", db, selectRc));
        }

        auto currentStatusTextRes = decodeRequiredTextColumn(selectStmt, 0, "result_status");
        if (!currentStatusTextRes.hasValue()) {
            return Result<void>::err(std::move(currentStatusTextRes).error());
        }
        const auto currentStatus = auditResultFromDbString(currentStatusTextRes.value());
        if (!currentStatus.has_value()) {
            return Result<void>::err(Error{
                ErrorCode::StorageError,
                "Corrupt audit_log row: unrecognized result_status value",
                0,
                "audit_id=" + std::to_string(auditId) + " result_status=" + currentStatusTextRes.value()
            });
        }
        if (currentStatus.value() != AuditResult::Pending) {
            return Result<void>::err(Error{
                ErrorCode::InvalidArgument,
                "Audit entry is already in a terminal state and cannot be updated",
                0,
                "audit_id=" + std::to_string(auditId) +
                    " current_status=" + currentStatusTextRes.value() +
                    " requested_status=" + std::string(targetStatusText.value())
            });
        }
        selectStmt.finalize();

        // 2. Finalize Pending -> terminal status atomically.
        auto updateStmtRes = Statement::prepare(
            db,
            "UPDATE audit_log "
            "   SET result_status = ?1, error_message = ?2 "
            " WHERE id = ?3 AND result_status = 'pending';");
        if (!updateStmtRes.hasValue()) {
            return Result<void>::err(std::move(updateStmtRes).error());
        }
        auto updateStmt = std::move(updateStmtRes).value();
        if (auto r = updateStmt.bindText(1, targetStatusText.value()); !r.hasValue()) { return r; }
        if (auto r = updateStmt.bindText(2, errorMessage); !r.hasValue()) { return r; }
        if (auto r = updateStmt.bindInt64(3, auditId); !r.hasValue()) { return r; }

        const int updateRc = updateStmt.step();
        if (updateRc != SQLITE_DONE) {
            Error err = makeSqliteError("SqliteAuditRepository::updateResult(update)", db, updateRc);
            if (auto log = Logger::get()) {
                log->warn("Audit updateResult failed for audit_id={}: {}", auditId, err.context);
            }
            return Result<void>::err(std::move(err));
        }
        updateStmt.finalize();

        if (sqlite3_changes(db) != 1) {
            return Result<void>::err(Error{
                ErrorCode::StorageError,
                "Unexpected row count updated during audit finalization",
                0,
                "audit_id=" + std::to_string(auditId) + " changes=" + std::to_string(sqlite3_changes(db))
            });
        }

        return tx.commit();
    });
}

Result<std::vector<AuditEntry>> SqliteAuditRepository::queryRecent(
    size_t limit,
    std::optional<std::string_view> moduleFilter) {
    if (!database_) {
        return Result<std::vector<AuditEntry>>::err(Error{
            ErrorCode::InvalidArgument,
            "Database handle cannot be null",
            0,
            "SqliteAuditRepository::queryRecent"
        });
    }

    std::vector<AuditEntry> entries;
    const int64_t sqlLimit =
        (limit > static_cast<size_t>(std::numeric_limits<int64_t>::max()))
            ? std::numeric_limits<int64_t>::max()
            : static_cast<int64_t>(limit);

    auto opRes = database_->withLockedConnection([&](::sqlite3* db) -> Result<void> {
        if (limit == 0) {
            return Result<void>::ok();
        }

        std::string sql(kSelectAuditColumns);
        if (moduleFilter.has_value()) {
            sql += "WHERE module = ?1 ORDER BY timestamp_utc_ms DESC, id DESC LIMIT ?2;";
        } else {
            sql += "ORDER BY timestamp_utc_ms DESC, id DESC LIMIT ?1;";
        }

        auto stmtRes = Statement::prepare(db, sql);
        if (!stmtRes.hasValue()) {
            return Result<void>::err(std::move(stmtRes).error());
        }
        auto stmt = std::move(stmtRes).value();

        if (moduleFilter.has_value()) {
            if (auto r = stmt.bindText(1, moduleFilter.value()); !r.hasValue()) { return r; }
            if (auto r = stmt.bindInt64(2, sqlLimit); !r.hasValue()) { return r; }
        } else {
            if (auto r = stmt.bindInt64(1, sqlLimit); !r.hasValue()) { return r; }
        }

        while (true) {
            const int rc = stmt.step();
            if (rc == SQLITE_ROW) {
                auto rowRes = decodeAuditRow(stmt);
                if (!rowRes.hasValue()) {
                    entries.clear();
                    return Result<void>::err(std::move(rowRes).error());
                }
                entries.push_back(std::move(rowRes).value());
            } else if (rc == SQLITE_DONE) {
                break;
            } else {
                entries.clear();
                return Result<void>::err(makeSqliteError("SqliteAuditRepository::queryRecent", db, rc));
            }
        }
        return Result<void>::ok();
    });

    if (!opRes.hasValue()) {
        return Result<std::vector<AuditEntry>>::err(std::move(opRes).error());
    }
    return Result<std::vector<AuditEntry>>::ok(std::move(entries));
}

Result<std::optional<AuditEntry>> SqliteAuditRepository::findById(int64_t auditId) {
    if (!database_) {
        return Result<std::optional<AuditEntry>>::err(Error{
            ErrorCode::InvalidArgument,
            "Database handle cannot be null",
            0,
            "SqliteAuditRepository::findById"
        });
    }
    if (auditId <= 0) {
        return Result<std::optional<AuditEntry>>::err(Error{
            ErrorCode::InvalidArgument,
            "Audit entry id must be positive",
            0,
            "SqliteAuditRepository::findById audit_id=" + std::to_string(auditId)
        });
    }

    std::optional<AuditEntry> found;
    auto opRes = database_->withLockedConnection([&](::sqlite3* db) -> Result<void> {
        std::string sql(kSelectAuditColumns);
        sql += "WHERE id = ?1;";

        auto stmtRes = Statement::prepare(db, sql);
        if (!stmtRes.hasValue()) {
            return Result<void>::err(std::move(stmtRes).error());
        }
        auto stmt = std::move(stmtRes).value();
        if (auto r = stmt.bindInt64(1, auditId); !r.hasValue()) { return r; }

        const int rc = stmt.step();
        if (rc == SQLITE_DONE) {
            found.reset();
            return Result<void>::ok();
        }
        if (rc != SQLITE_ROW) {
            return Result<void>::err(makeSqliteError("SqliteAuditRepository::findById", db, rc));
        }

        auto rowRes = decodeAuditRow(stmt);
        if (!rowRes.hasValue()) {
            return Result<void>::err(std::move(rowRes).error());
        }
        found = std::move(rowRes).value();
        return Result<void>::ok();
    });

    if (!opRes.hasValue()) {
        return Result<std::optional<AuditEntry>>::err(std::move(opRes).error());
    }
    return Result<std::optional<AuditEntry>>::ok(std::move(found));
}

Result<void> SqliteAuditRepository::markRolledBack(int64_t auditId) {
    if (!database_) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Database handle cannot be null",
            0,
            "SqliteAuditRepository::markRolledBack"
        });
    }
    if (auditId <= 0) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Audit entry id must be positive",
            0,
            "SqliteAuditRepository::markRolledBack audit_id=" + std::to_string(auditId)
        });
    }

    return database_->withLockedConnection([&](::sqlite3* db) -> Result<void> {
        auto txRes = TransactionGuard::beginImmediate(db);
        if (!txRes.hasValue()) {
            return Result<void>::err(std::move(txRes).error());
        }
        auto tx = std::move(txRes).value();

        // 1. Inspect reversibility, rollback flag, and status atomically.
        auto selectStmtRes = Statement::prepare(
            db,
            "SELECT reversible, rolled_back, result_status FROM audit_log WHERE id = ?1;");
        if (!selectStmtRes.hasValue()) {
            return Result<void>::err(std::move(selectStmtRes).error());
        }
        auto selectStmt = std::move(selectStmtRes).value();
        if (auto r = selectStmt.bindInt64(1, auditId); !r.hasValue()) { return r; }

        const int selectRc = selectStmt.step();
        if (selectRc == SQLITE_DONE) {
            return Result<void>::err(Error{
                ErrorCode::NotFound,
                "Audit entry not found",
                0,
                "SqliteAuditRepository::markRolledBack audit_id=" + std::to_string(auditId)
            });
        }
        if (selectRc != SQLITE_ROW) {
            return Result<void>::err(makeSqliteError("SqliteAuditRepository::markRolledBack(select)", db, selectRc));
        }

        auto reversibleRes = decodeStrictBoolColumn(selectStmt, 0, "reversible");
        if (!reversibleRes.hasValue()) {
            return Result<void>::err(std::move(reversibleRes).error());
        }
        auto rolledBackRes = decodeStrictBoolColumn(selectStmt, 1, "rolled_back");
        if (!rolledBackRes.hasValue()) {
            return Result<void>::err(std::move(rolledBackRes).error());
        }
        auto statusTextRes = decodeRequiredTextColumn(selectStmt, 2, "result_status");
        if (!statusTextRes.hasValue()) {
            return Result<void>::err(std::move(statusTextRes).error());
        }
        const auto currentStatus = auditResultFromDbString(statusTextRes.value());
        if (!currentStatus.has_value()) {
            return Result<void>::err(Error{
                ErrorCode::StorageError,
                "Corrupt audit_log row: unrecognized result_status value",
                0,
                "audit_id=" + std::to_string(auditId) + " result_status=" + statusTextRes.value()
            });
        }
        selectStmt.finalize();

        if (!reversibleRes.value()) {
            return Result<void>::err(Error{
                ErrorCode::InvalidArgument,
                "Audit entry is not reversible and cannot be marked rolled back",
                0,
                "audit_id=" + std::to_string(auditId)
            });
        }
        if (rolledBackRes.value()) {
            return Result<void>::err(Error{
                ErrorCode::InvalidArgument,
                "Audit entry has already been marked rolled back",
                0,
                "audit_id=" + std::to_string(auditId)
            });
        }
        if (currentStatus.value() == AuditResult::Pending) {
            return Result<void>::err(Error{
                ErrorCode::InvalidArgument,
                "Pending audit entry cannot be marked rolled back before completion",
                0,
                "audit_id=" + std::to_string(auditId)
            });
        }

        // 2. Mark rolled_back = 1 without mutating result_status.
        auto updateStmtRes = Statement::prepare(
            db,
            "UPDATE audit_log "
            "   SET rolled_back = 1 "
            " WHERE id = ?1 AND reversible = 1 AND rolled_back = 0 AND result_status != 'pending';");
        if (!updateStmtRes.hasValue()) {
            return Result<void>::err(std::move(updateStmtRes).error());
        }
        auto updateStmt = std::move(updateStmtRes).value();
        if (auto r = updateStmt.bindInt64(1, auditId); !r.hasValue()) { return r; }

        const int updateRc = updateStmt.step();
        if (updateRc != SQLITE_DONE) {
            Error err = makeSqliteError("SqliteAuditRepository::markRolledBack(update)", db, updateRc);
            if (auto log = Logger::get()) {
                log->warn("Audit markRolledBack failed for audit_id={}: {}", auditId, err.context);
            }
            return Result<void>::err(std::move(err));
        }
        updateStmt.finalize();

        if (sqlite3_changes(db) != 1) {
            return Result<void>::err(Error{
                ErrorCode::StorageError,
                "Unexpected row count updated during markRolledBack",
                0,
                "audit_id=" + std::to_string(auditId) + " changes=" + std::to_string(sqlite3_changes(db))
            });
        }

        return tx.commit();
    });
}

} // namespace lcc
