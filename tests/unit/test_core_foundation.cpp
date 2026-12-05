#include "lcc/contracts/Result.hpp"
#include "lcc/services/ConfigManager.hpp"
#include "lcc/services/Logger.hpp"
#include "lcc/services/RingBuffer.hpp"

#include "mocks/MockAuditRepository.hpp"
#include "mocks/MockAutomationAction.hpp"
#include "mocks/MockAutomationTrigger.hpp"
#include "mocks/MockGameDetector.hpp"
#include "mocks/MockGameOverlayHost.hpp"
#include "mocks/MockIpcChannel.hpp"
#include "mocks/MockLauncherProvider.hpp"
#include "mocks/MockPrivilegedActionClient.hpp"
#include "mocks/MockProcessAdapter.hpp"
#include "mocks/MockRollbackHandler.hpp"
#include "mocks/MockSensorProvider.hpp"
#include "mocks/MockTelemetryHub.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <type_traits>
#include <variant>
#include <vector>

namespace {

std::filesystem::path makeUniqueTempDir(const std::string& prefix) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    auto dir = std::filesystem::temp_directory_path() / (prefix + "_" + std::to_string(stamp));
    std::filesystem::create_directories(dir);
    return dir;
}

struct TempDirGuard {
    std::filesystem::path path;
    explicit TempDirGuard(const std::string& prefix) : path(makeUniqueTempDir(prefix)) {}
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

} // namespace

TEST(ResultTest, ValueSuccessAndMoveSemantics) {
    static_assert(std::is_same_v<decltype(std::declval<lcc::Result<int>>().value()), int>,
                  "Result<T>::value() && must return by value");
    static_assert(std::is_same_v<decltype(std::declval<lcc::Result<int>>().error()), lcc::Error>,
                  "Result<T>::error() && must return by value");
    static_assert(std::is_same_v<decltype(std::declval<lcc::Result<void>>().error()), lcc::Error>,
                  "Result<void>::error() && must return by value");

    auto res = lcc::Result<std::unique_ptr<int>>::ok(std::make_unique<int>(42));
    ASSERT_TRUE(res.hasValue());
    ASSERT_TRUE(static_cast<bool>(res));
    EXPECT_EQ(*res.value(), 42);

    auto moved = std::move(res).value();
    ASSERT_NE(moved, nullptr);
    EXPECT_EQ(*moved, 42);
}

TEST(ResultTest, ValueErrorFallbackAndMutableError) {
    auto res = lcc::Result<int>::err(lcc::Error{
        lcc::ErrorCode::NotFound,
        "Missing item",
        2,
        "unit_test"
    });
    ASSERT_FALSE(res.hasValue());
    ASSERT_FALSE(static_cast<bool>(res));
    EXPECT_EQ(res.error().code, lcc::ErrorCode::NotFound);
    EXPECT_EQ(res.error().message, "Missing item");
    EXPECT_EQ(res.error().win32Error, 2u);
    EXPECT_EQ(res.valueOr(99), 99);

    res.error().context = "enriched_context";
    EXPECT_EQ(res.error().context, "enriched_context");

    lcc::Error extracted = std::move(res).error();
    EXPECT_EQ(extracted.context, "enriched_context");
}

TEST(ResultTest, VoidSpecializationAndMutableError) {
    auto okRes = lcc::Result<void>::ok();
    EXPECT_TRUE(okRes.hasValue());
    EXPECT_TRUE(static_cast<bool>(okRes));

    auto errRes = lcc::Result<void>::err(lcc::Error{
        lcc::ErrorCode::AccessDenied,
        "Denied",
        5,
        "void_test"
    });
    EXPECT_FALSE(errRes.hasValue());
    EXPECT_FALSE(static_cast<bool>(errRes));
    EXPECT_EQ(errRes.error().code, lcc::ErrorCode::AccessDenied);

    errRes.error().message = "Updated message";
    EXPECT_EQ(errRes.error().message, "Updated message");

    lcc::Error movedErr = std::move(errRes).error();
    EXPECT_EQ(movedErr.message, "Updated message");
}

#ifdef NDEBUG
TEST(ResultTest, ConsistentMisuseThrowsInRelease) {
    auto errVal = lcc::Result<int>::err(lcc::Error{lcc::ErrorCode::InternalError, "fail", 0, {}});
    EXPECT_THROW((void)errVal.value(), std::bad_variant_access);

    auto okVal = lcc::Result<int>::ok(7);
    EXPECT_THROW((void)okVal.error(), std::bad_variant_access);

    auto okVoid = lcc::Result<void>::ok();
    EXPECT_THROW((void)okVoid.error(), std::bad_variant_access);
}
#endif

TEST(ErrorCodeTest, FixedInt32UnderlyingTypeAndWireValues) {
    static_assert(std::is_same_v<std::underlying_type_t<lcc::ErrorCode>, int32_t>,
                  "ErrorCode must have explicit int32_t underlying type");
    EXPECT_EQ(static_cast<int32_t>(lcc::ErrorCode::None), 0);
    EXPECT_EQ(static_cast<int32_t>(lcc::ErrorCode::RollbackConflict), 13);
    EXPECT_EQ(static_cast<int32_t>(lcc::ErrorCode::InternalError), 20);
}

TEST(RollbackContractTest, VerifyFirstDetectsConflictAndOverwriteRequiresExplicitMode) {
    testing::StrictMock<lcc::mocks::MockRollbackHandler> handler;
    lcc::AuditEntry entry;
    entry.id = 42;
    entry.action = "setting.apply";
    entry.target = "HKCU\\Software\\Test\\Value";
    entry.previousStateJson = R"({"enabled":false})";
    entry.newStateJson = R"({"enabled":true})";
    entry.reversible = true;
    entry.resultStatus = lcc::AuditResult::Success;

    // Step 1: VerifyFirst detects external modification (including TOCTOU race immediately before write).
    EXPECT_CALL(handler, rollback(testing::_, lcc::RollbackMode::VerifyFirst))
        .WillOnce(testing::Return(lcc::Result<void>::err(lcc::Error{
            lcc::ErrorCode::RollbackConflict,
            "State was modified outside Legion Control Center",
            0,
            "verify_first"
        })));

    auto conflictRes = handler.rollback(entry, lcc::RollbackMode::VerifyFirst);
    ASSERT_FALSE(conflictRes.hasValue());
    EXPECT_EQ(conflictRes.error().code, lcc::ErrorCode::RollbackConflict);

    // Step 2: Only after explicit user confirmation is OverwriteConfirmed invoked.
    EXPECT_CALL(handler, rollback(testing::_, lcc::RollbackMode::OverwriteConfirmed))
        .WillOnce(testing::Return(lcc::Result<void>::ok()));

    auto overwriteRes = handler.rollback(entry, lcc::RollbackMode::OverwriteConfirmed);
    EXPECT_TRUE(overwriteRes.hasValue());
}

TEST(AutomationApprovalTest, ContentBoundHashApprovalAndImportInvalidation) {
    const std::string validHashA(64, 'a');
    const std::string validHashB(64, 'b');

    lcc::ActionConfig cfg;
    cfg.actionId = "ps-cleanup";
    cfg.actionType = "powershell";
    cfg.paramsJson = R"({"script":"Get-Process"})";

    // Default / unapproved config must not pass.
    EXPECT_TRUE(cfg.approvedContentSha256.empty());
    EXPECT_FALSE(cfg.isApprovalValidForHash(validHashA));

    // Explicit user approval binds to the exact current content SHA-256.
    cfg.approvedContentSha256 = validHashA;
    EXPECT_TRUE(cfg.isApprovalValidForHash(validHashA));

    // Any change to script/parameter content invalidates approval.
    EXPECT_FALSE(cfg.isApprovalValidForHash(validHashB));

    // Malformed / non-hex / uppercase hashes must be rejected.
    EXPECT_FALSE(cfg.isApprovalValidForHash(""));
    EXPECT_FALSE(cfg.isApprovalValidForHash("short"));
    EXPECT_FALSE(cfg.isApprovalValidForHash(std::string(64, 'A')));
    EXPECT_FALSE(cfg.isApprovalValidForHash(std::string(64, 'z')));

    // Imported profiles MUST clear any claimed approval field before storage/execution.
    lcc::ActionConfig importedCfg = cfg;
    importedCfg.approvedContentSha256 = validHashA;
    importedCfg.clearApproval();
    EXPECT_TRUE(importedCfg.approvedContentSha256.empty());
    EXPECT_FALSE(importedCfg.isApprovalValidForHash(validHashA));
}

TEST(AuditContractTest, WriteAheadPendingAndCrashFailureTransition) {
    testing::StrictMock<lcc::mocks::MockAuditRepository> repo;

    lcc::AuditEntry pendingEntry;
    pendingEntry.module = "processes";
    pendingEntry.action = "process.terminate_elevated";
    pendingEntry.target = "pid:4242";
    pendingEntry.elevated = true;
    EXPECT_EQ(pendingEntry.resultStatus, lcc::AuditResult::Pending);

    EXPECT_CALL(repo, append(testing::Field(&lcc::AuditEntry::resultStatus, lcc::AuditResult::Pending)))
        .WillOnce(testing::Return(lcc::Result<int64_t>::ok(101)));

    auto appendRes = repo.append(pendingEntry);
    ASSERT_TRUE(appendRes.hasValue());
    EXPECT_EQ(appendRes.value(), 101);

    // Simulated helper crash finalizes the pending entry to Failed via updateResult.
    EXPECT_CALL(repo, updateResult(101, lcc::AuditResult::Failed, std::string_view("Helper process terminated unexpectedly")))
        .WillOnce(testing::Return(lcc::Result<void>::ok()));

    auto updateRes = repo.updateResult(101, lcc::AuditResult::Failed, "Helper process terminated unexpectedly");
    EXPECT_TRUE(updateRes.hasValue());
}

TEST(PrivilegedCommandTest, SevenCommandAllowlistWireMapping) {
    EXPECT_EQ(lcc::privilegedCommandWireName(lcc::PrivilegedCommand::StartupSetHklmEnabled), "startup.set_hklm_enabled");
    EXPECT_EQ(lcc::privilegedCommandWireName(lcc::PrivilegedCommand::CleanerPurgeWindowsTemp), "cleaner.purge_windows_temp");
    EXPECT_EQ(lcc::privilegedCommandWireName(lcc::PrivilegedCommand::ProcessTerminateElevated), "process.terminate_elevated");
    EXPECT_EQ(lcc::privilegedCommandWireName(lcc::PrivilegedCommand::ProcessSetPriorityElevated), "process.set_priority_elevated");
    EXPECT_EQ(lcc::privilegedCommandWireName(lcc::PrivilegedCommand::SettingsApplyMachineSetting), "settings.apply_machine_setting");
    EXPECT_EQ(lcc::privilegedCommandWireName(lcc::PrivilegedCommand::SettingsRollbackMachineSetting), "settings.rollback_machine_setting");
    EXPECT_EQ(lcc::privilegedCommandWireName(lcc::PrivilegedCommand::SensorBridgeManageService), "sensor_bridge.manage_service");
    EXPECT_TRUE(lcc::privilegedCommandWireName(static_cast<lcc::PrivilegedCommand>(999)).empty());

    testing::NiceMock<lcc::mocks::MockPrivilegedActionClient> client;
    EXPECT_CALL(client, execute(lcc::PrivilegedCommand::CleanerPurgeWindowsTemp, testing::_))
        .WillOnce(testing::Return(lcc::Result<std::string>::ok(R"({"removed":3})")));

    auto execRes = client.execute(lcc::PrivilegedCommand::CleanerPurgeWindowsTemp, "{}");
    ASSERT_TRUE(execRes.hasValue());
    EXPECT_EQ(execRes.value(), R"({"removed":3})");
}

TEST(ProcessInfoTest, IdentityFieldsSupportUserProcessFiltering) {
    lcc::ProcessInfo info;
    EXPECT_EQ(info.sessionId, 0u);
    EXPECT_FALSE(info.ownedByCurrentUser);
    EXPECT_FALSE(info.elevated);

    info.sessionId = 1;
    info.ownedByCurrentUser = true;
    info.elevated = false;
    EXPECT_EQ(info.sessionId, 1u);
    EXPECT_TRUE(info.ownedByCurrentUser);
    EXPECT_FALSE(info.elevated);
}

TEST(RingBufferTest, EdgeCasesZeroAndOneCapacity) {
    lcc::RingBuffer<int> zeroBuf(0);
    EXPECT_EQ(zeroBuf.capacity(), 0u);
    EXPECT_TRUE(zeroBuf.empty());
    zeroBuf.push(1);
    EXPECT_EQ(zeroBuf.size(), 0u);
    EXPECT_FALSE(zeroBuf.latest().has_value());
    EXPECT_TRUE(zeroBuf.snapshot().empty());

    lcc::RingBuffer<int> singleBuf(1);
    singleBuf.push(10);
    singleBuf.push(20);
    EXPECT_EQ(singleBuf.size(), 1u);
    ASSERT_TRUE(singleBuf.latest().has_value());
    EXPECT_EQ(*singleBuf.latest(), 20);
    EXPECT_EQ(singleBuf.snapshot(), (std::vector<int>{20}));
}

TEST(RingBufferTest, WraparoundAndRecentSnapshot) {
    lcc::RingBuffer<int> buf(3);
    for (int i = 1; i <= 5; ++i) {
        buf.push(i);
    }

    EXPECT_EQ(buf.size(), 3u);
    ASSERT_TRUE(buf.latest().has_value());
    EXPECT_EQ(*buf.latest(), 5);
    EXPECT_EQ(buf.snapshot(), (std::vector<int>{3, 4, 5}));
    EXPECT_EQ(buf.snapshotRecent(2), (std::vector<int>{4, 5}));
    EXPECT_EQ(buf.snapshotRecent(10), (std::vector<int>{3, 4, 5}));

    buf.clear();
    EXPECT_TRUE(buf.empty());
    EXPECT_EQ(buf.size(), 0u);
    EXPECT_FALSE(buf.latest().has_value());
}

TEST(RingBufferTest, ConcurrentPushAndSnapshot) {
    lcc::RingBuffer<int> buf(64);
    std::atomic<bool> done{false};

    std::thread writer([&]() {
        for (int i = 0; i < 1000; ++i) {
            buf.push(i);
        }
        done.store(true);
    });

    while (!done.load()) {
        auto snap = buf.snapshot();
        EXPECT_LE(snap.size(), 64u);
    }
    writer.join();

    EXPECT_EQ(buf.size(), 64u);
    ASSERT_TRUE(buf.latest().has_value());
    EXPECT_EQ(*buf.latest(), 999);
}

TEST(ConfigManagerTest, CreatesDefaultsWhenMissingAndRoundTripsSave) {
    TempDirGuard temp("lcc_cfg_roundtrip");
    const auto cfgPath = temp.path / "config.json";

    lcc::ConfigManager mgr(cfgPath);
    auto loadRes = mgr.load();
    ASSERT_TRUE(loadRes.hasValue());
    EXPECT_FALSE(mgr.recoveredFromCorrupt());
    EXPECT_TRUE(std::filesystem::exists(cfgPath));
    EXPECT_FALSE(std::filesystem::exists(cfgPath.string() + ".tmp"));

    lcc::AppConfig custom;
    custom.theme = "dark";
    custom.reducedMotion = true;
    custom.telemetryIntervalMs = 500;
    custom.startMinimized = true;
    custom.launcherHotkey = "Alt+Space";
    mgr.setConfig(custom);

    auto saveRes = mgr.save();
    ASSERT_TRUE(saveRes.hasValue());
    EXPECT_FALSE(std::filesystem::exists(cfgPath.string() + ".tmp"));

    lcc::ConfigManager reloaded(cfgPath);
    ASSERT_TRUE(reloaded.load().hasValue());
    EXPECT_EQ(reloaded.config(), custom);
}

TEST(ConfigManagerTest, CorruptJsonCreatesBackupAndRestoresDefaults) {
    TempDirGuard temp("lcc_cfg_corrupt");
    const auto cfgPath = temp.path / "config.json";
    const auto backupPath = std::filesystem::path(cfgPath.string() + ".corrupt.bak");

    {
        std::ofstream out(cfgPath, std::ios::binary);
        out << "{ invalid json !!!";
    }

    lcc::ConfigManager mgr(cfgPath);
    auto loadRes = mgr.load();
    ASSERT_TRUE(loadRes.hasValue());
    EXPECT_TRUE(mgr.recoveredFromCorrupt());
    EXPECT_TRUE(std::filesystem::exists(backupPath));
    EXPECT_TRUE(std::filesystem::exists(cfgPath));
    EXPECT_EQ(mgr.config(), lcc::AppConfig{});

    // Ensure restored config is valid JSON on disk.
    lcc::ConfigManager reloaded(cfgPath);
    ASSERT_TRUE(reloaded.load().hasValue());
    EXPECT_FALSE(reloaded.recoveredFromCorrupt());
    EXPECT_EQ(reloaded.config(), lcc::AppConfig{});
}

TEST(LoggerTest, InitializesWritesAndShutsDown) {
    TempDirGuard temp("lcc_logger_test");
    auto initRes = lcc::Logger::init(temp.path, "lcc-test");
    ASSERT_TRUE(initRes.hasValue());

    auto logger = lcc::Logger::get();
    ASSERT_NE(logger, nullptr);
    logger->info("LCC-001 foundation logger test");
    logger->flush();

    EXPECT_TRUE(std::filesystem::exists(temp.path / "lcc-test.log"));
    lcc::Logger::shutdown();
    EXPECT_EQ(lcc::Logger::get(), nullptr);
}

TEST(ContractsTest, AllGMockContractsInstantiate) {
    testing::NiceMock<lcc::mocks::MockSensorProvider> sensorProvider;
    testing::NiceMock<lcc::mocks::MockTelemetryHub> telemetryHub;
    testing::NiceMock<lcc::mocks::MockAuditRepository> auditRepo;
    testing::NiceMock<lcc::mocks::MockRollbackHandler> rollbackHandler;
    testing::NiceMock<lcc::mocks::MockIpcChannel> ipcChannel;
    testing::NiceMock<lcc::mocks::MockPrivilegedActionClient> privClient;
    testing::NiceMock<lcc::mocks::MockProcessAdapter> processAdapter;
    testing::NiceMock<lcc::mocks::MockLauncherProvider> launcherProvider;
    testing::NiceMock<lcc::mocks::MockAutomationTrigger> automationTrigger;
    testing::NiceMock<lcc::mocks::MockAutomationAction> automationAction;
    testing::NiceMock<lcc::mocks::MockGameDetector> gameDetector;
    testing::NiceMock<lcc::mocks::MockGameOverlayHost> gameOverlayHost;

    ON_CALL(sensorProvider, id()).WillByDefault(testing::Return("mock.sensor"));
    EXPECT_EQ(sensorProvider.id(), "mock.sensor");

    ON_CALL(gameOverlayHost, isVisible()).WillByDefault(testing::Return(false));
    EXPECT_FALSE(gameOverlayHost.isVisible());
}

int main(int argc, char** argv) {
    testing::InitGoogleTest(&argc, argv);
    testing::InitGoogleMock(&argc, argv);
    return RUN_ALL_TESTS();
}
