#include "HelperServer.hpp"
#include "PrivilegedActionClient.hpp"

#include "lcc/contracts/AuditTypes.hpp"
#include "lcc/contracts/Error.hpp"
#include "lcc/contracts/IRollbackHandler.hpp"
#include "lcc/ipc/IpcProtocol.hpp"
#include "lcc/ipc/MutualSecurityVerifier.hpp"
#include "lcc/ipc/PipeDacl.hpp"
#include "lcc/services/ActionCoordinator.hpp"
#include "lcc/services/Database.hpp"
#include "lcc/services/EventBus.hpp"
#include "lcc/services/RollbackEngine.hpp"
#include "lcc/services/SqliteAuditRepository.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <windows.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

using json = nlohmann::json;
using lcc::ActionCoordinator;
using lcc::ActionRequest;
using lcc::AuditEntry;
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
using lcc::helper::HelperExitCode;
using lcc::helper::HelperLaunchSpec;
using lcc::helper::HelperRunResult;
using lcc::helper::HelperServer;
using lcc::helper::HelperServerConfig;
using lcc::helper::IHelperCommandHandler;
using lcc::helper::IHelperLauncher;
using lcc::helper::IHelperProcessHandle;
using lcc::helper::PrivilegedActionClient;
using lcc::helper::PrivilegedActionClientConfig;
using lcc::helper::parseHelperCommandLine;
using lcc::ipc::IProcessIdentityInspector;
using lcc::ipc::MutualSecurityVerifier;
using lcc::ipc::PeerRole;
using lcc::ipc::PipeDacl;
using lcc::ipc::ProcessIdentitySnapshot;
using lcc::ipc::SettingsApplyMachineSettingParams;
using lcc::ipc::SettingsRollbackMachineSettingParams;
using lcc::ipc::ValidatedCommand;

constexpr std::string_view kTestCertPin =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

class StubInspector final : public IProcessIdentityInspector {
public:
    Result<ProcessIdentitySnapshot> nextResult{
        Result<ProcessIdentitySnapshot>::err(Error{ErrorCode::InternalError, "unset", 0, "test"})};

    Result<ProcessIdentitySnapshot> inspectProcess(uint32_t pid) const override {
        if (!nextResult.hasValue()) {
            return nextResult;
        }
        auto snap = nextResult.value();
        snap.pid = pid;
        return Result<ProcessIdentitySnapshot>::ok(std::move(snap));
    }
};

class LambdaHandler final : public IHelperCommandHandler {
public:
    LambdaHandler(
        PrivilegedCommand cmd,
        std::function<Result<std::string>(const ValidatedCommand&)> fn)
        : cmd_(cmd)
        , fn_(std::move(fn)) {}

    PrivilegedCommand supportedCommand() const noexcept override { return cmd_; }

    Result<std::string> execute(const ValidatedCommand& command) override {
        calls_.fetch_add(1, std::memory_order_relaxed);
        return fn_(command);
    }

    int callCount() const noexcept { return calls_.load(std::memory_order_relaxed); }

private:
    PrivilegedCommand cmd_;
    std::function<Result<std::string>(const ValidatedCommand&)> fn_;
    std::atomic<int> calls_{0};
};

/// Real in-process HelperServer hosted on a joined std::thread exposing IHelperProcessHandle.
class InProcessHelperHandle final : public IHelperProcessHandle {
public:
    InProcessHelperHandle(
        uint32_t fakePid,
        std::shared_ptr<HelperServer> server,
        std::thread worker,
        std::shared_ptr<std::atomic<bool>> exited,
        std::shared_ptr<std::atomic<uint32_t>> exitCode,
        std::shared_ptr<std::mutex> cvMutex,
        std::shared_ptr<std::condition_variable> cv)
        : pid_(fakePid)
        , server_(std::move(server))
        , worker_(std::move(worker))
        , exited_(std::move(exited))
        , exitCode_(std::move(exitCode))
        , cvMutex_(std::move(cvMutex))
        , cv_(std::move(cv)) {}

    ~InProcessHelperHandle() override {
        if (server_) {
            server_->shutdown();
        }
        if (worker_.joinable()) {
            worker_.join();
        }
    }

    uint32_t pid() const noexcept override { return pid_; }
    bool isRunning() const noexcept override { return !exited_->load(std::memory_order_acquire); }

    bool waitForExit(std::chrono::milliseconds timeout) noexcept override {
        std::unique_lock<std::mutex> lock(*cvMutex_);
        return cv_->wait_for(lock, timeout, [&]() {
            return exited_->load(std::memory_order_acquire);
        });
    }

    std::optional<uint32_t> exitCode() const noexcept override {
        if (!exited_->load(std::memory_order_acquire)) {
            return std::nullopt;
        }
        return exitCode_->load(std::memory_order_acquire);
    }

    void simulateCrashNow(uint32_t crashCode = 0xC0000005u) {
        exitCode_->store(crashCode, std::memory_order_release);
        if (server_) {
            server_->shutdown();
        }
    }

private:
    uint32_t pid_{0};
    std::shared_ptr<HelperServer> server_;
    std::thread worker_;
    std::shared_ptr<std::atomic<bool>> exited_;
    std::shared_ptr<std::atomic<uint32_t>> exitCode_;
    std::shared_ptr<std::mutex> cvMutex_;
    std::shared_ptr<std::condition_variable> cv_;
};

/// Dead process handle representing a helper that exited immediately before listening.
class ImmediateExitHandle final : public IHelperProcessHandle {
public:
    explicit ImmediateExitHandle(uint32_t code) noexcept : code_(code) {}
    uint32_t pid() const noexcept override { return 99999u; }
    bool isRunning() const noexcept override { return false; }
    bool waitForExit(std::chrono::milliseconds) noexcept override { return true; }
    std::optional<uint32_t> exitCode() const noexcept override { return code_; }

private:
    uint32_t code_{1};
};

class TestHelperLauncher final : public IHelperLauncher {
public:
    uint32_t sessionId{0};
    std::string userSid;
    std::string uiPath{R"(C:\Program Files\Legion Control Center\legion-ui.exe)"};
    std::shared_ptr<StubInspector> uiInspector;
    std::chrono::milliseconds helperIdleTimeout{5000};
    std::vector<std::shared_ptr<IHelperCommandHandler>> handlers;

    // Optional fault injection hooks
    std::optional<Error> nextLaunchError;
    std::optional<uint32_t> immediateExitCode;

    std::atomic<int> launchCount{0};
    std::vector<HelperLaunchSpec> recordedSpecs;
    std::weak_ptr<HelperServer> lastServer;

    Result<std::unique_ptr<IHelperProcessHandle>> launchElevated(
        const HelperLaunchSpec& spec) override {
        launchCount.fetch_add(1, std::memory_order_relaxed);
        recordedSpecs.push_back(spec);

        // Enforce that client NEVER passes secrets or invalid CLI args to helper.
        const std::array<std::string_view, 2> cliArgs = {spec.helperExecutablePath, spec.arguments};
        auto parsed = parseHelperCommandLine(cliArgs);
        EXPECT_TRUE(parsed.hasValue()) << "Launcher received invalid helper CLI args";

        if (nextLaunchError.has_value()) {
            Error err = *nextLaunchError;
            nextLaunchError.reset();
            return Result<std::unique_ptr<IHelperProcessHandle>>::err(std::move(err));
        }

        if (immediateExitCode.has_value()) {
            const uint32_t code = *immediateExitCode;
            immediateExitCode.reset();
            return Result<std::unique_ptr<IHelperProcessHandle>>::ok(
                std::make_unique<ImmediateExitHandle>(code));
        }

        HelperServerConfig hcfg;
        hcfg.sessionId = sessionId;
        hcfg.pipeId = spec.pipeId;
        hcfg.allowedUserSid = userSid;
        hcfg.expectedUiExecutablePath = uiPath;
        hcfg.pinnedCertSha256 = std::string(kTestCertPin);
        hcfg.allowUnsignedDev = false;
        hcfg.connectTimeout = std::chrono::milliseconds(3000);
        hcfg.handshakeTimeout = std::chrono::milliseconds(3000);
        hcfg.idleTimeout = helperIdleTimeout;
        hcfg.identityInspector = uiInspector;

        auto server = std::make_shared<HelperServer>(std::move(hcfg));
        for (const auto& h : handlers) {
            EXPECT_TRUE(server->registerHandler(h).hasValue());
        }
        lastServer = server;

        auto exited = std::make_shared<std::atomic<bool>>(false);
        auto exitCode = std::make_shared<std::atomic<uint32_t>>(0);
        auto cvMutex = std::make_shared<std::mutex>();
        auto cv = std::make_shared<std::condition_variable>();

        std::thread worker([server, exited, exitCode, cvMutex, cv]() {
            const HelperRunResult res = server->run();
            if (exitCode->load(std::memory_order_acquire) == 0u) {
                exitCode->store(static_cast<uint32_t>(res.exitCode), std::memory_order_release);
            }
            {
                std::lock_guard<std::mutex> lock(*cvMutex);
                exited->store(true, std::memory_order_release);
            }
            cv->notify_all();
        });

        const uint32_t pid = 50000u + static_cast<uint32_t>(launchCount.load());
        return Result<std::unique_ptr<IHelperProcessHandle>>::ok(
            std::make_unique<InProcessHelperHandle>(
                pid, std::move(server), std::move(worker),
                std::move(exited), std::move(exitCode),
                std::move(cvMutex), std::move(cv)));
    }
};

class PrivilegedClientSqliteFixture : public ::testing::Test {
protected:
    void SetUp() override {
        const auto suffix = std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count());
        tempDir_ = std::filesystem::temp_directory_path() / ("lcc_priv_client_test_" + suffix);
        std::filesystem::create_directories(tempDir_);

        database_ = std::make_shared<Database>(tempDir_ / "lcc.db");
        ASSERT_TRUE(database_->open().hasValue());
        auditRepo_ = std::make_shared<SqliteAuditRepository>(database_);
        eventBus_ = std::make_shared<EventBus>();

        DWORD sid = 0;
        ASSERT_TRUE(ProcessIdToSessionId(GetCurrentProcessId(), &sid));
        sessionId_ = static_cast<uint32_t>(sid);
        auto sidRes = PipeDacl::currentProcessUserSid();
        ASSERT_TRUE(sidRes.hasValue());
        userSid_ = sidRes.value();

        uiInspector_ = std::make_shared<StubInspector>();
        ProcessIdentitySnapshot uiSnap;
        uiSnap.creationTimeFileTime = 133800000000000101ULL;
        uiSnap.sessionId = sessionId_;
        uiSnap.userSid = userSid_;
        uiSnap.isElevated = false;
        uiSnap.canonicalExecutablePath = uiPath_;
        uiSnap.authenticodeValid = true;
        uiSnap.leafCertSha256 = std::string(kTestCertPin);
        uiInspector_->nextResult = Result<ProcessIdentitySnapshot>::ok(uiSnap);

        helperInspector_ = std::make_shared<StubInspector>();
        ProcessIdentitySnapshot helperSnap;
        helperSnap.creationTimeFileTime = 133800000000000202ULL;
        helperSnap.sessionId = sessionId_;
        helperSnap.userSid = userSid_;
        helperSnap.isElevated = true;
        helperSnap.canonicalExecutablePath = helperPath_;
        helperSnap.authenticodeValid = true;
        helperSnap.leafCertSha256 = std::string(kTestCertPin);
        helperInspector_->nextResult = Result<ProcessIdentitySnapshot>::ok(helperSnap);

        launcher_ = std::make_shared<TestHelperLauncher>();
        launcher_->sessionId = sessionId_;
        launcher_->userSid = userSid_;
        launcher_->uiPath = uiPath_;
        launcher_->uiInspector = uiInspector_;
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

    PrivilegedActionClientConfig makeClientConfig() const {
        PrivilegedActionClientConfig cfg;
        cfg.sessionId = sessionId_;
        cfg.currentUserSid = userSid_;
        cfg.helperExecutablePath = helperPath_;
        cfg.pinnedCertSha256 = std::string(kTestCertPin);
        cfg.allowUnsignedDev = false;
        cfg.connectTimeout = std::chrono::milliseconds(3000);
        cfg.standardRequestTimeout = std::chrono::milliseconds(3000);
        cfg.cleanerRequestTimeout = std::chrono::milliseconds(5000);
        cfg.connectPollSlice = std::chrono::milliseconds(40);
        cfg.shutdownGrace = std::chrono::milliseconds(500);
        cfg.launcher = launcher_;
        cfg.identityInspector = helperInspector_;
        return cfg;
    }

    std::filesystem::path tempDir_;
    std::shared_ptr<Database> database_;
    std::shared_ptr<SqliteAuditRepository> auditRepo_;
    std::shared_ptr<EventBus> eventBus_;

    uint32_t sessionId_{0};
    std::string userSid_;
    std::string uiPath_{R"(C:\Program Files\Legion Control Center\legion-ui.exe)"};
    std::string helperPath_{R"(C:\Program Files\Legion Control Center\legion-helper.exe)"};
    std::shared_ptr<StubInspector> uiInspector_;
    std::shared_ptr<StubInspector> helperInspector_;
    std::shared_ptr<TestHelperLauncher> launcher_;
};

// ============================================================================
// 1. Policy, UUID Generation, Timeouts & Real Win32 Missing-Binary Rejection
// ============================================================================

TEST(PrivilegedActionClientPolicyTest, GeneratesValidUuidEnforcesPolicyTimeoutsAndMissingExeCheck) {
    auto id1 = PrivilegedActionClient::generateUuidV4PipeId();
    auto id2 = PrivilegedActionClient::generateUuidV4PipeId();
    ASSERT_TRUE(id1.hasValue());
    ASSERT_TRUE(id2.hasValue());
    EXPECT_TRUE(lcc::ipc::isValidPipeId(id1.value()));
    EXPECT_TRUE(lcc::ipc::isValidPipeId(id2.value()));
    EXPECT_NE(id1.value(), id2.value());

    // Production config resolves live OS Session ID, User SID, canonical helper path & exact default timeouts
    auto prodCfgRes = PrivilegedActionClient::createProductionConfig();
    ASSERT_TRUE(prodCfgRes.hasValue());
    const auto& prodCfg = prodCfgRes.value();
    EXPECT_FALSE(prodCfg.currentUserSid.empty());
    EXPECT_NE(prodCfg.helperExecutablePath.find("legion-helper.exe"), std::string::npos);
    EXPECT_EQ(prodCfg.connectTimeout, std::chrono::seconds(30));
    EXPECT_EQ(prodCfg.standardRequestTimeout, std::chrono::seconds(15));
    EXPECT_EQ(prodCfg.cleanerRequestTimeout, std::chrono::seconds(60));

    // Server verification policy MUST enforce ElevatedHelperServer + requireElevated = true
    const auto policy = PrivilegedActionClient::buildHelperServerPolicy(prodCfg);
    EXPECT_EQ(policy.expectedRole, PeerRole::ElevatedHelperServer);
    EXPECT_TRUE(policy.requireElevated);

    // Command-specific timeout mapping (60 s for CleanerPurgeWindowsTemp, 15 s for all others)
    PrivilegedActionClient client(prodCfg);
    EXPECT_EQ(client.requestTimeoutForCommand(PrivilegedCommand::CleanerPurgeWindowsTemp),
              std::chrono::seconds(60));
    EXPECT_EQ(client.requestTimeoutForCommand(PrivilegedCommand::StartupSetHklmEnabled),
              std::chrono::seconds(15));
    EXPECT_EQ(client.requestTimeoutForCommand(PrivilegedCommand::ProcessTerminateElevated),
              std::chrono::seconds(15));
    EXPECT_EQ(client.requestTimeoutForCommand(PrivilegedCommand::SettingsApplyMachineSetting),
              std::chrono::seconds(15));
    EXPECT_EQ(client.requestTimeoutForCommand(PrivilegedCommand::SensorBridgeManageService),
              std::chrono::seconds(15));

    // Default Win32 ShellExecuteExW launcher fails cleanly with NotFound if helper binary does not exist
    PrivilegedActionClientConfig missingExeCfg = prodCfg;
    missingExeCfg.helperExecutablePath = R"(C:\NonExistent_LCC_Dir_987654\legion-helper.exe)";
    PrivilegedActionClient missingClient(missingExeCfg);
    auto missingRes = missingClient.execute(
        PrivilegedCommand::SensorBridgeManageService, R"({"operation":"query"})");
    ASSERT_FALSE(missingRes.hasValue());
    EXPECT_EQ(missingRes.error().code, ErrorCode::NotFound);
    EXPECT_FALSE(missingClient.isHelperActive());
}

// ============================================================================
// 2. On-Demand Launch, UAC Cancel Audit, Session Reuse & Relaunch After Idle
// ============================================================================

TEST_F(PrivilegedClientSqliteFixture, OnDemandLaunchUacCancelAuditSessionReuseAndRelaunchAfterIdle) {
    auto queryHandler = std::make_shared<LambdaHandler>(
        PrivilegedCommand::SensorBridgeManageService,
        [](const ValidatedCommand&) -> Result<std::string> {
            return Result<std::string>::ok(R"({"status":"stopped"})");
        });
    launcher_->handlers.push_back(queryHandler);
    launcher_->helperIdleTimeout = std::chrono::milliseconds(160);

    PrivilegedActionClient client(makeClientConfig());
    ActionCoordinator coordinator(auditRepo_, eventBus_);

    // Helper is NOT active until a privileged operation is actually requested
    EXPECT_FALSE(client.isHelperActive());
    EXPECT_EQ(launcher_->launchCount.load(), 0);

    // 1. UAC Cancelled -> ElevationCancelled, zero retries, audit_log records Cancelled + elevated=1
    launcher_->nextLaunchError = Error{
        ErrorCode::ElevationCancelled, "UAC elevation prompt was cancelled by the user", 1223, "uac"};

    ActionRequest req;
    req.module = "hardware";
    req.action = "sensor_bridge.manage_service";
    req.target = "LegionSensorBridge";
    auto uacRes = coordinator.executePrivileged(
        req, client, PrivilegedCommand::SensorBridgeManageService, R"({"operation":"query"})");
    ASSERT_FALSE(uacRes.hasValue());
    EXPECT_EQ(uacRes.error().code, ErrorCode::ElevationCancelled);
    EXPECT_EQ(launcher_->launchCount.load(), 1);
    EXPECT_FALSE(client.isHelperActive());

    // 2. First real privileged command launches helper once and authenticates over live pipe
    auto res1 = coordinator.executePrivileged(
        req, client, PrivilegedCommand::SensorBridgeManageService, R"({"operation":"query"})");
    ASSERT_TRUE(res1.hasValue());
    EXPECT_EQ(res1.value().resultPayload, R"({"status":"stopped"})");
    EXPECT_EQ(launcher_->launchCount.load(), 2);
    EXPECT_TRUE(client.isHelperActive());
    EXPECT_NE(client.activeHelperPid(), 0u);

    // 3. Second command immediately reuses the active authenticated helper session (no second UAC!)
    auto res2 = coordinator.executePrivileged(
        req, client, PrivilegedCommand::SensorBridgeManageService, R"({"operation":"query"})");
    ASSERT_TRUE(res2.hasValue());
    EXPECT_EQ(launcher_->launchCount.load(), 2);
    EXPECT_EQ(queryHandler->callCount(), 2);

    // 4. Wait past helper's 160 ms idle timeout -> helper exits cleanly, next call relaunches with new pipeId
    std::this_thread::sleep_for(std::chrono::milliseconds(260));
    EXPECT_FALSE(client.isHelperActive());

    auto res3 = coordinator.executePrivileged(
        req, client, PrivilegedCommand::SensorBridgeManageService, R"({"operation":"query"})");
    ASSERT_TRUE(res3.hasValue());
    EXPECT_EQ(launcher_->launchCount.load(), 3);
    ASSERT_EQ(launcher_->recordedSpecs.size(), 3u);
    EXPECT_NE(launcher_->recordedSpecs[1].pipeId, launcher_->recordedSpecs[2].pipeId);

    client.shutdown();
    EXPECT_FALSE(client.isHelperActive());

    // Verify SQLite audit trail: 1 Cancelled (UAC) + 3 Success, all elevated=1
    auto rows = auditRepo_->queryRecent(10, "hardware");
    ASSERT_TRUE(rows.hasValue());
    ASSERT_EQ(rows.value().size(), 4u);
    EXPECT_EQ(rows.value()[0].resultStatus, AuditResult::Success);
    EXPECT_EQ(rows.value()[1].resultStatus, AuditResult::Success);
    EXPECT_EQ(rows.value()[2].resultStatus, AuditResult::Success);
    EXPECT_EQ(rows.value()[3].resultStatus, AuditResult::Cancelled);
    for (const auto& row : rows.value()) {
        EXPECT_TRUE(row.elevated);
    }
}

// ============================================================================
// 3. Early Exit Detection, Mid-Request Crash (No Retries + Audit Failed) & Untrusted Server
// ============================================================================

TEST_F(PrivilegedClientSqliteFixture, DetectsEarlyExitMidRequestCrashNeverRetriesAndRejectsUntrustedServer) {
    ActionCoordinator coordinator(auditRepo_, eventBus_);

    // Case A: Helper exits immediately before listening -> fast failure (does NOT stall for 30 s!)
    {
        launcher_->immediateExitCode = static_cast<uint32_t>(HelperExitCode::PipeCreateFailed);
        auto cfg = makeClientConfig();
        cfg.connectTimeout = std::chrono::seconds(30);
        cfg.connectPollSlice = std::chrono::milliseconds(40);
        PrivilegedActionClient client(std::move(cfg));

        const auto start = std::chrono::steady_clock::now();
        auto res = client.execute(
            PrivilegedCommand::SensorBridgeManageService, R"({"operation":"query"})");
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count();

        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, ErrorCode::IpcConnectionFailed);
        EXPECT_LT(elapsedMs, 1500);
        EXPECT_FALSE(client.isHelperActive());
    }

    // Case B: Helper crashes mid-request -> IpcConnectionFailed, ZERO retries, audit_log finalized Failed
    {
        auto crashLauncher = std::make_shared<TestHelperLauncher>();
        crashLauncher->sessionId = sessionId_;
        crashLauncher->userSid = userSid_;
        crashLauncher->uiPath = uiPath_;
        crashLauncher->uiInspector = uiInspector_;

        auto crashingHandler = std::make_shared<LambdaHandler>(
            PrivilegedCommand::CleanerPurgeWindowsTemp,
            [&](const ValidatedCommand&) -> Result<std::string> {
                // Simulate helper crashing right while handling the mutating command!
                if (auto srv = crashLauncher->lastServer.lock()) {
                    srv->shutdown();
                }
                return Result<std::string>::ok(R"({"neverDelivered":true})");
            });
        crashLauncher->handlers.push_back(crashingHandler);

        auto cfg = makeClientConfig();
        cfg.launcher = crashLauncher;
        PrivilegedActionClient client(std::move(cfg));

        ActionRequest cleanReq;
        cleanReq.module = "optimizer";
        cleanReq.action = "cleaner.purge_windows_temp";
        cleanReq.target = R"(C:\Windows\Temp)";
        auto crashRes = coordinator.executePrivileged(
            cleanReq, client, PrivilegedCommand::CleanerPurgeWindowsTemp,
            R"({"minAgeHours":24,"dryRun":false})");

        ASSERT_FALSE(crashRes.hasValue());
        EXPECT_EQ(crashRes.error().code, ErrorCode::IpcConnectionFailed);
        EXPECT_EQ(crashLauncher->launchCount.load(), 1); // NEVER auto-retried!
        EXPECT_EQ(crashingHandler->callCount(), 1);      // NEVER executed twice!
        EXPECT_FALSE(client.isHelperActive());

        auto rows = auditRepo_->queryRecent(5, "optimizer");
        ASSERT_TRUE(rows.hasValue());
        ASSERT_EQ(rows.value().size(), 1u);
        EXPECT_EQ(rows.value()[0].resultStatus, AuditResult::Failed);
        EXPECT_TRUE(rows.value()[0].elevated);
    }

    // Case C: Helper launches successfully, but server peer is NOT elevated -> IpcSecurityViolation
    {
        auto badHelperInspector = std::make_shared<StubInspector>();
        auto nonElevSnap = helperInspector_->nextResult.value();
        nonElevSnap.isElevated = false;
        badHelperInspector->nextResult = Result<ProcessIdentitySnapshot>::ok(nonElevSnap);

        auto handler = std::make_shared<LambdaHandler>(
            PrivilegedCommand::SensorBridgeManageService,
            [](const ValidatedCommand&) { return Result<std::string>::ok("{}"); });
        launcher_->handlers.clear();
        launcher_->handlers.push_back(handler);

        auto cfg = makeClientConfig();
        cfg.identityInspector = badHelperInspector;
        PrivilegedActionClient client(std::move(cfg));

        auto secRes = client.execute(
            PrivilegedCommand::SensorBridgeManageService, R"({"operation":"query"})");
        ASSERT_FALSE(secRes.hasValue());
        EXPECT_EQ(secRes.error().code, ErrorCode::IpcSecurityViolation);
        EXPECT_EQ(handler->callCount(), 0); // Never dispatched!
        EXPECT_FALSE(client.isHelperActive());
    }
}

// ============================================================================
// 4. Request Timeout & Thread-Safe Shutdown While Request Is Blocked
// ============================================================================

TEST_F(PrivilegedClientSqliteFixture, EnforcesRequestTimeoutAndInterruptsBlockedRequestOnShutdown) {
    // Case A: Request exceeds standardRequestTimeout -> ErrorCode::Timeout & clean session reset
    {
        std::atomic<bool> releaseSlowHandler{false};
        auto slowHandler = std::make_shared<LambdaHandler>(
            PrivilegedCommand::SensorBridgeManageService,
            [&](const ValidatedCommand&) -> Result<std::string> {
                const auto stopAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(450);
                while (!releaseSlowHandler.load(std::memory_order_acquire)
                       && std::chrono::steady_clock::now() < stopAt) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                return Result<std::string>::ok("{}");
            });

        launcher_->handlers.clear();
        launcher_->handlers.push_back(slowHandler);

        auto cfg = makeClientConfig();
        cfg.standardRequestTimeout = std::chrono::milliseconds(150);
        PrivilegedActionClient client(std::move(cfg));

        auto timeoutRes = client.execute(
            PrivilegedCommand::SensorBridgeManageService, R"({"operation":"query"})");
        releaseSlowHandler.store(true, std::memory_order_release);
        ASSERT_FALSE(timeoutRes.hasValue());
        EXPECT_EQ(timeoutRes.error().code, ErrorCode::Timeout);
        EXPECT_NE(timeoutRes.error().message.find("outcome unknown"), std::string::npos);
        EXPECT_FALSE(client.isHelperActive());
        client.shutdown();
    }

    // Case B: Concurrent shutdown() interrupts a blocked execute() without deadlocking
    {
        std::atomic<bool> inHandler{false};
        std::atomic<bool> releaseHandler{false};
        auto blockedHandler = std::make_shared<LambdaHandler>(
            PrivilegedCommand::SensorBridgeManageService,
            [&](const ValidatedCommand&) -> Result<std::string> {
                inHandler.store(true, std::memory_order_release);
                while (!releaseHandler.load(std::memory_order_acquire)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                return Result<std::string>::ok("{}");
            });

        launcher_->handlers.clear();
        launcher_->handlers.push_back(blockedHandler);

        auto cfg = makeClientConfig();
        cfg.standardRequestTimeout = std::chrono::milliseconds(5000);
        PrivilegedActionClient client(std::move(cfg));

        Result<std::string> execRes = Result<std::string>::ok({});
        std::thread worker([&]() {
            execRes = client.execute(
                PrivilegedCommand::SensorBridgeManageService, R"({"operation":"query"})");
        });

        while (!inHandler.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        // Release handler shortly after shutdown so in-process helper thread joins promptly.
        std::thread releaser([&]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            releaseHandler.store(true, std::memory_order_release);
        });

        client.shutdown();
        worker.join();
        releaser.join();

        ASSERT_FALSE(execRes.hasValue());
        EXPECT_TRUE(execRes.error().code == ErrorCode::Cancelled
                    || execRes.error().code == ErrorCode::IpcConnectionFailed);
        EXPECT_FALSE(client.isHelperActive());
    }
}

// ============================================================================
// 5. Full LCC-007 Vertical Integration: Coordinator + Client + HelperServer + RollbackEngine + SQLite
// ============================================================================

TEST_F(PrivilegedClientSqliteFixture, FullEndToEndElevatedApplyAndConflictSafeRollbackWithSqliteAudit) {
    std::mutex osMutex;
    std::string liveMachineSetting = "default";

    auto applyHandler = std::make_shared<LambdaHandler>(
        PrivilegedCommand::SettingsApplyMachineSetting,
        [&](const ValidatedCommand& cmd) -> Result<std::string> {
            const auto& p = std::get<SettingsApplyMachineSettingParams>(cmd.params);
            std::lock_guard<std::mutex> lock(osMutex);
            liveMachineSetting = std::get<std::string>(p.value);
            return Result<std::string>::ok(R"({"applied":true})");
        });

    auto rollbackCmdHandler = std::make_shared<LambdaHandler>(
        PrivilegedCommand::SettingsRollbackMachineSetting,
        [&](const ValidatedCommand& cmd) -> Result<std::string> {
            const auto& p = std::get<SettingsRollbackMachineSettingParams>(cmd.params);
            std::lock_guard<std::mutex> lock(osMutex);
            const std::string expected = std::get<std::string>(p.expectedCurrentValue);
            const std::string restore = std::get<std::string>(p.restoreValue);
            if (!p.overwriteConfirmed && liveMachineSetting != expected) {
                return Result<std::string>::err(Error{
                    ErrorCode::RollbackConflict,
                    "Machine setting modified externally since LCC applied it",
                    0,
                    "helper.settings.rollback_conflict",
                });
            }
            liveMachineSetting = restore;
            return Result<std::string>::ok(R"({"restored":true})");
        });

    launcher_->handlers = {applyHandler, rollbackCmdHandler};

    PrivilegedActionClient privClient(makeClientConfig());
    ActionCoordinator coordinator(auditRepo_, eventBus_);
    RollbackEngine rollbackEngine(auditRepo_, eventBus_);

    class ElevatedMachineSettingRollback final : public IRollbackHandler {
    public:
        ElevatedMachineSettingRollback(
            PrivilegedActionClient& client,
            std::mutex& osMutex,
            std::string& liveValue)
            : client_(client), osMutex_(osMutex), liveValue_(liveValue) {}

        std::string supportedAction() const override { return "settings.apply_machine_setting"; }

        Result<void> verifyCanRollback(const AuditEntry& entry) const override {
            const json desired = json::parse(entry.newStateJson);
            std::lock_guard<std::mutex> lock(osMutex_);
            if (liveValue_ != desired["value"].get<std::string>()) {
                return Result<void>::err(Error{
                    ErrorCode::RollbackConflict,
                    "External modification detected before rollback",
                    0,
                    "test.verify_conflict",
                });
            }
            return Result<void>::ok();
        }

        Result<void> rollback(const AuditEntry& entry, RollbackMode mode) override {
            const json prev = json::parse(entry.previousStateJson);
            const json applied = json::parse(entry.newStateJson);
            const json params = {
                {"settingId", entry.target},
                {"expectedCurrentValue", applied["value"].get<std::string>()},
                {"restoreValue", prev["value"].get<std::string>()},
                {"overwriteConfirmed", mode == RollbackMode::OverwriteConfirmed},
            };
            auto res = client_.execute(
                PrivilegedCommand::SettingsRollbackMachineSetting, params.dump());
            if (!res.hasValue()) {
                return Result<void>::err(std::move(res).error());
            }
            return Result<void>::ok();
        }

    private:
        PrivilegedActionClient& client_;
        std::mutex& osMutex_;
        std::string& liveValue_;
    };

    ASSERT_TRUE(rollbackEngine.registerHandler(
        std::make_shared<ElevatedMachineSettingRollback>(privClient, osMutex, liveMachineSetting)).hasValue());

    // 1. Apply elevated machine setting through ActionCoordinator -> PrivilegedActionClient -> HelperServer
    ActionRequest applyReq;
    applyReq.module = "optimizer";
    applyReq.action = "settings.apply_machine_setting";
    applyReq.target = "win11.power.telemetry_level";
    applyReq.previousStateJson = R"({"value":"default"})";
    applyReq.newStateJson = R"({"value":"minimal"})";
    applyReq.elevated = true;
    applyReq.reversible = true;

    auto applyRes = coordinator.executePrivileged(
        applyReq, privClient, PrivilegedCommand::SettingsApplyMachineSetting,
        R"({"settingId":"win11.power.telemetry_level","value":"minimal"})");
    ASSERT_TRUE(applyRes.hasValue());
    const int64_t auditId = applyRes.value().auditId;
    EXPECT_EQ(liveMachineSetting, "minimal");

    // 2. External change occurs -> VerifyFirst detects RollbackConflict, OverwriteConfirmed restores via helper
    {
        std::lock_guard<std::mutex> lock(osMutex);
        liveMachineSetting = "external_admin_change";
    }

    auto conflictRes = rollbackEngine.rollback(auditId, RollbackMode::VerifyFirst);
    ASSERT_FALSE(conflictRes.hasValue());
    EXPECT_EQ(conflictRes.error().code, ErrorCode::RollbackConflict);

    auto overwriteRes = rollbackEngine.rollback(auditId, RollbackMode::OverwriteConfirmed);
    ASSERT_TRUE(overwriteRes.hasValue());
    EXPECT_EQ(liveMachineSetting, "default");

    auto stored = auditRepo_->findById(auditId);
    ASSERT_TRUE(stored.hasValue() && stored.value().has_value());
    EXPECT_TRUE(stored.value()->elevated);
    EXPECT_TRUE(stored.value()->rolledBack);

    // 3. Double rollback is blocked
    EXPECT_EQ(rollbackEngine.rollback(auditId, RollbackMode::OverwriteConfirmed).error().code,
              ErrorCode::InvalidArgument);

    privClient.shutdown();
}

} // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
