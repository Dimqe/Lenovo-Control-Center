#pragma once

#include "AutomationInterfaces.hpp"
#include "ScriptApproval.hpp"
#include "lcc/contracts/IAutomationAction.hpp"
#include "lcc/contracts/IAutomationTrigger.hpp"
#include "lcc/contracts/Result.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace lcc::automation {

struct AutomationLogEntry {
    int64_t timestampUtcMs{0};
    std::string ruleId;
    std::string actionId;
    std::string actionType;
    std::string level; // "info", "warn", "error"
    std::string message;
};

using AutomationLogCallback = std::function<void(const AutomationLogEntry&)>;

struct RuleExecutionSummary {
    std::string ruleId;
    size_t actionsSucceeded{0};
    size_t actionsFailed{0};
    bool cancelled{false};
    std::string lastError;
};

/// Layer 3 pure C++20 Automation Engine Runtime (TASKS.md LCC-023).
///
/// Guarantees:
/// - Registers typed IAutomationAction implementations (power_plan, audio_volume, launch_app,
///   close_app, toast, macro, powershell) and IAutomationTrigger instances per rule.
/// - Never executes actions on trigger callback threads or UI threads: trigger fires enqueue
///   onto an owned std::jthread execution worker with per-rule cooldown and instant `stopRunningActions()`.
/// - Enforces mandatory preview-approval checks for rules marked `requiresReview` or actions
///   lacking valid content-bound SHA-256 (`ActionConfig::approvedContentSha256`).
/// - Deterministic teardown via `stop()` / `shutdown()` with zero callbacks after stop.
class AutomationEngine final {
public:
    AutomationEngine() = default;
    ~AutomationEngine();

    AutomationEngine(const AutomationEngine&) = delete;
    AutomationEngine& operator=(const AutomationEngine&) = delete;

    [[nodiscard]] Result<void> registerAction(std::shared_ptr<IAutomationAction> action);
    [[nodiscard]] bool hasAction(std::string_view actionType) const;

    /// Attaches a live trigger instance associated with a ruleId.
    [[nodiscard]] Result<void> registerTrigger(
        std::string ruleId,
        std::shared_ptr<IAutomationTrigger> trigger);
    void clearTriggers();

    /// Sets the active AutomationProfile (replaces existing rules).
    void setProfile(AutomationProfile profile);
    [[nodiscard]] AutomationProfile profile() const;

    /// Sets an observer invoked outside internal locks for live console logs (LCC-024).
    void setLogCallback(AutomationLogCallback callback);

    /// Starts the execution worker and all registered triggers.
    [[nodiscard]] Result<void> start();

    /// Stops all triggers, cancels any running action, and joins the execution worker.
    void stop();

    /// Cancels currently running action(s) (e.g. Live Console Stop button) without stopping triggers.
    void stopRunningActions();

    /// Preview all actions of a rule without mutating OS state.
    [[nodiscard]] Result<std::vector<ActionPreview>> previewRule(std::string_view ruleId) const;

    /// Synchronously executes a rule by ID (honoring stopToken and approval invariants).
    [[nodiscard]] Result<RuleExecutionSummary> executeRuleSync(
        std::string_view ruleId,
        std::stop_token stopToken = {});

    /// Enqueues a rule execution asynchronously on the engine worker thread.
    [[nodiscard]] Result<void> enqueueRuleExecution(std::string ruleId);

    [[nodiscard]] bool isRunning() const noexcept { return running_.load(std::memory_order_acquire); }
    [[nodiscard]] bool isActionExecuting() const noexcept { return executingAction_.load(std::memory_order_acquire); }

private:
    void workerLoop(std::stop_token workerStop);
    void emitLog(std::string ruleId, std::string actionId, std::string actionType, std::string level, std::string message) const;
    Result<RuleExecutionSummary> runRuleActions(const AutomationRule& rule, std::stop_token stopToken);

    mutable std::mutex actionsMutex_;
    std::unordered_map<std::string, std::shared_ptr<IAutomationAction>> actions_;

    mutable std::mutex profileMutex_;
    AutomationProfile profile_;
    std::unordered_map<std::string, int64_t> lastRuleFireNs_;

    mutable std::mutex triggersMutex_;
    std::vector<std::pair<std::string, std::shared_ptr<IAutomationTrigger>>> triggers_;

    mutable std::mutex logMutex_;
    AutomationLogCallback logCallback_;

    mutable std::mutex queueMutex_;
    std::condition_variable_any queueCv_;
    std::deque<std::string> pendingRuleIds_;

    mutable std::mutex activeStopMutex_;
    std::stop_source activeActionStop_;

    std::atomic<bool> running_{false};
    std::atomic<bool> executingAction_{false};
    std::jthread worker_;
};

} // namespace lcc::automation
