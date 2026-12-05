#include "CleanerService.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <sstream>

namespace lcc::optimizer {

namespace {

using json = nlohmann::json;

constexpr uint64_t kFileTimeTicksPerHour = 3600ULL * 10000000ULL;

std::string normalizePathForCompare(std::string_view path) {
    std::string out;
    out.reserve(path.size());
    for (unsigned char c : path) {
        if (c == '/') {
            out.push_back('\\');
        } else {
            out.push_back(static_cast<char>(std::tolower(c)));
        }
    }
    while (out.size() > 3 && out.back() == '\\') {
        out.pop_back();
    }
    return out;
}

bool hasParentTraversalSegment(std::string_view normalized) noexcept {
    size_t pos = 0;
    while (pos <= normalized.size()) {
        size_t next = normalized.find('\\', pos);
        if (next == std::string_view::npos) {
            next = normalized.size();
        }
        const std::string_view seg = normalized.substr(pos, next - pos);
        if (seg == "..") {
            return true;
        }
        if (next == normalized.size()) {
            break;
        }
        pos = next + 1;
    }
    return false;
}

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

bool startsWith(std::string_view s, std::string_view prefix) noexcept {
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

bool endsWith(std::string_view s, std::string_view suffix) noexcept {
    return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

std::string formatBytesHuman(uint64_t bytes) {
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    std::ostringstream oss;
    oss.setf(std::ios::fixed);
    oss.precision(2);
    oss << mb << " MB";
    return oss.str();
}

int64_t nowUnixMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

struct ScopedAtomicFlag {
    std::atomic<bool>& flag;
    bool acquired{false};

    explicit ScopedAtomicFlag(std::atomic<bool>& f) noexcept : flag(f) {
        bool expected = false;
        acquired = flag.compare_exchange_strong(expected, true, std::memory_order_acq_rel);
    }
    ~ScopedAtomicFlag() {
        if (acquired) {
            flag.store(false, std::memory_order_release);
        }
    }
};

struct CleanerAuditState {
    bool useRecycleBin{false};
    std::vector<std::string> deletedPaths;
};

std::optional<CleanerAuditState> parseCleanerAuditState(std::string_view rawJson) {
    if (rawJson.empty()) {
        return std::nullopt;
    }
    try {
        const json j = json::parse(rawJson);
        if (!j.is_object()
            || !j.contains("useRecycleBin") || !j["useRecycleBin"].is_boolean()
            || !j.contains("deletedPaths") || !j["deletedPaths"].is_array()) {
            return std::nullopt;
        }
        CleanerAuditState st;
        st.useRecycleBin = j["useRecycleBin"].get<bool>();
        for (const auto& item : j["deletedPaths"]) {
            if (!item.is_string()) {
                return std::nullopt;
            }
            st.deletedPaths.push_back(item.get<std::string>());
        }
        return st;
    } catch (...) {
        return std::nullopt;
    }
}

} // namespace

std::string_view cleanerCategoryToString(CleanerCategory category) noexcept {
    switch (category) {
        case CleanerCategory::UserTemp:
            return "user_temp";
        case CleanerCategory::DirectXShaderCache:
            return "directx_shader_cache";
        case CleanerCategory::ThumbnailCache:
            return "thumbnail_cache";
        case CleanerCategory::WerDumps:
            return "wer_dumps";
        case CleanerCategory::WindowsTemp:
            return "windows_temp";
    }
    return "unknown";
}

bool cleanerCategoryRequiresElevation(CleanerCategory category) noexcept {
    return category == CleanerCategory::WindowsTemp;
}

bool isCanonicalPathWithinRoot(
    std::string_view canonicalRoot,
    std::string_view canonicalTarget) noexcept {
    if (canonicalRoot.empty() || canonicalTarget.empty()) {
        return false;
    }
    const std::string normRoot = normalizePathForCompare(canonicalRoot);
    const std::string normTarget = normalizePathForCompare(canonicalTarget);
    if (normRoot.empty() || normTarget.size() <= normRoot.size()) {
        return false;
    }
    if (hasParentTraversalSegment(normRoot) || hasParentTraversalSegment(normTarget)) {
        return false;
    }
    if (normTarget.compare(0, normRoot.size(), normRoot) != 0) {
        return false;
    }
    // Must be separated by a directory boundary (prevents C:\Temp2 matching C:\Temp)
    return normTarget[normRoot.size()] == '\\';
}

bool isAllowedCleanerFileName(
    CleanerCategory category,
    std::string_view fileName) noexcept {
    if (fileName.empty() || fileName.size() > 255u || fileName == "." || fileName == "..") {
        return false;
    }
    for (unsigned char c : fileName) {
        if (c < 0x20u || c == 0x7Fu || c == '\\' || c == '/') {
            return false;
        }
    }
    if (fileName.find("..") != std::string_view::npos) {
        return false;
    }
    if (category == CleanerCategory::ThumbnailCache) {
        const std::string lower = toLowerAscii(fileName);
        return (startsWith(lower, "thumbcache_") || startsWith(lower, "iconcache_"))
            && endsWith(lower, ".db");
    }
    return true;
}

bool isOlderThanMinAge(
    uint64_t lastWriteFileTime,
    uint64_t nowFileTime,
    uint32_t minAgeHours) noexcept {
    if (minAgeHours < CleanerService::kMinAgeHoursFloor || lastWriteFileTime == 0u) {
        return false;
    }
    if (nowFileTime <= lastWriteFileTime) {
        return false;
    }
    const uint64_t requiredTicks = static_cast<uint64_t>(minAgeHours) * kFileTimeTicksPerHour;
    return (nowFileTime - lastWriteFileTime) >= requiredTicks;
}

CleanerService::CleanerService(
    std::shared_ptr<ITempCleanerAdapter> adapter,
    std::shared_ptr<IPrivilegedActionClient> privilegedClient,
    std::shared_ptr<ActionCoordinator> coordinator,
    std::shared_ptr<IAuditRepository> auditRepository)
    : adapter_(std::move(adapter)),
      privilegedClient_(std::move(privilegedClient)),
      coordinator_(std::move(coordinator)),
      auditRepository_(std::move(auditRepository)) {}

Result<CleanerDryRunReport> CleanerService::dryRun(
    const std::vector<CleanerCategory>& categories,
    uint32_t minAgeHours,
    bool useRecycleBin,
    std::stop_token stopToken) {
    if (!adapter_) {
        return Result<CleanerDryRunReport>::err(Error{
            ErrorCode::InvalidArgument,
            "Temp cleaner adapter is not configured",
            0,
            "optimizer.cleaner.dry_run.adapter"});
    }
    if (categories.empty()) {
        return Result<CleanerDryRunReport>::err(Error{
            ErrorCode::InvalidArgument,
            "At least one allowlisted cleaner category is required",
            0,
            "optimizer.cleaner.dry_run.categories"});
    }
    if (minAgeHours < kMinAgeHoursFloor || minAgeHours > kMaxAgeHoursCeiling) {
        return Result<CleanerDryRunReport>::err(Error{
            ErrorCode::InvalidArgument,
            "minAgeHours must be between 24 and 8760 hours",
            0,
            "optimizer.cleaner.dry_run.age"});
    }

    CleanerDryRunReport report;
    report.categories = categories;
    report.minAgeHours = minAgeHours;
    report.useRecycleBin = useRecycleBin;
    const uint64_t nowFt = adapter_->currentUtcFileTime();

    for (CleanerCategory cat : categories) {
        if (stopToken.stop_requested()) {
            return Result<CleanerDryRunReport>::err(Error{
                ErrorCode::Cancelled,
                "Cleaner dry-run cancelled",
                0,
                "optimizer.cleaner.dry_run.cancelled"});
        }

        if (cleanerCategoryRequiresElevation(cat)) {
            report.requiresElevation = true;
            if (privilegedClient_) {
                json params;
                params["minAgeHours"] = minAgeHours;
                params["dryRun"] = true;
                auto helperRes = privilegedClient_->execute(
                    PrivilegedCommand::CleanerPurgeWindowsTemp,
                    params.dump());
                if (helperRes.hasValue()) {
                    try {
                        const json j = json::parse(helperRes.value());
                        report.totalBytes += j.value("candidateBytes", uint64_t{0});
                        report.skippedReparseCount += j.value("skippedReparseCount", uint64_t{0});
                        report.skippedRecentCount += j.value("skippedRecentCount", uint64_t{0});
                    } catch (...) {
                    }
                }
            }
            continue;
        }

        auto scanRes = adapter_->scanCategory(cat, minAgeHours, stopToken);
        if (!scanRes.hasValue()) {
            if (scanRes.error().code == ErrorCode::Cancelled) {
                return Result<CleanerDryRunReport>::err(scanRes.error());
            }
            continue;
        }

        const auto& scanned = scanRes.value();
        report.skippedRecentCount += scanned.skippedRecentCount;
        report.skippedReparseCount += scanned.skippedReparseCount;
        report.skippedPlaceholderCount += scanned.skippedPlaceholderCount;
        report.skippedOutsideRootCount += scanned.skippedOutsideRootCount;

        // Independent Layer 3 defense-in-depth filtering on every candidate
        for (const auto& c : scanned.candidates) {
            if (c.isReparsePoint) {
                ++report.skippedReparseCount;
                continue;
            }
            if (c.isPlaceholder) {
                ++report.skippedPlaceholderCount;
                continue;
            }
            if (!isCanonicalPathWithinRoot(c.canonicalRoot, c.canonicalPath)
                || !isAllowedCleanerFileName(cat, c.fileName)) {
                ++report.skippedOutsideRootCount;
                continue;
            }
            if (!isOlderThanMinAge(c.lastWriteTimeFileTime, nowFt, minAgeHours)) {
                ++report.skippedRecentCount;
                continue;
            }
            report.totalBytes += c.sizeBytes;
            report.candidates.push_back(c);
        }
    }

    report.planId = "cleaner-plan-" + std::to_string(nextPlanSeq_.fetch_add(1, std::memory_order_relaxed));

    // Populate Diff-Preview
    report.preview.title = "Safe Temp Cleaner";
    report.preview.summary = "Clean " + std::to_string(report.candidates.size())
        + " eligible temporary file(s) (" + formatBytesHuman(report.totalBytes) + ").";
    report.preview.risk = report.useRecycleBin ? ActionRiskLevel::Safe : ActionRiskLevel::Caution;
    report.preview.requiresElevation = report.requiresElevation;
    report.preview.reversible = report.useRecycleBin && !report.requiresElevation;
    report.preview.diffs.push_back(ActionDiffItem{
        "Temporary Files",
        std::to_string(report.candidates.size()) + " files (" + formatBytesHuman(report.totalBytes) + ")",
        report.useRecycleBin ? "Moved to Recycle Bin" : "Permanently Deleted",
    });

    {
        std::lock_guard<std::mutex> lock(plansMutex_);
        pendingPlans_[report.planId] = report;
    }
    return Result<CleanerDryRunReport>::ok(std::move(report));
}

Result<CleanerExecutionSummary> CleanerService::execute(
    const CleanerDryRunReport& confirmedPlan,
    bool userConfirmed,
    std::stop_token stopToken) {
    if (!adapter_) {
        return Result<CleanerExecutionSummary>::err(Error{
            ErrorCode::InvalidArgument,
            "Temp cleaner adapter is not configured",
            0,
            "optimizer.cleaner.execute.adapter"});
    }
    if (!userConfirmed) {
        return Result<CleanerExecutionSummary>::err(Error{
            ErrorCode::Cancelled,
            "User confirmation after Dry-Run / Diff-Preview is required before deleting files",
            0,
            "optimizer.cleaner.execute.unconfirmed"});
    }
    if (confirmedPlan.planId.empty()) {
        return Result<CleanerExecutionSummary>::err(Error{
            ErrorCode::InvalidArgument,
            "A valid Dry-Run planId is required before cleanup execution",
            0,
            "optimizer.cleaner.execute.no_plan"});
    }

    // Acquire concurrency lock before consuming the plan
    ScopedAtomicFlag lockGuard(running_);
    if (!lockGuard.acquired) {
        return Result<CleanerExecutionSummary>::err(Error{
            ErrorCode::AlreadyRunning,
            "Another cleaner operation is already running",
            0,
            "optimizer.cleaner.execute.already_running"});
    }

    CleanerDryRunReport storedPlan;
    {
        std::lock_guard<std::mutex> lock(plansMutex_);
        auto it = pendingPlans_.find(confirmedPlan.planId);
        if (it == pendingPlans_.end()) {
            return Result<CleanerExecutionSummary>::err(Error{
                ErrorCode::InvalidArgument,
                "Dry-Run plan is unknown or already consumed; run Dry-Run again",
                0,
                "optimizer.cleaner.execute.stale_plan"});
        }
        storedPlan = std::move(it->second);
        pendingPlans_.erase(it);
    }

    return executeUnlocked(storedPlan, stopToken);
}

Result<CleanerExecutionSummary> CleanerService::executeUnlocked(
    const CleanerDryRunReport& plan,
    std::stop_token stopToken) {
    CleanerExecutionSummary summary;
    summary.recycleBinUsed = plan.useRecycleBin;
    summary.reversible = plan.useRecycleBin && !plan.requiresElevation;

    const auto runPass = [&]() -> Result<CleanerExecutionSummary> {
        const uint64_t nowFt = adapter_->currentUtcFileTime();

        // 1. Clean user-level candidates with defense-in-depth re-verification
        for (const auto& candidate : plan.candidates) {
            if (stopToken.stop_requested()) {
                summary.notes.push_back("Cancelled mid-pass");
                summary.partialSuccess = true;
                break;
            }
            if (candidate.isReparsePoint
                || candidate.isPlaceholder
                || !isCanonicalPathWithinRoot(candidate.canonicalRoot, candidate.canonicalPath)
                || !isAllowedCleanerFileName(candidate.category, candidate.fileName)
                || !isOlderThanMinAge(candidate.lastWriteTimeFileTime, nowFt, plan.minAgeHours)) {
                ++summary.securityBlockedCount;
                continue;
            }

            auto delRes = adapter_->deleteFileSafe(candidate, plan.useRecycleBin);
            if (!delRes.hasValue()) {
                ++summary.lockedSkippedCount;
                summary.partialSuccess = true;
                summary.notes.push_back(delRes.error().message);
                continue;
            }

            switch (delRes.value()) {
                case CleanerDeleteOutcome::Deleted:
                    ++summary.deletedCount;
                    summary.deletedBytes += candidate.sizeBytes;
                    summary.deletedPaths.push_back(candidate.canonicalPath);
                    break;
                case CleanerDeleteOutcome::LockedSkipped:
                    ++summary.lockedSkippedCount;
                    summary.partialSuccess = true;
                    break;
                case CleanerDeleteOutcome::MissingSkipped:
                    ++summary.missingSkippedCount;
                    break;
                case CleanerDeleteOutcome::SecurityBlocked:
                    ++summary.securityBlockedCount;
                    summary.partialSuccess = true;
                    break;
            }
        }

        // 2. Elevated %SystemRoot%\Temp via Helper allowlist
        if (plan.requiresElevation) {
            if (!privilegedClient_) {
                return Result<CleanerExecutionSummary>::err(Error{
                    ErrorCode::ElevationRequired,
                    "Administrator elevation helper is unavailable for Windows\\Temp cleanup",
                    0,
                    "optimizer.cleaner.execute.no_helper"});
            }
            json params;
            params["minAgeHours"] = plan.minAgeHours;
            params["dryRun"] = false;
            auto helperRes = privilegedClient_->execute(
                PrivilegedCommand::CleanerPurgeWindowsTemp,
                params.dump());
            if (!helperRes.hasValue()) {
                return Result<CleanerExecutionSummary>::err(helperRes.error());
            }
            try {
                const json j = json::parse(helperRes.value());
                summary.deletedCount += j.value("deletedCount", uint64_t{0});
                summary.deletedBytes += j.value("deletedBytes", uint64_t{0});
                summary.lockedSkippedCount += j.value("lockedSkippedCount", uint64_t{0});
                if (j.value("partialSuccess", false)) {
                    summary.partialSuccess = true;
                }
            } catch (...) {
            }
        }

        return Result<CleanerExecutionSummary>::ok(summary);
    };

    json prevJson;
    prevJson["useRecycleBin"] = plan.useRecycleBin;
    prevJson["plannedCount"] = plan.candidates.size();
    prevJson["plannedBytes"] = plan.totalBytes;
    json plannedPaths = json::array();
    for (const auto& c : plan.candidates) {
        plannedPaths.push_back(c.canonicalPath);
    }
    prevJson["deletedPaths"] = plannedPaths;

    if (coordinator_) {
        ActionRequest req;
        req.operationKey = std::string(kOperationKey);
        req.module = std::string(kAuditModule);
        req.action = std::string(kAuditAction);
        req.target = plan.planId;
        req.previousStateJson = prevJson.dump();
        req.newStateJson = R"({"status":"cleaned"})";
        req.elevated = plan.requiresElevation;
        req.reversible = summary.reversible;

        auto coordRes = coordinator_->execute(req, [&]() -> Result<ActionOutput> {
            auto passRes = runPass();
            if (!passRes.hasValue()) {
                return Result<ActionOutput>::err(passRes.error());
            }
            ActionOutput out;
            out.partialSuccess = summary.partialSuccess;
            if (summary.partialSuccess) {
                out.statusNote = "Completed with skipped locked/blocked files";
            }
            return Result<ActionOutput>::ok(std::move(out));
        });
        if (!coordRes.hasValue()) {
            return Result<CleanerExecutionSummary>::err(coordRes.error());
        }
        summary.auditId = coordRes.value().auditId;
        return Result<CleanerExecutionSummary>::ok(std::move(summary));
    }

    // Fallback direct IAuditRepository path if no ActionCoordinator was injected
    int64_t auditId = -1;
    if (auditRepository_) {
        AuditEntry pending;
        pending.timestampUtcMs = nowUnixMs();
        pending.module = std::string(kAuditModule);
        pending.action = std::string(kAuditAction);
        pending.target = plan.planId;
        pending.previousStateJson = prevJson.dump();
        pending.newStateJson = R"({"status":"cleaned"})";
        pending.elevated = plan.requiresElevation;
        pending.reversible = summary.reversible;
        pending.resultStatus = AuditResult::Pending;
        if (auto idRes = auditRepository_->append(pending); idRes.hasValue()) {
            auditId = idRes.value();
        }
    }

    auto passRes = runPass();
    if (!passRes.hasValue()) {
        if (auditRepository_ && auditId >= 0) {
            const AuditResult st = (passRes.error().code == ErrorCode::ElevationCancelled)
                ? AuditResult::Cancelled
                : AuditResult::Failed;
            (void)auditRepository_->updateResult(auditId, st, passRes.error().message);
        }
        return passRes;
    }

    if (auditRepository_ && auditId >= 0) {
        const AuditResult st = summary.partialSuccess
            ? AuditResult::PartialSuccess
            : AuditResult::Success;
        (void)auditRepository_->updateResult(
            auditId,
            st,
            summary.partialSuccess ? "Skipped locked or blocked files" : "");
    }
    summary.auditId = auditId > 0 ? auditId : 0;
    return Result<CleanerExecutionSummary>::ok(std::move(summary));
}

// ============================================================================
// CleanerRollbackHandler
// ============================================================================

CleanerRollbackHandler::CleanerRollbackHandler(
    std::shared_ptr<ITempCleanerAdapter> adapter,
    RecycleBinRestoreFn recycleBinRestorer)
    : adapter_(std::move(adapter)),
      recycleBinRestorer_(std::move(recycleBinRestorer)) {}

std::string CleanerRollbackHandler::supportedAction() const {
    return std::string(CleanerService::kAuditAction);
}

Result<void> CleanerRollbackHandler::verifyCanRollback(const AuditEntry& entry) const {
    if (!adapter_) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Cleaner adapter is not configured for rollback",
            0,
            "optimizer.cleaner.rollback.adapter"});
    }
    if (!entry.reversible) {
        return Result<void>::err(Error{
            ErrorCode::RollbackConflict,
            "Permanent temp deletions are not reversible",
            0,
            "optimizer.cleaner.rollback.not_reversible"});
    }

    const auto state = parseCleanerAuditState(entry.previousStateJson);
    if (!state.has_value() || !state->useRecycleBin) {
        return Result<void>::err(Error{
            ErrorCode::RollbackConflict,
            "Audit entry does not contain valid Recycle Bin restoration metadata",
            0,
            "optimizer.cleaner.rollback.invalid_metadata"});
    }

    for (const auto& path : state->deletedPaths) {
        if (adapter_->pathExists(path)) {
            return Result<void>::err(Error{
                ErrorCode::RollbackConflict,
                "A file already exists at original path (" + path + "); explicit overwrite required",
                0,
                "optimizer.cleaner.rollback.path_recreated"});
        }
    }

    return Result<void>::ok();
}

Result<void> CleanerRollbackHandler::rollback(const AuditEntry& entry, RollbackMode mode) {
    if (mode == RollbackMode::VerifyFirst) {
        if (auto verifyRes = verifyCanRollback(entry); !verifyRes.hasValue()) {
            return verifyRes;
        }
    }

    const auto state = parseCleanerAuditState(entry.previousStateJson);
    if (!state.has_value() || !state->useRecycleBin) {
        return Result<void>::err(Error{
            ErrorCode::RollbackConflict,
            "Permanent temp deletions cannot be rolled back",
            0,
            "optimizer.cleaner.rollback.not_reversible"});
    }
    if (!recycleBinRestorer_) {
        return Result<void>::err(Error{
            ErrorCode::RollbackConflict,
            "Programmatic Recycle Bin restoration is unavailable; restore items manually from Windows Recycle Bin",
            0,
            "optimizer.cleaner.rollback.no_restorer"});
    }
    return recycleBinRestorer_(state->deletedPaths);
}

} // namespace lcc::optimizer
