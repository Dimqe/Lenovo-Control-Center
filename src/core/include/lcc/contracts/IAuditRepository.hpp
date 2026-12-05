#pragma once

#include "lcc/contracts/AuditTypes.hpp"
#include "lcc/contracts/Result.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace lcc {

/// Persistence contract for the local audit log (SQLite-backed in Layer 3/4).
///
/// Write-ahead model:
/// 1. Before executing a privileged or mutating operation, callers persist an
///    AuditEntry with resultStatus == AuditResult::Pending via append().
/// 2. Upon completion, cancellation, or helper crash/disconnect, callers finalize
///    the entry via updateResult(auditId, terminalStatus, errorMessage).
/// 3. Terminal entries MUST NOT transition back to AuditResult::Pending.
/// 4. markRolledBack(auditId) transitions rolledBack false -> true at most once.
///
/// Threading: Implementations perform blocking disk I/O and MUST NOT be called
/// on the UI thread. All string parameters are UTF-8 encoded.
class IAuditRepository {
public:
    virtual ~IAuditRepository() = default;
    virtual Result<int64_t> append(const AuditEntry& entry) = 0;
    virtual Result<void> updateResult(int64_t auditId, AuditResult status, std::string_view errorMessage) = 0;
    virtual Result<std::vector<AuditEntry>> queryRecent(size_t limit, std::optional<std::string_view> moduleFilter) = 0;
    virtual Result<std::optional<AuditEntry>> findById(int64_t auditId) = 0;
    virtual Result<void> markRolledBack(int64_t auditId) = 0;
};

} // namespace lcc
