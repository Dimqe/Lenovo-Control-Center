#pragma once

#include "lcc/contracts/AuditTypes.hpp"
#include "lcc/contracts/Error.hpp"
#include "lcc/contracts/IAuditRepository.hpp"
#include "lcc/contracts/IPrivilegedActionClient.hpp"
#include "lcc/contracts/Result.hpp"
#include "lcc/services/EventBus.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>

namespace lcc {

/// Event published on EventBus whenever an audit entry is finalized or marked rolled back.
/// Contains only non-sensitive metadata (never payloads, tokens, or command parameters).
struct AuditEntryChangedEvent {
    int64_t auditId{0};
    std::string module;
    std::string action;
    AuditResult status{AuditResult::Pending};
    bool rolledBack{false};
};

/// Metadata describing a single audited system action coordinated by ActionCoordinator.
/// All strings are UTF-8 encoded.
struct ActionRequest {
    /// Concurrency lock key preventing parallel execution of the same mutating operation.
    /// If empty, defaults to "<module>:<action>:<target>".
    std::string operationKey;
    std::string module;            // Required, non-empty (e.g. "optimizer", "processes")
    std::string action;            // Required, non-empty (e.g. "startup.disable")
    std::string target;            // Target identifier or path
    std::string previousStateJson; // Captured state prior to mutation
    std::string newStateJson;      // Desired state after mutation
    bool elevated{false};
    bool reversible{false};
};

/// Result returned by a coordinated action callback on success or partial success.
struct ActionOutput {
    std::string resultPayload; // Optional UTF-8 result (e.g. helper response JSON)
    bool partialSuccess{false};
    std::string statusNote;    // Optional UTF-8 summary recorded when partialSuccess == true
};

/// Summary returned to callers when ActionCoordinator::execute() completes without fatal error.
struct ActionExecutionReport {
    int64_t auditId{0};
    AuditResult finalStatus{AuditResult::Pending};
    std::string resultPayload;
};

/// Layer 3 pure C++20 coordinator for mutating and privileged system actions
/// (ARCHITECTURE.md §4.2, §8; SECURITY.md §4; TASKS.md LCC-007).
///
/// Guarantees:
/// - Per-operation concurrency lock: concurrent invocations with the same operationKey
///   immediately fail with ErrorCode::AlreadyRunning without mutating OS or audit state.
/// - Write-ahead audit logging: persists an AuditEntry with AuditResult::Pending BEFORE
///   executing the operation; refuses to run if audit persistence fails.
/// - Deterministic finalization: maps operation outcomes to Success, PartialSuccess,
///   Failed, or Cancelled (including UAC ElevationCancelled and helper crash/disconnect).
/// - Zero internal locks held while invoking operation callbacks, repository I/O, or EventBus.
/// - Never logs command parameters or sensitive payloads.
/// - Performs blocking I/O and MUST NOT be called on the UI thread.
class ActionCoordinator final {
public:
    explicit ActionCoordinator(
        std::shared_ptr<IAuditRepository> auditRepository,
        std::shared_ptr<EventBus> eventBus = nullptr);

    ~ActionCoordinator() = default;

    ActionCoordinator(const ActionCoordinator&) = delete;
    ActionCoordinator& operator=(const ActionCoordinator&) = delete;
    ActionCoordinator(ActionCoordinator&&) = delete;
    ActionCoordinator& operator=(ActionCoordinator&&) = delete;

    /// Executes `operation` under a per-key concurrency lock with write-ahead audit logging.
    [[nodiscard]] Result<ActionExecutionReport> execute(
        const ActionRequest& request,
        const std::function<Result<ActionOutput>()>& operation);

    /// Convenience helper for privileged actions routed through IPrivilegedActionClient.
    /// Forces `elevated = true` on the write-ahead audit record and never auto-retries.
    [[nodiscard]] Result<ActionExecutionReport> executePrivileged(
        const ActionRequest& request,
        IPrivilegedActionClient& privilegedClient,
        PrivilegedCommand command,
        std::string_view paramsJson);

    /// Persists an explicitly cancelled operation (e.g. user cancelled Diff-Preview or UAC)
    /// into the audit log as Pending -> Cancelled.
    [[nodiscard]] Result<int64_t> recordCancelled(
        const ActionRequest& request,
        std::string_view reason);

    /// Returns true if an operation with `operationKey` is currently executing.
    [[nodiscard]] bool isOperationRunning(std::string_view operationKey) const;

    /// Returns the total number of currently running coordinated operations.
    [[nodiscard]] size_t activeOperationCount() const;

    /// Canonical mapping from ErrorCode to terminal AuditResult.
    [[nodiscard]] static AuditResult mapErrorToAuditResult(ErrorCode code) noexcept;

    /// Computes the effective concurrency key for a request.
    [[nodiscard]] static std::string resolveOperationKey(const ActionRequest& request);

private:
    class OperationLockGuard;

    [[nodiscard]] Result<OperationLockGuard> acquireLock(std::string key);
    void releaseLock(const std::string& key) noexcept;
    void publishAuditChanged(
        int64_t auditId,
        const std::string& module,
        const std::string& action,
        AuditResult status,
        bool rolledBack) const noexcept;

    std::shared_ptr<IAuditRepository> auditRepository_;
    std::shared_ptr<EventBus> eventBus_;

    mutable std::mutex activeMutex_;
    std::unordered_set<std::string> activeOperations_;
};

} // namespace lcc
