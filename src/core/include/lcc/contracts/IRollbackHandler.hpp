#pragma once

#include "lcc/contracts/AuditTypes.hpp"
#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <string>

namespace lcc {

/// Explicit conflict-handling mode for IRollbackHandler::rollback().
enum class RollbackMode : int32_t {
    /// Default safe mode: MUST re-verify current live OS state matches
    /// entry.newStateJson immediately before writing (preserving TOCTOU
    /// race protection). Returns ErrorCode::RollbackConflict without writing
    /// if the state was modified outside LCC.
    VerifyFirst = 0,

    /// Explicit overwrite mode: MUST ONLY be reachable after verifyCanRollback()
    /// or rollback(..., VerifyFirst) returned ErrorCode::RollbackConflict AND
    /// the user explicitly confirmed overwriting external changes in UI.
    OverwriteConfirmed = 1
};

/// Contract for reversible system operations.
/// Threading: verifyCanRollback() and rollback() perform blocking OS/IPC I/O
/// and MUST NOT be called on the UI thread. All std::string values are UTF-8.
class IRollbackHandler {
public:
    virtual ~IRollbackHandler() = default;
    virtual std::string supportedAction() const = 0;
    virtual Result<void> verifyCanRollback(const AuditEntry& entry) const = 0;
    virtual Result<void> rollback(const AuditEntry& entry, RollbackMode mode) = 0;
};

} // namespace lcc
