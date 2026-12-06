#pragma once

#include "lcc/contracts/AuditTypes.hpp"
#include "lcc/contracts/AutomationTypes.hpp"
#include "lcc/contracts/IAuditRepository.hpp"
#include "lcc/contracts/Result.hpp"
#include "lcc/services/ActionCoordinator.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace lcc::optimizer {

enum class SoftwareKind : uint8_t {
    AppX = 0,
    Win32Uninstall = 1,
};

enum class BloatwareClassification : uint8_t {
    Bloatware = 0,
    Optional = 1,
    ProtectedSystem = 2,
    Normal = 3,
};

struct BloatwareRuleEntry {
    std::string id;
    std::string matchSubstring; // lowercase substring matched against packageName / displayName / publisher
    std::string reason;
};

struct BloatwareRuleSet {
    uint32_t version{1};
    std::vector<BloatwareRuleEntry> protectedPatterns;
    std::vector<BloatwareRuleEntry> bloatwareRules;
    std::vector<BloatwareRuleEntry> optionalRules;
};

struct InstalledSoftwareItem {
    std::string id;              // Stable unique ID: "appx:<fullName>" or "win32:<key>"
    SoftwareKind kind{SoftwareKind::AppX};
    std::string displayName;
    std::string publisher;
    std::string version;
    std::string packageName;     // AppX family/short name or Win32 key name
    std::string packageFullName; // AppX full name (validated charset)
    std::string uninstallCommand;
    bool requiresElevation{false};
};

struct ClassifiedSoftwareItem {
    InstalledSoftwareItem item;
    BloatwareClassification classification{BloatwareClassification::Normal};
    std::string matchedRuleId;
    std::string reason;
    bool canRemove{false};
    std::string blockReason;
};

struct BloatwareRemovalPlan {
    std::string planId;
    ClassifiedSoftwareItem target;
    ActionPreview preview;
};

struct BloatwareRemovalSummary {
    int64_t auditId{0};
    std::string itemId;
    std::string displayName;
    bool removed{false};
    std::string note;
};

// Pure Layer 3 rule parsing, validation, and classification functions.
[[nodiscard]] BloatwareRuleSet defaultBloatwareRuleSet();
[[nodiscard]] Result<BloatwareRuleSet> parseBloatwareRulesJson(std::string_view jsonText);
[[nodiscard]] bool isValidAppXPackageFullName(std::string_view fullName) noexcept;
[[nodiscard]] std::string_view softwareKindToString(SoftwareKind kind) noexcept;
[[nodiscard]] std::string_view bloatwareClassificationToString(BloatwareClassification c) noexcept;

/// Pure Layer 3 adapter interface implemented by AppxAdapter in Layer 4.
class IInstalledSoftwareAdapter {
public:
    virtual ~IInstalledSoftwareAdapter() = default;

    [[nodiscard]] virtual Result<std::vector<InstalledSoftwareItem>> enumerateInstalled() const = 0;

    [[nodiscard]] virtual Result<void> removeSoftware(const InstalledSoftwareItem& item) = 0;
};

/// Layer 3 Curated Bloatware Detector (pure C++20, zero <windows.h>, zero Qt).
/// Classifies installed AppX & Win32 software against `bloatware_rules.json` while
/// hard-protecting Store, WebView2, .NET, VC++, drivers, and Windows Security components.
class BloatwareDetector final {
public:
    static constexpr std::string_view kAuditModule = "optimizer";
    static constexpr std::string_view kAuditAction = "bloatware.remove";
    static constexpr std::string_view kOperationKey = "optimizer:bloatware.remove";

    BloatwareDetector(
        std::shared_ptr<IInstalledSoftwareAdapter> adapter,
        BloatwareRuleSet rules = defaultBloatwareRuleSet(),
        std::shared_ptr<ActionCoordinator> coordinator = nullptr,
        std::shared_ptr<IAuditRepository> auditRepository = nullptr);

    /// Loads and replaces the active rule set from a UTF-8 JSON payload.
    /// Always retains mandatory core protected patterns even if omitted by the JSON.
    [[nodiscard]] Result<void> loadRulesFromJson(std::string_view jsonText);

    /// Pure classification function applying Protected -> Bloatware -> Optional -> Normal priority.
    [[nodiscard]] ClassifiedSoftwareItem classifyItem(const InstalledSoftwareItem& item) const;

    /// Enumerates and classifies installed software (read-only).
    [[nodiscard]] Result<std::vector<ClassifiedSoftwareItem>> scanInstalled() const;

    /// Mandatory Dry-Run Diff-Preview for removing a classified non-protected item.
    /// Hard-blocks `ProtectedSystem` items with `ErrorCode::ProtectedTarget`.
    [[nodiscard]] Result<BloatwareRemovalPlan> dryRunRemove(const ClassifiedSoftwareItem& item);

    /// Executes removal ONLY for a previously generated Dry-Run plan when `userConfirmed == true`.
    /// Enforces `ErrorCode::AlreadyRunning` lock and re-verifies protection before uninstall.
    [[nodiscard]] Result<BloatwareRemovalSummary> executeRemoval(
        const BloatwareRemovalPlan& plan,
        bool userConfirmed);

    [[nodiscard]] bool isRunning() const noexcept {
        return running_.load(std::memory_order_acquire);
    }

private:
    std::shared_ptr<IInstalledSoftwareAdapter> adapter_;
    mutable std::mutex rulesMutex_;
    BloatwareRuleSet rules_;
    std::shared_ptr<ActionCoordinator> coordinator_;
    std::shared_ptr<IAuditRepository> auditRepository_;

    std::atomic<bool> running_{false};
    std::atomic<uint64_t> nextPlanSeq_{1};
    mutable std::mutex plansMutex_;
    std::unordered_map<std::string, BloatwareRemovalPlan> pendingPlans_;
};

} // namespace lcc::optimizer
