#pragma once

#include "lcc/contracts/AutomationTypes.hpp"
#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lcc::automation {

/// Pure C++20 FIPS 180-4 SHA-256 digest returning 64-character lowercase hex string.
[[nodiscard]] std::string computeSha256Hex(std::string_view data);

/// Computes the deterministic content-bound SHA-256 hash for an ActionConfig
/// (`actionType + "\n" + paramsJson`) used to enforce manual preview approval
/// (SECURITY.md §5, TASKS.md LCC-023 / LCC-024).
[[nodiscard]] std::string computeActionContentSha256(const ActionConfig& cfg);

/// Stamps `cfg.approvedContentSha256` with `computeActionContentSha256(cfg)`
/// after explicit user review in the Preview dialog.
void approveActionContent(ActionConfig& cfg);

/// Returns true iff `cfg` has a valid non-empty 64-hex SHA-256 matching its exact current content.
[[nodiscard]] bool isActionContentApproved(const ActionConfig& cfg) noexcept;

/// Returns true if the given actionType requires explicit user script/command preview approval
/// (e.g. "powershell").
[[nodiscard]] bool actionRequiresPreviewApproval(std::string_view actionType) noexcept;

struct AutomationRule {
    std::string id;
    std::string name;
    bool enabled{true};
    bool requiresReview{false}; // Set true on import when rule contains actions needing approval
    std::string triggerType;    // "hotkey", "process", "power", "sensor_threshold", "manual"
    std::string triggerParamsJson;
    uint32_t cooldownMs{500};
    std::vector<ActionConfig> actions;
};

struct AutomationProfile {
    uint32_t schemaVersion{1};
    std::string id;
    std::string name;
    bool enabled{true};
    std::vector<AutomationRule> rules;
};

/// Serializes an AutomationProfile to JSON.
[[nodiscard]] std::string serializeProfileToJson(const AutomationProfile& profile);

/// Loads an AutomationProfile from trusted local storage (`profiles/automation.json`).
/// Preserves existing `approvedContentSha256` values so previously approved local rules keep working,
/// while still validating against live content hash at execution time.
[[nodiscard]] Result<AutomationProfile> deserializeLocalProfileJson(std::string_view jsonText);

/// Imports an untrusted external AutomationProfile JSON.
/// SECURITY INVARIANT (SECURITY.md §5, AutomationTypes.hpp):
/// - ALWAYS invokes `ActionConfig::clearApproval()` on EVERY imported action!
/// - Marks any rule containing approval-gated actions (`powershell`, etc.) with
///   `enabled = false` and `requiresReview = true` until explicitly previewed and approved.
[[nodiscard]] Result<AutomationProfile> importExternalProfileJson(std::string_view jsonText);

} // namespace lcc::automation
