#pragma once

#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

struct sqlite3;

namespace lcc {

namespace detail {
struct DatabaseTestAccess;

/// Internal filesystem operation hooks used solely by Database unit tests for
/// deterministic fault injection without relying on sleeps or OS file locks.
struct DatabaseFileOps {
    std::function<void(const std::filesystem::path&, const std::filesystem::path&, std::error_code&)> rename;
    std::function<bool(const std::filesystem::path&, std::error_code&)> createDirectory;
};
} // namespace detail

/// Declarative schema migration step applied atomically inside a transaction.
struct SchemaMigration {
    int32_t version{0};
    std::string_view description;
    std::vector<std::string_view> statements;
};

/// Read-only diagnostic snapshot of an open Database instance.
struct DatabaseStatus {
    std::string journalMode;
    int synchronous{0};
    bool foreignKeys{false};
    int busyTimeoutMs{0};
    int32_t schemaVersion{0};
    int32_t userVersion{0};
    std::vector<std::string> tables;
};

/// RAII SQLite persistence manager (Layer 3 pure C++20, SQLite encapsulated via PIMPL).
///
/// Guarantees:
/// - No <sqlite3.h> or arbitrary raw SQL execution surface is exposed in this header.
/// - Opens UTF-8 paths (supporting Windows Unicode/Cyrillic paths) and creates missing parent directories.
/// - Enforces PRAGMA foreign_keys=ON, busy_timeout=5000, journal_mode=WAL, synchronous=NORMAL.
/// - Runs pre-open header validation (plus orphaned WAL/SHM protection) and PRAGMA quick_check(1).
/// - Quarantines corrupt DB + WAL/SHM sidecars into an atomically reserved unique directory
///   (create_directory) with rollback on partial transfer failure before recreating a clean schema.
/// - Applies versioned schema migrations atomically (BEGIN IMMEDIATE ... COMMIT, rollback on error).
/// - Refuses to open databases whose schema version is newer than supported.
/// - Thread-safe connection access guarded internally; must NOT be called on the UI thread.
class Database {
public:
    static constexpr int kDefaultBusyTimeoutMs = 5000;
    static constexpr int32_t kCurrentSchemaVersion = 1;

    explicit Database(std::filesystem::path dbPath = defaultDatabasePath());
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    Database(Database&&) = delete;
    Database& operator=(Database&&) = delete;

    /// Opens the database, validates integrity, applies PRAGMAs and built-in migrations.
    Result<void> open();

    /// Best-effort WAL truncate checkpoint and clean SQLite close. Idempotent.
    void close();

    [[nodiscard]] bool isOpen() const noexcept;
    [[nodiscard]] std::filesystem::path databasePath() const;
    [[nodiscard]] int32_t schemaVersion() const noexcept;
    [[nodiscard]] bool recoveredFromCorrupt() const noexcept;

    /// Returns the quarantine backup directory path if a corrupt DB was quarantined
    /// (populated even if subsequent recreation of the fresh DB failed).
    [[nodiscard]] std::filesystem::path lastCorruptBackupPath() const;

    /// Returns read-only PRAGMA, schema version, and table metadata for diagnostics/tests.
    [[nodiscard]] Result<DatabaseStatus> inspectStatus() const;

    /// Default path: %LOCALAPPDATA%\LegionControlCenter\data\lcc.db (UTF-16/Unicode safe).
    [[nodiscard]] static std::filesystem::path defaultDatabasePath();

private:
    friend class SqliteAuditRepository;
    friend struct detail::DatabaseTestAccess;

    struct Impl;
    std::unique_ptr<Impl> impl_;

    Result<void> openWithMigrations(std::span<const SchemaMigration> migrations);
    Result<void> withLockedConnection(const std::function<Result<void>(::sqlite3*)>& fn) const;
    void setFileOpsForTesting(detail::DatabaseFileOps ops);
    static const std::vector<SchemaMigration>& builtinMigrations();
};

} // namespace lcc
