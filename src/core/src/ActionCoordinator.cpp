#include "lcc/services/ActionCoordinator.hpp"
#include "lcc/services/Logger.hpp"

#include <chrono>
#include <exception>
#include <utility>

namespace lcc {

namespace {

int64_t currentUtcMilliseconds() noexcept {
    const auto now = std::chrono::system_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
}

Result<void> validateRequestMetadata(const ActionRequest& request, const char* context) {
    if (request.module.empty()) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Action request module cannot be empty",
            0,
            context,
        });
    }
    if (request.action.empty()) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Action request action cannot be empty",
            0,
            context,
        });
    }
    return Result<void>::ok();
}

AuditEntry buildPendingAuditEntry(const ActionRequest& request, bool forceElevated) {
    AuditEntry entry;
    entry.id = 0;
    entry.timestampUtcMs = currentUtcMilliseconds();
    entry.module = request.module;
    entry.action = request.action;
    entry.target = request.target;
    entry.previousStateJson = request.previousStateJson;
    entry.newStateJson = request.newStateJson;
    entry.elevated = forceElevated || request.elevated;
    entry.reversible = request.reversible;
    entry.rolledBack = false;
    entry.resultStatus = AuditResult::Pending;
    entry.errorMessage.clear();
    return entry;
}

} // namespace

class ActionCoordinator::OperationLockGuard final {
public:
    OperationLockGuard(ActionCoordinator* owner, std::string key) noexcept
        : owner_(owner)
        , key_(std::move(key)) {}

    ~OperationLockGuard() {
        release();
    }

    OperationLockGuard(const OperationLockGuard&) = delete;
    OperationLockGuard& operator=(const OperationLockGuard&) = delete;

    OperationLockGuard(OperationLockGuard&& other) noexcept
        : owner_(std::exchange(other.owner_, nullptr))
        , key_(std::move(other.key_)) {}

    OperationLockGuard& operator=(OperationLockGuard&& other) noexcept {
        if (this != &other) {
            release();
            owner_ = std::exchange(other.owner_, nullptr);
            key_ = std::move(other.key_);
        }
        return *this;
    }

    void release() noexcept {
        if (owner_ != nullptr) {
            owner_->releaseLock(key_);
            owner_ = nullptr;
        }
    }

private:
    ActionCoordinator* owner_{nullptr};
    std::string key_;
};

ActionCoordinator::ActionCoordinator(
    std::shared_ptr<IAuditRepository> auditRepository,
    std::shared_ptr<EventBus> eventBus)
    : auditRepository_(std::move(auditRepository))
    , eventBus_(std::move(eventBus)) {}

AuditResult ActionCoordinator::mapErrorToAuditResult(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::Cancelled:
        case ErrorCode::ElevationCancelled:
            return AuditResult::Cancelled;
        case ErrorCode::PartialFailure:
            return AuditResult::PartialSuccess;
        case ErrorCode::None:
            return AuditResult::Success;
        default:
            return AuditResult::Failed;
    }
}

std::string ActionCoordinator::resolveOperationKey(const ActionRequest& request) {
    if (!request.operationKey.empty()) {
        return request.operationKey;
    }
    std::string key;
    key.reserve(request.module.size() + request.action.size() + request.target.size() + 2u);
    key.append(request.module);
    key.push_back(':');
    key.append(request.action);
    if (!request.target.empty()) {
        key.push_back(':');
        key.append(request.target);
    }
    return key;
}

Result<ActionCoordinator::OperationLockGuard> ActionCoordinator::acquireLock(std::string key) {
    std::lock_guard<std::mutex> lock(activeMutex_);
    auto [it, inserted] = activeOperations_.emplace(key);
    if (!inserted) {
        return Result<OperationLockGuard>::err(Error{
            ErrorCode::AlreadyRunning,
            "An identical operation is already in progress",
            0,
            "core.action_coordinator.already_running",
        });
    }
    return Result<OperationLockGuard>::ok(OperationLockGuard(this, std::move(key)));
}

void ActionCoordinator::releaseLock(const std::string& key) noexcept {
    std::lock_guard<std::mutex> lock(activeMutex_);
    activeOperations_.erase(key);
}

void ActionCoordinator::publishAuditChanged(
    int64_t auditId,
    const std::string& module,
    const std::string& action,
    AuditResult status,
    bool rolledBack) const noexcept {
    if (!eventBus_) {
        return;
    }
    try {
        AuditEntryChangedEvent event;
        event.auditId = auditId;
        event.module = module;
        event.action = action;
        event.status = status;
        event.rolledBack = rolledBack;
        eventBus_->publish(event);
    } catch (...) {
        // EventBus isolates subscriber exceptions; guard against OOM in event construction.
    }
}

Result<ActionExecutionReport> ActionCoordinator::execute(
    const ActionRequest& request,
    const std::function<Result<ActionOutput>()>& operation) {
    if (!auditRepository_) {
        return Result<ActionExecutionReport>::err(Error{
            ErrorCode::InvalidArgument,
            "Audit repository cannot be null",
            0,
            "core.action_coordinator.null_repo",
        });
    }
    if (!operation) {
        return Result<ActionExecutionReport>::err(Error{
            ErrorCode::InvalidArgument,
            "Action operation callback cannot be null",
            0,
            "core.action_coordinator.null_operation",
        });
    }
    if (auto validRes = validateRequestMetadata(request, "core.action_coordinator.execute");
        !validRes.hasValue()) {
        return Result<ActionExecutionReport>::err(std::move(validRes).error());
    }

    // 1. Acquire per-operation concurrency lock (rejects duplicate concurrent execution).
    auto lockRes = acquireLock(resolveOperationKey(request));
    if (!lockRes.hasValue()) {
        return Result<ActionExecutionReport>::err(std::move(lockRes).error());
    }
    OperationLockGuard lockGuard = std::move(lockRes).value();

    // 2. Write-ahead audit log entry (AuditResult::Pending). Refuse to mutate if append fails.
    const AuditEntry pendingEntry = buildPendingAuditEntry(request, false);
    auto appendRes = auditRepository_->append(pendingEntry);
    if (!appendRes.hasValue()) {
        if (auto log = Logger::get()) {
            log->warn(
                "ActionCoordinator refused execution for {}/{}: audit append failed ({})",
                request.module,
                request.action,
                static_cast<int32_t>(appendRes.error().code));
        }
        return Result<ActionExecutionReport>::err(std::move(appendRes).error());
    }
    const int64_t auditId = appendRes.value();

    // 3. Execute operation outside all internal mutexes with exception isolation.
    Result<ActionOutput> opResult = Result<ActionOutput>::err(Error{
        ErrorCode::InternalError,
        "Action did not produce a result",
        0,
        "core.action_coordinator.uninitialized",
    });
    try {
        opResult = operation();
    } catch (const std::exception& ex) {
        opResult = Result<ActionOutput>::err(Error{
            ErrorCode::InternalError,
            std::string("Unhandled exception during action execution: ") + ex.what(),
            0,
            "core.action_coordinator.std_exception",
        });
    } catch (...) {
        opResult = Result<ActionOutput>::err(Error{
            ErrorCode::InternalError,
            "Unhandled unknown exception during action execution",
            0,
            "core.action_coordinator.unknown_exception",
        });
    }

    // 4. Finalize audit entry atomically to its terminal AuditResult.
    if (opResult.hasValue()) {
        ActionOutput output = std::move(opResult).value();
        const AuditResult terminalStatus =
            output.partialSuccess ? AuditResult::PartialSuccess : AuditResult::Success;
        const std::string_view note =
            output.partialSuccess ? std::string_view(output.statusNote) : std::string_view{};

        auto finalizeRes = auditRepository_->updateResult(auditId, terminalStatus, note);
        lockGuard.release();

        if (!finalizeRes.hasValue()) {
            if (auto log = Logger::get()) {
                log->error(
                    "ActionCoordinator failed to finalize audit_id={} ({}/{}) to terminal status {}",
                    auditId,
                    request.module,
                    request.action,
                    static_cast<int32_t>(terminalStatus));
            }
            return Result<ActionExecutionReport>::err(std::move(finalizeRes).error());
        }

        publishAuditChanged(auditId, request.module, request.action, terminalStatus, false);

        ActionExecutionReport report;
        report.auditId = auditId;
        report.finalStatus = terminalStatus;
        report.resultPayload = std::move(output.resultPayload);
        return Result<ActionExecutionReport>::ok(std::move(report));
    }

    Error opError = std::move(opResult).error();
    const AuditResult terminalStatus = mapErrorToAuditResult(opError.code);
    const std::string& summary = opError.message.empty() ? opError.context : opError.message;

    auto finalizeRes = auditRepository_->updateResult(auditId, terminalStatus, summary);
    lockGuard.release();

    if (!finalizeRes.hasValue()) {
        if (auto log = Logger::get()) {
            log->error(
                "ActionCoordinator failed to finalize failed audit_id={} ({}/{}): repo error {}",
                auditId,
                request.module,
                request.action,
                static_cast<int32_t>(finalizeRes.error().code));
        }
    } else {
        publishAuditChanged(auditId, request.module, request.action, terminalStatus, false);
    }

    if (auto log = Logger::get()) {
        log->info(
            "Action audit_id={} ({}/{}) finalized with status={} errorCode={}",
            auditId,
            request.module,
            request.action,
            static_cast<int32_t>(terminalStatus),
            static_cast<int32_t>(opError.code));
    }

    return Result<ActionExecutionReport>::err(std::move(opError));
}

Result<ActionExecutionReport> ActionCoordinator::executePrivileged(
    const ActionRequest& request,
    IPrivilegedActionClient& privilegedClient,
    PrivilegedCommand command,
    std::string_view paramsJson) {
    if (privilegedCommandWireName(command).empty()) {
        return Result<ActionExecutionReport>::err(Error{
            ErrorCode::IpcUnauthorizedCommand,
            "Invalid privileged command identifier",
            0,
            "core.action_coordinator.invalid_privileged_command",
        });
    }

    ActionRequest elevatedReq = request;
    elevatedReq.elevated = true;

    return execute(elevatedReq, [&]() -> Result<ActionOutput> {
        // Never auto-retry mutating privileged commands (ARCHITECTURE.md §6.1, SECURITY.md §3.5).
        auto execRes = privilegedClient.execute(command, paramsJson);
        if (!execRes.hasValue()) {
            return Result<ActionOutput>::err(std::move(execRes).error());
        }
        ActionOutput output;
        output.resultPayload = std::move(execRes).value();
        output.partialSuccess = false;
        return Result<ActionOutput>::ok(std::move(output));
    });
}

Result<int64_t> ActionCoordinator::recordCancelled(
    const ActionRequest& request,
    std::string_view reason) {
    if (!auditRepository_) {
        return Result<int64_t>::err(Error{
            ErrorCode::InvalidArgument,
            "Audit repository cannot be null",
            0,
            "core.action_coordinator.record_cancelled.null_repo",
        });
    }
    if (auto validRes = validateRequestMetadata(request, "core.action_coordinator.record_cancelled");
        !validRes.hasValue()) {
        return Result<int64_t>::err(std::move(validRes).error());
    }

    const AuditEntry pendingEntry = buildPendingAuditEntry(request, false);
    auto appendRes = auditRepository_->append(pendingEntry);
    if (!appendRes.hasValue()) {
        return Result<int64_t>::err(std::move(appendRes).error());
    }
    const int64_t auditId = appendRes.value();

    const std::string_view effectiveReason =
        reason.empty() ? std::string_view("Cancelled by user") : reason;
    auto updateRes = auditRepository_->updateResult(auditId, AuditResult::Cancelled, effectiveReason);
    if (!updateRes.hasValue()) {
        return Result<int64_t>::err(std::move(updateRes).error());
    }

    publishAuditChanged(auditId, request.module, request.action, AuditResult::Cancelled, false);
    return Result<int64_t>::ok(auditId);
}

bool ActionCoordinator::isOperationRunning(std::string_view operationKey) const {
    std::lock_guard<std::mutex> lock(activeMutex_);
    return activeOperations_.contains(std::string(operationKey));
}

size_t ActionCoordinator::activeOperationCount() const {
    std::lock_guard<std::mutex> lock(activeMutex_);
    return activeOperations_.size();
}

} // namespace lcc
