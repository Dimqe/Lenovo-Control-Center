#include "AutomationEngine.hpp"

#include <chrono>
#include <utility>

namespace lcc::automation {

namespace {

int64_t nowUtcMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

int64_t nowSteadyNs() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

AutomationEngine::~AutomationEngine() {
    stop();
}

Result<void> AutomationEngine::registerAction(std::shared_ptr<IAutomationAction> action) {
    if (!action || action->actionType().empty()) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Action handler must be non-null with a non-empty actionType.",
            .win32Error = 0,
            .context = "AutomationEngine::registerAction",
        });
    }
    std::lock_guard<std::mutex> lock(actionsMutex_);
    const std::string type = action->actionType();
    if (actions_.contains(type)) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Duplicate automation action handler registered for type: " + type,
            .win32Error = 0,
            .context = "AutomationEngine::registerAction",
        });
    }
    actions_.emplace(type, std::move(action));
    return Result<void>::ok();
}

bool AutomationEngine::hasAction(std::string_view actionType) const {
    std::lock_guard<std::mutex> lock(actionsMutex_);
    return actions_.contains(std::string(actionType));
}

Result<void> AutomationEngine::registerTrigger(
    std::string ruleId,
    std::shared_ptr<IAutomationTrigger> trigger) {
    if (ruleId.empty() || !trigger) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Trigger registration requires non-empty ruleId and trigger.",
            .win32Error = 0,
            .context = "AutomationEngine::registerTrigger",
        });
    }
    std::lock_guard<std::mutex> lock(triggersMutex_);
    triggers_.emplace_back(std::move(ruleId), std::move(trigger));
    return Result<void>::ok();
}

void AutomationEngine::clearTriggers() {
    std::vector<std::shared_ptr<IAutomationTrigger>> toStop;
    {
        std::lock_guard<std::mutex> lock(triggersMutex_);
        toStop.reserve(triggers_.size());
        for (auto& entry : triggers_) {
            toStop.push_back(entry.second);
        }
        triggers_.clear();
    }
    for (auto& t : toStop) {
        if (t) {
            t->stop();
        }
    }
}

void AutomationEngine::setProfile(AutomationProfile profile) {
    std::lock_guard<std::mutex> lock(profileMutex_);
    profile_ = std::move(profile);
    lastRuleFireNs_.clear();
}

AutomationProfile AutomationEngine::profile() const {
    std::lock_guard<std::mutex> lock(profileMutex_);
    return profile_;
}

void AutomationEngine::setLogCallback(AutomationLogCallback callback) {
    std::lock_guard<std::mutex> lock(logMutex_);
    logCallback_ = std::move(callback);
}

Result<void> AutomationEngine::start() {
    if (running_.exchange(true, std::memory_order_acq_rel)) {
        return Result<void>::err(Error{
            .code = ErrorCode::AlreadyRunning,
            .message = "AutomationEngine is already running.",
            .win32Error = 0,
            .context = "AutomationEngine::start",
        });
    }

    worker_ = std::jthread([this](std::stop_token st) { workerLoop(st); });

    std::vector<std::pair<std::string, std::shared_ptr<IAutomationTrigger>>> snapshot;
    {
        std::lock_guard<std::mutex> lock(triggersMutex_);
        snapshot = triggers_;
    }

    for (auto& [ruleId, trigger] : snapshot) {
        if (!trigger) continue;
        auto res = trigger->start([this, ruleId](const TriggerEvent& ev) {
            if (!running_.load(std::memory_order_acquire)) {
                return;
            }
            const std::string targetRule = ev.ruleId.empty() ? ruleId : ev.ruleId;
            (void)enqueueRuleExecution(targetRule);
        });
        if (!res) {
            emitLog(ruleId, {}, trigger->triggerType(), "error",
                "Failed to start trigger: " + res.error().message);
        }
    }

    return Result<void>::ok();
}

void AutomationEngine::stop() {
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }

    // 1. Stop all triggers first so no new events can be enqueued
    std::vector<std::shared_ptr<IAutomationTrigger>> snapshot;
    {
        std::lock_guard<std::mutex> lock(triggersMutex_);
        snapshot.reserve(triggers_.size());
        for (auto& [id, t] : triggers_) {
            snapshot.push_back(t);
        }
    }
    for (auto& t : snapshot) {
        if (t) {
            t->stop();
        }
    }

    // 2. Cancel any running action immediately
    stopRunningActions();

    // 3. Stop and join worker
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        pendingRuleIds_.clear();
    }
    if (worker_.joinable()) {
        worker_.request_stop();
        queueCv_.notify_all();
        if (worker_.get_id() != std::this_thread::get_id()) {
            worker_.join();
        }
    }
}

void AutomationEngine::stopRunningActions() {
    std::lock_guard<std::mutex> lock(activeStopMutex_);
    activeActionStop_.request_stop();
}

Result<std::vector<ActionPreview>> AutomationEngine::previewRule(std::string_view ruleId) const {
    AutomationRule found;
    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(profileMutex_);
        for (const auto& r : profile_.rules) {
            if (r.id == ruleId) {
                found = r;
                ok = true;
                break;
            }
        }
    }
    if (!ok) {
        return Result<std::vector<ActionPreview>>::err(Error{
            .code = ErrorCode::NotFound,
            .message = "Automation rule not found: " + std::string(ruleId),
            .win32Error = 0,
            .context = "AutomationEngine::previewRule",
        });
    }

    std::vector<ActionPreview> previews;
    previews.reserve(found.actions.size());
    for (const auto& cfg : found.actions) {
        std::shared_ptr<IAutomationAction> handler;
        {
            std::lock_guard<std::mutex> lock(actionsMutex_);
            if (auto it = actions_.find(cfg.actionType); it != actions_.end()) {
                handler = it->second;
            }
        }
        if (!handler) {
            return Result<std::vector<ActionPreview>>::err(Error{
                .code = ErrorCode::NotFound,
                .message = "No automation action handler registered for: " + cfg.actionType,
                .win32Error = 0,
                .context = "AutomationEngine::previewRule",
            });
        }
        auto pv = handler->preview(cfg);
        if (!pv) {
            return Result<std::vector<ActionPreview>>::err(pv.error());
        }
        previews.push_back(std::move(pv.value()));
    }
    return Result<std::vector<ActionPreview>>::ok(std::move(previews));
}

Result<void> AutomationEngine::enqueueRuleExecution(std::string ruleId) {
    if (!running_.load(std::memory_order_acquire)) {
        return Result<void>::err(Error{
            .code = ErrorCode::Cancelled,
            .message = "AutomationEngine is stopped.",
            .win32Error = 0,
            .context = "AutomationEngine::enqueueRuleExecution",
        });
    }
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        if (pendingRuleIds_.size() >= 64u) {
            return Result<void>::err(Error{
                .code = ErrorCode::AlreadyRunning,
                .message = "Automation execution queue is full.",
                .win32Error = 0,
                .context = "AutomationEngine::enqueueRuleExecution",
            });
        }
        pendingRuleIds_.push_back(std::move(ruleId));
    }
    queueCv_.notify_one();
    return Result<void>::ok();
}

Result<RuleExecutionSummary> AutomationEngine::executeRuleSync(
    std::string_view ruleId,
    std::stop_token stopToken) {
    AutomationRule found;
    bool profileEnabled = false;
    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(profileMutex_);
        profileEnabled = profile_.enabled;
        for (const auto& r : profile_.rules) {
            if (r.id == ruleId) {
                found = r;
                ok = true;
                break;
            }
        }
    }
    if (!ok) {
        return Result<RuleExecutionSummary>::err(Error{
            .code = ErrorCode::NotFound,
            .message = "Automation rule not found: " + std::string(ruleId),
            .win32Error = 0,
            .context = "AutomationEngine::executeRuleSync",
        });
    }
    if (!profileEnabled || !found.enabled) {
        return Result<RuleExecutionSummary>::err(Error{
            .code = ErrorCode::AccessDenied,
            .message = "Automation rule or profile is disabled.",
            .win32Error = 0,
            .context = "AutomationEngine::executeRuleSync",
        });
    }
    if (found.requiresReview) {
        return Result<RuleExecutionSummary>::err(Error{
            .code = ErrorCode::AccessDenied,
            .message = "Imported automation rule requires manual preview review before execution.",
            .win32Error = 0,
            .context = "AutomationEngine::executeRuleSync",
        });
    }
    return runRuleActions(found, stopToken);
}

void AutomationEngine::workerLoop(std::stop_token workerStop) {
    while (!workerStop.stop_requested() && running_.load(std::memory_order_acquire)) {
        std::string nextRuleId;
        {
            std::unique_lock<std::mutex> lock(queueMutex_);
            queueCv_.wait(lock, workerStop, [&]() {
                return !pendingRuleIds_.empty() || !running_.load(std::memory_order_acquire);
            });
            if (workerStop.stop_requested() || !running_.load(std::memory_order_acquire)) {
                break;
            }
            if (pendingRuleIds_.empty()) {
                continue;
            }
            nextRuleId = std::move(pendingRuleIds_.front());
            pendingRuleIds_.pop_front();
        }

        AutomationRule found;
        bool allowed = false;
        {
            std::lock_guard<std::mutex> lock(profileMutex_);
            if (profile_.enabled) {
                for (const auto& r : profile_.rules) {
                    if (r.id == nextRuleId && r.enabled && !r.requiresReview) {
                        const int64_t nowNs = nowSteadyNs();
                        const int64_t cooldownNs = static_cast<int64_t>(r.cooldownMs) * 1'000'000LL;
                        const auto it = lastRuleFireNs_.find(r.id);
                        if (it == lastRuleFireNs_.end() || (nowNs - it->second) >= cooldownNs) {
                            lastRuleFireNs_[r.id] = nowNs;
                            found = r;
                            allowed = true;
                        }
                        break;
                    }
                }
            }
        }

        if (!allowed) {
            continue;
        }

        std::stop_source actionStopSource;
        {
            std::lock_guard<std::mutex> lock(activeStopMutex_);
            activeActionStop_ = actionStopSource;
        }
        std::stop_callback workerForward(workerStop, [&]() { actionStopSource.request_stop(); });

        executingAction_.store(true, std::memory_order_release);
        (void)runRuleActions(found, actionStopSource.get_token());
        executingAction_.store(false, std::memory_order_release);
    }
}

Result<RuleExecutionSummary> AutomationEngine::runRuleActions(
    const AutomationRule& rule,
    std::stop_token stopToken) {
    RuleExecutionSummary summary;
    summary.ruleId = rule.id;

    emitLog(rule.id, {}, "rule", "info", "Executing automation rule '" + rule.name + "'");

    for (const auto& cfg : rule.actions) {
        if (stopToken.stop_requested()) {
            summary.cancelled = true;
            emitLog(rule.id, cfg.actionId, cfg.actionType, "warn", "Rule execution stopped.");
            break;
        }

        // Defense-in-depth: engine also blocks unapproved approval-gated actions before handler dispatch
        if (actionRequiresPreviewApproval(cfg.actionType) && !isActionContentApproved(cfg)) {
            ++summary.actionsFailed;
            summary.lastError = "Blocked unapproved or modified script action (" + cfg.actionId + ").";
            emitLog(rule.id, cfg.actionId, cfg.actionType, "error", summary.lastError);
            return Result<RuleExecutionSummary>::err(Error{
                .code = ErrorCode::AccessDenied,
                .message = summary.lastError,
                .win32Error = 0,
                .context = "AutomationEngine::runRuleActions",
            });
        }

        std::shared_ptr<IAutomationAction> handler;
        {
            std::lock_guard<std::mutex> lock(actionsMutex_);
            if (auto it = actions_.find(cfg.actionType); it != actions_.end()) {
                handler = it->second;
            }
        }

        if (!handler) {
            ++summary.actionsFailed;
            summary.lastError = "No handler registered for actionType '" + cfg.actionType + "'.";
            emitLog(rule.id, cfg.actionId, cfg.actionType, "error", summary.lastError);
            continue;
        }

        auto execRes = handler->execute(cfg, stopToken);
        if (execRes) {
            ++summary.actionsSucceeded;
            emitLog(rule.id, cfg.actionId, cfg.actionType, "info", "Action completed.");
        } else {
            ++summary.actionsFailed;
            summary.lastError = execRes.error().message;
            if (execRes.error().code == ErrorCode::Cancelled) {
                summary.cancelled = true;
            }
            emitLog(rule.id, cfg.actionId, cfg.actionType, "error", summary.lastError);
        }
    }

    return Result<RuleExecutionSummary>::ok(std::move(summary));
}

void AutomationEngine::emitLog(
    std::string ruleId,
    std::string actionId,
    std::string actionType,
    std::string level,
    std::string message) const {
    AutomationLogCallback cb;
    {
        std::lock_guard<std::mutex> lock(logMutex_);
        cb = logCallback_;
    }
    if (cb) {
        cb(AutomationLogEntry{
            .timestampUtcMs = nowUtcMs(),
            .ruleId = std::move(ruleId),
            .actionId = std::move(actionId),
            .actionType = std::move(actionType),
            .level = std::move(level),
            .message = std::move(message),
        });
    }
}

} // namespace lcc::automation
