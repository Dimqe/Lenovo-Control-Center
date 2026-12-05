#include "CleanerService.hpp"
#include "TempCleanerWin32.hpp"
#include "handlers/TempCleanerHandler.hpp"
#include "lcc/contracts/IAuditRepository.hpp"
#include "lcc/contracts/IPrivilegedActionClient.hpp"
#include "lcc/ipc/CommandAllowlistValidator.hpp"
#include "lcc/services/ActionCoordinator.hpp"
#include "lcc/services/RollbackEngine.hpp"

#include <gtest/gtest.h>
#include <windows.h>

#include <atomic>
#include <future>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

using lcc::ActionCoordinator;
using lcc::AuditEntry;
using lcc::AuditResult;
using lcc::Error;
using lcc::ErrorCode;
using lcc::IAuditRepository;
using lcc::IPrivilegedActionClient;
using lcc::PrivilegedCommand;
using lcc::Result;
using lcc::RollbackEngine;
using lcc::RollbackMode;
using namespace lcc::optimizer;

constexpr uint64_t kTicksPerHour = 3600ULL * 10000000ULL;
constexpr uint64_t kFakeNowFt = 134150000000000000ULL;

class InMemoryAuditRepo final : public IAuditRepository {
public:
    int64_t nextId{1};
    std::vector<AuditEntry> entries;

    Result<int64_t> append(const AuditEntry& entry) override {
        AuditEntry copy = entry;
        copy.id = nextId++;
        entries.push_back(copy);
        return Result<int64_t>::ok(copy.id);
    }

    Result<void> updateResult(int64_t id, AuditResult status, std::string_view err) override {
        for (auto& e : entries) {
            if (e.id == id) {
                e.resultStatus = status;
                e.errorMessage = std::string(err);
                return Result<void>::ok();
            }
        }
        return Result<void>::err(Error{ErrorCode::NotFound, "Not found", 0, "test"});
    }

    Result<std::vector<AuditEntry>> queryRecent(size_t, std::optional<std::string_view>) override {
        return Result<std::vector<AuditEntry>>::ok(entries);
    }

    Result<std::optional<AuditEntry>> findById(int64_t id) override {
        for (const auto& e : entries) {
            if (e.id == id) {
                return Result<std::optional<AuditEntry>>::ok(e);
            }
        }
        return Result<std::optional<AuditEntry>>::ok(std::nullopt);
    }

    Result<void> markRolledBack(int64_t id) override {
        for (auto& e : entries) {
            if (e.id == id) {
                e.rolledBack = true;
                return Result<void>::ok();
            }
        }
        return Result<void>::err(Error{ErrorCode::NotFound, "Not found", 0, "test"});
    }
};

class FakeCleanerAdapter final : public ITempCleanerAdapter {
public:
    CategoryScanResult nextScan;
    std::set<std::string> lockedPaths;
    std::set<std::string> existingPaths;
    std::vector<std::string> deletedPaths;
    std::function<void()> onBeforeDelete;
    int windowsTempCalls{0};
    bool lastWindowsTempDryRun{true};

    Result<CategoryScanResult> scanCategory(CleanerCategory, uint32_t, std::stop_token) override {
        return Result<CategoryScanResult>::ok(nextScan);
    }

    Result<CleanerDeleteOutcome> deleteFileSafe(const CleanerCandidate& c, bool) override {
        if (onBeforeDelete) {
            onBeforeDelete();
        }
        if (lockedPaths.contains(c.canonicalPath)) {
            return Result<CleanerDeleteOutcome>::ok(CleanerDeleteOutcome::LockedSkipped);
        }
        deletedPaths.push_back(c.canonicalPath);
        existingPaths.erase(c.canonicalPath);
        return Result<CleanerDeleteOutcome>::ok(CleanerDeleteOutcome::Deleted);
    }

    Result<WindowsTempPurgeResult> purgeWindowsTemp(uint32_t, bool dryRun, std::stop_token) override {
        ++windowsTempCalls;
        lastWindowsTempDryRun = dryRun;
        WindowsTempPurgeResult r;
        r.dryRun = dryRun;
        r.candidateCount = 3;
        r.candidateBytes = 4096;
        if (!dryRun) {
            r.deletedCount = 2;
            r.deletedBytes = 3072;
            r.lockedSkippedCount = 1;
            r.partialSuccess = true;
        }
        return Result<WindowsTempPurgeResult>::ok(r);
    }

    bool pathExists(std::string_view canonicalPath) const override {
        return existingPaths.contains(std::string(canonicalPath));
    }

    uint64_t currentUtcFileTime() const noexcept override { return kFakeNowFt; }
};

class StubHelperClient final : public IPrivilegedActionClient {
public:
    Result<std::string> nextResult = Result<std::string>::ok(
        R"({"ok":true,"dryRun":false,"deletedCount":2,"deletedBytes":2048,"lockedSkippedCount":0,"partialSuccess":false})");
    int calls{0};

    Result<std::string> execute(PrivilegedCommand, std::string_view) override {
        ++calls;
        return nextResult;
    }
    bool isHelperActive() const override { return true; }
    void shutdown() override {}
};

TEST(CleanerPolicySecurityTest, EnforcesCanonicalRootTraversalAgeAndFilenameAllowlist) {
    // Canonical root containment
    EXPECT_TRUE(isCanonicalPathWithinRoot("C:\\Users\\Demo\\AppData\\Local\\Temp",
                                          "C:\\Users\\Demo\\AppData\\Local\\Temp\\sub\\file.tmp"));
    EXPECT_TRUE(isCanonicalPathWithinRoot("C:\\Temp\\", "c:\\temp\\a.tmp"));
    // Prefix collision attack: C:\Temp2 is NOT inside C:\Temp
    EXPECT_FALSE(isCanonicalPathWithinRoot("C:\\Temp", "C:\\Temp2\\a.tmp"));
    // Root itself is not a deletable child
    EXPECT_FALSE(isCanonicalPathWithinRoot("C:\\Temp", "C:\\Temp"));
    // Parent directory traversal rejected
    EXPECT_FALSE(isCanonicalPathWithinRoot("C:\\Temp", "C:\\Temp\\..\\Windows\\System32\\cmd.exe"));
    // Drive mismatch
    EXPECT_FALSE(isCanonicalPathWithinRoot("C:\\Temp", "D:\\Temp\\a.tmp"));

    // ThumbnailCache filename allowlist
    EXPECT_TRUE(isAllowedCleanerFileName(CleanerCategory::ThumbnailCache, "thumbcache_256.db"));
    EXPECT_TRUE(isAllowedCleanerFileName(CleanerCategory::ThumbnailCache, "iconcache_96.db"));
    EXPECT_FALSE(isAllowedCleanerFileName(CleanerCategory::ThumbnailCache, "desktop.ini"));
    EXPECT_FALSE(isAllowedCleanerFileName(CleanerCategory::ThumbnailCache, "ntuser.dat"));
    EXPECT_FALSE(isAllowedCleanerFileName(CleanerCategory::UserTemp, "..\\evil.tmp"));

    // 24-hour hard age floor
    EXPECT_FALSE(isOlderThanMinAge(kFakeNowFt - 10ULL * kTicksPerHour, kFakeNowFt, 24));
    EXPECT_FALSE(isOlderThanMinAge(kFakeNowFt - 48ULL * kTicksPerHour, kFakeNowFt, 12)); // < 24h floor rejected
    EXPECT_TRUE(isOlderThanMinAge(kFakeNowFt - 25ULL * kTicksPerHour, kFakeNowFt, 24));
}

TEST(CleanerServiceDryRunConfirmAndConcurrencyTest, RequiresConfirmEnforcesLockAndReportsPartialSuccess) {
    auto adapter = std::make_shared<FakeCleanerAdapter>();
    auto audit = std::make_shared<InMemoryAuditRepo>();
    auto coord = std::make_shared<ActionCoordinator>(audit);

    const std::string root = "C:\\Users\\Demo\\AppData\\Local\\Temp";
    CleanerCandidate okFile{CleanerCategory::UserTemp, root, root + "\\old.tmp", "old.tmp", 1024, kFakeNowFt - 48ULL * kTicksPerHour, false, false};
    CleanerCandidate lockedFile{CleanerCategory::UserTemp, root, root + "\\locked.tmp", "locked.tmp", 2048, kFakeNowFt - 48ULL * kTicksPerHour, false, false};
    CleanerCandidate symlinkFile{CleanerCategory::UserTemp, root, root + "\\link.tmp", "link.tmp", 512, kFakeNowFt - 48ULL * kTicksPerHour, true, false};
    CleanerCandidate placeholderFile{CleanerCategory::UserTemp, root, root + "\\cloud.tmp", "cloud.tmp", 512, kFakeNowFt - 48ULL * kTicksPerHour, false, true};
    CleanerCandidate recentFile{CleanerCategory::UserTemp, root, root + "\\fresh.tmp", "fresh.tmp", 512, kFakeNowFt - 2ULL * kTicksPerHour, false, false};
    CleanerCandidate escapeFile{CleanerCategory::UserTemp, root, "C:\\Windows\\System32\\kernel32.dll", "kernel32.dll", 512, kFakeNowFt - 48ULL * kTicksPerHour, false, false};

    adapter->nextScan.category = CleanerCategory::UserTemp;
    adapter->nextScan.canonicalRoot = root;
    adapter->nextScan.candidates = {okFile, lockedFile, symlinkFile, placeholderFile, recentFile, escapeFile};
    adapter->lockedPaths.insert(lockedFile.canonicalPath);

    CleanerService svc(adapter, nullptr, coord, audit);

    // 1. Dry-Run filters out symlink, placeholder, recent, and outside-root candidates
    auto dryRes = svc.dryRun({CleanerCategory::UserTemp}, 24, true);
    ASSERT_TRUE(dryRes.hasValue());
    const auto plan = dryRes.value();
    EXPECT_EQ(plan.candidates.size(), 2u);
    EXPECT_EQ(plan.totalBytes, 3072u);
    EXPECT_EQ(plan.skippedReparseCount, 1u);
    EXPECT_EQ(plan.skippedPlaceholderCount, 1u);
    EXPECT_EQ(plan.skippedRecentCount, 1u);
    EXPECT_EQ(plan.skippedOutsideRootCount, 1u);
    EXPECT_FALSE(plan.preview.diffs.empty());

    // 2. Execute without user confirmation is strictly blocked
    auto unconfirmed = svc.execute(plan, false);
    ASSERT_FALSE(unconfirmed.hasValue());
    EXPECT_EQ(unconfirmed.error().code, ErrorCode::Cancelled);
    EXPECT_TRUE(adapter->deletedPaths.empty());

    // 3. Concurrency lock (AlreadyRunning) while first execution is in-flight
    std::promise<void> enteredDelete;
    std::promise<void> releaseDelete;
    auto enteredFuture = enteredDelete.get_future();
    auto releaseFuture = releaseDelete.get_future().share();
    std::atomic<bool> signaled{false};

    adapter->onBeforeDelete = [&]() {
        if (!signaled.exchange(true)) {
            enteredDelete.set_value();
            releaseFuture.wait();
        }
    };

    std::future<Result<CleanerExecutionSummary>> firstRun = std::async(std::launch::async, [&]() {
        return svc.execute(plan, true);
    });

    enteredFuture.wait();
    auto concurrentRes = svc.execute(plan, true);
    ASSERT_FALSE(concurrentRes.hasValue());
    EXPECT_EQ(concurrentRes.error().code, ErrorCode::AlreadyRunning);

    releaseDelete.set_value();
    auto firstRes = firstRun.get();
    ASSERT_TRUE(firstRes.hasValue());
    EXPECT_EQ(firstRes.value().deletedCount, 1u);
    EXPECT_EQ(firstRes.value().lockedSkippedCount, 1u);
    EXPECT_TRUE(firstRes.value().partialSuccess);
    ASSERT_EQ(audit->entries.size(), 1u);
    EXPECT_EQ(audit->entries[0].resultStatus, AuditResult::PartialSuccess);

    // 4. Reusing an already consumed planId is rejected
    auto replayRes = svc.execute(plan, true);
    ASSERT_FALSE(replayRes.hasValue());
    EXPECT_EQ(replayRes.error().code, ErrorCode::InvalidArgument);
}

TEST(CleanerServiceHelperAndRollbackTest, HandlesWindowsTempElevationAndRollbackConflict) {
    auto adapter = std::make_shared<FakeCleanerAdapter>();
    auto audit = std::make_shared<InMemoryAuditRepo>();
    auto coord = std::make_shared<ActionCoordinator>(audit);

    // WindowsTemp without Helper -> ElevationRequired
    CleanerService noHelperSvc(adapter, nullptr, coord, audit);
    auto winPlan = noHelperSvc.dryRun({CleanerCategory::WindowsTemp}, 24, false);
    ASSERT_TRUE(winPlan.hasValue());
    EXPECT_TRUE(winPlan.value().requiresElevation);
    auto noHelperExec = noHelperSvc.execute(winPlan.value(), true);
    ASSERT_FALSE(noHelperExec.hasValue());
    EXPECT_EQ(noHelperExec.error().code, ErrorCode::ElevationRequired);

    // WindowsTemp with UAC cancel -> ElevationCancelled
    auto helper = std::make_shared<StubHelperClient>();
    helper->nextResult = Result<std::string>::err(
        Error{ErrorCode::ElevationCancelled, "User cancelled UAC", 0, "uac"});
    CleanerService withHelperSvc(adapter, helper, coord, audit);
    auto winPlan2 = withHelperSvc.dryRun({CleanerCategory::WindowsTemp}, 24, false);
    ASSERT_TRUE(winPlan2.hasValue());
    auto cancelExec = withHelperSvc.execute(winPlan2.value(), true);
    ASSERT_FALSE(cancelExec.hasValue());
    EXPECT_EQ(cancelExec.error().code, ErrorCode::ElevationCancelled);

    // Recycle Bin Rollback conflict detection & restoration
    const std::string root = "C:\\Users\\Demo\\AppData\\Local\\Temp";
    const std::string filePath = root + "\\restore_me.tmp";
    adapter->nextScan.category = CleanerCategory::UserTemp;
    adapter->nextScan.canonicalRoot = root;
    adapter->nextScan.candidates = {
        CleanerCandidate{CleanerCategory::UserTemp, root, filePath, "restore_me.tmp", 512, kFakeNowFt - 48ULL * kTicksPerHour, false, false}
    };
    adapter->existingPaths.insert(filePath);

    auto rbPlan = withHelperSvc.dryRun({CleanerCategory::UserTemp}, 24, true);
    ASSERT_TRUE(rbPlan.hasValue());
    auto rbExec = withHelperSvc.execute(rbPlan.value(), true);
    ASSERT_TRUE(rbExec.hasValue());
    const int64_t rbAuditId = rbExec.value().auditId;

    int restoreCalls = 0;
    RollbackEngine rbEngine(audit);
    ASSERT_TRUE(rbEngine.registerHandler(std::make_shared<CleanerRollbackHandler>(
        adapter,
        [&](const std::vector<std::string>& paths) {
            ++restoreCalls;
            EXPECT_EQ(paths.size(), 1u);
            EXPECT_EQ(paths[0], filePath);
            return Result<void>::ok();
        })).hasValue());

    // Simulate external file recreation at same path -> RollbackConflict!
    adapter->existingPaths.insert(filePath);
    auto conflict = rbEngine.verifyRollback(rbAuditId);
    ASSERT_FALSE(conflict.hasValue());
    EXPECT_EQ(conflict.error().code, ErrorCode::RollbackConflict);

    // Remove recreated file -> VerifyFirst rollback succeeds cleanly
    adapter->existingPaths.erase(filePath);
    ASSERT_TRUE(rbEngine.rollback(rbAuditId, RollbackMode::VerifyFirst).hasValue());
    EXPECT_EQ(restoreCalls, 1);
}

TEST(TempCleanerHandlerHelperTest, RejectsArbitraryPathsAndEnforcesAgeFloor) {
    // CommandAllowlistValidator rejects any extra "path" field
    auto badPathCmd = lcc::ipc::CommandAllowlistValidator::validate(
        "cleaner.purge_windows_temp",
        R"({"minAgeHours":24,"dryRun":false,"path":"C:\\Users\\Victim"})");
    ASSERT_FALSE(badPathCmd.hasValue());
    EXPECT_EQ(badPathCmd.error().code, ErrorCode::InvalidArgument);

    // Rejects minAgeHours < 24
    auto badAgeCmd = lcc::ipc::CommandAllowlistValidator::validate(
        "cleaner.purge_windows_temp",
        R"({"minAgeHours":1,"dryRun":false})");
    ASSERT_FALSE(badAgeCmd.hasValue());
    EXPECT_EQ(badAgeCmd.error().code, ErrorCode::InvalidArgument);

    // Valid command executes via TempCleanerHandler
    auto adapter = std::make_shared<FakeCleanerAdapter>();
    lcc::helper::TempCleanerHandler handler(adapter);
    EXPECT_EQ(handler.supportedCommand(), PrivilegedCommand::CleanerPurgeWindowsTemp);

    auto validCmd = lcc::ipc::CommandAllowlistValidator::validate(
        "cleaner.purge_windows_temp",
        R"({"minAgeHours":48,"dryRun":false})");
    ASSERT_TRUE(validCmd.hasValue());
    auto res = handler.execute(validCmd.value());
    ASSERT_TRUE(res.hasValue());
    EXPECT_EQ(adapter->windowsTempCalls, 1);
    EXPECT_FALSE(adapter->lastWindowsTempDryRun);
    EXPECT_NE(res.value().find("\"partialSuccess\":true"), std::string::npos);
}

TEST(TempCleanerWin32LiveIntegrationTest, RealNtfsScanToctouGuardAndLockedFileSkip) {
    using lcc::platform::win32::TempCleanerWin32;

    wchar_t tempRoot[MAX_PATH + 1] = {};
    ASSERT_GT(GetTempPathW(MAX_PATH, tempRoot), 0u);
    const std::wstring sandbox = std::wstring(tempRoot)
        + L"LCC_Test_Cleaner_LCC018_" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(sandbox.c_str(), nullptr);

    auto createTestFile = [](const std::wstring& path, bool makeOld) -> HANDLE {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            return INVALID_HANDLE_VALUE;
        }
        const char data[] = "lcc-temp-test";
        DWORD written = 0;
        WriteFile(h, data, sizeof(data) - 1, &written, nullptr);
        if (makeOld) {
            FILETIME nowFt{};
            GetSystemTimeAsFileTime(&nowFt);
            ULARGE_INTEGER ui{};
            ui.LowPart = nowFt.dwLowDateTime;
            ui.HighPart = nowFt.dwHighDateTime;
            ui.QuadPart -= 48ULL * kTicksPerHour;
            FILETIME oldFt{ui.LowPart, ui.HighPart};
            SetFileTime(h, &oldFt, &oldFt, &oldFt);
        }
        return h;
    };

    const std::wstring oldPath = sandbox + L"\\old.tmp";
    const std::wstring recentPath = sandbox + L"\\recent.tmp";
    const std::wstring lockedPath = sandbox + L"\\locked.tmp";

    HANDLE hOld = createTestFile(oldPath, true);
    ASSERT_NE(hOld, INVALID_HANDLE_VALUE);
    CloseHandle(hOld);

    HANDLE hRecent = createTestFile(recentPath, false);
    ASSERT_NE(hRecent, INVALID_HANDLE_VALUE);
    CloseHandle(hRecent);

    // Keep locked.tmp open exclusively (dwShareMode = 0)
    HANDLE hLocked = createTestFile(lockedPath, true);
    ASSERT_NE(hLocked, INVALID_HANDLE_VALUE);

    auto scanRes = TempCleanerWin32::scanExplicitDirectoryForTest(sandbox, CleanerCategory::UserTemp, 24);
    ASSERT_TRUE(scanRes.hasValue());
    EXPECT_EQ(scanRes.value().skippedRecentCount, 1u);
    ASSERT_EQ(scanRes.value().candidates.size(), 2u);

    TempCleanerWin32 win32;
    CleanerCandidate oldCand{};
    CleanerCandidate lockedCand{};
    for (const auto& c : scanRes.value().candidates) {
        if (c.fileName == "old.tmp") oldCand = c;
        if (c.fileName == "locked.tmp") lockedCand = c;
    }
    ASSERT_FALSE(oldCand.canonicalPath.empty());
    ASSERT_FALSE(lockedCand.canonicalPath.empty());

    // 1. TOCTOU guard: tampered lastWriteTimeFileTime must be blocked (SecurityBlocked)
    CleanerCandidate tampered = oldCand;
    tampered.lastWriteTimeFileTime += 12345ULL;
    auto toctouRes = win32.deleteFileSafe(tampered, false);
    ASSERT_TRUE(toctouRes.hasValue());
    EXPECT_EQ(toctouRes.value(), CleanerDeleteOutcome::SecurityBlocked);
    EXPECT_TRUE(win32.pathExists(oldCand.canonicalPath));

    // 2. Traversal path outside root must be blocked (SecurityBlocked)
    CleanerCandidate traversal = oldCand;
    traversal.canonicalPath = oldCand.canonicalRoot + "\\..\\outside.tmp";
    auto travRes = win32.deleteFileSafe(traversal, false);
    ASSERT_TRUE(travRes.hasValue());
    EXPECT_EQ(travRes.value(), CleanerDeleteOutcome::SecurityBlocked);

    // 3. Valid delete removes old.tmp cleanly
    auto delOld = win32.deleteFileSafe(oldCand, false);
    ASSERT_TRUE(delOld.hasValue());
    EXPECT_EQ(delOld.value(), CleanerDeleteOutcome::Deleted);
    EXPECT_FALSE(win32.pathExists(oldCand.canonicalPath));

    // 4. Locked file yields LockedSkipped (partial_success without crash)
    auto delLocked = win32.deleteFileSafe(lockedCand, false);
    ASSERT_TRUE(delLocked.hasValue());
    EXPECT_EQ(delLocked.value(), CleanerDeleteOutcome::LockedSkipped);

    // Cleanup sandbox
    CloseHandle(hLocked);
    DeleteFileW(lockedPath.c_str());
    DeleteFileW(recentPath.c_str());
    RemoveDirectoryW(sandbox.c_str());
}

} // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
