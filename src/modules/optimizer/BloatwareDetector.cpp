#include "BloatwareDetector.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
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

void appendMandatoryProtectedPatterns(std::vector<BloatwareRuleEntry>& dst) {
    static const std::vector<BloatwareRuleEntry> kMandatory = {
        {"protect.store", "microsoft.windowsstore", "Microsoft Store core component"},
        {"protect.store_purchase", "microsoft.storepurchaseapp", "Microsoft Store licensing component"},
        {"protect.desktop_app_installer", "microsoft.desktopappinstaller", "Windows App Installer / winget runtime"},
        {"protect.webview2", "webview2", "Microsoft Edge WebView2 Runtime"},
        {"protect.edge_core", "microsoftedge", "Windows WebView/Edge system runtime"},
        {"protect.dotnet", ".net", "Microsoft .NET Runtime"},
        {"protect.windows_desktop_runtime", "windowsdesktop", ".NET Windows Desktop Runtime"},
        {"protect.vcpp", "visual c++", "Microsoft Visual C++ Redistributable"},
        {"protect.vclibs", "microsoft.vclibs", "UWP Visual C++ Runtime Library"},
        {"protect.winappruntime", "windowsappruntime", "Windows App SDK Runtime"},
        {"protect.ui_xaml", "microsoft.ui.xaml", "Windows UI XAML Framework"},
        {"protect.defender", "defender", "Windows Security / Defender component"},
        {"protect.sechealth", "sechealthui", "Windows Security Health UI"},
        {"protect.securityhealth", "securityhealth", "Windows Security Health component"},
        {"protect.shell_experience", "shellexperiencehost", "Windows Shell Experience Host"},
        {"protect.start_menu", "startmenuexperiencehost", "Windows Start Menu Host"},
        {"protect.nvidia_driver", "nvidia", "NVIDIA Graphics / System Driver"},
        {"protect.amd_driver", "amd ", "AMD Chipset / Graphics Driver"},
        {"protect.intel_driver", "intel(", "Intel System / Graphics Driver"},
        {"protect.realtek_driver", "realtek", "Realtek Audio / Network Driver"},
        {"protect.legion_cc", "legion control center", "Legion Control Center application"},
    };
    for (const auto& m : kMandatory) {
        const bool exists = std::any_of(dst.begin(), dst.end(), [&](const BloatwareRuleEntry& e) {
            return e.matchSubstring == m.matchSubstring;
        });
        if (!exists) {
            dst.push_back(m);
        }
    }
}

bool parseRuleArray(const json& obj, const char* key, std::vector<BloatwareRuleEntry>& out) {
    if (!obj.contains(key)) {
        return true;
    }
    if (!obj[key].is_array()) {
        return false;
    }
    for (const auto& entry : obj[key]) {
        if (!entry.is_object() ||
            !entry.contains("id") || !entry["id"].is_string() ||
            !entry.contains("match") || !entry["match"].is_string() ||
            !entry.contains("reason") || !entry["reason"].is_string()) {
            return false;
        }
        std::string match = toLowerAscii(entry["match"].get<std::string>());
        if (match.empty()) {
            continue;
        }
        out.push_back(BloatwareRuleEntry{
            .id = entry["id"].get<std::string>(),
            .matchSubstring = std::move(match),
            .reason = entry["reason"].get<std::string>(),
        });
    }
    return true;
}

const BloatwareRuleEntry* findMatchingRule(
    const std::vector<BloatwareRuleEntry>& rules,
    const std::string& haystackLower) noexcept {
    for (const auto& rule : rules) {
        if (!rule.matchSubstring.empty() && haystackLower.find(rule.matchSubstring) != std::string::npos) {
            return &rule;
        }
    }
    return nullptr;
}

} // namespace

BloatwareRuleSet defaultBloatwareRuleSet() {
    BloatwareRuleSet set;
    set.version = 1;
    appendMandatoryProtectedPatterns(set.protectedPatterns);
    set.bloatwareRules = {
        {"bloat.bing_news", "microsoft.bingnews", "Pre-installed Microsoft News feed app"},
        {"bloat.bing_weather", "microsoft.bingweather", "Pre-installed MSN Weather app"},
        {"bloat.solitaire", "microsoft.microsoftsolitairecollection", "Pre-installed ad-supported Solitaire game"},
        {"bloat.getstarted", "microsoft.getstarted", "Windows Tips / Get Started promotional app"},
        {"bloat.clipchamp", "clipchamp.clipchamp", "Pre-installed Clipchamp video editor"},
        {"bloat.candy_crush", "candycrush", "Pre-installed third-party promotional game"},
        {"bloat.disney", "disney.", "Pre-installed streaming promotional stub"},
        {"bloat.tiktok", "bytedancep", "Pre-installed TikTok promotional app"},
        {"bloat.mcafee", "mcafee", "OEM pre-installed trial antivirus bundle"},
        {"bloat.officehub", "microsoft.microsoftofficehub", "Pre-installed Microsoft 365 promotional hub"},
        {"bloat.people", "microsoft.people", "Legacy People integration app"},
        {"bloat.mixed_reality", "microsoft.mixedreality.portal", "Deprecated Mixed Reality Portal"},
    };
    set.optionalRules = {
        {"opt.feedback_hub", "microsoft.windowsfeedbackhub", "Optional Windows Feedback Hub"},
        {"opt.maps", "microsoft.windowsmaps", "Optional Windows Maps application"},
        {"opt.your_phone", "microsoft.yourphone", "Optional Phone Link companion app"},
        {"opt.alarms", "microsoft.windowsalarms", "Optional Windows Clock & Alarms app"},
        {"opt.sound_recorder", "microsoft.windowssoundrecorder", "Optional Windows Sound Recorder"},
        {"opt.sticky_notes", "microsoft.microsoftstickynotes", "Optional Microsoft Sticky Notes"},
        {"opt.todos", "microsoft.todos", "Optional Microsoft To Do app"},
        {"opt.zune_video", "microsoft.zunevideo", "Optional Movies & TV player"},
        {"opt.zune_music", "microsoft.zunemusic", "Optional Media Player / Groove app"},
    };
    return set;
}

Result<BloatwareRuleSet> parseBloatwareRulesJson(std::string_view jsonText) {
    const json parsed = json::parse(jsonText.begin(), jsonText.end(), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return Result<BloatwareRuleSet>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "bloatware_rules.json is not a valid JSON object.",
            .win32Error = 0,
            .context = "parseBloatwareRulesJson",
        });
    }

    BloatwareRuleSet set;
    if (parsed.contains("version") && parsed["version"].is_number_unsigned()) {
        set.version = parsed["version"].get<uint32_t>();
    }

    if (!parseRuleArray(parsed, "protectedPatterns", set.protectedPatterns) ||
        !parseRuleArray(parsed, "bloatwareRules", set.bloatwareRules) ||
        !parseRuleArray(parsed, "optionalRules", set.optionalRules)) {
        return Result<BloatwareRuleSet>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "bloatware_rules.json contains malformed rule entries.",
            .win32Error = 0,
            .context = "parseBloatwareRulesJson",
        });
    }

    // Hard guarantee: mandatory protected patterns can never be removed by external JSON.
    appendMandatoryProtectedPatterns(set.protectedPatterns);
    return Result<BloatwareRuleSet>::ok(std::move(set));
}

bool isValidAppXPackageFullName(std::string_view fullName) noexcept {
    if (fullName.empty() || fullName.size() > 255u) {
        return false;
    }
    if (fullName.find("..") != std::string_view::npos) {
        return false;
    }
    for (char c : fullName) {
        const bool ok =
            (c >= 'a' && c <= 'z') ||
            (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') ||
            c == '.' || c == '_' || c == '-' || c == '~';
        if (!ok) {
            return false;
        }
    }
    return true;
}

std::string_view softwareKindToString(SoftwareKind kind) noexcept {
    switch (kind) {
        case SoftwareKind::AppX: return "AppX";
        case SoftwareKind::Win32Uninstall: return "Win32";
    }
    return "AppX";
}

std::string_view bloatwareClassificationToString(BloatwareClassification c) noexcept {
    switch (c) {
        case BloatwareClassification::Bloatware: return "bloatware";
        case BloatwareClassification::Optional: return "optional";
        case BloatwareClassification::ProtectedSystem: return "protected";
        case BloatwareClassification::Normal: return "normal";
    }
    return "normal";
}

BloatwareDetector::BloatwareDetector(
    std::shared_ptr<IInstalledSoftwareAdapter> adapter,
    BloatwareRuleSet rules,
    std::shared_ptr<ActionCoordinator> coordinator,
    std::shared_ptr<IAuditRepository> auditRepository)
    : adapter_(std::move(adapter))
    , rules_(std::move(rules))
    , coordinator_(std::move(coordinator))
    , auditRepository_(std::move(auditRepository)) {
    appendMandatoryProtectedPatterns(rules_.protectedPatterns);
}

Result<void> BloatwareDetector::loadRulesFromJson(std::string_view jsonText) {
    auto parsed = parseBloatwareRulesJson(jsonText);
    if (!parsed) {
        return Result<void>::err(parsed.error());
    }
    std::lock_guard<std::mutex> lock(rulesMutex_);
    rules_ = std::move(parsed).value();
    return Result<void>::ok();
}

ClassifiedSoftwareItem BloatwareDetector::classifyItem(const InstalledSoftwareItem& item) const {
    BloatwareRuleSet snapshot;
    {
        std::lock_guard<std::mutex> lock(rulesMutex_);
        snapshot = rules_;
    }

    const std::string haystack = toLowerAscii(
        item.packageName + " " + item.packageFullName + " " +
        item.displayName + " " + item.publisher);

    ClassifiedSoftwareItem out;
    out.item = item;

    // 1. Protected system/runtime/driver check ALWAYS takes absolute precedence.
    if (const auto* prot = findMatchingRule(snapshot.protectedPatterns, haystack); prot != nullptr) {
        out.classification = BloatwareClassification::ProtectedSystem;
        out.matchedRuleId = prot->id;
        out.reason = prot->reason;
        out.canRemove = false;
        out.blockReason = "Protected system/runtime/driver package (" + prot->reason + ").";
        return out;
    }

    // 2. Curated bloatware match
    if (const auto* bloat = findMatchingRule(snapshot.bloatwareRules, haystack); bloat != nullptr) {
        out.classification = BloatwareClassification::Bloatware;
        out.matchedRuleId = bloat->id;
        out.reason = bloat->reason;
    } else if (const auto* opt = findMatchingRule(snapshot.optionalRules, haystack); opt != nullptr) {
        out.classification = BloatwareClassification::Optional;
        out.matchedRuleId = opt->id;
        out.reason = opt->reason;
    } else {
        out.classification = BloatwareClassification::Normal;
        out.reason = "Installed software (no curated bloatware rule matched).";
    }

    if (item.kind == SoftwareKind::AppX) {
        if (!isValidAppXPackageFullName(item.packageFullName)) {
            out.canRemove = false;
            out.blockReason = "AppX package full name is missing or malformed.";
        } else {
            out.canRemove = true;
        }
    } else {
        if (item.uninstallCommand.empty()) {
            out.canRemove = false;
            out.blockReason = "No uninstaller command registered for this Win32 application.";
        } else {
            out.canRemove = true;
        }
    }

    return out;
}

Result<std::vector<ClassifiedSoftwareItem>> BloatwareDetector::scanInstalled() const {
    if (!adapter_) {
        return Result<std::vector<ClassifiedSoftwareItem>>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Installed software adapter is not configured.",
            .win32Error = 0,
            .context = "BloatwareDetector::scanInstalled",
        });
    }

    auto rawRes = adapter_->enumerateInstalled();
    if (!rawRes) {
        return Result<std::vector<ClassifiedSoftwareItem>>::err(rawRes.error());
    }

    std::vector<ClassifiedSoftwareItem> results;
    results.reserve(rawRes.value().size());
    for (const auto& item : rawRes.value()) {
        results.push_back(classifyItem(item));
    }

    // Sort: Bloatware -> Optional -> Normal -> ProtectedSystem, then alphabetically by displayName.
    auto rank = [](BloatwareClassification c) noexcept -> int {
        switch (c) {
            case BloatwareClassification::Bloatware: return 0;
            case BloatwareClassification::Optional: return 1;
            case BloatwareClassification::Normal: return 2;
            case BloatwareClassification::ProtectedSystem: return 3;
        }
        return 4;
    };

    std::sort(results.begin(), results.end(), [&](const ClassifiedSoftwareItem& a, const ClassifiedSoftwareItem& b) {
        if (rank(a.classification) != rank(b.classification)) {
            return rank(a.classification) < rank(b.classification);
        }
        return toLowerAscii(a.item.displayName) < toLowerAscii(b.item.displayName);
    });

    return Result<std::vector<ClassifiedSoftwareItem>>::ok(std::move(results));
}

Result<BloatwareRemovalPlan> BloatwareDetector::dryRunRemove(const ClassifiedSoftwareItem& item) {
    // Always re-classify fresh to prevent tampered DTOs from bypassing ProtectedSystem checks.
    const ClassifiedSoftwareItem verified = classifyItem(item.item);
    if (verified.classification == BloatwareClassification::ProtectedSystem) {
        return Result<BloatwareRemovalPlan>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Removal blocked: " + verified.blockReason,
            .win32Error = 0,
            .context = "BloatwareDetector::dryRunRemove",
        });
    }
    if (!verified.canRemove) {
        return Result<BloatwareRemovalPlan>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = verified.blockReason.empty()
                ? "Selected software cannot be removed automatically."
                : verified.blockReason,
            .win32Error = 0,
            .context = "BloatwareDetector::dryRunRemove",
        });
    }

    BloatwareRemovalPlan plan;
    plan.planId = "bloat-plan-" + std::to_string(nextPlanSeq_.fetch_add(1, std::memory_order_relaxed));
    plan.target = verified;
    plan.preview.title = "Uninstall " + verified.item.displayName;
    plan.preview.summary =
        "Removes '" + verified.item.displayName + "' (" +
        std::string(softwareKindToString(verified.item.kind)) +
        "). " + verified.reason;
    plan.preview.risk = ActionRiskLevel::Destructive;
    plan.preview.requiresElevation = verified.item.requiresElevation;
    plan.preview.reversible = false;
    plan.preview.diffs.push_back(ActionDiffItem{
        .target = verified.item.kind == SoftwareKind::AppX
            ? verified.item.packageFullName
            : verified.item.displayName,
        .oldValue = "Installed (" + (verified.item.version.empty() ? "unknown version" : verified.item.version) + ")",
        .newValue = "Removed",
    });

    {
        std::lock_guard<std::mutex> lock(plansMutex_);
        if (pendingPlans_.size() >= 32u) {
            pendingPlans_.clear();
        }
        pendingPlans_[plan.planId] = plan;
    }

    return Result<BloatwareRemovalPlan>::ok(std::move(plan));
}

Result<BloatwareRemovalSummary> BloatwareDetector::executeRemoval(
    const BloatwareRemovalPlan& plan,
    bool userConfirmed) {
    if (!adapter_) {
        return Result<BloatwareRemovalSummary>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Installed software adapter is not configured.",
            .win32Error = 0,
            .context = "BloatwareDetector::executeRemoval",
        });
    }

    BloatwareRemovalPlan storedPlan;
    {
        std::lock_guard<std::mutex> lock(plansMutex_);
        auto it = pendingPlans_.find(plan.planId);
        if (it == pendingPlans_.end()) {
            return Result<BloatwareRemovalSummary>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Removal plan was not generated by Dry-Run or was already consumed.",
                .win32Error = 0,
                .context = "BloatwareDetector::executeRemoval",
            });
        }
        storedPlan = std::move(it->second);
        pendingPlans_.erase(it);
    }

    // Re-verify protection immediately prior to execution.
    const ClassifiedSoftwareItem rechecked = classifyItem(storedPlan.target.item);
    if (rechecked.classification == BloatwareClassification::ProtectedSystem) {
        return Result<BloatwareRemovalSummary>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Removal blocked: " + rechecked.blockReason,
            .win32Error = 0,
            .context = "BloatwareDetector::executeRemoval",
        });
    }

    if (!userConfirmed) {
        if (coordinator_) {
            ActionRequest req;
            req.operationKey = std::string(kOperationKey);
            req.module = std::string(kAuditModule);
            req.action = std::string(kAuditAction);
            req.target = storedPlan.target.item.id;
            req.elevated = storedPlan.target.item.requiresElevation;
            req.reversible = false;
            (void)coordinator_->recordCancelled(req, "User declined removal confirmation.");
        } else if (auditRepository_) {
            AuditEntry e;
            e.timestampUtcMs = currentUtcMs();
            e.module = std::string(kAuditModule);
            e.action = std::string(kAuditAction);
            e.target = storedPlan.target.item.id;
            e.elevated = storedPlan.target.item.requiresElevation;
            e.reversible = false;
            e.resultStatus = AuditResult::Cancelled;
            e.errorMessage = "User declined removal confirmation.";
            (void)auditRepository_->append(e);
        }
        return Result<BloatwareRemovalSummary>::err(Error{
            .code = ErrorCode::Cancelled,
            .message = "Software removal was cancelled by the user.",
            .win32Error = 0,
            .context = "BloatwareDetector::executeRemoval",
        });
    }

    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return Result<BloatwareRemovalSummary>::err(Error{
            .code = ErrorCode::AlreadyRunning,
            .message = "Another software removal operation is already in progress.",
            .win32Error = 0,
            .context = "BloatwareDetector::executeRemoval",
        });
    }

    struct ScopeGuard {
        std::atomic<bool>& flag;
        ~ScopeGuard() { flag.store(false, std::memory_order_release); }
    } guard{running_};

    json prevState = {
        {"id", storedPlan.target.item.id},
        {"kind", softwareKindToString(storedPlan.target.item.kind)},
        {"displayName", storedPlan.target.item.displayName},
        {"packageFullName", storedPlan.target.item.packageFullName},
        {"classification", bloatwareClassificationToString(rechecked.classification)},
    };
    json nextState = {
        {"id", storedPlan.target.item.id},
        {"status", "removed"},
    };

    int64_t auditId = 0;
    if (auditRepository_) {
        AuditEntry entry;
        entry.timestampUtcMs = currentUtcMs();
        entry.module = std::string(kAuditModule);
        entry.action = std::string(kAuditAction);
        entry.target = storedPlan.target.item.id;
        entry.previousStateJson = prevState.dump();
        entry.newStateJson = nextState.dump();
        entry.elevated = storedPlan.target.item.requiresElevation;
        entry.reversible = false;
        entry.resultStatus = AuditResult::Pending;
        if (auto appendRes = auditRepository_->append(entry); appendRes) {
            auditId = appendRes.value();
        }
    }

    auto removeRes = adapter_->removeSoftware(storedPlan.target.item);
    if (!removeRes) {
        if (auditRepository_ && auditId > 0) {
            const AuditResult st = (removeRes.error().code == ErrorCode::ElevationCancelled ||
                                    removeRes.error().code == ErrorCode::Cancelled)
                ? AuditResult::Cancelled
                : AuditResult::Failed;
            (void)auditRepository_->updateResult(auditId, st, removeRes.error().message);
        }
        return Result<BloatwareRemovalSummary>::err(removeRes.error());
    }

    if (auditRepository_ && auditId > 0) {
        (void)auditRepository_->updateResult(auditId, AuditResult::Success, {});
    }

    return Result<BloatwareRemovalSummary>::ok(BloatwareRemovalSummary{
        .auditId = auditId,
        .itemId = storedPlan.target.item.id,
        .displayName = storedPlan.target.item.displayName,
        .removed = true,
        .note = "Removed " + storedPlan.target.item.displayName + ".",
    });
}

} // namespace lcc::optimizer
