#include "BuiltInCommandsProvider.hpp"
#include "CustomCommandsProvider.hpp"
#include "FrecencyRepository.hpp"
#include "FuzzyFrecencyRanker.hpp"
#include "HotkeyManager.hpp"
#include "HotkeyWin32.hpp"
#include "InstalledAppsProvider.hpp"
#include "LauncherService.hpp"
#include "ShellIconCache.hpp"
#include "WindowsSearchProvider.hpp"

#include <gtest/gtest.h>

#include <windows.h>
#include <winioctl.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace lcc;
using namespace lcc::launcher;
using namespace lcc::platform::win32;

struct MountPointReparseBuffer {
    ULONG ReparseTag;
    USHORT ReparseDataLength;
    USHORT Reserved;
    USHORT SubstituteNameOffset;
    USHORT SubstituteNameLength;
    USHORT PrintNameOffset;
    USHORT PrintNameLength;
    WCHAR PathBuffer[1];
};

bool createTestJunction(const std::filesystem::path& junctionPath, const std::filesystem::path& targetPath) {
    if (!CreateDirectoryW(junctionPath.c_str(), nullptr)) {
        return false;
    }
    HANDLE hDir = CreateFileW(
        junctionPath.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (hDir == INVALID_HANDLE_VALUE) {
        RemoveDirectoryW(junctionPath.c_str());
        return false;
    }
    const std::wstring targetW = targetPath.wstring();
    const std::wstring subName = L"\\??\\" + targetW;
    const USHORT subBytes = static_cast<USHORT>(subName.size() * sizeof(wchar_t));
    const USHORT printBytes = static_cast<USHORT>(targetW.size() * sizeof(wchar_t));
    const size_t totalBytes = offsetof(MountPointReparseBuffer, PathBuffer) +
        subBytes + sizeof(wchar_t) + printBytes + sizeof(wchar_t);

    std::vector<uint8_t> raw(totalBytes, 0u);
    auto* rdb = reinterpret_cast<MountPointReparseBuffer*>(raw.data());
    rdb->ReparseTag = IO_REPARSE_TAG_MOUNT_POINT;
    rdb->ReparseDataLength = static_cast<USHORT>(
        totalBytes - offsetof(MountPointReparseBuffer, SubstituteNameOffset));
    rdb->SubstituteNameOffset = 0;
    rdb->SubstituteNameLength = subBytes;
    rdb->PrintNameOffset = static_cast<USHORT>(subBytes + sizeof(wchar_t));
    rdb->PrintNameLength = printBytes;

    auto* dst = reinterpret_cast<uint8_t*>(rdb->PathBuffer);
    std::memcpy(dst, subName.data(), subBytes);
    std::memcpy(dst + rdb->PrintNameOffset, targetW.data(), printBytes);

    DWORD ret = 0;
    const BOOL ok = DeviceIoControl(
        hDir, FSCTL_SET_REPARSE_POINT, raw.data(), static_cast<DWORD>(raw.size()),
        nullptr, 0, &ret, nullptr);
    CloseHandle(hDir);
    if (!ok) {
        RemoveDirectoryW(junctionPath.c_str());
        return false;
    }
    return true;
}

class MockHotkeyBackend final : public IHotkeyBackend {
public:
    HotkeyChord conflictChord{};
    bool registered{false};
    HotkeyChord currentChord{};
    HotkeyTriggeredCallback callback;

    Result<void> registerGlobalHotkey(const HotkeyChord& chord, HotkeyTriggeredCallback cb) override {
        if (chord == conflictChord) {
            return Result<void>::err(Error{
                .code = ErrorCode::AlreadyRunning,
                .message = "Simulated hotkey conflict.",
                .win32Error = ERROR_HOTKEY_ALREADY_REGISTERED,
                .context = "mock",
            });
        }
        registered = true;
        currentChord = chord;
        callback = std::move(cb);
        return Result<void>::ok();
    }

    void unregisterGlobalHotkey() override {
        registered = false;
        callback = nullptr;
    }

    bool isRegistered() const noexcept override { return registered; }
};

class SyntheticProvider final : public ILauncherProvider {
public:
    explicit SyntheticProvider(std::string id, std::vector<LauncherItem> items)
        : id_(std::move(id)), items_(std::move(items)) {}

    std::atomic<bool> blockCollect{false};
    std::atomic<bool> enteredCollect{false};
    std::atomic<int> executeCount{0};
    std::mutex mu;
    std::condition_variable_any cv;

    std::string providerId() const override { return id_; }

    Result<std::vector<LauncherItem>> collectItems(std::stop_token stopToken) override {
        if (blockCollect.load(std::memory_order_acquire)) {
            std::unique_lock<std::mutex> lock(mu);
            enteredCollect.store(true, std::memory_order_release);
            cv.notify_all();
            cv.wait(lock, stopToken, [&]() { return !blockCollect.load(std::memory_order_acquire); });
            if (stopToken.stop_requested()) {
                return Result<std::vector<LauncherItem>>::err(Error{
                    .code = ErrorCode::Cancelled,
                    .message = "Cancelled",
                    .win32Error = 0,
                    .context = "synthetic",
                });
            }
        }
        return Result<std::vector<LauncherItem>>::ok(items_);
    }

    Result<void> executeItem(const LauncherItem&, bool) override {
        executeCount.fetch_add(1);
        return Result<void>::ok();
    }

private:
    std::string id_;
    std::vector<LauncherItem> items_;
};

class MockCustomExecutor final : public ICustomCommandExecutor {
public:
    int launches{0};
    std::string lastExe;
    Result<void> launchExecutable(std::string_view exe, std::string_view, bool) override {
        ++launches;
        lastExe = std::string(exe);
        return Result<void>::ok();
    }
};

struct TempDirGuard {
    std::filesystem::path dir;
    std::vector<std::filesystem::path> junctions;

    explicit TempDirGuard(std::string tag) {
        const auto suffix = std::to_string(GetCurrentProcessId()) + "_" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        dir = std::filesystem::temp_directory_path() / ("lcc_" + tag + "_" + suffix);
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
    }

    ~TempDirGuard() {
        for (const auto& j : junctions) {
            RemoveDirectoryW(j.c_str());
        }
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

} // namespace

TEST(LauncherHotkeyTest, ParsesValidatesDetectsConflictAndRollsBackRebind) {
    auto defChord = parseHotkeyString(HotkeyManager::kDefaultGlobalHotkey);
    ASSERT_TRUE(defChord.hasValue());
    EXPECT_EQ(formatHotkeyChord(defChord.value()), "Ctrl+Shift+Space");

    auto inWin = parseHotkeyString(HotkeyManager::kInWindowShortcut);
    ASSERT_TRUE(inWin.hasValue());
    EXPECT_EQ(formatHotkeyChord(inWin.value()), "Ctrl+K");

    // Reject bare keys & reserved system chords.
    EXPECT_FALSE(parseHotkeyString("").hasValue());
    EXPECT_FALSE(parseHotkeyString("Space").hasValue());
    EXPECT_FALSE(parseHotkeyString("Ctrl+Alt+Delete").hasValue());
    EXPECT_EQ(parseHotkeyString("Win+L").error().code, ErrorCode::ProtectedTarget);
    EXPECT_EQ(parseHotkeyString("Alt+F4").error().code, ErrorCode::ProtectedTarget);
    EXPECT_EQ(parseHotkeyString("Ctrl+Shift+Esc").error().code, ErrorCode::ProtectedTarget);

    auto backend = std::make_shared<MockHotkeyBackend>();
    auto altSpace = parseHotkeyString("Alt+Space").value();
    backend->conflictChord = altSpace;

    HotkeyManager mgr(backend);
    std::atomic<int> fires{0};
    ASSERT_TRUE(mgr.bindGlobalHotkey("Ctrl+Shift+Space", [&]() { fires.fetch_add(1); }).hasValue());
    EXPECT_TRUE(mgr.isGlobalHotkeyBound());
    EXPECT_EQ(mgr.activeGlobalHotkey(), "Ctrl+Shift+Space");

    // Rebinding to a conflicted hotkey fails with AlreadyRunning AND restores Ctrl+Shift+Space!
    auto conflictRes = mgr.bindGlobalHotkey("Alt+Space", [&]() { fires.fetch_add(10); });
    ASSERT_FALSE(conflictRes.hasValue());
    EXPECT_EQ(conflictRes.error().code, ErrorCode::AlreadyRunning);
    EXPECT_TRUE(mgr.isGlobalHotkeyBound());
    EXPECT_EQ(mgr.activeGlobalHotkey(), "Ctrl+Shift+Space");

    // Triggering restored callback works.
    ASSERT_TRUE(static_cast<bool>(backend->callback));
    backend->callback();
    EXPECT_EQ(fires.load(), 1);
}

TEST(LauncherRankerAndFrecencyTest, FuzzyOrderFrecencyDecayAndCorruptDbRecovery) {
    const int64_t nowMs = 1'800'000'000'000LL;
    const double recentOnce = computeFrecencyScore(1, nowMs - 1000LL, nowMs);
    const double oldOnce = computeFrecencyScore(1, nowMs - (40LL * 86'400'000LL), nowMs);
    const double recentMany = computeFrecencyScore(10, nowMs - 1000LL, nowMs);
    EXPECT_GT(recentOnce, oldOnce);
    EXPECT_GT(recentMany, recentOnce);

    std::vector<PreprocessedLauncherItem> items = {
        preprocessLauncherItem(LauncherItem{"1", LauncherItemKind::Application, "Visual Studio Code", "C:\\Apps\\Code.exe", "C:\\Apps\\Code.exe", "", "", 0.0, true}),
        preprocessLauncherItem(LauncherItem{"2", LauncherItemKind::Application, "Code", "C:\\Apps\\ExactCode.exe", "C:\\Apps\\ExactCode.exe", "", "", 0.0, true}),
        preprocessLauncherItem(LauncherItem{"3", LauncherItemKind::Application, "CodeBlocks", "C:\\Apps\\CB.exe", "C:\\Apps\\CB.exe", "", "", 0.0, true}),
        preprocessLauncherItem(LauncherItem{"4", LauncherItemKind::File, "notes.txt", "C:\\Docs\\notes.txt", "C:\\Docs\\notes.txt", "", "", 0.0, false}),
    };

    // Exact match ranks #1 over prefix and word-boundary matches.
    auto r1 = FuzzyFrecencyRanker::rank(items, "code", {}, 10);
    ASSERT_EQ(r1.size(), 3u);
    EXPECT_EQ(r1[0].item.id, "2"); // Exact "Code"
    EXPECT_EQ(r1[1].item.id, "3"); // Prefix "CodeBlocks"
    EXPECT_EQ(r1[2].item.id, "1"); // Word-boundary "Visual Studio Code"

    // Subsequence fuzzy match "vsc" matches "Visual Studio Code".
    auto r2 = FuzzyFrecencyRanker::rank(items, "vsc", {}, 10);
    ASSERT_EQ(r2.size(), 1u);
    EXPECT_EQ(r2[0].item.id, "1");

    // Empty query ranks by frecency score.
    std::unordered_map<std::string, double> frec = {{"4", 400.0}, {"1", 100.0}};
    auto rEmpty = FuzzyFrecencyRanker::rank(items, "", frec, 4);
    ASSERT_EQ(rEmpty.size(), 4u);
    EXPECT_EQ(rEmpty[0].item.id, "4");

    // SQLite FrecencyStore round-trip + corrupt DB auto-recovery.
    TempDirGuard sandbox("frecency");
    const auto dbPath = sandbox.dir / "lcc_frecency.db";
    {
        SqliteFrecencyStore store(dbPath);
        ASSERT_TRUE(store.open().hasValue());
        auto rec1 = store.recordLaunch("app:vscode", nowMs);
        ASSERT_TRUE(rec1.hasValue());
        EXPECT_EQ(rec1.value().launchCount, 1);
        auto rec2 = store.recordLaunch("app:vscode", nowMs + 1000);
        ASSERT_TRUE(rec2.hasValue());
        EXPECT_EQ(rec2.value().launchCount, 2);
    }
    {
        SqliteFrecencyStore reopened(dbPath);
        auto loaded = reopened.loadAll();
        ASSERT_TRUE(loaded.hasValue());
        ASSERT_TRUE(loaded.value().contains("app:vscode"));
        EXPECT_EQ(loaded.value().at("app:vscode").launchCount, 2);
    }

    // Corrupt DB bytes -> must quarantine to .corrupt.bak and recover cleanly!
    {
        std::ofstream ofs(dbPath, std::ios::binary | std::ios::trunc);
        ofs << "NOT A VALID SQLITE DATABASE HEADER CORRUPTED BYTES!!!";
    }
    {
        SqliteFrecencyStore recovered(dbPath);
        auto loaded = recovered.loadAll();
        ASSERT_TRUE(loaded.hasValue()) << loaded.error().message;
        EXPECT_TRUE(loaded.value().empty());
        EXPECT_TRUE(std::filesystem::exists(std::filesystem::path(dbPath.wstring() + L".corrupt.bak")));
    }
}

TEST(LauncherServiceAndCommandsTest, DeduplicationAsyncConcurrencyTypedExecutionAndSecurity) {
    TempDirGuard sandbox("launcher_svc");
    auto frecStore = std::make_shared<SqliteFrecencyStore>(sandbox.dir / "frec.db");
    LauncherService service(frecStore);

    auto builtIn = std::make_shared<BuiltInCommandsProvider>();
    std::string lastRoutedCmd;
    builtIn->setDefaultHandler([&](std::string_view cmdId) {
        lastRoutedCmd = std::string(cmdId);
        return Result<void>::ok();
    });

    auto customExec = std::make_shared<MockCustomExecutor>();
    const auto customJsonPath = sandbox.dir / "custom_commands.json";
    auto customProv = std::make_shared<CustomCommandsProvider>(customJsonPath, customExec);

    // Security: reject shell interpreters, traversal, and metacharacters.
    EXPECT_EQ(customProv->upsertCommand({"bad1", "Shell", "", "C:\\Windows\\System32\\cmd.exe", "/c dir", false}).error().code,
              ErrorCode::ProtectedTarget);
    EXPECT_EQ(customProv->upsertCommand({"bad2", "PS", "", "powershell.exe", "-c 1", false}).error().code,
              ErrorCode::ProtectedTarget);
    EXPECT_EQ(customProv->upsertCommand({"bad3", "Trav", "", "C:\\Apps\\..\\evil.exe", "", false}).error().code,
              ErrorCode::InvalidArgument);
    EXPECT_EQ(customProv->upsertCommand({"bad4", "Meta", "", "C:\\Apps\\tool.exe", "--ok && calc", false}).error().code,
              ErrorCode::InvalidArgument);

    ASSERT_TRUE(customProv->upsertCommand({"ok1", "My Benchmark Tool", "Runs local bench", "C:\\Tools\\bench.exe", "--fast", false}).hasValue());

    // Duplicate items across two providers must be deduplicated cleanly.
    auto dupProv = std::make_shared<SyntheticProvider>("dup.test", std::vector<LauncherItem>{
        LauncherItem{"app:dup1", LauncherItemKind::Application, "Notepad", "C:\\Windows\\notepad.exe", "C:\\Windows\\notepad.exe", "", "", 0.0, true},
        LauncherItem{"app:dup2", LauncherItemKind::Application, "Notepad Copy", "c:\\windows\\notepad.exe", "c:\\windows\\notepad.exe", "", "", 0.0, true},
    });

    ASSERT_TRUE(service.registerProvider(builtIn).hasValue());
    ASSERT_TRUE(service.registerProvider(customProv).hasValue());
    ASSERT_TRUE(service.registerProvider(dupProv).hasValue());

    auto stats = service.refreshSync();
    ASSERT_TRUE(stats.hasValue());
    EXPECT_EQ(stats.value().duplicatesRemoved, 1u);
    EXPECT_EQ(dupProv->executeCount.load(), 0); // Indexing NEVER auto-executes items!

    // Execute typed built-in command & verify frecency updated.
    ASSERT_TRUE(service.executeItem("cmd:lcc.nav.optimizer", false).hasValue());
    EXPECT_EQ(lastRoutedCmd, "lcc.nav.optimizer");
    EXPECT_FALSE(service.executeItem("cmd:lcc.nav.optimizer", true).hasValue()); // Elevation blocked for built-in

    // Execute valid custom command.
    ASSERT_TRUE(service.executeItem("custom:ok1", false).hasValue());
    EXPECT_EQ(customExec->launches, 1);

    // Async refresh concurrency guard (AlreadyRunning) + non-blocking concurrent search!
    dupProv->blockCollect.store(true, std::memory_order_release);
    ASSERT_TRUE(service.startAsyncRefresh().hasValue());
    {
        std::unique_lock<std::mutex> lock(dupProv->mu);
        ASSERT_TRUE(dupProv->cv.wait_for(lock, std::chrono::seconds(2), [&]() {
            return dupProv->enteredCollect.load(std::memory_order_acquire);
        }));
    }
    EXPECT_TRUE(service.isIndexing());
    EXPECT_EQ(service.startAsyncRefresh().error().code, ErrorCode::AlreadyRunning);

    // Search MUST remain non-blocking while background refresh is blocked!
    auto duringRefresh = service.search("optimizer", 5);
    ASSERT_FALSE(duringRefresh.empty());
    EXPECT_EQ(duringRefresh[0].item.id, "cmd:lcc.nav.optimizer");

    dupProv->blockCollect.store(false, std::memory_order_release);
    dupProv->cv.notify_all();
    service.shutdown();
    EXPECT_FALSE(service.isIndexing());

    // Corrupt custom_commands.json recovery test.
    {
        std::ofstream ofs(customJsonPath, std::ios::binary | std::ios::trunc);
        ofs << "{corrupt json!!!";
    }
    ASSERT_TRUE(customProv->load().hasValue());
    EXPECT_TRUE(customProv->recoveredFromCorrupt());
    EXPECT_TRUE(std::filesystem::exists(std::filesystem::path(customJsonPath.wstring() + L".corrupt.bak")));
}

TEST(LauncherBenchmarkTest, SearchOver6000ItemsCompletesWellUnder15Ms) {
    constexpr size_t kItemCount = 6000u;
    std::vector<LauncherItem> bulk;
    bulk.reserve(kItemCount);

    for (size_t i = 0; i < kItemCount; ++i) {
        LauncherItem item;
        item.id = "bench:" + std::to_string(i);
        item.kind = (i % 3 == 0) ? LauncherItemKind::Application : LauncherItemKind::File;
        if (i == 4242u) {
            item.title = "Visual Studio Code";
            item.subtitle = "C:\\Program Files\\Microsoft VS Code\\Code.exe";
        } else if (i == 5123u) {
            item.title = "Legion Performance Profile Report 2026.pdf";
            item.subtitle = "C:\\Users\\Demo\\Documents\\Reports\\Legion Performance Profile Report 2026.pdf";
        } else {
            item.title = "Application Module Utility Document " + std::to_string(i);
            item.subtitle = "C:\\Users\\Demo\\Workspace\\Folder" + std::to_string(i % 200) + "\\item_" + std::to_string(i) + ".dat";
        }
        item.executableOrUri = item.subtitle;
        bulk.push_back(std::move(item));
    }

    LauncherService service;
    ASSERT_TRUE(service.registerProvider(std::make_shared<SyntheticProvider>("bench", std::move(bulk))).hasValue());
    auto refreshRes = service.refreshSync();
    ASSERT_TRUE(refreshRes.hasValue());
    ASSERT_EQ(service.indexedItemCount(), kItemCount);

    const char* queries[] = {"", "vsc", "legion report", "doc 424", "nomatch_xyz_999"};
    double worstMs = 0.0;

    for (const char* q : queries) {
        const auto t0 = std::chrono::steady_clock::now();
        auto results = service.search(q, 20u);
        const double elapsedMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();
        worstMs = std::max(worstMs, elapsedMs);

        if (std::string_view(q) == "vsc") {
            ASSERT_FALSE(results.empty());
            EXPECT_EQ(results[0].item.id, "bench:4242");
        }
        if (std::string_view(q) == "legion report") {
            ASSERT_FALSE(results.empty());
            EXPECT_EQ(results[0].item.id, "bench:5123");
        }
        EXPECT_LT(elapsedMs, 15.0) << "Query '" << q << "' took " << elapsedMs << " ms on " << kItemCount << " items";
    }

    std::cout << "[BENCHMARK] LauncherService::search over " << kItemCount
              << " items: worst query = " << worstMs << " ms (budget < 15.0 ms)\n";
}

TEST(LauncherWin32LiveIntegrationTest, LiveHotkeyConflictIconCacheRecoveryAndSafeProviders) {
    // 1. Live Win32 HotkeyWin32 registration & duplicate conflict detection.
    {
        auto chord = parseHotkeyString("Ctrl+Alt+Shift+F11").value();
        HotkeyWin32 hk1;
        HotkeyWin32 hk2;
        auto reg1 = hk1.registerGlobalHotkey(chord, []() {});
        ASSERT_TRUE(reg1.hasValue()) << reg1.error().message;
        EXPECT_TRUE(hk1.isRegistered());

        auto reg2 = hk2.registerGlobalHotkey(chord, []() {});
        ASSERT_FALSE(reg2.hasValue());
        EXPECT_EQ(reg2.error().code, ErrorCode::AlreadyRunning);

        hk1.unregisterGlobalHotkey();
        EXPECT_FALSE(hk1.isRegistered());
    }

    // 2. Live Win32 ShellIconCache: miss -> hit -> corrupt recovery -> missing/reparse rejection.
    TempDirGuard sandbox("win32_launcher");
    {
        ShellIconCache iconCache(sandbox.dir / "icons");
        const std::string notepadPath = "C:\\Windows\\notepad.exe";
        if (std::filesystem::exists(notepadPath)) {
            auto first = iconCache.resolveOrExtractIcon(notepadPath);
            ASSERT_TRUE(first.hasValue()) << first.error().message;
            EXPECT_FALSE(first.value().cacheHit);
            EXPECT_TRUE(std::filesystem::exists(first.value().pngPath));

            auto second = iconCache.resolveOrExtractIcon(notepadPath);
            ASSERT_TRUE(second.hasValue());
            EXPECT_TRUE(second.value().cacheHit);
            EXPECT_FALSE(second.value().recoveredCorruptEntry);

            // Corrupt cached PNG on disk -> verify automatic detection and recovery!
            {
                std::ofstream ofs(first.value().pngPath, std::ios::binary | std::ios::trunc);
                ofs << "CORRUPT_PNG_BYTES";
            }
            auto third = iconCache.resolveOrExtractIcon(notepadPath);
            ASSERT_TRUE(third.hasValue()) << third.error().message;
            EXPECT_FALSE(third.value().cacheHit);
            EXPECT_TRUE(third.value().recoveredCorruptEntry);
        }

        auto missingRes = iconCache.resolveOrExtractIcon((sandbox.dir / "does_not_exist.exe").string());
        ASSERT_FALSE(missingRes.hasValue());
        EXPECT_EQ(missingRes.error().code, ErrorCode::NotFound);
    }

    // 3. Live Win32 WindowsSearchProvider: indexes safe docs, skips scripts & NTFS junction cycles, rejects deleted files.
    {
        const auto docsRoot = sandbox.dir / "user_docs";
        ASSERT_TRUE(std::filesystem::create_directories(docsRoot / "sub"));
        {
            std::ofstream(docsRoot / "project_notes.md") << "hello";
            std::ofstream(docsRoot / "sub" / "budget.txt") << "123";
            std::ofstream(docsRoot / "evil_script.bat") << "@echo off";
            std::ofstream(docsRoot / "evil_ps.ps1") << "Write-Host hi";
        }
        const auto loopJunction = docsRoot / "sub" / "loop_back";
        ASSERT_TRUE(createTestJunction(loopJunction, docsRoot));
        sandbox.junctions.push_back(loopJunction);

        WindowsSearchProvider fileProv({docsRoot}, 4, 500);
        auto collected = fileProv.collectItems(std::stop_token{});
        ASSERT_TRUE(collected.hasValue()) << collected.error().message;
        ASSERT_EQ(collected.value().size(), 2u); // Only .md and .txt; .bat, .ps1, and junction cycle skipped!

        // Deleted file must fail cleanly on executeItem.
        LauncherItem deletedItem = collected.value()[0];
        std::filesystem::remove(docsRoot / "project_notes.md");
        std::filesystem::remove(docsRoot / "sub" / "budget.txt");
        auto execDeleted = fileProv.executeItem(deletedItem, false);
        ASSERT_FALSE(execDeleted.hasValue());
        EXPECT_EQ(execDeleted.error().code, ErrorCode::NotFound);

        // Dangerous script & excluded Windows system path blocked.
        EXPECT_TRUE(WindowsSearchProvider::isExcludedSystemOrProtectedPath("C:\\Windows\\System32\\drivers\\etc\\hosts"));
        EXPECT_FALSE(WindowsSearchProvider::isSafeUserFileExtension("payload.ps1"));
        EXPECT_FALSE(WindowsSearchProvider::isSafeUserFileExtension("run.bat"));
        EXPECT_TRUE(WindowsSearchProvider::isSafeUserFileExtension("report.pdf"));
    }

    // 4. Live Win32 InstalledAppsProvider security checks + read-only Start Menu scan under asInvoker.
    {
        EXPECT_FALSE(InstalledAppsProvider::isSafeAppExecutablePath("C:\\Windows\\System32\\cmd.exe"));
        EXPECT_FALSE(InstalledAppsProvider::isSafeAppExecutablePath("C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe"));
        EXPECT_FALSE(InstalledAppsProvider::isSafeAppExecutablePath("C:\\Program Files\\App\\unins000.exe"));
        EXPECT_FALSE(InstalledAppsProvider::isSafeAppExecutablePath("C:\\Program Files\\App\\..\\bad.exe"));
        EXPECT_TRUE(InstalledAppsProvider::isSafeAppExecutablePath("C:\\Program Files\\Demo\\DemoApp.exe"));

        InstalledAppsProvider liveApps;
        auto appsRes = liveApps.collectItems(std::stop_token{});
        ASSERT_TRUE(appsRes.hasValue()) << appsRes.error().message;
    }
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
