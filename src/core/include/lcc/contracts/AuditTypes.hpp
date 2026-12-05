#pragma once

#include <cstdint>
#include <string>

namespace lcc {

/// Audit entry lifecycle status.
/// Allowed transitions (write-ahead model):
///   Pending -> Success | PartialSuccess | Failed | Cancelled | SystemReboot
/// Terminal states (Success, PartialSuccess, Failed, Cancelled, SystemReboot)
/// MUST NOT transition back to Pending.
/// If legion-helper.exe crashes or IPC disconnects mid-operation, the pending
/// record is finalized to Failed via IAuditRepository::updateResult().
enum class AuditResult : int32_t {
    Pending = 0,
    Success = 1,
    PartialSuccess = 2,
    Failed = 3,
    Cancelled = 4,
    SystemReboot = 5
};

/// All std::string fields are UTF-8 encoded (including target paths and JSON payloads).
struct AuditEntry {
    int64_t id{0};
    int64_t timestampUtcMs{0};
    std::string module;          // UTF-8: "optimizer", "processes", "automation", "gaming"
    std::string action;          // UTF-8: "startup.disable", "process.terminate", "setting.apply"
    std::string target;          // UTF-8 target identifier or path
    std::string previousStateJson;
    std::string newStateJson;
    bool elevated{false};
    bool reversible{false};
    bool rolledBack{false};
    AuditResult resultStatus{AuditResult::Pending};
    std::string errorMessage;    // UTF-8 error summary if Failed / PartialSuccess / Cancelled
};

} // namespace lcc
