#include "SettingsEngine.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <utility>

namespace lcc::optimizer {

namespace {

using json = nlohmann::json;

std::string toLowerAscii(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (char c : input) {
        if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        } else {
            out.push_back(c);
        }
    }
    return out;
}

int64_t currentUtcMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

struct StoredRollbackItem {
    std::string settingId;
    SettingScope scope{SettingScope::CurrentUser};
    bool previousExisted{false};
    int64_t previousValue{0};
    int64_t appliedValue{0};
    int64_t defaultValue{0};
};

Result<std::vector<StoredRollbackItem>> parseRollbackItems(const AuditEntry& entry) {
    const json prev = json::parse(entry.previousStateJson, nullptr, false);
    const json next = json::parse(entry.newStateJson, nullptr, false);
    if (prev.is_discarded() || next.is_discarded() || !prev.is_object() || !next.is_object()) {
        return Result<std::vector<StoredRollbackItem>>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Malformed settings audit payload for rollback.",
            .win32Error = 0,
            .context = "SettingsRollbackHandler::parseRollbackItems",
        });
    }

    if (!prev.contains("changes") || !prev["changes"].is_array() ||
        !next.contains("changes") || !next["changes"].is_array()) {
        return Result<std::vector<StoredRollbackItem>>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Settings audit payload is missing rollback change list.",
            .win32Error = 0,
            .context = "SettingsRollbackHandler::parseRollbackItems",
        });
    }

    const auto& prevArr = prev["changes"];
    const auto& nextArr = next["changes"];
    if (prevArr.empty() || prevArr.size() != nextArr.size()) {
        return Result<std::vector<StoredRollbackItem>>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Settings audit previous/new change counts do not match.",
            .win32Error = 0,
            .context = "SettingsRollbackHandler::parseRollbackItems",
        });
    }

    std::vector<StoredRollbackItem> items;
    items.reserve(prevArr.size());
    for (size_t i = 0; i < prevArr.size(); ++i) {
        const auto& p = prevArr[i];
        const auto& n = nextArr[i];
        if (!p.is_object() || !n.is_object() ||
            !p.contains("settingId") || !p["settingId"].is_string() ||
            !p.contains("existed") || !p["existed"].is_boolean() ||
            !p.contains("value") || !p["value"].is_number_integer() ||
            !n.contains("settingId") || !n["settingId"].is_string() ||
            !n.contains("value") || !n["value"].is_number_integer()) {
            return Result<std::vector<StoredRollbackItem>>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Settings audit item has invalid rollback fields.",
                .win32Error = 0,
                .context = "SettingsRollbackHandler::parseRollbackItems",
            });
        }

        const std::string id = p["settingId"].get<std::string>();
        if (id != n["settingId"].get<std::string>()) {
            return Result<std::vector<StoredRollbackItem>>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Mismatched settingId between previous and new audit state.",
                .win32Error = 0,
                .context = "SettingsRollbackHandler::parseRollbackItems",
            });
        }

        const CuratedSettingDefinition* def = findCuratedSetting(id);
        if (def == nullptr) {
            return Result<std::vector<StoredRollbackItem>>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Audit entry references an unknown or non-curated settingId.",
                .win32Error = 0,
                .context = "SettingsRollbackHandler::parseRollbackItems",
            });
        }

        items.push_back(StoredRollbackItem{
            .settingId = id,
            .scope = def->scope,
            .previousExisted = p["existed"].get<bool>(),
            .previousValue = p["value"].get<int64_t>(),
            .appliedValue = n["value"].get<int64_t>(),
            .defaultValue = def->defaultValue,
        });
    }

    return Result<std::vector<StoredRollbackItem>>::ok(std::move(items));
}

bool isValidDwordRange(int64_t value) noexcept {
    return value >= 0 && value <= static_cast<int64_t>(std::numeric_limits<uint32_t>::max());
}

} // namespace

bool isValidCuratedSettingId(std::string_view settingId) noexcept {
    if (settingId.empty() || settingId.size() > 64u) {
        return false;
    }
    auto isAlphaNum = [](char c) noexcept {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    };
    if (!isAlphaNum(settingId.front())) {
        return false;
    }
    for (char c : settingId) {
        if (!isAlphaNum(c) && c != '.' && c != '_' && c != '-') {
            return false;
        }
    }
    return settingId.find("..") == std::string_view::npos;
}

bool isForbiddenSecuritySettingTarget(std::string_view idOrPath) noexcept {
    const std::string lower = toLowerAscii(idOrPath);
    static constexpr std::string_view kForbiddenTokens[] = {
        "defender",
        "firewall",
        "mpssvc",
        "smartscreen",
        "enablelua",
        "consentprompt",
        "uac",
        "hvci",
        "deviceguard",
        "hypervisor",
        "windowsupdate",
        "wuauserv",
        "securityhealth",
        "secureboot",
        "tpm",
        "tamperprotection",
        "realtimemonitoring",
    };
    for (const std::string_view token : kForbiddenTokens) {
        if (lower.find(token) != std::string::npos) {
            return true;
        }
    }
    return false;
}

const std::vector<CuratedSettingDefinition>& curatedWindowsSettingsCatalog() {
    static const std::vector<CuratedSettingDefinition> kCatalog = {
        CuratedSettingDefinition{
            .id = "privacy.advertising_id",
            .title = "Advertising ID",
            .description = "Controls whether apps can use Windows Advertising ID for cross-app ad tracking.",
            .category = SettingCategory::Privacy,
            .scope = SettingScope::CurrentUser,
            .risk = ActionRiskLevel::Safe,
            .registrySubKey = "Software\\Microsoft\\Windows\\CurrentVersion\\AdvertisingInfo",
            .registryValueName = "Enabled",
            .recommendedValue = 0,
            .defaultValue = 1,
            .recommendedLabel = "Disabled (0)",
            .defaultLabel = "Enabled (1)",
            .requiresReboot = false,
        },
        CuratedSettingDefinition{
            .id = "privacy.tailored_experiences",
            .title = "Tailored Diagnostic Experiences",
            .description = "Disables personalized tips and recommendations generated from diagnostic telemetry.",
            .category = SettingCategory::Privacy,
            .scope = SettingScope::CurrentUser,
            .risk = ActionRiskLevel::Safe,
            .registrySubKey = "Software\\Microsoft\\Windows\\CurrentVersion\\Privacy",
            .registryValueName = "TailoredExperiencesWithDiagnosticDataEnabled",
            .recommendedValue = 0,
            .defaultValue = 1,
            .recommendedLabel = "Disabled (0)",
            .defaultLabel = "Enabled (1)",
            .requiresReboot = false,
        },
        CuratedSettingDefinition{
            .id = "privacy.start_suggestions",
            .title = "Start Menu App Suggestions",
            .description = "Prevents promotional app suggestions from appearing in the Windows Start menu.",
            .category = SettingCategory::Privacy,
            .scope = SettingScope::CurrentUser,
            .risk = ActionRiskLevel::Safe,
            .registrySubKey = "Software\\Microsoft\\Windows\\CurrentVersion\\ContentDeliveryManager",
            .registryValueName = "SubscribedContent-338388Enabled",
            .recommendedValue = 0,
            .defaultValue = 1,
            .recommendedLabel = "Disabled (0)",
            .defaultLabel = "Enabled (1)",
            .requiresReboot = false,
        },
        CuratedSettingDefinition{
            .id = "privacy.settings_suggestions",
            .title = "Settings App Suggestions",
            .description = "Hides suggested content banners inside the Windows Settings application.",
            .category = SettingCategory::Privacy,
            .scope = SettingScope::CurrentUser,
            .risk = ActionRiskLevel::Safe,
            .registrySubKey = "Software\\Microsoft\\Windows\\CurrentVersion\\ContentDeliveryManager",
            .registryValueName = "SubscribedContent-338393Enabled",
            .recommendedValue = 0,
            .defaultValue = 1,
            .recommendedLabel = "Disabled (0)",
            .defaultLabel = "Enabled (1)",
            .requiresReboot = false,
        },
        CuratedSettingDefinition{
            .id = "gaming.game_mode",
            .title = "Windows Game Mode",
            .description = "Prioritizes foreground game threads and suppresses background update restarts while gaming.",
            .category = SettingCategory::Gaming,
            .scope = SettingScope::CurrentUser,
            .risk = ActionRiskLevel::Safe,
            .registrySubKey = "Software\\Microsoft\\GameBar",
            .registryValueName = "AutoGameModeEnabled",
            .recommendedValue = 1,
            .defaultValue = 1,
            .recommendedLabel = "Enabled (1)",
            .defaultLabel = "Enabled (1)",
            .requiresReboot = false,
        },
        CuratedSettingDefinition{
            .id = "gaming.game_dvr_capture",
            .title = "Background Game DVR Capture",
            .description = "Disables passive background Game Bar video recording to reduce GPU encoder overhead.",
            .category = SettingCategory::Gaming,
            .scope = SettingScope::CurrentUser,
            .risk = ActionRiskLevel::Safe,
            .registrySubKey = "System\\GameConfigStore",
            .registryValueName = "GameDVR_Enabled",
            .recommendedValue = 0,
            .defaultValue = 1,
            .recommendedLabel = "Disabled (0)",
            .defaultLabel = "Enabled (1)",
            .requiresReboot = false,
        },
        CuratedSettingDefinition{
            .id = "ui.transparency_effects",
            .title = "Window Transparency Effects",
            .description = "Disables DWM Acrylic/Mica transparency compositing for slightly lower GPU idle usage.",
            .category = SettingCategory::Interface,
            .scope = SettingScope::CurrentUser,
            .risk = ActionRiskLevel::Safe,
            .registrySubKey = "Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            .registryValueName = "EnableTransparency",
            .recommendedValue = 0,
            .defaultValue = 1,
            .recommendedLabel = "Disabled (0)",
            .defaultLabel = "Enabled (1)",
            .requiresReboot = false,
        },
        CuratedSettingDefinition{
            .id = "ui.show_file_extensions",
            .title = "Show Known File Extensions",
            .description = "Displays full file extensions in File Explorer (sets HideFileExt = 0) for clarity and safety.",
            .category = SettingCategory::Interface,
            .scope = SettingScope::CurrentUser,
            .risk = ActionRiskLevel::Safe,
            .registrySubKey = "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
            .registryValueName = "HideFileExt",
            .recommendedValue = 0,
            .defaultValue = 1,
            .recommendedLabel = "Show Extensions (0)",
            .defaultLabel = "Hide Extensions (1)",
            .requiresReboot = false,
        },
        CuratedSettingDefinition{
            .id = "performance.hags_gpu_scheduling",
            .title = "Hardware-Accelerated GPU Scheduling",
            .description = "Enables WDDM Hardware-Accelerated GPU Scheduling (HwSchMode = 2). Requires restart.",
            .category = SettingCategory::Performance,
            .scope = SettingScope::LocalMachine,
            .risk = ActionRiskLevel::Caution,
            .registrySubKey = "SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers",
            .registryValueName = "HwSchMode",
            .recommendedValue = 2,
            .defaultValue = 1,
            .recommendedLabel = "Enabled (2)",
            .defaultLabel = "Disabled (1)",
            .requiresReboot = true,
        },
        CuratedSettingDefinition{
            .id = "performance.power_throttling_off",
            .title = "Disable Background Power Throttling",
            .description = "Prevents Windows EcoQoS from aggressively throttling background workloads (HKLM, UAC).",
            .category = SettingCategory::Performance,
            .scope = SettingScope::LocalMachine,
            .risk = ActionRiskLevel::Caution,
            .registrySubKey = "SYSTEM\\CurrentControlSet\\Control\\Power\\PowerThrottling",
            .registryValueName = "PowerThrottlingOff",
            .recommendedValue = 1,
            .defaultValue = 0,
            .recommendedLabel = "Throttling Off (1)",
            .defaultLabel = "Default Auto (0)",
            .requiresReboot = false,
        },
    };
    return kCatalog;
}

const CuratedSettingDefinition* findCuratedSetting(std::string_view settingId) noexcept {
    if (!isValidCuratedSettingId(settingId) || isForbiddenSecuritySettingTarget(settingId)) {
        return nullptr;
    }
    const auto& catalog = curatedWindowsSettingsCatalog();
    for (const auto& def : catalog) {
        if (def.id == settingId) {
            if (isForbiddenSecuritySettingTarget(def.registrySubKey) ||
                isForbiddenSecuritySettingTarget(def.registryValueName)) {
                return nullptr;
            }
            return &def;
        }
    }
    return nullptr;
}

std::string_view settingCategoryToString(SettingCategory category) noexcept {
    switch (category) {
        case SettingCategory::Privacy: return "privacy";
        case SettingCategory::Gaming: return "gaming";
        case SettingCategory::Performance: return "performance";
        case SettingCategory::Interface: return "interface";
    }
    return "privacy";
}

std::string_view settingScopeToString(SettingScope scope) noexcept {
    switch (scope) {
        case SettingScope::CurrentUser: return "HKCU";
        case SettingScope::LocalMachine: return "HKLM";
    }
    return "HKCU";
}

std::string formatSettingValueDisplay(
    const CuratedSettingDefinition& def,
    bool existed,
    int64_t value) {
    if (!existed) {
        return "Not Set (Default: " + def.defaultLabel + ")";
    }
    if (value == def.recommendedValue) {
        return def.recommendedLabel;
    }
    if (value == def.defaultValue) {
        return def.defaultLabel;
    }
    return "Custom (" + std::to_string(value) + ")";
}

SettingsEngine::SettingsEngine(
    std::shared_ptr<IWindowsSettingsAdapter> adapter,
    std::shared_ptr<IPrivilegedActionClient> privilegedClient,
    std::shared_ptr<ActionCoordinator> coordinator,
    std::shared_ptr<IAuditRepository> auditRepository)
    : adapter_(std::move(adapter))
    , privilegedClient_(std::move(privilegedClient))
    , coordinator_(std::move(coordinator))
    , auditRepository_(std::move(auditRepository)) {}

Result<std::vector<SettingSnapshot>> SettingsEngine::inspectAll() const {
    if (!adapter_) {
        return Result<std::vector<SettingSnapshot>>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Windows settings adapter is not configured.",
            .win32Error = 0,
            .context = "SettingsEngine::inspectAll",
        });
    }

    const auto& catalog = curatedWindowsSettingsCatalog();
    std::vector<SettingSnapshot> snapshots;
    snapshots.reserve(catalog.size());

    for (const auto& def : catalog) {
        SettingSnapshot snap;
        snap.definition = def;
        auto readRes = adapter_->readDword(def.scope, def.registrySubKey, def.registryValueName);
        if (!readRes) {
            snap.readable = false;
            snap.readError = readRes.error().message;
            snap.currentValue = def.defaultValue;
            snap.isRecommended = false;
        } else {
            snap.readable = true;
            snap.valueExists = readRes.value().exists;
            snap.currentValue = readRes.value().exists
                ? static_cast<int64_t>(readRes.value().value)
                : def.defaultValue;
            snap.isRecommended = (snap.currentValue == def.recommendedValue);
        }
        snapshots.push_back(std::move(snap));
    }

    return Result<std::vector<SettingSnapshot>>::ok(std::move(snapshots));
}

Result<SettingsDryRunPlan> SettingsEngine::buildPlanFromTargets(
    const std::vector<std::pair<const CuratedSettingDefinition*, int64_t>>& targets,
    std::string title,
    std::string summary) {
    if (!adapter_) {
        return Result<SettingsDryRunPlan>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Windows settings adapter is not configured.",
            .win32Error = 0,
            .context = "SettingsEngine::buildPlanFromTargets",
        });
    }

    SettingsDryRunPlan plan;
    plan.preview.title = std::move(title);
    plan.preview.summary = std::move(summary);
    plan.preview.reversible = true;
    plan.preview.risk = ActionRiskLevel::Safe;

    for (const auto& [def, targetVal] : targets) {
        if (def == nullptr) {
            return Result<SettingsDryRunPlan>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Requested setting is not in the curated allowlist.",
                .win32Error = 0,
                .context = "SettingsEngine::buildPlanFromTargets",
            });
        }
        if (targetVal != def->recommendedValue && targetVal != def->defaultValue) {
            return Result<SettingsDryRunPlan>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Target value is outside curated bounds for setting '" + def->id + "'.",
                .win32Error = 0,
                .context = "SettingsEngine::buildPlanFromTargets",
            });
        }

        auto readRes = adapter_->readDword(def->scope, def->registrySubKey, def->registryValueName);
        if (!readRes) {
            return Result<SettingsDryRunPlan>::err(readRes.error());
        }

        const bool existed = readRes.value().exists;
        const int64_t prevVal = existed ? static_cast<int64_t>(readRes.value().value) : def->defaultValue;
        if (existed && prevVal == targetVal) {
            continue; // Already at desired state
        }

        PlannedSettingChange change;
        change.settingId = def->id;
        change.title = def->title;
        change.scope = def->scope;
        change.registrySubKey = def->registrySubKey;
        change.registryValueName = def->registryValueName;
        change.previousExisted = existed;
        change.previousValue = prevVal;
        change.targetValue = targetVal;
        change.defaultValue = def->defaultValue;
        change.oldDisplay = formatSettingValueDisplay(*def, existed, prevVal);
        change.newDisplay = formatSettingValueDisplay(*def, true, targetVal);
        change.requiresReboot = def->requiresReboot;

        if (def->scope == SettingScope::LocalMachine) {
            plan.requiresElevation = true;
        }
        if (def->requiresReboot) {
            plan.requiresReboot = true;
        }
        if (def->risk == ActionRiskLevel::Caution && plan.preview.risk == ActionRiskLevel::Safe) {
            plan.preview.risk = ActionRiskLevel::Caution;
        }

        plan.preview.diffs.push_back(ActionDiffItem{
            .target = std::string(settingScopeToString(def->scope)) + "\\" +
                      def->registrySubKey + "\\" + def->registryValueName,
            .oldValue = change.oldDisplay,
            .newValue = change.newDisplay,
        });
        plan.changes.push_back(std::move(change));
    }

    plan.preview.requiresElevation = plan.requiresElevation;
    plan.planId = "settings-plan-" + std::to_string(nextPlanSeq_.fetch_add(1, std::memory_order_relaxed));

    {
        std::lock_guard<std::mutex> lock(plansMutex_);
        if (pendingPlans_.size() >= 32u) {
            pendingPlans_.clear();
        }
        pendingPlans_[plan.planId] = plan;
    }

    return Result<SettingsDryRunPlan>::ok(std::move(plan));
}

Result<SettingsDryRunPlan> SettingsEngine::dryRunSingle(
    std::string_view settingId,
    int64_t targetValue) {
    const CuratedSettingDefinition* def = findCuratedSetting(settingId);
    if (def == nullptr) {
        return Result<SettingsDryRunPlan>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Setting ID is not in the curated Windows 11 allowlist.",
            .win32Error = 0,
            .context = "SettingsEngine::dryRunSingle",
        });
    }

    return buildPlanFromTargets(
        {{def, targetValue}},
        "Apply Setting: " + def->title,
        def->description);
}

Result<SettingsDryRunPlan> SettingsEngine::dryRunRecommended(
    const std::vector<std::string>& settingIds,
    bool includeElevated) {
    std::vector<std::pair<const CuratedSettingDefinition*, int64_t>> targets;
    if (settingIds.empty()) {
        for (const auto& def : curatedWindowsSettingsCatalog()) {
            if (!includeElevated && def.scope == SettingScope::LocalMachine) {
                continue;
            }
            targets.emplace_back(&def, def.recommendedValue);
        }
    } else {
        for (const auto& id : settingIds) {
            const CuratedSettingDefinition* def = findCuratedSetting(id);
            if (def == nullptr) {
                return Result<SettingsDryRunPlan>::err(Error{
                    .code = ErrorCode::InvalidArgument,
                    .message = "Batch contains non-curated setting ID: " + id,
                    .win32Error = 0,
                    .context = "SettingsEngine::dryRunRecommended",
                });
            }
            targets.emplace_back(def, def->recommendedValue);
        }
    }

    return buildPlanFromTargets(
        targets,
        "Apply Recommended Windows 11 Settings",
        "Applies curated, reversible privacy, gaming, and interface optimizations without touching Windows Security features.");
}

Result<void> SettingsEngine::applySingleChange(const PlannedSettingChange& change) {
    if (!isValidDwordRange(change.targetValue)) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Target setting value is out of DWORD range.",
            .win32Error = 0,
            .context = "SettingsEngine::applySingleChange",
        });
    }

    if (change.scope == SettingScope::LocalMachine) {
        if (!privilegedClient_) {
            return Result<void>::err(Error{
                .code = ErrorCode::ElevationRequired,
                .message = "Administrator elevation via legion-helper.exe is required for HKLM settings.",
                .win32Error = 0,
                .context = "SettingsEngine::applySingleChange",
            });
        }
        json params;
        params["settingId"] = change.settingId;
        params["value"] = change.targetValue;
        auto execRes = privilegedClient_->execute(
            PrivilegedCommand::SettingsApplyMachineSetting,
            params.dump());
        if (!execRes) {
            return Result<void>::err(execRes.error());
        }
        return Result<void>::ok();
    }

    return adapter_->writeDword(
        change.scope,
        change.registrySubKey,
        change.registryValueName,
        static_cast<uint32_t>(change.targetValue));
}

Result<SettingsApplySummary> SettingsEngine::applyPlan(
    const SettingsDryRunPlan& plan,
    bool userConfirmed) {
    if (!adapter_) {
        return Result<SettingsApplySummary>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Windows settings adapter is not configured.",
            .win32Error = 0,
            .context = "SettingsEngine::applyPlan",
        });
    }

    SettingsDryRunPlan storedPlan;
    {
        std::lock_guard<std::mutex> lock(plansMutex_);
        auto it = pendingPlans_.find(plan.planId);
        if (it == pendingPlans_.end()) {
            return Result<SettingsApplySummary>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Settings plan was not generated by Dry-Run or was already consumed.",
                .win32Error = 0,
                .context = "SettingsEngine::applyPlan",
            });
        }
        storedPlan = std::move(it->second);
        pendingPlans_.erase(it);
    }

    if (!userConfirmed) {
        if (coordinator_) {
            ActionRequest req;
            req.operationKey = std::string(kOperationKey);
            req.module = std::string(kAuditModule);
            req.action = std::string(kAuditAction);
            req.target = storedPlan.changes.empty() ? "settings.none" : storedPlan.changes.front().settingId;
            req.elevated = storedPlan.requiresElevation;
            req.reversible = true;
            (void)coordinator_->recordCancelled(req, "User declined Diff-Preview confirmation.");
        } else if (auditRepository_) {
            AuditEntry e;
            e.timestampUtcMs = currentUtcMs();
            e.module = std::string(kAuditModule);
            e.action = std::string(kAuditAction);
            e.target = storedPlan.changes.empty() ? "settings.none" : storedPlan.changes.front().settingId;
            e.elevated = storedPlan.requiresElevation;
            e.reversible = false;
            e.resultStatus = AuditResult::Cancelled;
            e.errorMessage = "User declined Diff-Preview confirmation.";
            (void)auditRepository_->append(e);
        }
        return Result<SettingsApplySummary>::err(Error{
            .code = ErrorCode::Cancelled,
            .message = "Settings change was cancelled by the user.",
            .win32Error = 0,
            .context = "SettingsEngine::applyPlan",
        });
    }

    if (storedPlan.changes.empty()) {
        return Result<SettingsApplySummary>::ok(SettingsApplySummary{});
    }

    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return Result<SettingsApplySummary>::err(Error{
            .code = ErrorCode::AlreadyRunning,
            .message = "Another settings operation is already in progress.",
            .win32Error = 0,
            .context = "SettingsEngine::applyPlan",
        });
    }

    struct ScopeGuard {
        std::atomic<bool>& flag;
        ~ScopeGuard() { flag.store(false, std::memory_order_release); }
    } guard{running_};

    return applyPlanUnlocked(storedPlan);
}

Result<SettingsApplySummary> SettingsEngine::applyPlanUnlocked(const SettingsDryRunPlan& plan) {
    SettingsApplySummary summary;
    std::vector<PlannedSettingChange> appliedChanges;
    Error firstError{ErrorCode::None, {}, 0, {}};

    for (const auto& change : plan.changes) {
        auto res = applySingleChange(change);
        if (res) {
            ++summary.appliedCount;
            if (change.requiresReboot) {
                summary.requiresReboot = true;
            }
            appliedChanges.push_back(change);
        } else {
            ++summary.failedCount;
            if (firstError.code == ErrorCode::None) {
                firstError = res.error();
            }
            summary.notes.push_back(change.settingId + ": " + res.error().message);
        }
    }

    json prevPayload;
    json nextPayload;
    prevPayload["changes"] = json::array();
    nextPayload["changes"] = json::array();

    const auto& auditList = appliedChanges.empty() ? plan.changes : appliedChanges;
    for (const auto& c : auditList) {
        prevPayload["changes"].push_back({
            {"settingId", c.settingId},
            {"scope", settingScopeToString(c.scope)},
            {"existed", c.previousExisted},
            {"value", c.previousValue},
        });
        nextPayload["changes"].push_back({
            {"settingId", c.settingId},
            {"scope", settingScopeToString(c.scope)},
            {"value", c.targetValue},
        });
    }

    const std::string targetLabel = (plan.changes.size() == 1u)
        ? plan.changes.front().settingId
        : ("batch:" + std::to_string(plan.changes.size()) + "_settings");

    const bool allFailed = (summary.appliedCount == 0u);
    summary.partialSuccess = (summary.appliedCount > 0u && summary.failedCount > 0u);

    AuditResult finalAuditStatus = AuditResult::Success;
    std::string auditErrorMsg;
    if (allFailed) {
        finalAuditStatus = (firstError.code == ErrorCode::ElevationCancelled ||
                            firstError.code == ErrorCode::Cancelled)
            ? AuditResult::Cancelled
            : AuditResult::Failed;
        auditErrorMsg = firstError.message;
    } else if (summary.partialSuccess) {
        finalAuditStatus = AuditResult::PartialSuccess;
        auditErrorMsg = firstError.message;
    }

    if (auditRepository_) {
        AuditEntry entry;
        entry.timestampUtcMs = currentUtcMs();
        entry.module = std::string(kAuditModule);
        entry.action = std::string(kAuditAction);
        entry.target = targetLabel;
        entry.previousStateJson = prevPayload.dump();
        entry.newStateJson = nextPayload.dump();
        entry.elevated = plan.requiresElevation;
        entry.reversible = (summary.appliedCount > 0u);
        entry.resultStatus = AuditResult::Pending;

        auto appendRes = auditRepository_->append(entry);
        if (appendRes) {
            summary.auditId = appendRes.value();
            (void)auditRepository_->updateResult(summary.auditId, finalAuditStatus, auditErrorMsg);
        }
    }

    if (allFailed) {
        return Result<SettingsApplySummary>::err(firstError);
    }
    return Result<SettingsApplySummary>::ok(std::move(summary));
}

SettingsRollbackHandler::SettingsRollbackHandler(
    std::shared_ptr<IWindowsSettingsAdapter> adapter,
    std::shared_ptr<IPrivilegedActionClient> privilegedClient)
    : adapter_(std::move(adapter))
    , privilegedClient_(std::move(privilegedClient)) {}

std::string SettingsRollbackHandler::supportedAction() const {
    return std::string(SettingsEngine::kAuditAction);
}

Result<void> SettingsRollbackHandler::verifyCanRollback(const AuditEntry& entry) const {
    if (!adapter_) {
        return Result<void>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Windows settings adapter is not configured for rollback.",
            .win32Error = 0,
            .context = "SettingsRollbackHandler::verifyCanRollback",
        });
    }

    auto itemsRes = parseRollbackItems(entry);
    if (!itemsRes) {
        return Result<void>::err(itemsRes.error());
    }

    for (const auto& item : itemsRes.value()) {
        const CuratedSettingDefinition* def = findCuratedSetting(item.settingId);
        if (def == nullptr) {
            return Result<void>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Setting is no longer in the curated allowlist.",
                .win32Error = 0,
                .context = "SettingsRollbackHandler::verifyCanRollback",
            });
        }

        auto liveRes = adapter_->readDword(def->scope, def->registrySubKey, def->registryValueName);
        if (!liveRes) {
            return Result<void>::err(liveRes.error());
        }

        if (!liveRes.value().exists ||
            static_cast<int64_t>(liveRes.value().value) != item.appliedValue) {
            return Result<void>::err(Error{
                .code = ErrorCode::RollbackConflict,
                .message = "Setting '" + def->title +
                           "' was modified outside Legion Control Center since it was applied.",
                .win32Error = 0,
                .context = "SettingsRollbackHandler::verifyCanRollback",
            });
        }
    }

    return Result<void>::ok();
}

Result<void> SettingsRollbackHandler::rollback(const AuditEntry& entry, RollbackMode mode) {
    if (!adapter_) {
        return Result<void>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Windows settings adapter is not configured for rollback.",
            .win32Error = 0,
            .context = "SettingsRollbackHandler::rollback",
        });
    }

    if (mode == RollbackMode::VerifyFirst) {
        if (auto verifyRes = verifyCanRollback(entry); !verifyRes) {
            return verifyRes;
        }
    }

    auto itemsRes = parseRollbackItems(entry);
    if (!itemsRes) {
        return Result<void>::err(itemsRes.error());
    }

    for (const auto& item : itemsRes.value()) {
        const CuratedSettingDefinition* def = findCuratedSetting(item.settingId);
        if (def == nullptr) {
            return Result<void>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Setting is not in the curated allowlist.",
                .win32Error = 0,
                .context = "SettingsRollbackHandler::rollback",
            });
        }

        if (def->scope == SettingScope::LocalMachine) {
            if (!privilegedClient_) {
                return Result<void>::err(Error{
                    .code = ErrorCode::ElevationRequired,
                    .message = "Administrator elevation via legion-helper.exe is required to roll back HKLM settings.",
                    .win32Error = 0,
                    .context = "SettingsRollbackHandler::rollback",
                });
            }
            json params;
            params["settingId"] = item.settingId;
            params["expectedCurrentValue"] = item.appliedValue;
            params["restoreValue"] = item.previousExisted ? item.previousValue : item.defaultValue;
            params["overwriteConfirmed"] = (mode == RollbackMode::OverwriteConfirmed);
            auto res = privilegedClient_->execute(
                PrivilegedCommand::SettingsRollbackMachineSetting,
                params.dump());
            if (!res) {
                return Result<void>::err(res.error());
            }
            continue;
        }

        // HKCU: re-verify immediately before write when VerifyFirst (TOCTOU guard)
        if (mode == RollbackMode::VerifyFirst) {
            auto liveRes = adapter_->readDword(def->scope, def->registrySubKey, def->registryValueName);
            if (!liveRes) {
                return Result<void>::err(liveRes.error());
            }
            if (!liveRes.value().exists ||
                static_cast<int64_t>(liveRes.value().value) != item.appliedValue) {
                return Result<void>::err(Error{
                    .code = ErrorCode::RollbackConflict,
                    .message = "Setting '" + def->title + "' changed concurrently before rollback write.",
                    .win32Error = 0,
                    .context = "SettingsRollbackHandler::rollback",
                });
            }
        }

        if (item.previousExisted) {
            if (!isValidDwordRange(item.previousValue)) {
                return Result<void>::err(Error{
                    .code = ErrorCode::InvalidArgument,
                    .message = "Stored rollback value is out of DWORD range.",
                    .win32Error = 0,
                    .context = "SettingsRollbackHandler::rollback",
                });
            }
            if (auto writeRes = adapter_->writeDword(
                    def->scope,
                    def->registrySubKey,
                    def->registryValueName,
                    static_cast<uint32_t>(item.previousValue));
                !writeRes) {
                return writeRes;
            }
        } else {
            if (auto delRes = adapter_->deleteValue(
                    def->scope, def->registrySubKey, def->registryValueName);
                !delRes) {
                return delRes;
            }
        }
    }

    return Result<void>::ok();
}

} // namespace lcc::optimizer
