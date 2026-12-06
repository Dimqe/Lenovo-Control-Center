#include "AutomationActions.hpp"
#include "PowerShellJobRunner.hpp"
#include "ScriptApproval.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>

namespace {

using namespace lcc;
using namespace lcc::automation;
using namespace lcc::platform::win32;

bool isPidAlive(DWORD pid) {
    if (pid == 0) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!h) {
        return false;
    }
    DWORD exitCode = 0;
    const BOOL ok = GetExitCodeProcess(h, &exitCode);
    const bool alive = (ok != FALSE) && (exitCode == STILL_ACTIVE);
    CloseHandle(h);
    return alive;
}

bool waitForPidExit(DWORD pid, std::chrono::milliseconds maxWait) {
    if (pid == 0) return true;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!h) {
        return true; // Process already gone
    }
    const DWORD rc = WaitForSingleObject(h, static_cast<DWORD>(maxWait.count()));
    CloseHandle(h);
    return rc == WAIT_OBJECT_0;
}

DWORD extractChildPidFromChunk(std::string_view text) {
    constexpr std::string_view kMarker = "CHILD_PID=";
    const size_t pos = text.find(kMarker);
    if (pos == std::string_view::npos) {
        return 0;
    }
    const size_t start = pos + kMarker.size();
    size_t end = start;
    while (end < text.size() && text[end] >= '0' && text[end] <= '9') {
        ++end;
    }
    if (end == start) {
        return 0;
    }
    return static_cast<DWORD>(std::strtoul(std::string(text.substr(start, end - start)).c_str(), nullptr, 10));
}

} // namespace

TEST(PowerShellJobRunnerIntegrationTest, ResolvesExecutableAndStreamsUtf8Output) {
    auto exeRes = PowerShellJobRunner::resolvePowerShellExecutable(true);
    ASSERT_TRUE(exeRes.hasValue()) << exeRes.error().message;
    EXPECT_FALSE(exeRes.value().empty());

    auto runner = std::make_shared<PowerShellJobRunner>();
    std::mutex outMutex;
    std::string streamedStdout;
    std::string streamedStderr;

    ScriptRunRequest req;
    req.scriptContent =
        "Write-Output 'LCC_UTF8_OK: Привіт Windows 11'; "
        "[Console]::Error.WriteLine('LCC_STDERR_LINE')";
    req.timeoutMs = 15000u;
    req.preferPwsh = false; // Use guaranteed inbox Windows PowerShell 5.1 for deterministic CI
    req.onOutput = [&](ScriptOutputStream stream, std::string_view chunk) {
        std::lock_guard<std::mutex> lock(outMutex);
        if (stream == ScriptOutputStream::Stdout) {
            streamedStdout.append(chunk);
        } else {
            streamedStderr.append(chunk);
        }
    };

    auto res = runner->runScript(req, {});
    ASSERT_TRUE(res.hasValue()) << res.error().message;
    EXPECT_EQ(res.value().exitCode, 0);
    EXPECT_FALSE(res.value().timedOut);
    EXPECT_FALSE(res.value().cancelled);
    EXPECT_NE(res.value().stdoutText.find("LCC_UTF8_OK"), std::string::npos);
    EXPECT_NE(res.value().stdoutText.find("Привіт Windows 11"), std::string::npos);
    EXPECT_NE(streamedStdout.find("LCC_UTF8_OK"), std::string::npos);
    EXPECT_NE(streamedStderr.find("LCC_STDERR_LINE"), std::string::npos);
}

TEST(PowerShellJobRunnerIntegrationTest, PowerShellActionEnforcesSha256ApprovalEndToEnd) {
    auto runner = std::make_shared<PowerShellJobRunner>();
    PowerShellAction action(runner);

    ActionConfig cfg;
    cfg.actionId = "ps-live-1";
    cfg.actionType = "powershell";
    cfg.paramsJson = R"({"script":"Write-Output 'APPROVED_OK'","preferPwsh":false})";
    cfg.timeoutMs = 15000u;

    // 1. Unapproved script is rejected with AccessDenied
    auto unapproved = action.execute(cfg, {});
    ASSERT_FALSE(unapproved.hasValue());
    EXPECT_EQ(unapproved.error().code, ErrorCode::AccessDenied);

    // 2. Approve content -> executes cleanly
    approveActionContent(cfg);
    auto approved = action.execute(cfg, {});
    ASSERT_TRUE(approved.hasValue()) << approved.error().message;

    // 3. Edit script after approval -> rejected with AccessDenied
    cfg.paramsJson = R"({"script":"Write-Output 'TAMPERED'","preferPwsh":false})";
    auto tampered = action.execute(cfg, {});
    ASSERT_FALSE(tampered.hasValue());
    EXPECT_EQ(tampered.error().code, ErrorCode::AccessDenied);
}

TEST(PowerShellJobRunnerIntegrationTest, StopKillsEntireChildProcessTreeViaJobObject) {
    auto runner = std::make_shared<PowerShellJobRunner>();
    std::stop_source stopSource;
    std::atomic<DWORD> childPid{0};
    std::mutex accMutex;
    std::string accumulated;

    ScriptRunRequest req;
    req.scriptContent =
        "$p = Start-Process -FilePath \"$env:SystemRoot\\System32\\WindowsPowerShell\\v1.0\\powershell.exe\" "
        "-ArgumentList '-NoProfile','-NonInteractive','-Command','Start-Sleep -Seconds 60' -WindowStyle Hidden -PassThru; "
        "Write-Output (\"CHILD_PID=\" + $p.Id); "
        "[Console]::Out.Flush(); "
        "Start-Sleep -Seconds 60";
    req.timeoutMs = 30000u;
    req.preferPwsh = false;
    req.onOutput = [&](ScriptOutputStream stream, std::string_view chunk) {
        if (stream != ScriptOutputStream::Stdout) return;
        std::lock_guard<std::mutex> lock(accMutex);
        accumulated.append(chunk);
        if (childPid.load(std::memory_order_acquire) == 0) {
            const DWORD found = extractChildPidFromChunk(accumulated);
            if (found != 0) {
                childPid.store(found, std::memory_order_release);
            }
        }
    };

    std::jthread stopper([&]() {
        const auto waitStart = std::chrono::steady_clock::now();
        while (childPid.load(std::memory_order_acquire) == 0 &&
               std::chrono::steady_clock::now() - waitStart < std::chrono::seconds(15)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        // Small grace so child process is definitely active before Stop
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        stopSource.request_stop();
    });

    auto res = runner->runScript(req, stopSource.get_token());
    stopper.join();

    ASSERT_TRUE(res.hasValue()) << res.error().message;
    EXPECT_TRUE(res.value().cancelled);
    EXPECT_FALSE(res.value().timedOut);

    const DWORD spawnedPid = childPid.load(std::memory_order_acquire);
    ASSERT_NE(spawnedPid, 0u) << "Child process did not report PID. stdout=" << res.value().stdoutText;
    EXPECT_TRUE(waitForPidExit(spawnedPid, std::chrono::milliseconds(2000)))
        << "Descendant child process PID=" << spawnedPid << " survived Stop!";
    EXPECT_FALSE(isPidAlive(spawnedPid));
}

TEST(PowerShellJobRunnerIntegrationTest, TimeoutKillsEntireChildProcessTreeViaJobObject) {
    auto runner = std::make_shared<PowerShellJobRunner>();
    std::atomic<DWORD> childPid{0};
    std::mutex accMutex;
    std::string accumulated;

    ScriptRunRequest req;
    req.scriptContent =
        "$p = Start-Process -FilePath \"$env:SystemRoot\\System32\\WindowsPowerShell\\v1.0\\powershell.exe\" "
        "-ArgumentList '-NoProfile','-NonInteractive','-Command','Start-Sleep -Seconds 60' -WindowStyle Hidden -PassThru; "
        "Write-Output (\"CHILD_PID=\" + $p.Id); "
        "[Console]::Out.Flush(); "
        "Start-Sleep -Seconds 60";
    req.timeoutMs = 3500u; // Enough for PowerShell startup + child spawn, then triggers timeout kill
    req.preferPwsh = false;
    req.onOutput = [&](ScriptOutputStream stream, std::string_view chunk) {
        if (stream != ScriptOutputStream::Stdout) return;
        std::lock_guard<std::mutex> lock(accMutex);
        accumulated.append(chunk);
        if (childPid.load(std::memory_order_acquire) == 0) {
            const DWORD found = extractChildPidFromChunk(accumulated);
            if (found != 0) {
                childPid.store(found, std::memory_order_release);
            }
        }
    };

    auto res = runner->runScript(req, {});
    ASSERT_TRUE(res.hasValue()) << res.error().message;
    EXPECT_TRUE(res.value().timedOut);
    EXPECT_FALSE(res.value().cancelled);

    const DWORD spawnedPid = childPid.load(std::memory_order_acquire);
    ASSERT_NE(spawnedPid, 0u) << "Child process did not report PID. stdout=" << res.value().stdoutText;
    EXPECT_TRUE(waitForPidExit(spawnedPid, std::chrono::milliseconds(2000)))
        << "Descendant child process PID=" << spawnedPid << " survived Timeout!";
    EXPECT_FALSE(isPidAlive(spawnedPid));
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
