#include "lcc/contracts/AuditTypes.hpp"
#include "lcc/contracts/Error.hpp"
#include "lcc/contracts/IRollbackHandler.hpp"
#include "lcc/services/ActionCoordinator.hpp"
#include "lcc/services/Database.hpp"
#include "lcc/services/EventBus.hpp"
#include "lcc/services/RollbackEngine.hpp"
#include "lcc/services/SqliteAuditRepository.hpp"
#include "mocks/MockAuditRepository.hpp"
#include "mocks/MockPrivilegedActionClient.hpp"
#include "mocks/MockRollbackHandler.hpp"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using lcc::ActionCoordinator;
using lcc::ActionOutput;
using lcc::ActionRequest;
using lcc::AuditEntry;
using lcc::AuditEntryChangedEvent;
using lcc::AuditResult;
using lcc::Database;
using lcc::Error;
using lcc::ErrorCode;
using lcc::EventBus;
using lcc::IRollbackHandler;
using lcc::PrivilegedCommand;
using lcc::Result;
using lcc::RollbackEngine;
using lcc::RollbackMode;
using lcc::SqliteAuditRepository;
using lcc::mocks::MockAuditRepository;
using lcc::mocks::MockPrivilegedActionClient;
using lcc::mocks::MockRollbackHandler;
using ::testing::_;
using ::testing::Return;

class TempSqliteAuditFixture : public ::testing::Test {
protected:
    void SetUp() override {
        const auto uniqueSuffix = std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count());
        tempDir_ = std::filesystem::temp_directory_path()
                   / ("lcc_rollback_test_" + uniqueSuffix);
        std::filesystem::create_directories(tempDir_);
        dbPath_ = tempDir_ / "lcc.db";

        database_ = std::make_shared<Database>(dbPath_);
        ASSERT_TRUE(database_->open().hasValue());
        auditRepo_ = std::make_shared<SqliteAuditRepository>(database_);
        eventBus_ = std::make_shared<EventBus>();
    }

    void TearDown() override {
        if (eventBus_) {
            eventBus_->shutdown();
        }
        if (database_) {
            database_->close();
        }
        std::error_code ec;
        std::filesystem::remove_all(tempDir_, ec);
    }

    std::filesystem::path tempDir_;
    std::filesystem::path dbPath_;
    std::shared_ptr<Database> database_;
    std::shared_ptr<SqliteAuditRepository> auditRepo_;
    std::shared_ptr<EventBus> eventBus_;
};

/// Stateful test handler simulating a live OS setting with external mutation and TOCTOU support.
class SimulatedSettingRollbackHandler final : public IRollbackHandler {
public:
    explicit SimulatedSettingRollbackHandler(std::string actionName, std::string initialValue)
        : actionName_(std::move(actionName))
        , liveValue_(std::move(initialValue)) {}

    std::string supportedAction() const override {
        return actionName_;
    }

    Result<void> verifyCanRollback(const AuditEntry& entry) const override {
        verifyCalls_.fetch_add(1, std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(mutex_);
        if (liveValue_ != entry.newStateJson) {
            return Result<void>::err(Error{
                ErrorCode::RollbackConflict,
                "Live setting value changed externally since LCC applied it",
                0,
                "test.simulated_setting.verify_conflict",
            });
        }
        return Result<void>::ok();
    }

    Result<void> rollback(const AuditEntry& entry, RollbackMode mode) override {
        rollbackCalls_.fetch_add(1, std::memory_order_relaxed);
        if (onBeforeRollbackWrite_) {
            onBeforeRollbackWrite_();
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (mode == RollbackMode::VerifyFirst && liveValue_ != entry.newStateJson) {
            return Result<void>::err(Error{
                ErrorCode::RollbackConflict,
                "Live setting value changed externally before write (TOCTOU)",
                0,
                "test.simulated_setting.toctou_conflict",
            });
        }
        liveValue_ = entry.previousStateJson;
        lastMode_ = mode;
        return Result<void>::ok();
    }

    void setLiveValue(std::string value) {
        std::lock_guard<std::mutex> lock(mutex_);
        liveValue_ = std::move(value);
    }

    std::string liveValue() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return liveValue_;
    }

    int verifyCalls() const noexcept { return verifyCalls_.load(std::memory_order_relaxed); }
    int rollbackCalls() const noexcept { return rollbackCalls_.load(std::memory_order_relaxed); }
    RollbackMode lastMode() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return lastMode_;
    }

    void setOnBeforeRollbackWrite(std::function<void()> hook) {
        onBeforeRollbackWrite_ = std::move(hook);
    }

private:
    std::string actionName_;
    mutable std::mutex mutex_;
    std::string liveValue_;
    RollbackMode lastMode_{RollbackMode::VerifyFirst};
    mutable std::atomic<int> verifyCalls_{0};
    std::atomic<int> rollbackCalls_{0};
    std::function<void()> onBeforeRollbackWrite_;
};

// ============================================================================
// ActionCoordinator Tests
// ============================================================================

TEST_F(TempSqliteAuditFixture, WriteAheadSuccessPartialFailureAndCancellationPersistence) {
    ActionCoordinator coordinator(auditRepo_, eventBus_);

    std::vector<AuditEntryChangedEvent> events;
    auto sub = eventBus_->subscribe<AuditEntryChangedEvent>(
        [&](const AuditEntryChangedEvent& ev) { events.push_back(ev); });

    // 1. Success with write-ahead verification (Pending row must exist BEFORE callback finishes)
    ActionRequest successReq;
    successReq.module = "optimizer";
    successReq.action = "setting.apply";
    successReq.target = "TransparencyEnabled";
    successReq.previousStateJson = R"({"enabled":true})";
    successReq.newStateJson = R"({"enabled":false})";
    successReq.reversible = true;

    bool sawPendingRowInDb = false;
    auto successRes = coordinator.execute(successReq, [&]() -> Result<ActionOutput> {
        auto recent = auditRepo_->queryRecent(5, "optimizer");
        if (recent.hasValue() && !recent.value().empty()
            && recent.value().front().resultStatus == AuditResult::Pending) {
            sawPendingRowInDb = true;
        }
        return Result<ActionOutput>::ok(ActionOutput{R"({"applied":true})", false, {}});
    });
    ASSERT_TRUE(successRes.hasValue());
    EXPECT_TRUE(sawPendingRowInDb);
    EXPECT_EQ(successRes.value().finalStatus, AuditResult::Success);
    EXPECT_EQ(successRes.value().resultPayload, R"({"applied":true})");

    auto storedSuccess = auditRepo_->findById(successRes.value().auditId);
    ASSERT_TRUE(storedSuccess.hasValue());
    ASSERT_TRUE(storedSuccess.value().has_value());
    EXPECT_EQ(storedSuccess.value()->resultStatus, AuditResult::Success);
    EXPECT_TRUE(storedSuccess.value()->reversible);
    EXPECT_FALSE(storedSuccess.value()->rolledBack);

    // 2. Partial success via ActionOutput::partialSuccess
    ActionRequest partialOkReq;
    partialOkReq.module = "optimizer";
    partialOkReq.action = "cleaner.purge_temp";
    partialOkReq.target = "%TEMP%";
    auto partialOkRes = coordinator.execute(partialOkReq, []() -> Result<ActionOutput> {
        return Result<ActionOutput>::ok(ActionOutput{R"({"deleted":12,"skipped":2})", true, "2 files locked"});
    });
    ASSERT_TRUE(partialOkRes.hasValue());
    EXPECT_EQ(partialOkRes.value().finalStatus, AuditResult::PartialSuccess);
    auto storedPartialOk = auditRepo_->findById(partialOkRes.value().auditId);
    ASSERT_TRUE(storedPartialOk.hasValue() && storedPartialOk.value().has_value());
    EXPECT_EQ(storedPartialOk.value()->resultStatus, AuditResult::PartialSuccess);
    EXPECT_EQ(storedPartialOk.value()->errorMessage, "2 files locked");

    // 3. Partial success via ErrorCode::PartialFailure
    ActionRequest partialErrReq = partialOkReq;
    partialErrReq.target = "%LOCALAPPDATA%\\Temp";
    auto partialErrRes = coordinator.execute(partialErrReq, []() -> Result<ActionOutput> {
        return Result<ActionOutput>::err(Error{
            ErrorCode::PartialFailure, "3 items skipped due to lock", 32, "test.cleaner"});
    });
    ASSERT_FALSE(partialErrRes.hasValue());
    EXPECT_EQ(partialErrRes.error().code, ErrorCode::PartialFailure);

    // 4. Cancellation via ErrorCode::Cancelled and explicit recordCancelled()
    ActionRequest cancelReq;
    cancelReq.module = "processes";
    cancelReq.action = "process.terminate";
    cancelReq.target = "pid:4242";
    auto cancelOpRes = coordinator.execute(cancelReq, []() -> Result<ActionOutput> {
        return Result<ActionOutput>::err(Error{
            ErrorCode::Cancelled, "Stopped by user", 0, "test.cancel"});
    });
    ASSERT_FALSE(cancelOpRes.hasValue());
    EXPECT_EQ(cancelOpRes.error().code, ErrorCode::Cancelled);

    auto explicitCancelRes = coordinator.recordCancelled(cancelReq, "Diff-Preview declined");
    ASSERT_TRUE(explicitCancelRes.hasValue());
    auto storedExplicitCancel = auditRepo_->findById(explicitCancelRes.value());
    ASSERT_TRUE(storedExplicitCancel.hasValue() && storedExplicitCancel.value().has_value());
    EXPECT_EQ(storedExplicitCancel.value()->resultStatus, AuditResult::Cancelled);
    EXPECT_EQ(storedExplicitCancel.value()->errorMessage, "Diff-Preview declined");

    // 5. Failure via SystemApiFailed
    ActionRequest failReq;
    failReq.module = "optimizer";
    failReq.action = "startup.disable";
    failReq.target = "AppX";
    auto failRes = coordinator.execute(failReq, []() -> Result<ActionOutput> {
        return Result<ActionOutput>::err(Error{
            ErrorCode::AccessDenied, "Registry key denied", 5, "test.access_denied"});
    });
    ASSERT_FALSE(failRes.hasValue());
    EXPECT_EQ(failRes.error().code, ErrorCode::AccessDenied);

    ASSERT_EQ(events.size(), 6u);
    EXPECT_EQ(events[0].status, AuditResult::Success);
    EXPECT_EQ(events[1].status, AuditResult::PartialSuccess);
    EXPECT_EQ(events[2].status, AuditResult::PartialSuccess);
    EXPECT_EQ(events[3].status, AuditResult::Cancelled);
    EXPECT_EQ(events[4].status, AuditResult::Cancelled);
    EXPECT_EQ(events[5].status, AuditResult::Failed);
}

TEST_F(TempSqliteAuditFixture, EnforcesPerKeyConcurrencyLockAndAllowsDistinctKeys) {
    ActionCoordinator coordinator(auditRepo_, eventBus_);

    ActionRequest reqA;
    reqA.operationKey = "cleaner.purge_temp";
    reqA.module = "optimizer";
    reqA.action = "cleaner.purge_temp";
    reqA.target = "%TEMP%";

    std::atomic<bool> insideOpA{false};
    std::atomic<bool> releaseOpA{false};

    Result<lcc::ActionExecutionReport> resA = Result<lcc::ActionExecutionReport>::err(
        Error{ErrorCode::InternalError, "not run", 0, "test"});
    std::thread threadA([&]() {
        resA = coordinator.execute(reqA, [&]() -> Result<ActionOutput> {
            insideOpA.store(true, std::memory_order_release);
            while (!releaseOpA.load(std::memory_order_acquire)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            return Result<ActionOutput>::ok(ActionOutput{"{}", false, {}});
        });
    });

    while (!insideOpA.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    EXPECT_TRUE(coordinator.isOperationRunning("cleaner.purge_temp"));
    EXPECT_EQ(coordinator.activeOperationCount(), 1u);

    // Concurrent call with SAME operationKey MUST fail immediately with AlreadyRunning
    std::atomic<bool> duplicateInvoked{false};
    auto duplicateRes = coordinator.execute(reqA, [&]() -> Result<ActionOutput> {
        duplicateInvoked.store(true, std::memory_order_release);
        return Result<ActionOutput>::ok(ActionOutput{"{}", false, {}});
    });
    ASSERT_FALSE(duplicateRes.hasValue());
    EXPECT_EQ(duplicateRes.error().code, ErrorCode::AlreadyRunning);
    EXPECT_FALSE(duplicateInvoked.load(std::memory_order_acquire));

    // Concurrent call with DISTINCT operationKey MUST proceed cleanly
    ActionRequest reqB;
    reqB.operationKey = "startup.set_hkcu";
    reqB.module = "optimizer";
    reqB.action = "startup.disable";
    reqB.target = "Steam";
    auto resB = coordinator.execute(reqB, []() -> Result<ActionOutput> {
        return Result<ActionOutput>::ok(ActionOutput{"{}", false, {}});
    });
    ASSERT_TRUE(resB.hasValue());

    releaseOpA.store(true, std::memory_order_release);
    threadA.join();

    ASSERT_TRUE(resA.hasValue());
    EXPECT_FALSE(coordinator.isOperationRunning("cleaner.purge_temp"));
    EXPECT_EQ(coordinator.activeOperationCount(), 0u);

    // Only 2 audit rows (reqA + reqB); the rejected duplicate created zero rows
    auto allRows = auditRepo_->queryRecent(10, std::nullopt);
    ASSERT_TRUE(allRows.hasValue());
    EXPECT_EQ(allRows.value().size(), 2u);
}

TEST_F(TempSqliteAuditFixture, RefusesExecutionWhenAuditAppendFailsAndIsolatesExceptions) {
    // Part 1: Audit append failure must refuse executing the mutating callback
    auto mockRepo = std::make_shared<MockAuditRepository>();
    EXPECT_CALL(*mockRepo, append(_))
        .WillOnce(Return(Result<int64_t>::err(Error{
            ErrorCode::StorageError, "disk full", 0, "mock.append"})));

    ActionCoordinator mockCoord(mockRepo);
    ActionRequest req;
    req.module = "optimizer";
    req.action = "setting.apply";
    req.target = "GameMode";

    bool callbackExecuted = false;
    auto appendFailRes = mockCoord.execute(req, [&]() -> Result<ActionOutput> {
        callbackExecuted = true;
        return Result<ActionOutput>::ok(ActionOutput{});
    });
    ASSERT_FALSE(appendFailRes.hasValue());
    EXPECT_EQ(appendFailRes.error().code, ErrorCode::StorageError);
    EXPECT_FALSE(callbackExecuted);
    EXPECT_EQ(mockCoord.activeOperationCount(), 0u);

    // Part 2: Callback throwing std::runtime_error is caught, lock released, audit finalized Failed
    ActionCoordinator realCoord(auditRepo_, eventBus_);
    auto exRes = realCoord.execute(req, []() -> Result<ActionOutput> {
        throw std::runtime_error("simulated driver fault");
    });
    ASSERT_FALSE(exRes.hasValue());
    EXPECT_EQ(exRes.error().code, ErrorCode::InternalError);
    EXPECT_EQ(realCoord.activeOperationCount(), 0u);

    auto recent = auditRepo_->queryRecent(5, "optimizer");
    ASSERT_TRUE(recent.hasValue());
    ASSERT_EQ(recent.value().size(), 1u);
    EXPECT_EQ(recent.value().front().resultStatus, AuditResult::Failed);
    EXPECT_NE(recent.value().front().errorMessage.find("simulated driver fault"), std::string::npos);
}

TEST_F(TempSqliteAuditFixture, ExecutePrivilegedRecordsUacCancelHelperCrashAndNeverRetries) {
    ActionCoordinator coordinator(auditRepo_, eventBus_);
    MockPrivilegedActionClient mockClient;

    ActionRequest req;
    req.module = "optimizer";
    req.action = "startup.set_hklm_enabled";
    req.target = "HKLM\\Run\\VendorUpdater";
    req.previousStateJson = R"({"enabled":true})";
    req.newStateJson = R"({"enabled":false})";
    req.elevated = false; // executePrivileged MUST force elevated = true
    req.reversible = true;

    // 1. UAC Cancelled -> single call, zero retries, audit status Cancelled + elevated=true
    EXPECT_CALL(mockClient, execute(PrivilegedCommand::StartupSetHklmEnabled, _))
        .Times(1)
        .WillOnce(Return(Result<std::string>::err(Error{
            ErrorCode::ElevationCancelled, "User declined UAC prompt", 1223, "uac.cancelled"})));

    auto uacRes = coordinator.executePrivileged(
        req, mockClient, PrivilegedCommand::StartupSetHklmEnabled, R"({"enabled":false})");
    ASSERT_FALSE(uacRes.hasValue());
    EXPECT_EQ(uacRes.error().code, ErrorCode::ElevationCancelled);

    // 2. Helper crash / broken pipe -> single call, zero retries, audit status Failed + elevated=true
    EXPECT_CALL(mockClient, execute(PrivilegedCommand::CleanerPurgeWindowsTemp, _))
        .Times(1)
        .WillOnce(Return(Result<std::string>::err(Error{
            ErrorCode::IpcConnectionFailed, "legion-helper.exe terminated unexpectedly", 109, "helper.crash"})));

    ActionRequest cleanReq;
    cleanReq.module = "optimizer";
    cleanReq.action = "cleaner.purge_windows_temp";
    cleanReq.target = "C:\\Windows\\Temp";
    auto crashRes = coordinator.executePrivileged(
        cleanReq, mockClient, PrivilegedCommand::CleanerPurgeWindowsTemp, R"({"dryRun":false})");
    ASSERT_FALSE(crashRes.hasValue());
    EXPECT_EQ(crashRes.error().code, ErrorCode::IpcConnectionFailed);

    // 3. Invalid enum value -> rejected with IpcUnauthorizedCommand before IPC or audit append
    const auto invalidCmd = static_cast<PrivilegedCommand>(999);
    auto invalidRes = coordinator.executePrivileged(req, mockClient, invalidCmd, "{}");
    ASSERT_FALSE(invalidRes.hasValue());
    EXPECT_EQ(invalidRes.error().code, ErrorCode::IpcUnauthorizedCommand);

    // 4. Successful privileged execution
    EXPECT_CALL(mockClient, execute(PrivilegedCommand::StartupSetHklmEnabled, _))
        .Times(1)
        .WillOnce(Return(Result<std::string>::ok(R"({"ok":true})")));

    auto okRes = coordinator.executePrivileged(
        req, mockClient, PrivilegedCommand::StartupSetHklmEnabled, R"({"enabled":false})");
    ASSERT_TRUE(okRes.hasValue());
    EXPECT_EQ(okRes.value().finalStatus, AuditResult::Success);

    auto rows = auditRepo_->queryRecent(10, "optimizer");
    ASSERT_TRUE(rows.hasValue());
    ASSERT_EQ(rows.value().size(), 3u);
    // Ordered newest-first: [0]=Success, [1]=Failed(helper crash), [2]=Cancelled(UAC)
    EXPECT_EQ(rows.value()[0].resultStatus, AuditResult::Success);
    EXPECT_TRUE(rows.value()[0].elevated);
    EXPECT_EQ(rows.value()[1].resultStatus, AuditResult::Failed);
    EXPECT_TRUE(rows.value()[1].elevated);
    EXPECT_EQ(rows.value()[2].resultStatus, AuditResult::Cancelled);
    EXPECT_TRUE(rows.value()[2].elevated);
}

// ============================================================================
// RollbackEngine Tests
// ============================================================================

TEST_F(TempSqliteAuditFixture, EndToEndCoordinatorToRollbackVerifyFirstAndBlocksDoubleRollback) {
    ActionCoordinator coordinator(auditRepo_, eventBus_);
    RollbackEngine rollbackEngine(auditRepo_, eventBus_);

    auto handler = std::make_shared<SimulatedSettingRollbackHandler>("setting.apply", R"({"value":"off"})");
    ASSERT_TRUE(rollbackEngine.registerHandler(handler).hasValue());
    EXPECT_TRUE(rollbackEngine.hasHandler("setting.apply"));

    // Apply reversible change via ActionCoordinator
    ActionRequest applyReq;
    applyReq.module = "optimizer";
    applyReq.action = "setting.apply";
    applyReq.target = "GameMode";
    applyReq.previousStateJson = R"({"value":"off"})";
    applyReq.newStateJson = R"({"value":"on"})";
    applyReq.reversible = true;

    auto execRes = coordinator.execute(applyReq, [&]() -> Result<ActionOutput> {
        handler->setLiveValue(applyReq.newStateJson);
        return Result<ActionOutput>::ok(ActionOutput{R"({"ok":true})", false, {}});
    });
    ASSERT_TRUE(execRes.hasValue());
    const int64_t auditId = execRes.value().auditId;
    EXPECT_EQ(handler->liveValue(), R"({"value":"on"})");

    std::vector<AuditEntryChangedEvent> rbEvents;
    auto sub = eventBus_->subscribe<AuditEntryChangedEvent>(
        [&](const AuditEntryChangedEvent& ev) { rbEvents.push_back(ev); });

    // Pre-flight verification passes
    auto verifyRes = rollbackEngine.verifyRollback(auditId);
    ASSERT_TRUE(verifyRes.hasValue());
    EXPECT_EQ(verifyRes.value().id, auditId);
    EXPECT_FALSE(rollbackEngine.hasPendingConflict(auditId));

    // Rollback in VerifyFirst mode restores previous value and marks rolled_back = true
    auto rbRes = rollbackEngine.rollback(auditId, RollbackMode::VerifyFirst);
    ASSERT_TRUE(rbRes.hasValue());
    EXPECT_EQ(handler->liveValue(), R"({"value":"off"})");
    EXPECT_EQ(handler->lastMode(), RollbackMode::VerifyFirst);
    EXPECT_EQ(handler->verifyCalls(), 2); // 1 from verifyRollback + 1 inside rollback(VerifyFirst)
    EXPECT_EQ(handler->rollbackCalls(), 1);

    auto stored = auditRepo_->findById(auditId);
    ASSERT_TRUE(stored.hasValue() && stored.value().has_value());
    EXPECT_TRUE(stored.value()->rolledBack);
    ASSERT_EQ(rbEvents.size(), 1u);
    EXPECT_TRUE(rbEvents[0].rolledBack);

    // Double rollback MUST be blocked in all modes and never call handler again
    auto verifyAgain = rollbackEngine.verifyRollback(auditId);
    ASSERT_FALSE(verifyAgain.hasValue());
    EXPECT_EQ(verifyAgain.error().code, ErrorCode::InvalidArgument);

    auto rbAgainVerify = rollbackEngine.rollback(auditId, RollbackMode::VerifyFirst);
    ASSERT_FALSE(rbAgainVerify.hasValue());
    EXPECT_EQ(rbAgainVerify.error().code, ErrorCode::InvalidArgument);

    auto rbAgainOverwrite = rollbackEngine.rollback(auditId, RollbackMode::OverwriteConfirmed);
    ASSERT_FALSE(rbAgainOverwrite.hasValue());
    EXPECT_EQ(rbAgainOverwrite.error().code, ErrorCode::InvalidArgument);

    EXPECT_EQ(handler->rollbackCalls(), 1);
}

TEST_F(TempSqliteAuditFixture, DetectsExternalChangeConflictAndGatesOverwriteConfirmed) {
    ActionCoordinator coordinator(auditRepo_, eventBus_);
    RollbackEngine rollbackEngine(auditRepo_, eventBus_);

    auto handler = std::make_shared<SimulatedSettingRollbackHandler>("setting.apply", R"({"mode":"default"})");
    ASSERT_TRUE(rollbackEngine.registerHandler(handler).hasValue());

    ActionRequest applyReq;
    applyReq.module = "optimizer";
    applyReq.action = "setting.apply";
    applyReq.target = "Transparency";
    applyReq.previousStateJson = R"({"mode":"default"})";
    applyReq.newStateJson = R"({"mode":"reduced"})";
    applyReq.reversible = true;

    auto execRes = coordinator.execute(applyReq, [&]() -> Result<ActionOutput> {
        handler->setLiveValue(applyReq.newStateJson);
        return Result<ActionOutput>::ok(ActionOutput{});
    });
    ASSERT_TRUE(execRes.hasValue());
    const int64_t auditId = execRes.value().auditId;

    // External modification happens outside LCC
    handler->setLiveValue(R"({"mode":"external_user_override"})");

    // 1. Attempting OverwriteConfirmed BEFORE any RollbackConflict verification MUST fail closed
    auto prematureOverwrite = rollbackEngine.rollback(auditId, RollbackMode::OverwriteConfirmed);
    ASSERT_FALSE(prematureOverwrite.hasValue());
    EXPECT_EQ(prematureOverwrite.error().code, ErrorCode::InvalidArgument);
    EXPECT_EQ(handler->rollbackCalls(), 0);
    EXPECT_EQ(handler->liveValue(), R"({"mode":"external_user_override"})");

    // 2. VerifyFirst detects external change -> RollbackConflict, does NOT call rollback(), does NOT mark rolledBack
    auto conflictRes = rollbackEngine.rollback(auditId, RollbackMode::VerifyFirst);
    ASSERT_FALSE(conflictRes.hasValue());
    EXPECT_EQ(conflictRes.error().code, ErrorCode::RollbackConflict);
    EXPECT_EQ(handler->rollbackCalls(), 0);
    EXPECT_TRUE(rollbackEngine.hasPendingConflict(auditId));

    auto storedBeforeOverwrite = auditRepo_->findById(auditId);
    ASSERT_TRUE(storedBeforeOverwrite.hasValue() && storedBeforeOverwrite.value().has_value());
    EXPECT_FALSE(storedBeforeOverwrite.value()->rolledBack);

    // 3. After user explicitly confirms overwrite in UI, OverwriteConfirmed succeeds
    auto overwriteRes = rollbackEngine.rollback(auditId, RollbackMode::OverwriteConfirmed);
    ASSERT_TRUE(overwriteRes.hasValue());
    EXPECT_EQ(handler->rollbackCalls(), 1);
    EXPECT_EQ(handler->lastMode(), RollbackMode::OverwriteConfirmed);
    EXPECT_EQ(handler->liveValue(), R"({"mode":"default"})");
    EXPECT_FALSE(rollbackEngine.hasPendingConflict(auditId));

    auto storedAfterOverwrite = auditRepo_->findById(auditId);
    ASSERT_TRUE(storedAfterOverwrite.hasValue() && storedAfterOverwrite.value().has_value());
    EXPECT_TRUE(storedAfterOverwrite.value()->rolledBack);
}

TEST_F(TempSqliteAuditFixture, HandlesToctouConflictDuringWriteAndHandlerFailureWithoutMarkingRolledBack) {
    ActionCoordinator coordinator(auditRepo_, eventBus_);
    RollbackEngine rollbackEngine(auditRepo_, eventBus_);

    // Case A: TOCTOU race between verifyCanRollback() and handler->rollback(VerifyFirst)
    auto toctouHandler = std::make_shared<SimulatedSettingRollbackHandler>("startup.disable", R"({"enabled":true})");
    ASSERT_TRUE(rollbackEngine.registerHandler(toctouHandler).hasValue());

    ActionRequest reqA;
    reqA.module = "optimizer";
    reqA.action = "startup.disable";
    reqA.target = "Discord";
    reqA.previousStateJson = R"({"enabled":true})";
    reqA.newStateJson = R"({"enabled":false})";
    reqA.reversible = true;

    auto execA = coordinator.execute(reqA, [&]() -> Result<ActionOutput> {
        toctouHandler->setLiveValue(reqA.newStateJson);
        return Result<ActionOutput>::ok(ActionOutput{});
    });
    ASSERT_TRUE(execA.hasValue());
    const int64_t auditIdA = execA.value().auditId;

    // Mutate live state right after verifyCanRollback passes, inside rollback(VerifyFirst)
    toctouHandler->setOnBeforeRollbackWrite([&]() {
        toctouHandler->setLiveValue(R"({"enabled":"externally_modified_mid_flight"})");
    });

    auto toctouRes = rollbackEngine.rollback(auditIdA, RollbackMode::VerifyFirst);
    ASSERT_FALSE(toctouRes.hasValue());
    EXPECT_EQ(toctouRes.error().code, ErrorCode::RollbackConflict);
    EXPECT_TRUE(rollbackEngine.hasPendingConflict(auditIdA));

    auto storedA = auditRepo_->findById(auditIdA);
    ASSERT_TRUE(storedA.hasValue() && storedA.value().has_value());
    EXPECT_FALSE(storedA.value()->rolledBack);

    // Explicit overwrite recovers cleanly
    toctouHandler->setOnBeforeRollbackWrite(nullptr);
    ASSERT_TRUE(rollbackEngine.rollback(auditIdA, RollbackMode::OverwriteConfirmed).hasValue());
    EXPECT_EQ(toctouHandler->liveValue(), R"({"enabled":true})");

    // Case B: Handler fails (e.g. UAC cancelled during elevated rollback) -> entry remains NOT rolled back
    auto mockHandler = std::make_shared<MockRollbackHandler>();
    EXPECT_CALL(*mockHandler, supportedAction()).WillRepeatedly(Return("startup.set_hklm_enabled"));
    ASSERT_TRUE(rollbackEngine.registerHandler(mockHandler).hasValue());

    ActionRequest reqB;
    reqB.module = "optimizer";
    reqB.action = "startup.set_hklm_enabled";
    reqB.target = "HKLM\\Run\\Tool";
    reqB.previousStateJson = R"({"enabled":true})";
    reqB.newStateJson = R"({"enabled":false})";
    reqB.elevated = true;
    reqB.reversible = true;

    auto execB = coordinator.execute(reqB, []() -> Result<ActionOutput> {
        return Result<ActionOutput>::ok(ActionOutput{});
    });
    ASSERT_TRUE(execB.hasValue());
    const int64_t auditIdB = execB.value().auditId;

    EXPECT_CALL(*mockHandler, verifyCanRollback(_)).WillOnce(Return(Result<void>::ok()));
    EXPECT_CALL(*mockHandler, rollback(_, RollbackMode::VerifyFirst))
        .WillOnce(Return(Result<void>::err(Error{
            ErrorCode::ElevationCancelled, "UAC declined on rollback", 1223, "test.uac"})));

    auto failRbRes = rollbackEngine.rollback(auditIdB, RollbackMode::VerifyFirst);
    ASSERT_FALSE(failRbRes.hasValue());
    EXPECT_EQ(failRbRes.error().code, ErrorCode::ElevationCancelled);

    auto storedB = auditRepo_->findById(auditIdB);
    ASSERT_TRUE(storedB.hasValue() && storedB.value().has_value());
    EXPECT_FALSE(storedB.value()->rolledBack);
}

TEST_F(TempSqliteAuditFixture, RejectsIneligibleEntriesBadRegistrationsAndConcurrentDuplicateRollback) {
    ActionCoordinator coordinator(auditRepo_, eventBus_);
    RollbackEngine rollbackEngine(auditRepo_, eventBus_);

    // 1. Handler registration validation
    EXPECT_EQ(rollbackEngine.registerHandler(nullptr).error().code, ErrorCode::InvalidArgument);

    auto emptyHandler = std::make_shared<MockRollbackHandler>();
    EXPECT_CALL(*emptyHandler, supportedAction()).WillOnce(Return(""));
    EXPECT_EQ(rollbackEngine.registerHandler(emptyHandler).error().code, ErrorCode::InvalidArgument);

    auto h1 = std::make_shared<SimulatedSettingRollbackHandler>("setting.apply", "a");
    ASSERT_TRUE(rollbackEngine.registerHandler(h1).hasValue());
    auto h1Dup = std::make_shared<SimulatedSettingRollbackHandler>("setting.apply", "b");
    EXPECT_EQ(rollbackEngine.registerHandler(h1Dup).error().code, ErrorCode::InvalidArgument);

    // 2. Non-reversible entry rejected
    ActionRequest nonRevReq;
    nonRevReq.module = "optimizer";
    nonRevReq.action = "setting.apply";
    nonRevReq.target = "OneWay";
    nonRevReq.reversible = false;
    auto nonRevExec = coordinator.execute(nonRevReq, []() -> Result<ActionOutput> {
        return Result<ActionOutput>::ok(ActionOutput{});
    });
    ASSERT_TRUE(nonRevExec.hasValue());
    EXPECT_EQ(rollbackEngine.rollback(nonRevExec.value().auditId).error().code, ErrorCode::InvalidArgument);

    // 3. Pending entry rejected
    AuditEntry pending;
    pending.timestampUtcMs = 1700000000000;
    pending.module = "optimizer";
    pending.action = "setting.apply";
    pending.target = "StillPending";
    pending.reversible = true;
    pending.resultStatus = AuditResult::Pending;
    auto pendingIdRes = auditRepo_->append(pending);
    ASSERT_TRUE(pendingIdRes.hasValue());
    EXPECT_EQ(rollbackEngine.rollback(pendingIdRes.value()).error().code, ErrorCode::InvalidArgument);

    // 4. Failed and Cancelled entries rejected
    ActionRequest failReq = nonRevReq;
    failReq.reversible = true;
    auto failExec = coordinator.execute(failReq, []() -> Result<ActionOutput> {
        return Result<ActionOutput>::err(Error{ErrorCode::SystemApiFailed, "boom", 1, "test"});
    });
    ASSERT_FALSE(failExec.hasValue());
    auto cancelIdRes = coordinator.recordCancelled(failReq, "user cancelled");
    ASSERT_TRUE(cancelIdRes.hasValue());
    EXPECT_EQ(rollbackEngine.rollback(cancelIdRes.value()).error().code, ErrorCode::InvalidArgument);

    // 5. Missing auditId and missing handler
    EXPECT_EQ(rollbackEngine.rollback(999999).error().code, ErrorCode::NotFound);
    EXPECT_EQ(rollbackEngine.rollback(0).error().code, ErrorCode::InvalidArgument);

    ActionRequest unregReq;
    unregReq.module = "optimizer";
    unregReq.action = "unregistered.action";
    unregReq.target = "X";
    unregReq.reversible = true;
    auto unregExec = coordinator.execute(unregReq, []() -> Result<ActionOutput> {
        return Result<ActionOutput>::ok(ActionOutput{});
    });
    ASSERT_TRUE(unregExec.hasValue());
    EXPECT_EQ(rollbackEngine.rollback(unregExec.value().auditId).error().code, ErrorCode::NotFound);

    // 6. Concurrent duplicate rollback on the same auditId -> one succeeds, second gets AlreadyRunning
    ActionRequest concReq;
    concReq.module = "optimizer";
    concReq.action = "setting.apply";
    concReq.target = "ConcurrentTarget";
    concReq.previousStateJson = "old";
    concReq.newStateJson = "new";
    concReq.reversible = true;

    auto concExec = coordinator.execute(concReq, [&]() -> Result<ActionOutput> {
        h1->setLiveValue("new");
        return Result<ActionOutput>::ok(ActionOutput{});
    });
    ASSERT_TRUE(concExec.hasValue());
    const int64_t concId = concExec.value().auditId;

    std::atomic<bool> insideRollback{false};
    std::atomic<bool> releaseRollback{false};
    h1->setOnBeforeRollbackWrite([&]() {
        insideRollback.store(true, std::memory_order_release);
        while (!releaseRollback.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    });

    Result<void> firstRbRes = Result<void>::err(Error{ErrorCode::InternalError, "not run", 0, "test"});
    std::thread t1([&]() {
        firstRbRes = rollbackEngine.rollback(concId, RollbackMode::VerifyFirst);
    });

    while (!insideRollback.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    EXPECT_TRUE(rollbackEngine.isRollbackInProgress(concId));

    auto secondRbRes = rollbackEngine.rollback(concId, RollbackMode::VerifyFirst);
    ASSERT_FALSE(secondRbRes.hasValue());
    EXPECT_EQ(secondRbRes.error().code, ErrorCode::AlreadyRunning);

    releaseRollback.store(true, std::memory_order_release);
    t1.join();

    ASSERT_TRUE(firstRbRes.hasValue());
    EXPECT_FALSE(rollbackEngine.isRollbackInProgress(concId));
    EXPECT_EQ(h1->liveValue(), "old");

    // 7. Exception thrown by handler is caught, lock released, entry stays un-rolled-back
    auto throwingHandler = std::make_shared<MockRollbackHandler>();
    EXPECT_CALL(*throwingHandler, supportedAction()).WillRepeatedly(Return("throwing.action"));
    ASSERT_TRUE(rollbackEngine.registerHandler(throwingHandler).hasValue());

    ActionRequest throwReq;
    throwReq.module = "optimizer";
    throwReq.action = "throwing.action";
    throwReq.target = "Faulty";
    throwReq.reversible = true;
    auto throwExec = coordinator.execute(throwReq, []() -> Result<ActionOutput> {
        return Result<ActionOutput>::ok(ActionOutput{});
    });
    ASSERT_TRUE(throwExec.hasValue());
    const int64_t throwId = throwExec.value().auditId;

    EXPECT_CALL(*throwingHandler, verifyCanRollback(_)).WillOnce(Return(Result<void>::ok()));
    EXPECT_CALL(*throwingHandler, rollback(_, RollbackMode::VerifyFirst))
        .WillOnce([](const AuditEntry&, RollbackMode) -> Result<void> {
            throw std::runtime_error("unexpected handler crash");
        });

    auto throwRbRes = rollbackEngine.rollback(throwId, RollbackMode::VerifyFirst);
    ASSERT_FALSE(throwRbRes.hasValue());
    EXPECT_EQ(throwRbRes.error().code, ErrorCode::InternalError);
    EXPECT_FALSE(rollbackEngine.isRollbackInProgress(throwId));

    auto storedThrow = auditRepo_->findById(throwId);
    ASSERT_TRUE(storedThrow.hasValue() && storedThrow.value().has_value());
    EXPECT_FALSE(storedThrow.value()->rolledBack);
}

TEST_F(TempSqliteAuditFixture, ConflictAuthorizationIsSingleUseExpiresOnTtlAndClearsWhenConflictResolves) {
    ActionCoordinator coordinator(auditRepo_, eventBus_);
    // Short 80 ms conflict-confirmation TTL for deterministic expiry testing
    RollbackEngine rollbackEngine(auditRepo_, eventBus_, std::chrono::milliseconds(80));

    auto mockHandler = std::make_shared<MockRollbackHandler>();
    EXPECT_CALL(*mockHandler, supportedAction()).WillRepeatedly(Return("setting.apply"));
    ASSERT_TRUE(rollbackEngine.registerHandler(mockHandler).hasValue());

    ActionRequest req;
    req.module = "optimizer";
    req.action = "setting.apply";
    req.target = "ConflictTtlTarget";
    req.previousStateJson = R"({"v":1})";
    req.newStateJson = R"({"v":2})";
    req.reversible = true;

    auto execRes = coordinator.execute(req, []() -> Result<ActionOutput> {
        return Result<ActionOutput>::ok(ActionOutput{});
    });
    ASSERT_TRUE(execRes.hasValue());
    const int64_t auditId = execRes.value().auditId;

    // 1. Single-use consumption: if OverwriteConfirmed fails (e.g. UAC cancelled), permission is CONSUMED
    EXPECT_CALL(*mockHandler, verifyCanRollback(_))
        .WillOnce(Return(Result<void>::err(Error{ErrorCode::RollbackConflict, "external edit", 0, "test"})));
    ASSERT_EQ(rollbackEngine.rollback(auditId, RollbackMode::VerifyFirst).error().code,
              ErrorCode::RollbackConflict);
    EXPECT_TRUE(rollbackEngine.hasPendingConflict(auditId));

    EXPECT_CALL(*mockHandler, rollback(_, RollbackMode::OverwriteConfirmed))
        .WillOnce(Return(Result<void>::err(Error{ErrorCode::ElevationCancelled, "uac cancel", 1223, "test"})));
    ASSERT_EQ(rollbackEngine.rollback(auditId, RollbackMode::OverwriteConfirmed).error().code,
              ErrorCode::ElevationCancelled);
    EXPECT_FALSE(rollbackEngine.hasPendingConflict(auditId));

    // Retrying OverwriteConfirmed without re-verifying MUST fail closed (single-use!)
    ASSERT_EQ(rollbackEngine.rollback(auditId, RollbackMode::OverwriteConfirmed).error().code,
              ErrorCode::InvalidArgument);

    // 2. Expiry: conflict authorization expires after TTL (80 ms)
    EXPECT_CALL(*mockHandler, verifyCanRollback(_))
        .WillOnce(Return(Result<void>::err(Error{ErrorCode::RollbackConflict, "external edit", 0, "test"})));
    ASSERT_EQ(rollbackEngine.verifyRollback(auditId).error().code, ErrorCode::RollbackConflict);
    EXPECT_TRUE(rollbackEngine.hasPendingConflict(auditId));

    std::this_thread::sleep_for(std::chrono::milliseconds(110));
    EXPECT_FALSE(rollbackEngine.hasPendingConflict(auditId));
    ASSERT_EQ(rollbackEngine.rollback(auditId, RollbackMode::OverwriteConfirmed).error().code,
              ErrorCode::InvalidArgument);

    // 3. Clean re-verification clears prior conflict authorization
    EXPECT_CALL(*mockHandler, verifyCanRollback(_))
        .WillOnce(Return(Result<void>::err(Error{ErrorCode::RollbackConflict, "external edit", 0, "test"})))
        .WillOnce(Return(Result<void>::ok()));
    ASSERT_EQ(rollbackEngine.verifyRollback(auditId).error().code, ErrorCode::RollbackConflict);
    EXPECT_TRUE(rollbackEngine.hasPendingConflict(auditId));

    ASSERT_TRUE(rollbackEngine.verifyRollback(auditId).hasValue());
    EXPECT_FALSE(rollbackEngine.hasPendingConflict(auditId));
    ASSERT_EQ(rollbackEngine.rollback(auditId, RollbackMode::OverwriteConfirmed).error().code,
              ErrorCode::InvalidArgument);
}

} // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
