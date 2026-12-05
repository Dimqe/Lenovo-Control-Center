#include "lcc/services/RollbackEngine.hpp"
#include "lcc/services/Logger.hpp"

#include <exception>
#include <utility>

namespace lcc {

namespace {

Result<void> validateEntryEligibleForRollback(const AuditEntry& entry, const char* context) {
    if (!entry.reversible) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Audit entry is not reversible",
            0,
            context,
        });
    }
    if (entry.rolledBack) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Audit entry has already been rolled back",
            0,
            context,
        });
    }
    if (entry.resultStatus == AuditResult::Pending) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Pending audit entry cannot be rolled back before completion",
            0,
            context,
        });
    }
    if (entry.resultStatus != AuditResult::Success
        && entry.resultStatus != AuditResult::PartialSuccess) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Only succeeded or partially succeeded audit entries can be rolled back",
            0,
            context,
        });
    }
    return Result<void>::ok();
}

} // namespace

class RollbackEngine::RollbackLockGuard final {
public:
    RollbackLockGuard(RollbackEngine* owner, int64_t auditId) noexcept
        : owner_(owner)
        , auditId_(auditId) {}

    ~RollbackLockGuard() {
        release();
    }

    RollbackLockGuard(const RollbackLockGuard&) = delete;
    RollbackLockGuard& operator=(const RollbackLockGuard&) = delete;

    RollbackLockGuard(RollbackLockGuard&& other) noexcept
        : owner_(std::exchange(other.owner_, nullptr))
        , auditId_(std::exchange(other.auditId_, 0)) {}

    RollbackLockGuard& operator=(RollbackLockGuard&& other) noexcept {
        if (this != &other) {
            release();
            owner_ = std::exchange(other.owner_, nullptr);
            auditId_ = std::exchange(other.auditId_, 0);
        }
        return *this;
    }

    void release() noexcept {
        if (owner_ != nullptr) {
            owner_->releaseRollbackLock(auditId_);
            owner_ = nullptr;
            auditId_ = 0;
        }
    }

private:
    RollbackEngine* owner_{nullptr};
    int64_t auditId_{0};
};

RollbackEngine::RollbackEngine(
    std::shared_ptr<IAuditRepository> auditRepository,
    std::shared_ptr<EventBus> eventBus,
    std::chrono::milliseconds conflictConfirmationTtl)
    : auditRepository_(std::move(auditRepository))
    , eventBus_(std::move(eventBus))
    , conflictConfirmationTtl_(
          conflictConfirmationTtl.count() > 0 ? conflictConfirmationTtl : kDefaultConflictConfirmationTtl) {}

Result<void> RollbackEngine::registerHandler(std::shared_ptr<IRollbackHandler> handler) {
    if (!handler) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Rollback handler cannot be null",
            0,
            "core.rollback_engine.register.null_handler",
        });
    }

    const std::string action = handler->supportedAction();
    if (action.empty()) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Rollback handler supportedAction() cannot be empty",
            0,
            "core.rollback_engine.register.empty_action",
        });
    }

    std::lock_guard<std::mutex> lock(handlersMutex_);
    auto [it, inserted] = handlers_.emplace(action, std::move(handler));
    if (!inserted) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "A rollback handler is already registered for action: " + action,
            0,
            "core.rollback_engine.register.duplicate_action",
        });
    }
    return Result<void>::ok();
}

Result<void> RollbackEngine::unregisterHandler(std::string_view action) {
    if (action.empty()) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Action name cannot be empty",
            0,
            "core.rollback_engine.unregister.empty_action",
        });
    }

    std::lock_guard<std::mutex> lock(handlersMutex_);
    const auto it = handlers_.find(std::string(action));
    if (it == handlers_.end()) {
        return Result<void>::err(Error{
            ErrorCode::NotFound,
            "No rollback handler registered for requested action",
            0,
            "core.rollback_engine.unregister.not_found",
        });
    }
    handlers_.erase(it);
    return Result<void>::ok();
}

bool RollbackEngine::hasHandler(std::string_view action) const {
    return findHandler(action) != nullptr;
}

std::shared_ptr<IRollbackHandler> RollbackEngine::findHandler(std::string_view action) const {
    std::lock_guard<std::mutex> lock(handlersMutex_);
    const auto it = handlers_.find(std::string(action));
    return (it != handlers_.end()) ? it->second : nullptr;
}

Result<RollbackEngine::RollbackLockGuard> RollbackEngine::acquireRollbackLock(int64_t auditId) {
    std::lock_guard<std::mutex> lock(stateMutex_);
    auto [it, inserted] = activeRollbacks_.emplace(auditId);
    if (!inserted) {
        return Result<RollbackLockGuard>::err(Error{
            ErrorCode::AlreadyRunning,
            "Rollback for this audit entry is already in progress",
            0,
            "core.rollback_engine.already_running",
        });
    }
    return Result<RollbackLockGuard>::ok(RollbackLockGuard(this, auditId));
}

void RollbackEngine::releaseRollbackLock(int64_t auditId) noexcept {
    std::lock_guard<std::mutex> lock(stateMutex_);
    activeRollbacks_.erase(auditId);
}

void RollbackEngine::markConflictObserved(int64_t auditId) {
    std::lock_guard<std::mutex> lock(stateMutex_);
    conflictAuthorizations_[auditId] = std::chrono::steady_clock::now() + conflictConfirmationTtl_;
}

void RollbackEngine::clearConflictObserved(int64_t auditId) noexcept {
    std::lock_guard<std::mutex> lock(stateMutex_);
    conflictAuthorizations_.erase(auditId);
}

bool RollbackEngine::consumeConflictAuthorization(int64_t auditId) noexcept {
    std::lock_guard<std::mutex> lock(stateMutex_);
    const auto it = conflictAuthorizations_.find(auditId);
    if (it == conflictAuthorizations_.end()) {
        return false;
    }
    const auto expiresAt = it->second;
    // Always consume immediately (single-use) so a failed overwrite cannot be replayed without re-verifying.
    conflictAuthorizations_.erase(it);
    return std::chrono::steady_clock::now() <= expiresAt;
}

bool RollbackEngine::isConflictObserved(int64_t auditId) const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    const auto it = conflictAuthorizations_.find(auditId);
    if (it == conflictAuthorizations_.end()) {
        return false;
    }
    return std::chrono::steady_clock::now() <= it->second;
}

bool RollbackEngine::isRollbackInProgress(int64_t auditId) const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return activeRollbacks_.contains(auditId);
}

bool RollbackEngine::hasPendingConflict(int64_t auditId) const {
    return isConflictObserved(auditId);
}

void RollbackEngine::publishRolledBackEvent(const AuditEntry& entry) const noexcept {
    if (!eventBus_) {
        return;
    }
    try {
        AuditEntryChangedEvent event;
        event.auditId = entry.id;
        event.module = entry.module;
        event.action = entry.action;
        event.status = entry.resultStatus;
        event.rolledBack = true;
        eventBus_->publish(event);
    } catch (...) {
        // Guard against OOM when building notification DTO.
    }
}

Result<RollbackEngine::ResolvedRollbackTarget> RollbackEngine::resolveEligibleTarget(
    int64_t auditId,
    const char* context) const {
    if (!auditRepository_) {
        return Result<ResolvedRollbackTarget>::err(Error{
            ErrorCode::InvalidArgument,
            "Audit repository cannot be null",
            0,
            context,
        });
    }
    if (auditId <= 0) {
        return Result<ResolvedRollbackTarget>::err(Error{
            ErrorCode::InvalidArgument,
            "Audit entry id must be positive",
            0,
            context,
        });
    }

    auto findRes = auditRepository_->findById(auditId);
    if (!findRes.hasValue()) {
        return Result<ResolvedRollbackTarget>::err(std::move(findRes).error());
    }
    if (!findRes.value().has_value()) {
        return Result<ResolvedRollbackTarget>::err(Error{
            ErrorCode::NotFound,
            "Audit entry not found",
            0,
            context,
        });
    }

    AuditEntry entry = std::move(findRes).value().value();
    if (auto eligRes = validateEntryEligibleForRollback(entry, context); !eligRes.hasValue()) {
        return Result<ResolvedRollbackTarget>::err(std::move(eligRes).error());
    }

    auto handler = findHandler(entry.action);
    if (!handler) {
        return Result<ResolvedRollbackTarget>::err(Error{
            ErrorCode::NotFound,
            "No rollback handler registered for action: " + entry.action,
            0,
            context,
        });
    }

    ResolvedRollbackTarget target;
    target.entry = std::move(entry);
    target.handler = std::move(handler);
    return Result<ResolvedRollbackTarget>::ok(std::move(target));
}

Result<AuditEntry> RollbackEngine::verifyRollback(int64_t auditId) {
    auto targetRes = resolveEligibleTarget(auditId, "core.rollback_engine.verify");
    if (!targetRes.hasValue()) {
        return Result<AuditEntry>::err(std::move(targetRes).error());
    }
    ResolvedRollbackTarget target = std::move(targetRes).value();

    Result<void> verifyRes = Result<void>::ok();
    try {
        verifyRes = target.handler->verifyCanRollback(target.entry);
    } catch (const std::exception& ex) {
        verifyRes = Result<void>::err(Error{
            ErrorCode::InternalError,
            std::string("Unhandled exception during rollback verification: ") + ex.what(),
            0,
            "core.rollback_engine.verify.std_exception",
        });
    } catch (...) {
        verifyRes = Result<void>::err(Error{
            ErrorCode::InternalError,
            "Unhandled unknown exception during rollback verification",
            0,
            "core.rollback_engine.verify.unknown_exception",
        });
    }

    if (!verifyRes.hasValue()) {
        if (verifyRes.error().code == ErrorCode::RollbackConflict) {
            markConflictObserved(auditId);
        }
        return Result<AuditEntry>::err(std::move(verifyRes).error());
    }

    clearConflictObserved(auditId);
    return Result<AuditEntry>::ok(std::move(target.entry));
}

Result<void> RollbackEngine::rollback(int64_t auditId, RollbackMode mode) {
    if (mode != RollbackMode::VerifyFirst && mode != RollbackMode::OverwriteConfirmed) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Unsupported RollbackMode value",
            0,
            "core.rollback_engine.rollback.invalid_mode",
        });
    }
    if (auditId <= 0) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Audit entry id must be positive",
            0,
            "core.rollback_engine.rollback.invalid_id",
        });
    }

    // 1. Prevent concurrent duplicate rollbacks on the same auditId.
    auto lockRes = acquireRollbackLock(auditId);
    if (!lockRes.hasValue()) {
        return Result<void>::err(std::move(lockRes).error());
    }
    RollbackLockGuard lockGuard = std::move(lockRes).value();

    // 2. Fetch fresh audit entry from repository and enforce reversibility / single-rollback rules.
    auto targetRes = resolveEligibleTarget(auditId, "core.rollback_engine.rollback");
    if (!targetRes.hasValue()) {
        if (targetRes.error().code == ErrorCode::InvalidArgument
            || targetRes.error().code == ErrorCode::NotFound) {
            clearConflictObserved(auditId);
        }
        return Result<void>::err(std::move(targetRes).error());
    }
    ResolvedRollbackTarget target = std::move(targetRes).value();

    // 3. Enforce strict single-use, expiring mode gate: OverwriteConfirmed is ONLY reachable
    //    after a fresh, non-expired RollbackConflict for this auditId, and is consumed immediately.
    if (mode == RollbackMode::OverwriteConfirmed && !consumeConflictAuthorization(auditId)) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "RollbackMode::OverwriteConfirmed requires a fresh, unexpired RollbackConflict verification",
            0,
            "core.rollback_engine.rollback.unconfirmed_or_expired_overwrite",
        });
    }

    // 4. In VerifyFirst mode, run verifyCanRollback() first so obvious external changes stop
    //    before any write attempt. Still pass RollbackMode::VerifyFirst to handler->rollback()
    //    so the handler re-checks live OS state right before writing (TOCTOU protection).
    if (mode == RollbackMode::VerifyFirst) {
        Result<void> verifyRes = Result<void>::ok();
        try {
            verifyRes = target.handler->verifyCanRollback(target.entry);
        } catch (const std::exception& ex) {
            verifyRes = Result<void>::err(Error{
                ErrorCode::InternalError,
                std::string("Unhandled exception during verifyCanRollback: ") + ex.what(),
                0,
                "core.rollback_engine.rollback.verify_std_exception",
            });
        } catch (...) {
            verifyRes = Result<void>::err(Error{
                ErrorCode::InternalError,
                "Unhandled unknown exception during verifyCanRollback",
                0,
                "core.rollback_engine.rollback.verify_unknown_exception",
            });
        }

        if (!verifyRes.hasValue()) {
            if (verifyRes.error().code == ErrorCode::RollbackConflict) {
                markConflictObserved(auditId);
            }
            return verifyRes;
        }
        // Clean verification clears any previously recorded conflict authorization.
        clearConflictObserved(auditId);
    }

    // 5. Execute rollback via registered handler outside all internal locks.
    Result<void> rollbackRes = Result<void>::ok();
    try {
        rollbackRes = target.handler->rollback(target.entry, mode);
    } catch (const std::exception& ex) {
        rollbackRes = Result<void>::err(Error{
            ErrorCode::InternalError,
            std::string("Unhandled exception during rollback execution: ") + ex.what(),
            0,
            "core.rollback_engine.rollback.std_exception",
        });
    } catch (...) {
        rollbackRes = Result<void>::err(Error{
            ErrorCode::InternalError,
            "Unhandled unknown exception during rollback execution",
            0,
            "core.rollback_engine.rollback.unknown_exception",
        });
    }

    if (!rollbackRes.hasValue()) {
        // Handler may still detect a TOCTOU external state change during VerifyFirst rollback.
        if (rollbackRes.error().code == ErrorCode::RollbackConflict) {
            markConflictObserved(auditId);
        }
        return rollbackRes;
    }

    // 6. Atomically mark rolled_back = true in repository to permanently block double rollback.
    clearConflictObserved(auditId);
    auto markRes = auditRepository_->markRolledBack(auditId);
    lockGuard.release();

    if (!markRes.hasValue()) {
        if (auto log = Logger::get()) {
            log->error(
                "Rollback succeeded for audit_id={} ({}/{}) but markRolledBack failed ({})",
                auditId,
                target.entry.module,
                target.entry.action,
                static_cast<int32_t>(markRes.error().code));
        }
        return markRes;
    }

    publishRolledBackEvent(target.entry);

    if (auto log = Logger::get()) {
        log->info(
            "Rollback completed for audit_id={} ({}/{}) mode={}",
            auditId,
            target.entry.module,
            target.entry.action,
            static_cast<int32_t>(mode));
    }

    return Result<void>::ok();
}

} // namespace lcc
