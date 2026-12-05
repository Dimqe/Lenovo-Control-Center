#pragma once

#include "lcc/contracts/AuditTypes.hpp"
#include "lcc/contracts/IAuditRepository.hpp"
#include "lcc/contracts/IRollbackHandler.hpp"
#include "lcc/contracts/Result.hpp"
#include "lcc/services/ActionCoordinator.hpp"
#include "lcc/services/EventBus.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace lcc {

/// Layer 3 pure C++20 Rollback Engine enforcing conflict-safe, one-time system rollback
/// (ARCHITECTURE.md §4.2, §8; SECURITY.md §4; TASKS.md LCC-007).
///
/// Safety & security guarantees:
/// - Rejects rollback of non-reversible, already-rolled-back, pending, failed, or cancelled entries.
/// - Per-auditId concurrency lock prevents concurrent duplicate rollback (ErrorCode::AlreadyRunning).
/// - In default RollbackMode::VerifyFirst:
///     1. Calls IRollbackHandler::verifyCanRollback(entry) before mutating OS state.
///     2. Calls IRollbackHandler::rollback(entry, RollbackMode::VerifyFirst) so the handler also
///        re-verifies live OS state immediately before writing (TOCTOU protection).
///     3. On ErrorCode::RollbackConflict, aborts without marking rolledBack and records conflict
///        eligibility so the UI can explicitly request user confirmation to overwrite.
/// - RollbackMode::OverwriteConfirmed is strictly gated: requires a fresh, non-expired,
///   single-use conflict authorization recorded by a prior RollbackConflict for that auditId
///   via verifyRollback() or rollback(..., VerifyFirst). The authorization is consumed
///   immediately when OverwriteConfirmed is attempted (even if that attempt fails) and expires
///   after conflictConfirmationTtl (default 60 s).
/// - Marks rolled_back = true atomically in IAuditRepository ONLY after handler->rollback()
///   succeeds, permanently blocking double rollback.
/// - Never holds internal locks while calling IRollbackHandler, IAuditRepository, or EventBus.
/// - Performs blocking I/O and MUST NOT be called on the UI thread.
class RollbackEngine final {
public:
    static constexpr std::chrono::seconds kDefaultConflictConfirmationTtl{60};

    explicit RollbackEngine(
        std::shared_ptr<IAuditRepository> auditRepository,
        std::shared_ptr<EventBus> eventBus = nullptr,
        std::chrono::milliseconds conflictConfirmationTtl = kDefaultConflictConfirmationTtl);

    ~RollbackEngine() = default;

    RollbackEngine(const RollbackEngine&) = delete;
    RollbackEngine& operator=(const RollbackEngine&) = delete;
    RollbackEngine(RollbackEngine&&) = delete;
    RollbackEngine& operator=(RollbackEngine&&) = delete;

    /// Registers a rollback handler for its supportedAction(). Fails closed if null,
    /// empty action name, or duplicate registration.
    [[nodiscard]] Result<void> registerHandler(std::shared_ptr<IRollbackHandler> handler);

    /// Removes a previously registered rollback handler.
    [[nodiscard]] Result<void> unregisterHandler(std::string_view action);

    /// Returns true if a handler is registered for `action`.
    [[nodiscard]] bool hasHandler(std::string_view action) const;

    /// Read-only verification step: validates audit entry eligibility and invokes
    /// IRollbackHandler::verifyCanRollback(entry). If ErrorCode::RollbackConflict is
    /// returned, marks `auditId` eligible for an explicit RollbackMode::OverwriteConfirmed
    /// call after user confirmation.
    [[nodiscard]] Result<AuditEntry> verifyRollback(int64_t auditId);

    /// Executes rollback for `auditId`.
    /// - RollbackMode::VerifyFirst: runs verifyCanRollback() and rollback(..., VerifyFirst).
    /// - RollbackMode::OverwriteConfirmed: permitted ONLY after a prior RollbackConflict
    ///   for `auditId`; invokes rollback(..., OverwriteConfirmed).
    /// On success, atomically marks the audit entry as rolled back and publishes
    /// AuditEntryChangedEvent (if an EventBus is attached).
    [[nodiscard]] Result<void> rollback(
        int64_t auditId,
        RollbackMode mode = RollbackMode::VerifyFirst);

    /// Returns true if a rollback for `auditId` is currently in progress.
    [[nodiscard]] bool isRollbackInProgress(int64_t auditId) const;

    /// Returns true if `auditId` previously reported RollbackConflict and is awaiting
    /// explicit user confirmation for RollbackMode::OverwriteConfirmed.
    [[nodiscard]] bool hasPendingConflict(int64_t auditId) const;

private:
    class RollbackLockGuard;

    struct ResolvedRollbackTarget {
        AuditEntry entry;
        std::shared_ptr<IRollbackHandler> handler;
    };

    [[nodiscard]] Result<RollbackLockGuard> acquireRollbackLock(int64_t auditId);
    void releaseRollbackLock(int64_t auditId) noexcept;

    [[nodiscard]] Result<ResolvedRollbackTarget> resolveEligibleTarget(
        int64_t auditId,
        const char* context) const;

    [[nodiscard]] std::shared_ptr<IRollbackHandler> findHandler(std::string_view action) const;

    void markConflictObserved(int64_t auditId);
    void clearConflictObserved(int64_t auditId) noexcept;
    [[nodiscard]] bool consumeConflictAuthorization(int64_t auditId) noexcept;
    [[nodiscard]] bool isConflictObserved(int64_t auditId) const;

    void publishRolledBackEvent(const AuditEntry& entry) const noexcept;

    std::shared_ptr<IAuditRepository> auditRepository_;
    std::shared_ptr<EventBus> eventBus_;
    std::chrono::milliseconds conflictConfirmationTtl_{kDefaultConflictConfirmationTtl};

    mutable std::mutex handlersMutex_;
    std::unordered_map<std::string, std::shared_ptr<IRollbackHandler>> handlers_;

    mutable std::mutex stateMutex_;
    std::unordered_set<int64_t> activeRollbacks_;
    std::unordered_map<int64_t, std::chrono::steady_clock::time_point> conflictAuthorizations_;
};

} // namespace lcc
