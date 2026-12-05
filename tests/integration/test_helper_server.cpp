#include "HelperServer.hpp"

#include "lcc/contracts/Error.hpp"
#include "lcc/contracts/IPrivilegedActionClient.hpp"
#include "lcc/ipc/IpcFraming.hpp"
#include "lcc/ipc/IpcProtocol.hpp"
#include "lcc/ipc/MutualSecurityVerifier.hpp"
#include "lcc/ipc/NamedPipeClient.hpp"
#include "lcc/ipc/PipeDacl.hpp"

#include <gtest/gtest.h>
#include <windows.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using lcc::Error;
using lcc::ErrorCode;
using lcc::PrivilegedCommand;
using lcc::Result;
using lcc::helper::HelperExitCode;
using lcc::helper::HelperRunResult;
using lcc::helper::HelperServer;
using lcc::helper::HelperServerConfig;
using lcc::helper::HelperStopReason;
using lcc::helper::IHelperCommandHandler;
using lcc::helper::parseHelperCommandLine;
using lcc::ipc::CommandRequest;
using lcc::ipc::IProcessIdentityInspector;
using lcc::ipc::MutualSecurityVerifier;
using lcc::ipc::NamedPipeClient;
using lcc::ipc::NamedPipeClientConfig;
using lcc::ipc::PeerRole;
using lcc::ipc::PeerVerificationPolicy;
using lcc::ipc::PipeDacl;
using lcc::ipc::ProcessIdentitySnapshot;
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

class LambdaHelperHandler final : public IHelperCommandHandler {
public:
    LambdaHelperHandler(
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

struct HelperLoopbackEnv {
    uint32_t sessionId{0};
    std::string userSid;
    std::string uiPath{R"(C:\Program Files\Legion Control Center\legion-ui.exe)"};
    std::string helperPath{R"(C:\Program Files\Legion Control Center\legion-helper.exe)"};
    std::shared_ptr<StubInspector> uiInspector;
    std::shared_ptr<StubInspector> helperInspector;

    static HelperLoopbackEnv create() {
        HelperLoopbackEnv env;
        DWORD sid = 0;
        EXPECT_TRUE(ProcessIdToSessionId(GetCurrentProcessId(), &sid));
        env.sessionId = static_cast<uint32_t>(sid);
        auto userSidRes = PipeDacl::currentProcessUserSid();
        EXPECT_TRUE(userSidRes.hasValue());
        env.userSid = userSidRes.value();

        env.uiInspector = std::make_shared<StubInspector>();
        ProcessIdentitySnapshot uiSnap;
        uiSnap.creationTimeFileTime = 133800000000000001ULL;
        uiSnap.sessionId = env.sessionId;
        uiSnap.userSid = env.userSid;
        uiSnap.isElevated = false; // UI runs asInvoker (non-elevated)
        uiSnap.canonicalExecutablePath = env.uiPath;
        uiSnap.authenticodeValid = true;
        uiSnap.leafCertSha256 = std::string(kTestCertPin);
        env.uiInspector->nextResult = Result<ProcessIdentitySnapshot>::ok(uiSnap);

        env.helperInspector = std::make_shared<StubInspector>();
        ProcessIdentitySnapshot helperSnap;
        helperSnap.creationTimeFileTime = 133800000000000002ULL;
        helperSnap.sessionId = env.sessionId;
        helperSnap.userSid = env.userSid;
        helperSnap.isElevated = true; // Helper runs requireAdministrator (elevated)
        helperSnap.canonicalExecutablePath = env.helperPath;
        helperSnap.authenticodeValid = true;
        helperSnap.leafCertSha256 = std::string(kTestCertPin);
        env.helperInspector->nextResult = Result<ProcessIdentitySnapshot>::ok(helperSnap);

        return env;
    }

    HelperServerConfig makeHelperConfig(
        const std::string& pipeId,
        std::chrono::milliseconds idleTimeout = std::chrono::milliseconds(5000),
        std::chrono::milliseconds connectTimeout = std::chrono::milliseconds(3000)) const {
        HelperServerConfig cfg;
        cfg.sessionId = sessionId;
        cfg.pipeId = pipeId;
        cfg.allowedUserSid = userSid;
        cfg.expectedUiExecutablePath = uiPath;
        cfg.pinnedCertSha256 = std::string(kTestCertPin);
        cfg.allowUnsignedDev = false;
        cfg.connectTimeout = connectTimeout;
        cfg.handshakeTimeout = std::chrono::milliseconds(3000);
        cfg.idleTimeout = idleTimeout;
        cfg.identityInspector = uiInspector;
        return cfg;
    }

    NamedPipeClientConfig makeClientConfig(const std::string& pipeId) const {
        NamedPipeClientConfig cfg;
        cfg.sessionId = sessionId;
        cfg.pipeId = pipeId;
        cfg.serverPolicy.expectedRole = PeerRole::ElevatedHelperServer;
        cfg.serverPolicy.expectedSessionId = sessionId;
        cfg.serverPolicy.expectedUserSid = userSid;
        cfg.serverPolicy.expectedCanonicalPath = helperPath;
        cfg.serverPolicy.requireElevated = true;
        cfg.serverPolicy.pinnedCertSha256 = std::string(kTestCertPin);
        cfg.serverPolicy.allowUnsignedDev = false;
        cfg.identityInspector = helperInspector;
        return cfg;
    }
};

struct ListeningLatch {
    std::mutex mutex;
    std::condition_variable cv;
    bool ready{false};
    std::string pipeName;

    void signal(const std::string& name) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            pipeName = name;
            ready = true;
        }
        cv.notify_all();
    }

    bool wait(std::chrono::milliseconds timeout = std::chrono::milliseconds(3000)) {
        std::unique_lock<std::mutex> lock(mutex);
        return cv.wait_for(lock, timeout, [&]() { return ready; });
    }
};

HANDLE openRawLoopbackClientPipe(const std::string& pipeName) {
    std::wstring wName(pipeName.begin(), pipeName.end());
    for (int attempt = 0; attempt < 40; ++attempt) {
        HANDLE h = CreateFileW(
            wName.c_str(),
            FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE,
            0, nullptr, OPEN_EXISTING,
            SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
            nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            return h;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return INVALID_HANDLE_VALUE;
}

bool writeRawSync(HANDLE h, std::span<const uint8_t> bytes) {
    size_t off = 0;
    while (off < bytes.size()) {
        DWORD written = 0;
        if (!WriteFile(h, bytes.data() + off, static_cast<DWORD>(bytes.size() - off), &written, nullptr)
            || written == 0) {
            return false;
        }
        off += written;
    }
    return true;
}

Result<std::string> readRawFrameSync(HANDLE h) {
    return lcc::ipc::readFrame([&](std::span<uint8_t> dst) -> Result<size_t> {
        DWORD readBytes = 0;
        if (!ReadFile(h, dst.data(), static_cast<DWORD>(dst.size()), &readBytes, nullptr)) {
            const DWORD err = GetLastError();
            if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED) {
                return Result<size_t>::ok(0u);
            }
            return Result<size_t>::err(Error{
                ErrorCode::IpcConnectionFailed, "raw read failed", static_cast<uint32_t>(err), "test"});
        }
        return Result<size_t>::ok(static_cast<size_t>(readBytes));
    });
}

Result<std::string> readEmbeddedManifestUtf8(const std::string& exePath) {
    const int wideLen = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        exePath.data(), static_cast<int>(exePath.size()),
        nullptr, 0);
    if (wideLen <= 0) {
        return Result<std::string>::err(Error{ErrorCode::InvalidArgument, "bad path", 0, "manifest"});
    }
    std::wstring widePath(static_cast<size_t>(wideLen), L'\0');
    MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        exePath.data(), static_cast<int>(exePath.size()),
        widePath.data(), wideLen);

    HMODULE mod = LoadLibraryExW(
        widePath.c_str(),
        nullptr,
        LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (mod == nullptr) {
        return Result<std::string>::err(Error{
            ErrorCode::NotFound, "LoadLibraryExW failed", static_cast<uint32_t>(GetLastError()), "manifest"});
    }

    HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(1), RT_MANIFEST);
    if (res == nullptr) {
        FreeLibrary(mod);
        return Result<std::string>::err(Error{
            ErrorCode::NotFound, "RT_MANIFEST resource #1 missing", static_cast<uint32_t>(GetLastError()), "manifest"});
    }
    const DWORD size = SizeofResource(mod, res);
    HGLOBAL loaded = LoadResource(mod, res);
    const char* data = (loaded != nullptr) ? static_cast<const char*>(LockResource(loaded)) : nullptr;
    if (data == nullptr || size == 0) {
        FreeLibrary(mod);
        return Result<std::string>::err(Error{ErrorCode::SystemApiFailed, "LockResource failed", 0, "manifest"});
    }

    std::string xml(data, static_cast<size_t>(size));
    FreeLibrary(mod);
    return Result<std::string>::ok(std::move(xml));
}

// ============================================================================
// 1. CLI Parsing Tests
// ============================================================================

TEST(HelperCliParsingTest, AcceptsCanonicalPipeIdAndRejectsInvalidMissingExtraOrDuplicateArgs) {
    // Valid canonical lowercase UUID
    {
        const std::array<std::string_view, 2> args = {
            "legion-helper.exe",
            "--pipe-id=a1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5d",
        };
        auto res = parseHelperCommandLine(args);
        ASSERT_TRUE(res.hasValue());
        EXPECT_EQ(res.value().pipeId, "a1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5d");
    }

    // Missing arguments
    {
        const std::vector<std::string_view> emptyArgs;
        EXPECT_EQ(parseHelperCommandLine(emptyArgs).error().code, ErrorCode::InvalidArgument);

        const std::array<std::string_view, 1> progOnly = {"legion-helper.exe"};
        EXPECT_EQ(parseHelperCommandLine(progOnly).error().code, ErrorCode::InvalidArgument);
    }

    // Extra / duplicate / secret / split arguments
    const std::vector<std::vector<std::string_view>> rejectedMultiArg = {
        {"legion-helper.exe", "--pipe-id=a1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5d", "--extra"},
        {"legion-helper.exe", "--pipe-id=a1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5d", "--pipe-id=a1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5d"},
        {"legion-helper.exe", "--pipe-id", "a1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5d"},
        {"legion-helper.exe", "--pipe-id=a1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5d", "--token=secret"},
    };
    for (const auto& args : rejectedMultiArg) {
        auto res = parseHelperCommandLine(args);
        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, ErrorCode::InvalidArgument);
    }

    // Malformed single argument values
    const std::vector<std::string_view> badSecondArgs = {
        "",
        "--pipe-id=",
        "--pipe-id=A1B2C3D4-E5F6-4A7B-8C9D-0E1F2A3B4C5D", // uppercase rejected by isValidPipeId
        "--pipe-id=not-a-uuid",
        "--pipe-id=..\\..\\evil",
        "--pipe-id=a1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5d ",
        "--pipe_id=a1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5d",
        "--token=a1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5d",
        "-p=a1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5d",
    };
    for (std::string_view bad : badSecondArgs) {
        const std::array<std::string_view, 2> args = {"legion-helper.exe", bad};
        auto res = parseHelperCommandLine(args);
        ASSERT_FALSE(res.hasValue()) << "Expected failure for arg: " << bad;
        EXPECT_EQ(res.error().code, ErrorCode::InvalidArgument);
    }
}

// ============================================================================
// 2. Peer Policy, Production Config & Real Embedded Manifest Tests
// ============================================================================

TEST(HelperPolicyAndManifestTest, EnforcesUiClientNonElevatedPolicyAndVerifiesEmbeddedManifests) {
    // Policy role must ALWAYS be UiClient with requireElevated == false
    HelperServerConfig cfg;
    cfg.sessionId = 3;
    cfg.pipeId = "11111111-2222-4333-8444-555555555555";
    cfg.allowedUserSid = "S-1-5-21-1000-2000-3000-1001";
    cfg.expectedUiExecutablePath = R"(C:\Program Files\Legion Control Center\legion-ui.exe)";
    cfg.pinnedCertSha256 = ""; // empty pin must fail closed when unsigned dev is not active
    cfg.allowUnsignedDev = false;

    const PeerVerificationPolicy policy = HelperServer::buildUiClientPolicy(cfg);
    EXPECT_EQ(policy.expectedRole, PeerRole::UiClient);
    EXPECT_FALSE(policy.requireElevated);
    EXPECT_EQ(policy.expectedSessionId, 3u);
    EXPECT_EQ(policy.expectedUserSid, cfg.allowedUserSid);
    EXPECT_EQ(policy.expectedCanonicalPath, cfg.expectedUiExecutablePath);
    EXPECT_FALSE(policy.allowUnsignedDev);

    // Empty pin MUST fail closed in MutualSecurityVerifier
    auto inspector = std::make_shared<StubInspector>();
    ProcessIdentitySnapshot uiSnap;
    uiSnap.creationTimeFileTime = 133800000000000010ULL;
    uiSnap.sessionId = 3u;
    uiSnap.userSid = cfg.allowedUserSid;
    uiSnap.isElevated = false;
    uiSnap.canonicalExecutablePath = cfg.expectedUiExecutablePath;
    uiSnap.authenticodeValid = true;
    uiSnap.leafCertSha256 = std::string(kTestCertPin);
    inspector->nextResult = Result<ProcessIdentitySnapshot>::ok(uiSnap);

    MutualSecurityVerifier verifier(inspector);
    auto emptyPinRes = verifier.verifyPeer(4242, policy);
    ASSERT_FALSE(emptyPinRes.hasValue());
    EXPECT_EQ(emptyPinRes.error().code, ErrorCode::IpcSecurityViolation);

    // Live OS production config resolution works cleanly
    auto prodCfgRes = HelperServer::createProductionConfig("22222222-2222-4333-8444-555555555555");
    ASSERT_TRUE(prodCfgRes.hasValue());
    EXPECT_FALSE(prodCfgRes.value().allowedUserSid.empty());
    EXPECT_NE(prodCfgRes.value().expectedUiExecutablePath.find("legion-ui.exe"), std::string::npos);
    EXPECT_EQ(prodCfgRes.value().idleTimeout, std::chrono::seconds(60));
    EXPECT_EQ(prodCfgRes.value().connectTimeout, std::chrono::seconds(30));

    // Real embedded Win32 RT_MANIFEST inspection of freshly built executables
    auto helperManifestRes = readEmbeddedManifestUtf8(LCC_HELPER_EXE_PATH);
    ASSERT_TRUE(helperManifestRes.hasValue()) << helperManifestRes.error().message;
    EXPECT_NE(helperManifestRes.value().find(R"(level="requireAdministrator")"), std::string::npos);
    EXPECT_NE(helperManifestRes.value().find(R"(uiAccess="false")"), std::string::npos);

    auto uiManifestRes = readEmbeddedManifestUtf8(LCC_UI_EXE_PATH);
    ASSERT_TRUE(uiManifestRes.hasValue()) << uiManifestRes.error().message;
    EXPECT_NE(uiManifestRes.value().find(R"(level="asInvoker")"), std::string::npos);
    EXPECT_EQ(uiManifestRes.value().find("requireAdministrator"), std::string::npos);
}

// ============================================================================
// 3. Authenticated Dispatch, Typed Errors, Exceptions & No Fake Success
// ============================================================================

TEST(HelperServerTest, DispatchesAllowlistedCommandsReturnsTypedErrorsAndNeverFakesSuccess) {
    const auto env = HelperLoopbackEnv::create();
    const std::string pipeId = "30000001-0000-4000-8000-000000000001";

    ListeningLatch listening;
    auto cfg = env.makeHelperConfig(pipeId);
    cfg.onListening = [&](const std::string& name) { listening.signal(name); };

    HelperServer server(std::move(cfg));

    // Registration validation
    EXPECT_EQ(server.registerHandler(nullptr).error().code, ErrorCode::InvalidArgument);

    auto queryHandler = std::make_shared<LambdaHelperHandler>(
        PrivilegedCommand::SensorBridgeManageService,
        [](const ValidatedCommand&) -> Result<std::string> {
            return Result<std::string>::ok(R"({"serviceState":"stopped"})");
        });
    ASSERT_TRUE(server.registerHandler(queryHandler).hasValue());
    EXPECT_TRUE(server.hasHandler(PrivilegedCommand::SensorBridgeManageService));
    // Duplicate registration rejected
    EXPECT_EQ(server.registerHandler(queryHandler).error().code, ErrorCode::InvalidArgument);

    // Handler returning typed error
    auto protectedHandler = std::make_shared<LambdaHelperHandler>(
        PrivilegedCommand::ProcessTerminateElevated,
        [](const ValidatedCommand&) -> Result<std::string> {
            return Result<std::string>::err(Error{
                ErrorCode::ProtectedTarget, "Critical system process protected", 5, "test.guard"});
        });
    ASSERT_TRUE(server.registerHandler(protectedHandler).hasValue());

    // Handler throwing std::runtime_error -> mapped to InternalError without crashing server
    auto throwingHandler = std::make_shared<LambdaHelperHandler>(
        PrivilegedCommand::ProcessSetPriorityElevated,
        [](const ValidatedCommand&) -> Result<std::string> {
            throw std::runtime_error("unexpected internal failure");
        });
    ASSERT_TRUE(server.registerHandler(throwingHandler).hasValue());

    HelperRunResult runRes;
    std::thread serverThread([&]() { runRes = server.run(); });
    ASSERT_TRUE(listening.wait());

    NamedPipeClient client(env.makeClientConfig(pipeId));
    ASSERT_TRUE(client.connect(std::chrono::milliseconds(3000)).hasValue());

    // 1. Valid registered command -> succeeds with exact payload
    auto okRes = client.executeCommand(
        PrivilegedCommand::SensorBridgeManageService,
        R"({"operation":"query"})",
        std::chrono::milliseconds(3000));
    ASSERT_TRUE(okRes.hasValue());
    EXPECT_EQ(okRes.value(), R"({"serviceState":"stopped"})");
    EXPECT_EQ(queryHandler->callCount(), 1);

    // 2. Allowlisted command with NO registered OS handler yet -> ErrorCode::NotFound (NEVER fake success!)
    auto unimplRes = client.executeCommand(
        PrivilegedCommand::CleanerPurgeWindowsTemp,
        R"({"minAgeHours":24,"dryRun":true})",
        std::chrono::milliseconds(3000));
    ASSERT_FALSE(unimplRes.hasValue());
    EXPECT_EQ(unimplRes.error().code, ErrorCode::NotFound);

    // 3. Unknown command -> ErrorCode::IpcUnauthorizedCommand
    auto unknownRes = client.sendRequest(
        R"({"command":"shell.exec","params":{"cmd":"calc.exe"}})",
        std::chrono::milliseconds(3000));
    ASSERT_FALSE(unknownRes.hasValue());
    EXPECT_EQ(unknownRes.error().code, ErrorCode::IpcUnauthorizedCommand);

    // 4. Invalid parameters for allowlisted command -> ErrorCode::InvalidArgument
    auto badParamsRes = client.executeCommand(
        PrivilegedCommand::ProcessSetPriorityElevated,
        R"({"pid":1234,"creationTimeFileTime":999,"priority":"realtime"})",
        std::chrono::milliseconds(3000));
    ASSERT_FALSE(badParamsRes.hasValue());
    EXPECT_EQ(badParamsRes.error().code, ErrorCode::InvalidArgument);
    EXPECT_EQ(throwingHandler->callCount(), 0);

    // 5. Typed error propagation from handler
    auto protRes = client.executeCommand(
        PrivilegedCommand::ProcessTerminateElevated,
        R"({"pid":4,"creationTimeFileTime":123456789,"gracefulFirst":true})",
        std::chrono::milliseconds(3000));
    ASSERT_FALSE(protRes.hasValue());
    EXPECT_EQ(protRes.error().code, ErrorCode::ProtectedTarget);
    EXPECT_EQ(protRes.error().win32Error, 5u);
    EXPECT_EQ(protectedHandler->callCount(), 1);

    // 6. Uncaught exception in handler -> InternalError, server stays alive for clean close
    auto throwRes = client.executeCommand(
        PrivilegedCommand::ProcessSetPriorityElevated,
        R"({"pid":1234,"creationTimeFileTime":999,"priority":"high"})",
        std::chrono::milliseconds(3000));
    ASSERT_FALSE(throwRes.hasValue());
    EXPECT_EQ(throwRes.error().code, ErrorCode::InternalError);
    EXPECT_EQ(throwingHandler->callCount(), 1);

    client.close();
    serverThread.join();

    EXPECT_EQ(runRes.exitCode, HelperExitCode::Ok);
    EXPECT_EQ(runRes.stopReason, HelperStopReason::ClientDisconnected);
    EXPECT_EQ(runRes.processedRequests, 4u); // ok + unimpl + prot + throw (unknown & badParams excluded)
}

// ============================================================================
// 4. Authentication Required Before Dispatch & Fatal Protocol Violation Cleanup
// ============================================================================

TEST(HelperServerTest, RejectsUnverifiedPeerPreHandshakeCommandAndFatalProtocolError) {
    // Case A: Foreign User SID peer -> rejected fail-closed, handler NEVER called
    {
        auto env = HelperLoopbackEnv::create();
        auto badUiSnap = env.uiInspector->nextResult.value();
        badUiSnap.userSid = "S-1-5-21-9999-8888-7777-500";
        env.uiInspector->nextResult = Result<ProcessIdentitySnapshot>::ok(badUiSnap);

        const std::string pipeId = "40000001-0000-4000-8000-000000000001";
        ListeningLatch listening;
        auto cfg = env.makeHelperConfig(pipeId);
        cfg.onListening = [&](const std::string& name) { listening.signal(name); };

        HelperServer server(std::move(cfg));
        auto handler = std::make_shared<LambdaHelperHandler>(
            PrivilegedCommand::SensorBridgeManageService,
            [](const ValidatedCommand&) { return Result<std::string>::ok("{}"); });
        ASSERT_TRUE(server.registerHandler(handler).hasValue());

        HelperRunResult runRes;
        std::thread t([&]() { runRes = server.run(); });
        ASSERT_TRUE(listening.wait());

        NamedPipeClient client(env.makeClientConfig(pipeId));
        auto connRes = client.connect(std::chrono::milliseconds(2000));
        EXPECT_FALSE(connRes.hasValue());
        client.close();
        t.join();

        EXPECT_EQ(runRes.exitCode, HelperExitCode::SecurityViolation);
        EXPECT_EQ(runRes.stopReason, HelperStopReason::SecurityViolation);
        EXPECT_EQ(handler->callCount(), 0);
    }

    // Case B: Raw pre-handshake CommandRequest -> SecurityViolation, handler NEVER called
    {
        const auto env = HelperLoopbackEnv::create();
        const std::string pipeId = "40000002-0000-4000-8000-000000000002";
        ListeningLatch listening;
        auto cfg = env.makeHelperConfig(pipeId);
        cfg.onListening = [&](const std::string& name) { listening.signal(name); };

        HelperServer server(std::move(cfg));
        auto handler = std::make_shared<LambdaHelperHandler>(
            PrivilegedCommand::SensorBridgeManageService,
            [](const ValidatedCommand&) { return Result<std::string>::ok("{}"); });
        ASSERT_TRUE(server.registerHandler(handler).hasValue());

        HelperRunResult runRes;
        std::thread t([&]() { runRes = server.run(); });
        ASSERT_TRUE(listening.wait());

        HANDLE hRaw = openRawLoopbackClientPipe(listening.pipeName);
        ASSERT_NE(hRaw, INVALID_HANDLE_VALUE);
        CommandRequest fakeReq;
        fakeReq.sessionToken = "0123456789abcdef0123456789abcdef";
        fakeReq.requestId = 1u;
        fakeReq.nonce = "pre-auth-nonce";
        fakeReq.command = "sensor_bridge.manage_service";
        fakeReq.paramsJson = R"({"operation":"query"})";
        auto frame = lcc::ipc::encodeFrame(lcc::ipc::serializeCommandRequest(fakeReq).value()).value();
        EXPECT_TRUE(writeRawSync(hRaw, frame));
        (void)FlushFileBuffers(hRaw);
        (void)readRawFrameSync(hRaw);
        CloseHandle(hRaw);
        t.join();

        EXPECT_EQ(runRes.exitCode, HelperExitCode::SecurityViolation);
        EXPECT_EQ(runRes.stopReason, HelperStopReason::SecurityViolation);
        EXPECT_EQ(handler->callCount(), 0);
    }

    // Case C: Post-handshake oversized frame header -> fatal SecurityViolation & clean teardown
    {
        const auto env = HelperLoopbackEnv::create();
        const std::string pipeId = "40000003-0000-4000-8000-000000000003";
        ListeningLatch listening;
        auto cfg = env.makeHelperConfig(pipeId);
        cfg.onListening = [&](const std::string& name) { listening.signal(name); };

        HelperServer server(std::move(cfg));
        HelperRunResult runRes;
        std::thread t([&]() { runRes = server.run(); });
        ASSERT_TRUE(listening.wait());

        HANDLE hRaw = openRawLoopbackClientPipe(listening.pipeName);
        ASSERT_NE(hRaw, INVALID_HANDLE_VALUE);
        auto hello = lcc::ipc::encodeFrame(lcc::ipc::serializeHandshakeHello({}).value()).value();
        ASSERT_TRUE(writeRawSync(hRaw, hello));
        ASSERT_TRUE(readRawFrameSync(hRaw).hasValue());

        EXPECT_TRUE(writeRawSync(hRaw, lcc::ipc::encodeLengthPrefix(0xFFFFFFFFu)));
        (void)FlushFileBuffers(hRaw);
        (void)readRawFrameSync(hRaw);
        CloseHandle(hRaw);
        t.join();

        EXPECT_EQ(runRes.exitCode, HelperExitCode::SecurityViolation);
        EXPECT_EQ(runRes.stopReason, HelperStopReason::SecurityViolation);
    }
}

// ============================================================================
// 5. Monotonic Idle Timeout & Anti-Keepalive on Rejected Traffic
// ============================================================================

TEST(HelperServerTest, EnforcesIdleTimeoutAndDoesNotResetIdleClockOnRejectedCommands) {
    const auto env = HelperLoopbackEnv::create();

    // Case A: Silent authenticated client triggers clean IdleTimeout
    {
        const std::string pipeId = "50000001-0000-4000-8000-000000000001";
        ListeningLatch listening;
        auto cfg = env.makeHelperConfig(pipeId, std::chrono::milliseconds(160));
        cfg.onListening = [&](const std::string& name) { listening.signal(name); };

        HelperServer server(std::move(cfg));
        HelperRunResult runRes;
        std::thread t([&]() { runRes = server.run(); });
        ASSERT_TRUE(listening.wait());

        NamedPipeClient client(env.makeClientConfig(pipeId));
        ASSERT_TRUE(client.connect(std::chrono::milliseconds(3000)).hasValue());

        // Stay idle; server MUST exit cleanly on IdleTimeout without client closing first
        t.join();
        client.close();

        EXPECT_EQ(runRes.exitCode, HelperExitCode::Ok);
        EXPECT_EQ(runRes.stopReason, HelperStopReason::IdleTimeout);
        EXPECT_EQ(runRes.processedRequests, 0u);
    }

    // Case B: Repeated unknown/unauthorized commands MUST NOT reset idle deadline
    {
        const std::string pipeId = "50000002-0000-4000-8000-000000000002";
        ListeningLatch listening;
        auto cfg = env.makeHelperConfig(pipeId, std::chrono::milliseconds(220));
        cfg.onListening = [&](const std::string& name) { listening.signal(name); };

        HelperServer server(std::move(cfg));
        HelperRunResult runRes;
        std::thread t([&]() { runRes = server.run(); });
        ASSERT_TRUE(listening.wait());

        NamedPipeClient client(env.makeClientConfig(pipeId));
        ASSERT_TRUE(client.connect(std::chrono::milliseconds(3000)).hasValue());

        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 10; ++i) {
            auto r = client.sendRequest(
                R"({"command":"unknown.ping","params":{}})",
                std::chrono::milliseconds(400));
            if (!r.hasValue() && r.error().code != ErrorCode::IpcUnauthorizedCommand) {
                break; // Server tore down on idle timeout
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }

        t.join();
        const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count();
        client.close();

        EXPECT_EQ(runRes.exitCode, HelperExitCode::Ok);
        EXPECT_EQ(runRes.stopReason, HelperStopReason::IdleTimeout);
        EXPECT_EQ(runRes.processedRequests, 0u);
        EXPECT_LT(totalMs, 1000);
    }

    // Case C: Valid authenticated allowlisted requests DO reset the monotonic idle clock
    {
        const std::string pipeId = "50000003-0000-4000-8000-000000000003";
        ListeningLatch listening;
        auto cfg = env.makeHelperConfig(pipeId, std::chrono::milliseconds(180));
        cfg.onListening = [&](const std::string& name) { listening.signal(name); };

        HelperServer server(std::move(cfg));
        auto handler = std::make_shared<LambdaHelperHandler>(
            PrivilegedCommand::SensorBridgeManageService,
            [](const ValidatedCommand&) { return Result<std::string>::ok(R"({"ok":true})"); });
        ASSERT_TRUE(server.registerHandler(handler).hasValue());

        HelperRunResult runRes;
        std::thread t([&]() { runRes = server.run(); });
        ASSERT_TRUE(listening.wait());

        NamedPipeClient client(env.makeClientConfig(pipeId));
        ASSERT_TRUE(client.connect(std::chrono::milliseconds(3000)).hasValue());

        // Send 3 valid requests spaced 100 ms apart (total > 180 ms idle timeout): must stay alive!
        for (int i = 0; i < 3; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            auto r = client.executeCommand(
                PrivilegedCommand::SensorBridgeManageService,
                R"({"operation":"query"})",
                std::chrono::milliseconds(2000));
            ASSERT_TRUE(r.hasValue()) << "Valid request #" << i << " failed: " << r.error().message;
        }

        client.close();
        t.join();

        EXPECT_EQ(runRes.exitCode, HelperExitCode::Ok);
        EXPECT_EQ(runRes.stopReason, HelperStopReason::ClientDisconnected);
        EXPECT_EQ(runRes.processedRequests, 3u);
    }
}

// ============================================================================
// 6. Connect Timeout & Explicit Shutdown During Pending Overlapped I/O
// ============================================================================

TEST(HelperServerTest, HandlesConnectTimeoutAndExplicitShutdownCleanly) {
    const auto env = HelperLoopbackEnv::create();

    // Case A: Connect timeout when no client connects
    {
        const std::string pipeId = "60000001-0000-4000-8000-000000000001";
        auto cfg = env.makeHelperConfig(
            pipeId,
            std::chrono::milliseconds(5000),
            std::chrono::milliseconds(100));
        HelperServer server(std::move(cfg));
        const HelperRunResult runRes = server.run();

        EXPECT_EQ(runRes.exitCode, HelperExitCode::ConnectTimeout);
        EXPECT_EQ(runRes.stopReason, HelperStopReason::ConnectTimeout);
    }

    // Case B: Explicit shutdown while waiting in ConnectNamedPipe
    {
        const std::string pipeId = "60000002-0000-4000-8000-000000000002";
        ListeningLatch listening;
        auto cfg = env.makeHelperConfig(pipeId);
        cfg.onListening = [&](const std::string& name) { listening.signal(name); };

        HelperServer server(std::move(cfg));
        HelperRunResult runRes;
        std::thread t([&]() { runRes = server.run(); });
        ASSERT_TRUE(listening.wait());

        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        server.shutdown();
        t.join();

        EXPECT_EQ(runRes.exitCode, HelperExitCode::Ok);
        EXPECT_EQ(runRes.stopReason, HelperStopReason::ShutdownRequested);
        EXPECT_FALSE(server.isRunning());
    }

    // Case C: Explicit shutdown while authenticated and blocked waiting for requests
    {
        const std::string pipeId = "60000003-0000-4000-8000-000000000003";
        ListeningLatch listening;
        auto cfg = env.makeHelperConfig(pipeId, std::chrono::milliseconds(10000));
        cfg.onListening = [&](const std::string& name) { listening.signal(name); };

        HelperServer server(std::move(cfg));
        HelperRunResult runRes;
        std::thread t([&]() { runRes = server.run(); });
        ASSERT_TRUE(listening.wait());

        NamedPipeClient client(env.makeClientConfig(pipeId));
        ASSERT_TRUE(client.connect(std::chrono::milliseconds(3000)).hasValue());

        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        server.shutdown();
        t.join();
        client.close();

        EXPECT_EQ(runRes.exitCode, HelperExitCode::Ok);
        EXPECT_EQ(runRes.stopReason, HelperStopReason::ShutdownRequested);
        EXPECT_FALSE(server.isRunning());
    }
}

} // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
