#include "ProcessSnapshotService.hpp"
#include "ProcessWin32Adapter.hpp"
#include "ProtectedProcessGuard.hpp"
#include "TrustVerifierCache.hpp"
#include "handlers/ProcessControlHandler.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {

using namespace lcc;
using namespace lcc::processes;
using namespace lcc::platform::win32;
using namespace lcc::helper;

class MockProcessAdapter final : public IProcessAdapter {
public:
    std::vector<ProcessInfo> processes;
    int terminateCalls{0};
    int priorityCalls{0};
    ProcessPriority lastPriority{ProcessPriority::Normal};

    Result<std::vector<ProcessInfo>> enumerateProcesses() override {
        return Result<std::vector<ProcessInfo>>::ok(processes);
    }

    Result<void> terminateProcess(uint32_t, uint64_t, bool) override {
        ++terminateCalls;
        return Result<void>::ok();
    }

    Result<void> setPriorityClass(uint32_t, uint64_t, ProcessPriority priority) override {
        ++priorityCalls;
        lastPriority = priority;
        return Result<void>::ok();
    }
};

ProcessInfo makeProc(uint32_t pid, uint64_t ctime, std::string name, bool osCritical = false) {
    ProcessInfo p;
    p.pid = pid;
    p.creationTimeFileTime = ctime;
    p.name = std::move(name);
    p.isProtectedCritical = osCritical;
    p.ownedByCurrentUser = true;
    return p;
}

TEST(ProtectedProcessGuardTest, BlocksCriticalProcessesSelfPidAndCaseInsensitiveNames) {
    ProtectedProcessGuard guard(9999u);

    EXPECT_TRUE(guard.isProtectedByIdentity(0, "System Idle Process", false));
    EXPECT_TRUE(guard.isProtectedByIdentity(4, "System", false));
    EXPECT_TRUE(guard.isProtectedByIdentity(9999, "legion-ui.exe", false));
    EXPECT_TRUE(guard.isProtectedByIdentity(512, "LSASS.EXE", false));
    EXPECT_TRUE(guard.isProtectedByIdentity(600, "C:\\Windows\\System32\\csrss.exe", false));
    EXPECT_TRUE(guard.isProtectedByIdentity(1234, "custom.exe", true));
    EXPECT_FALSE(guard.isProtectedByIdentity(4242, "notepad.exe", false));

    // Additional custom rule via JSON
    ASSERT_TRUE(guard.loadRulesFromJson(R"({"protectedImageNames":["MyGuard.exe"],"protectedPids":[7777]})").hasValue());
    EXPECT_TRUE(guard.isProtectedByIdentity(5555, "myguard.exe", false));
    EXPECT_TRUE(guard.isProtectedByIdentity(7777, "anything.exe", false));
}

TEST(ProcessSnapshotServiceTest, EnforcesPidCreationTimeAndProtectedGuard) {
    auto adapter = std::make_shared<MockProcessAdapter>();
    adapter->processes = {
        makeProc(500, 10001ULL, "csrss.exe", true),
        makeProc(4242, 20002ULL, "notepad.exe", false),
    };

    ProtectedProcessGuard guard(9999u);
    ProcessSnapshotService svc(adapter, guard);

    // 1. Critical process blocked
    auto critRes = svc.terminateProcess(500, 10001ULL, true);
    ASSERT_FALSE(critRes.hasValue());
    EXPECT_EQ(critRes.error().code, ErrorCode::ProtectedTarget);
    EXPECT_EQ(adapter->terminateCalls, 0);

    // 2. PID reuse race (wrong CreationTime) blocked with StaleTarget
    auto staleRes = svc.terminateProcess(4242, 99999ULL, true);
    ASSERT_FALSE(staleRes.hasValue());
    EXPECT_EQ(staleRes.error().code, ErrorCode::StaleTarget);
    EXPECT_EQ(adapter->terminateCalls, 0);

    // 3. Valid (PID + CreationTime) succeeds
    auto okRes = svc.terminateProcess(4242, 20002ULL, true);
    ASSERT_TRUE(okRes.hasValue());
    EXPECT_EQ(adapter->terminateCalls, 1);

    // 4. Priority update on valid target succeeds
    auto prioRes = svc.setPriorityClass(4242, 20002ULL, ProcessPriority::BelowNormal);
    ASSERT_TRUE(prioRes.hasValue());
    EXPECT_EQ(adapter->priorityCalls, 1);
    EXPECT_EQ(adapter->lastPriority, ProcessPriority::BelowNormal);
}

TEST(ProcessControlHandlerTest, IndependentlyRevalidatesProtectedAndStaleTargetsOnHelperSide) {
    auto adapter = std::make_shared<MockProcessAdapter>();
    adapter->processes = {
        makeProc(500, 10001ULL, "lsass.exe", true),
        makeProc(4242, 20002ULL, "game.exe", false),
    };
    auto svc = std::make_shared<ProcessSnapshotService>(adapter, ProtectedProcessGuard{});

    ProcessControlHandler termHandler(PrivilegedCommand::ProcessTerminateElevated, svc);
    ProcessControlHandler prioHandler(PrivilegedCommand::ProcessSetPriorityElevated, svc);

    // Critical process blocked in helper
    lcc::ipc::ValidatedCommand critCmd{
        PrivilegedCommand::ProcessTerminateElevated,
        "process.terminate_elevated",
        lcc::ipc::ProcessTerminateElevatedParams{500, 10001ULL, true}};
    auto critRes = termHandler.execute(critCmd);
    ASSERT_FALSE(critRes.hasValue());
    EXPECT_EQ(critRes.error().code, ErrorCode::ProtectedTarget);

    // PID reuse race blocked in helper
    lcc::ipc::ValidatedCommand staleCmd{
        PrivilegedCommand::ProcessSetPriorityElevated,
        "process.set_priority_elevated",
        lcc::ipc::ProcessSetPriorityElevatedParams{4242, 55555ULL, lcc::ipc::AllowedProcessPriority::High}};
    auto staleRes = prioHandler.execute(staleCmd);
    ASSERT_FALSE(staleRes.hasValue());
    EXPECT_EQ(staleRes.error().code, ErrorCode::StaleTarget);

    // Valid elevated priority change succeeds
    lcc::ipc::ValidatedCommand okPrioCmd{
        PrivilegedCommand::ProcessSetPriorityElevated,
        "process.set_priority_elevated",
        lcc::ipc::ProcessSetPriorityElevatedParams{4242, 20002ULL, lcc::ipc::AllowedProcessPriority::High}};
    auto okRes = prioHandler.execute(okPrioCmd);
    ASSERT_TRUE(okRes.hasValue());
    EXPECT_EQ(adapter->priorityCalls, 1);
    EXPECT_EQ(adapter->lastPriority, ProcessPriority::High);
}

TEST(TrustVerifierCacheTest, CachesByPathAndLastWriteTimeAndStopsPromptly) {
    std::atomic<uint64_t> mtime{1000ULL};
    std::atomic<int> verifyCalls{0};

    TrustVerifierCache cache(
        [&mtime](const std::string&) { return mtime.load(); },
        [&verifyCalls](const std::string&) {
            ++verifyCalls;
            return TrustLookupResult{SignatureStatus::ValidTrusted, "Microsoft Corporation"};
        });

    // First lookup returns Unknown immediately and enqueues background check
    auto r1 = cache.lookupOrEnqueue("C:\\Windows\\notepad.exe");
    EXPECT_EQ(r1.status, SignatureStatus::Unknown);

    // Wait briefly for background worker
    for (int i = 0; i < 50 && verifyCalls.load() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ASSERT_EQ(verifyCalls.load(), 1);

    // Cached hit returns ValidTrusted without re-verifying
    auto r2 = cache.lookupOrEnqueue("C:\\Windows\\notepad.exe");
    EXPECT_EQ(r2.status, SignatureStatus::ValidTrusted);
    EXPECT_EQ(r2.publisher, "Microsoft Corporation");
    EXPECT_EQ(verifyCalls.load(), 1);

    // Changing lastWriteTime invalidates entry and triggers re-verification
    mtime.store(2000ULL);
    auto r3 = cache.lookupOrEnqueue("C:\\Windows\\notepad.exe");
    EXPECT_EQ(r3.status, SignatureStatus::Unknown);
    for (int i = 0; i < 50 && verifyCalls.load() < 2; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_EQ(verifyCalls.load(), 2);

    const auto t0 = std::chrono::steady_clock::now();
    cache.stop();
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    EXPECT_LT(elapsedMs, 100);
}

TEST(ProcessWin32AdapterTest, LiveSnapshotEnumeratesCurrentProcessFast) {
    ProcessWin32Adapter adapter{ProtectedProcessGuard{static_cast<uint32_t>(GetCurrentProcessId())}};
    const auto t0 = std::chrono::steady_clock::now();
    auto res = adapter.enumerateProcesses();
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();

    ASSERT_TRUE(res.hasValue()) << res.error().message;
    EXPECT_GT(res.value().size(), 10u);
    EXPECT_LT(elapsedMs, 500); // generous CI ceiling; typical local < 25 ms

    const uint32_t selfPid = static_cast<uint32_t>(GetCurrentProcessId());
    bool foundSelf = false;
    for (const auto& p : res.value()) {
        if (p.pid == selfPid) {
            foundSelf = true;
            EXPECT_GT(p.creationTimeFileTime, 0u);
            EXPECT_TRUE(p.ownedByCurrentUser);
            EXPECT_TRUE(p.isProtectedCritical); // self PID protected
            EXPECT_FALSE(p.executablePath.empty());
            break;
        }
    }
    EXPECT_TRUE(foundSelf);
}

} // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
