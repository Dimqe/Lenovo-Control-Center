#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lcc {

/// All std::string fields in automation DTOs (including paths and JSON payloads)
/// are UTF-8 encoded.
struct TriggerEvent {
    std::string ruleId;
    std::string triggerType;     // UTF-8: "hotkey", "process", "power", "sensor_threshold", "manual"
    int64_t monotonicTimestampNs{0};
    std::string payloadJson;     // UTF-8 JSON payload
};

enum class ActionRiskLevel { Safe, Caution, Destructive };

struct ActionDiffItem {
    std::string target;          // UTF-8 target identifier or path
    std::string oldValue;
    std::string newValue;
};

struct ActionPreview {
    std::string title;
    std::string summary;
    ActionRiskLevel risk{ActionRiskLevel::Safe};
    bool requiresElevation{false};
    bool reversible{false};
    std::vector<ActionDiffItem> diffs;
};

/// Configuration for a single automation action.
///
/// Content-bound approval invariant (SECURITY.md §5):
/// - approvedContentSha256 stores the 64-character lowercase hex SHA-256 digest
///   of the exact script/parameter content approved by the user after preview.
/// - Empty approvedContentSha256 means unapproved.
/// - Any change to script or parameter content invalidates approval because the
///   freshly computed SHA-256 will no longer match approvedContentSha256.
/// - Imported automation profiles MUST ALWAYS call clearApproval() on import;
///   an imported script MUST NEVER execute merely because an imported JSON field
///   claims approval.
struct ActionConfig {
    std::string actionId;
    std::string actionType;            // UTF-8: "power_plan", "audio_volume", "launch_app", "close_app", "toast", "macro", "powershell"
    std::string paramsJson;            // UTF-8 JSON parameters / script payload
    uint32_t timeoutMs{30000};
    std::string approvedContentSha256; // 64-char lowercase hex SHA-256 of approved content; empty = unapproved

    void clearApproval() noexcept {
        approvedContentSha256.clear();
    }

    [[nodiscard]] bool isApprovalValidForHash(std::string_view currentContentSha256) const noexcept {
        if (approvedContentSha256.size() != 64 || currentContentSha256.size() != 64) {
            return false;
        }
        for (const char ch : currentContentSha256) {
            const bool isHex = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
            if (!isHex) {
                return false;
            }
        }
        return approvedContentSha256 == currentContentSha256;
    }
};

} // namespace lcc
