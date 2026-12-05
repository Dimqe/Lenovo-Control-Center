#pragma once

#include "lcc/contracts/IAuditRepository.hpp"
#include "lcc/services/Database.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace lcc {

/// SQLite-backed implementation of the frozen IAuditRepository contract (Layer 3/4).
///
/// Guarantees:
/// - Reuses the single synchronized SQLite connection managed by Database (no duplicate connections).
/// - Uses 100% parameterized prepared statements (RAII sqlite3_stmt) — zero SQL interpolation.
/// - Enforces write-ahead Pending creation on append(), atomic Pending -> terminal transitions on
///   updateResult(), and atomic one-time reversible rollback marking on markRolledBack().
/// - Does not expose <sqlite3.h> or raw SQL in this header.
/// - Performs blocking disk I/O and MUST NOT be called on the UI thread.
class SqliteAuditRepository final : public IAuditRepository {
public:
    explicit SqliteAuditRepository(std::shared_ptr<Database> database);
    ~SqliteAuditRepository() override = default;

    SqliteAuditRepository(const SqliteAuditRepository&) = delete;
    SqliteAuditRepository& operator=(const SqliteAuditRepository&) = delete;
    SqliteAuditRepository(SqliteAuditRepository&&) = delete;
    SqliteAuditRepository& operator=(SqliteAuditRepository&&) = delete;

    Result<int64_t> append(const AuditEntry& entry) override;
    Result<void> updateResult(int64_t auditId, AuditResult status, std::string_view errorMessage) override;
    Result<std::vector<AuditEntry>> queryRecent(size_t limit, std::optional<std::string_view> moduleFilter) override;
    Result<std::optional<AuditEntry>> findById(int64_t auditId) override;
    Result<void> markRolledBack(int64_t auditId) override;

private:
    std::shared_ptr<Database> database_;
};

} // namespace lcc
