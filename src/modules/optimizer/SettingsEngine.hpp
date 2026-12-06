#pragma once

#include "lcc/contracts/AuditTypes.hpp"
#include "lcc/contracts/AutomationTypes.hpp"
#include "lcc/contracts/IAuditRepository.hpp"
#include "lcc/contracts/IPrivilegedActionClient.hpp"
#include "lcc/contracts/IRollbackHandler.hpp"
#include "lcc/contracts/Result.hpp"
#include "lcc/services/ActionCoordinator.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace lcc::optimizer {

enum class SettingScope : uint8_t {
    CurrentUser = 0,  // HKCU (Standard User)
    LocalMachine = 1, // HKLM (Elevated via legion-helper.exe)
};

enum class SettingCategory : uint8_t {
    Privacy = 0,
    Gaming = 1,
    Performance = 2,
    Interface = 3,
};

struct CuratedSettingDefinition {
    std::string id;
    std::string title;
    std::string description;
    SettingCategory category{SettingCategory::Privacy};
    SettingScope scope{SettingScope::CurrentUser};
    ActionRiskLevel risk{ActionRiskLevel::Safe};
    std::string registrySubKey;
    std::string registryValueName;
    int64_t recommendedValue{0};
    int64_t defaultValue{1};
    std::string recommendedLabel;
    std::string defaultLabel;
    bool requiresReboot{false};
};

struct RegistryDwordState {
    bool exists{false};
    uint32_t value{0};
};

struct SettingSnapshot {
    CuratedSettingDefinition definition;
    bool valueExists{false};
    int64_t currentValue{0};
    bool isRecommended{false};
    bool readable{true};
    std::string readError;
};

struct PlannedSettingChange {
    std::string settingId;
    std::string title;
    SettingScope scope{SettingScope::CurrentUser};
    std::string registrySubKey;
    std::string registryValueName;
    bool previousExisted{false};
    int64_t previousValue{0};
    int64_t targetValue{0};
    int64_t defaultValue{0};
    std::string oldDisplay;
    std::string newDisplay;
    bool requiresReboot{false};
};

struct SettingsDryRunPlan {
    std::string planId;
    std::vector<PlannedSettingChange> changes;
    bool requiresElevation{false};
    bool requiresReboot{false};
    ActionPreview preview;
};

struct SettingsApplySummary {
    int64_t auditId{0};
    size_t appliedCount{0};
    size_t failedCount{0};
    bool partialSuccess{false};
    bool requiresReboot{false};
    std::vector<std::string> notes;
};

// Pure Layer 3 curated catalog & security validation functions.
[[nodiscard]] const std::vector<CuratedSettingDefinition>& curatedWindowsSettingsCatalog();
[[nodiscard]] const CuratedSettingDefinition* findCuratedSetting(std::string_view settingId) noexcept;
[[nodiscard]] bool isValidCuratedSettingId(std::string_view settingId) noexcept;
[[nodiscard]] bool isForbiddenSecuritySettingTarget(std::string_view idOrPath) noexcept;
[[nodiscard]] std::string_view settingCategoryToString(SettingCategory category) noexcept;
[[nodiscard]] std::string_view settingScopeToString(SettingScope scope) noexcept;
[[nodiscard]] std::string formatSettingValueDisplay(
    const CuratedSettingDefinition& def,
    bool existed,
    int64_t value);

/// Pure Layer 3 adapter interface implemented by WindowsSettingsAdapter in Layer 4.
class IWindowsSettingsAdapter {
public:
    virtual ~IWindowsSettingsAdapter() = default;

    [[nodiscard]] virtual Result<RegistryDwordState> readDword(
        SettingScope scope,
        std::string_view subKey,
        std::string_view valueName) const = 0;

    [[nodiscard]] virtual Result<void> writeDword(
        SettingScope scope,
        std::string_view subKey,
        std::string_view valueName,
        uint32_t value) = 0;

    [[nodiscard]] virtual Result<void> deleteValue(
        SettingScope scope,
        std::string_view subKey,
        std::string_view valueName) = 0;
};

/// Layer 3 Curated Windows 11 Settings Engine (pure C++20, zero <windows.h>, zero Qt).
/// Enforces curated allowlist (zero Defender/Firewall/UAC/SmartScreen/HVCI interference),
/// mandatory Dry-Run Diff-Preview, single-flight concurrency lock (`ErrorCode::AlreadyRunning`),
/// AuditLog persistence, and UAC routing for HKLM settings.
class SettingsEngine final {
public:
    static constexpr std::string_view kAuditModule = "optimizer";
    static constexpr std::string_view kAuditAction = "settings.apply";
    static constexpr std::string_view kOperationKey = "optimizer:settings.apply";

    SettingsEngine(
        std::shared_ptr<IWindowsSettingsAdapter> adapter,
        std::shared_ptr<IPrivilegedActionClient> privilegedClient = nullptr,
        std::shared_ptr<ActionCoordinator> coordinator = nullptr,
        std::shared_ptr<IAuditRepository> auditRepository = nullptr);

    /// Reads current live state of all curated settings.
    [[nodiscard]] Result<std::vector<SettingSnapshot>> inspectAll() const;

    /// Builds a single-use Dry-Run Diff-Preview plan for setting `settingId` to `targetValue`.
    /// Never modifies OS state.
    [[nodiscard]] Result<SettingsDryRunPlan> dryRunSingle(
        std::string_view settingId,
        int64_t targetValue);

    /// Builds a single-use Dry-Run Diff-Preview plan to apply recommended values for `settingIds`
    /// (or all curated HKCU settings when `settingIds` is empty and `includeElevated == false`).
    [[nodiscard]] Result<SettingsDryRunPlan> dryRunRecommended(
        const std::vector<std::string>& settingIds,
        bool includeElevated = false);

    /// Executes a previously generated Dry-Run plan ONLY when `userConfirmed == true`.
    /// Enforces `ErrorCode::AlreadyRunning` lock and records reversible audit entries.
    [[nodiscard]] Result<SettingsApplySummary> applyPlan(
        const SettingsDryRunPlan& plan,
        bool userConfirmed);

    [[nodiscard]] bool isRunning() const noexcept {
        return running_.load(std::memory_order_acquire);
    }

private:
    Result<SettingsDryRunPlan> buildPlanFromTargets(
        const std::vector<std::pair<const CuratedSettingDefinition*, int64_t>>& targets,
        std::string title,
        std::string summary);

    Result<SettingsApplySummary> applyPlanUnlocked(const SettingsDryRunPlan& plan);
    Result<void> applySingleChange(const PlannedSettingChange& change);

    std::shared_ptr<IWindowsSettingsAdapter> adapter_;
    std::shared_ptr<IPrivilegedActionClient> privilegedClient_;
    std::shared_ptr<ActionCoordinator> coordinator_;
    std::shared_ptr<IAuditRepository> auditRepository_;

    std::atomic<bool> running_{false};
    std::atomic<uint64_t> nextPlanSeq_{1};
    mutable std::mutex plansMutex_;
    std::unordered_map<std::string, SettingsDryRunPlan> pendingPlans_;
};

/// Conflict-safe IRollbackHandler for `settings.apply`.
/// Verifies current OS registry value matches the applied value before rolling back;
/// returns `ErrorCode::RollbackConflict` on external modification unless `OverwriteConfirmed`.
class SettingsRollbackHandler final : public IRollbackHandler {
public:
    SettingsRollbackHandler(
        std::shared_ptr<IWindowsSettingsAdapter> adapter,
        std::shared_ptr<IPrivilegedActionClient> privilegedClient = nullptr);

    [[nodiscard]] std::string supportedAction() const override;
    [[nodiscard]] Result<void> verifyCanRollback(const AuditEntry& entry) const override;
    [[nodiscard]] Result<void> rollback(const AuditEntry& entry, RollbackMode mode) override;

private:
    std::shared_ptr<IWindowsSettingsAdapter> adapter_;
    std::shared_ptr<IPrivilegedActionClient> privilegedClient_;
};

} // namespace lcc::optimizer
