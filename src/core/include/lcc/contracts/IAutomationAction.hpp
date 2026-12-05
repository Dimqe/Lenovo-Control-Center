#pragma once

#include "lcc/contracts/AutomationTypes.hpp"
#include "lcc/contracts/Result.hpp"

#include <stop_token>
#include <string>

namespace lcc {

/// Contract for typed automation actions (including PowerShellJobRunner).
///
/// Security & threading guarantees:
/// - execute() performs blocking work on worker threads (never on the UI thread)
///   and MUST honor stopToken and cfg.timeoutMs.
/// - For actions requiring explicit preview approval (such as "powershell"),
///   execute() MUST compute the SHA-256 of the exact current script/parameter
///   content and verify cfg.isApprovalValidForHash(currentSha256) before running;
///   unapproved or modified content MUST be rejected with ErrorCode::AccessDenied.
/// - All std::string values (including paths and scripts) are UTF-8 encoded.
class IAutomationAction {
public:
    virtual ~IAutomationAction() = default;
    virtual std::string actionType() const = 0;
    virtual Result<ActionPreview> preview(const ActionConfig& cfg) const = 0;
    virtual Result<void> execute(const ActionConfig& cfg, std::stop_token stopToken) = 0;
};

} // namespace lcc
