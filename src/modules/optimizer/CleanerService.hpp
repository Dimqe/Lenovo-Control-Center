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
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace lcc::optimizer {

enum class CleanerCategory : uint8_t {
    UserTemp = 0,
    DirectXShaderCache = 1,
    ThumbnailCache = 2,
    WerDumps = 3,
    WindowsTemp = 4, // Elevated via legion-helper.exe ONLY (%SystemRoot%\Temp)
};

enum class CleanerDeleteOutcome : uint8_t {
    Deleted = 0,
    LockedSkipped = 1,
    MissingSkipped = 2,
    SecurityBlocked = 3,
};

struct CleanerCandidate {
    CleanerCategory category{CleanerCategory::UserTemp};
    std::string canonicalRoot;
    std::string canonicalPath;
    std::string fileName;
    uint64_t sizeBytes{0};
    uint64_t lastWriteTimeFileTime{0};
    bool isReparsePoint{false};
    bool isPlaceholder{false};
};

struct CategoryScanResult {
    CleanerCategory category{CleanerCategory::UserTemp};
    std::string canonicalRoot;
    std::vector<CleanerCandidate> candidates;
    uint64_t skippedRecentCount{0};
    uint64_t skippedReparseCount{0};
    uint64_t skippedPlaceholderCount{0};
    uint64_t skippedOutsideRootCount{0};
};

struct CleanerDryRunReport {
    std::string planId;
    std::vector<CleanerCategory> categories;
    uint32_t minAgeHours{24};
    bool useRecycleBin{true};
    bool requiresElevation{false};
    std::vector<CleanerCandidate> candidates;
    uint64_t totalBytes{0};
    uint64_t skippedRecentCount{0};
    uint64_t skippedReparseCount{0};
    uint64_t skippedPlaceholderCount{0};
    uint64_t skippedOutsideRootCount{0};
    ActionPreview preview;
};

struct CleanerExecutionSummary {
    int64_t auditId{0};
    uint64_t deletedCount{0};
    uint64_t deletedBytes{0};
    uint64_t lockedSkippedCount{0};
    uint64_t missingSkippedCount{0};
    uint64_t securityBlockedCount{0};
    bool partialSuccess{false};
    bool reversible{false};
    bool recycleBinUsed{false};
    std::vector<std::string> deletedPaths;
    std::vector<std::string> notes;
};

struct WindowsTempPurgeResult {
    bool dryRun{true};
    uint64_t candidateCount{0};
    uint64_t candidateBytes{0};
    uint64_t deletedCount{0};
    uint64_t deletedBytes{0};
    uint64_t lockedSkippedCount{0};
    uint64_t skippedReparseCount{0};
    uint64_t skippedRecentCount{0};
    bool partialSuccess{false};
};

// Pure Layer 3 security & policy functions
[[nodiscard]] std::string_view cleanerCategoryToString(CleanerCategory category) noexcept;
[[nodiscard]] bool cleanerCategoryRequiresElevation(CleanerCategory category) noexcept;

/// Verifies that `canonicalTarget` is strictly inside `canonicalRoot` (case-insensitive,
/// separator-bounded, rejects `..` segments, empty paths, and prefix collisions like
/// `C:\Temp2` vs `C:\Temp`).
[[nodiscard]] bool isCanonicalPathWithinRoot(
    std::string_view canonicalRoot,
    std::string_view canonicalTarget) noexcept;

/// Validates filename against category allowlist rules (e.g. ThumbnailCache permits ONLY
/// `thumbcache_*.db` / `iconcache_*.db`; rejects path separators, `..`, control chars).
[[nodiscard]] bool isAllowedCleanerFileName(
    CleanerCategory category,
    std::string_view fileName) noexcept;

/// Returns true iff `lastWriteFileTime` is strictly older than `minAgeHours` relative to
/// `nowFileTime`. Enforces hard minimum of 24 hours.
[[nodiscard]] bool isOlderThanMinAge(
    uint64_t lastWriteFileTime,
    uint64_t nowFileTime,
    uint32_t minAgeHours) noexcept;

/// Pure Layer 3 adapter interface implemented by TempCleanerWin32 in Layer 4.
class ITempCleanerAdapter {
public:
    virtual ~ITempCleanerAdapter() = default;

    [[nodiscard]] virtual Result<CategoryScanResult> scanCategory(
        CleanerCategory category,
        uint32_t minAgeHours,
        std::stop_token stopToken) = 0;

    /// Performs TOCTOU-safe re-verification (not reparse point, still within canonicalRoot,
    /// lastWriteTime unchanged) immediately before moving to Recycle Bin or deleting.
    [[nodiscard]] virtual Result<CleanerDeleteOutcome> deleteFileSafe(
        const CleanerCandidate& candidate,
        bool useRecycleBin) = 0;

    /// Executed strictly inside elevated `legion-helper.exe`: resolves canonical
    /// `%SystemRoot%\Temp` internally and ignores any external paths.
    [[nodiscard]] virtual Result<WindowsTempPurgeResult> purgeWindowsTemp(
        uint32_t minAgeHours,
        bool dryRun,
        std::stop_token stopToken) = 0;

    /// Checks whether a file path currently exists (used by CleanerRollbackHandler
    /// to detect RollbackConflict if a file was recreated externally).
    [[nodiscard]] virtual bool pathExists(std::string_view canonicalPath) const = 0;

    [[nodiscard]] virtual uint64_t currentUtcFileTime() const noexcept = 0;
};

/// Optional restorer hook for Recycle Bin rollback verification/restoration.
using RecycleBinRestoreFn = std::function<Result<void>(const std::vector<std::string>& paths)>;

/// Layer 3 Safe Temp Cleaner service (pure C++20, zero <windows.h>, zero Qt).
class CleanerService final {
public:
    static constexpr std::string_view kAuditModule = "optimizer";
    static constexpr std::string_view kAuditAction = "cleaner.purge";
    static constexpr std::string_view kOperationKey = "optimizer:cleaner.purge";
    static constexpr uint32_t kMinAgeHoursFloor = 24u;
    static constexpr uint32_t kMaxAgeHoursCeiling = 8760u;

    CleanerService(
        std::shared_ptr<ITempCleanerAdapter> adapter,
        std::shared_ptr<IPrivilegedActionClient> privilegedClient = nullptr,
        std::shared_ptr<ActionCoordinator> coordinator = nullptr,
        std::shared_ptr<IAuditRepository> auditRepository = nullptr);

    /// Mandatory Dry-Run scan returning a Diff-Preview and a single-use `planId`.
    /// Never modifies or deletes any files.
    [[nodiscard]] Result<CleanerDryRunReport> dryRun(
        const std::vector<CleanerCategory>& categories,
        uint32_t minAgeHours = kMinAgeHoursFloor,
        bool useRecycleBin = true,
        std::stop_token stopToken = {});

    /// Executes cleanup ONLY for a previously generated Dry-Run plan when
    /// `userConfirmed == true`. Enforces `ErrorCode::AlreadyRunning` concurrency lock.
    [[nodiscard]] Result<CleanerExecutionSummary> execute(
        const CleanerDryRunReport& confirmedPlan,
        bool userConfirmed,
        std::stop_token stopToken = {});

    [[nodiscard]] bool isRunning() const noexcept { return running_.load(std::memory_order_acquire); }

private:
    Result<CleanerExecutionSummary> executeUnlocked(
        const CleanerDryRunReport& plan,
        std::stop_token stopToken);

    std::shared_ptr<ITempCleanerAdapter> adapter_;
    std::shared_ptr<IPrivilegedActionClient> privilegedClient_;
    std::shared_ptr<ActionCoordinator> coordinator_;
    std::shared_ptr<IAuditRepository> auditRepository_;

    std::atomic<bool> running_{false};
    std::atomic<uint64_t> nextPlanSeq_{1};
    mutable std::mutex plansMutex_;
    std::unordered_map<std::string, CleanerDryRunReport> pendingPlans_;
};

/// Conflict-safe IRollbackHandler for `cleaner.purge`.
class CleanerRollbackHandler final : public IRollbackHandler {
public:
    CleanerRollbackHandler(
        std::shared_ptr<ITempCleanerAdapter> adapter,
        RecycleBinRestoreFn recycleBinRestorer = {});

    [[nodiscard]] std::string supportedAction() const override;
    [[nodiscard]] Result<void> verifyCanRollback(const AuditEntry& entry) const override;
    [[nodiscard]] Result<void> rollback(const AuditEntry& entry, RollbackMode mode) override;

private:
    std::shared_ptr<ITempCleanerAdapter> adapter_;
    RecycleBinRestoreFn recycleBinRestorer_;
};

} // namespace lcc::optimizer
