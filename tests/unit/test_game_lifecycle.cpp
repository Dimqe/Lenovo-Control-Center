#include "EpicManifestParser.hpp"
#include "GameDetector.hpp"
#include "GameProfileLifecycle.hpp"
#include "HudOverlayWindow.hpp"
#include "PowerPlanWin32.hpp"
#include "ProcessWin32Adapter.hpp"
#include "SteamLibraryParser.hpp"
#include "WasapiAudioWin32.hpp"
#include "lcc/services/Database.hpp"
#include "lcc/services/SqliteAuditRepository.hpp"

#include <gtest/gtest.h>
#include <sqlite3.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace lcc::gaming::testing_ns {

namespace {

constexpr const char* kPlanBalanced = "{381b4222-f694-41f0-9685-ff5bb260df2e}";
constexpr const char* kPlanHighPerf = "{8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c}";
constexpr const char* kPlanUltimate = "{e9a42b02-d5df-448d-aa00-03f14749eb61}";
constexpr const char* kPlanPowerSaver = "{a1841308-3541-4fab-bc81-f71556f20b4a}";

struct ScopedTempDir {
    std::filesystem::path path;

    explicit ScopedTempDir(std::string_view tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("lcc_game_test_" + std::string(tag) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~ScopedTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void writeFileText(const std::filesystem::path& filePath, std::string_view text) {
    std::filesystem::create_directories(filePath.parent_path());
    std::ofstream ofs(filePath, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(ofs.is_open());
    ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
}

class FakePowerPlanAdapter final : public automation::IPowerPlanAdapter {
public:
    explicit FakePowerPlanAdapter(std::string initialGuid = kPlanBalanced)
        : activeGuid_(std::move(initialGuid)) {}

    Result<std::vector<automation::PowerPlanInfo>> listPowerPlans() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return Result<std::vector<automation::PowerPlanInfo>>::ok({
            {kPlanBalanced, "Balanced", activeGuid_ == kPlanBalanced},
            {kPlanHighPerf, "High Performance", activeGuid_ == kPlanHighPerf},
            {kPlanUltimate, "Ultimate Performance", activeGuid_ == kPlanUltimate},
            {kPlanPowerSaver, "Power Saver", activeGuid_ == kPlanPowerSaver},
        });
    }

    Result<std::string> activePowerPlanGuid() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return Result<std::string>::ok(activeGuid_);
    }

    Result<void> setActivePowerPlan(std::string_view guid) override {
        std::lock_guard<std::mutex> lock(mutex_);
        activeGuid_ = std::string(guid);
        ++setCallCount_;
        return Result<void>::ok();
    }

    void simulateManualChange(std::string guid) {
        std::lock_guard<std::mutex> lock(mutex_);
        activeGuid_ = std::move(guid);
    }

    std::string currentGuid() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return activeGuid_;
    }

    int setCallCount() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return setCallCount_;
    }

private:
    mutable std::mutex mutex_;
    std::string activeGuid_;
    int setCallCount_{0};
};

class FakeAudioAdapter final : public automation::IAudioAdapter {
public:
    FakeAudioAdapter(std::string deviceId, float initialVolume, bool initialMuted) {
        state_.deviceId = std::move(deviceId);
        state_.friendlyName = "Legion Speakers (WASAPI)";
        state_.volumeScalar = initialVolume;
        state_.muted = initialMuted;
        state_.isActive = true;
    }

    Result<std::vector<automation::AudioEndpointInfo>> listActiveEndpoints(
        automation::AudioDataFlow flow) const override {
        std::lock_guard<std::mutex> lock(mutex_);
        automation::AudioEndpointInfo info;
        info.deviceId = state_.deviceId;
        info.friendlyName = state_.friendlyName;
        info.flow = flow;
        info.isActive = true;
        info.isDefaultConsole = true;
        return Result<std::vector<automation::AudioEndpointInfo>>::ok({info});
    }

    Result<automation::AudioEndpointState> readEndpointState(
        std::string_view /*deviceId*/,
        automation::AudioDataFlow /*flow*/,
        automation::AudioEndpointRole /*role*/) const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return Result<automation::AudioEndpointState>::ok(state_);
    }

    Result<automation::AudioEndpointState> applyEndpointState(
        std::string_view /*deviceId*/,
        automation::AudioDataFlow /*flow*/,
        automation::AudioEndpointRole /*role*/,
        std::optional<float> targetVolumeScalar,
        std::optional<bool> targetMuted) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (targetVolumeScalar.has_value()) {
            state_.volumeScalar = *targetVolumeScalar;
        }
        if (targetMuted.has_value()) {
            state_.muted = *targetMuted;
        }
        ++applyCount_;
        return Result<automation::AudioEndpointState>::ok(state_);
    }

    Result<uint64_t> subscribeDeviceNotifications(
        automation::AudioDeviceNotificationCallback /*callback*/) override {
        return Result<uint64_t>::ok(1u);
    }

    void unsubscribeDeviceNotifications(uint64_t /*subscriptionId*/) override {}

    void simulateManualVolumeAndMute(float vol, bool muted) {
        std::lock_guard<std::mutex> lock(mutex_);
        state_.volumeScalar = vol;
        state_.muted = muted;
    }

    automation::AudioEndpointState currentState() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return state_;
    }

    int applyCount() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return applyCount_;
    }

private:
    mutable std::mutex mutex_;
    automation::AudioEndpointState state_;
    int applyCount_{0};
};

class FakeProcessAdapter final : public IProcessAdapter {
public:
    void setProcesses(std::vector<ProcessInfo> procs) {
        std::lock_guard<std::mutex> lock(mutex_);
        processes_ = std::move(procs);
    }

    Result<std::vector<ProcessInfo>> enumerateProcesses() override {
        std::lock_guard<std::mutex> lock(mutex_);
        return Result<std::vector<ProcessInfo>>::ok(processes_);
    }

    Result<void> terminateProcess(
        uint32_t /*pid*/,
        uint64_t /*creationTimeFileTime*/,
        bool /*gracefulFirst*/) override {
        return Result<void>::ok();
    }

    Result<void> setPriorityClass(
        uint32_t pid,
        uint64_t creationTimeFileTime,
        ProcessPriority priority) override {
        std::lock_guard<std::mutex> lock(mutex_);
        ++setPriorityCallCount_;
        for (auto& p : processes_) {
            if (p.pid == pid) {
                if (p.creationTimeFileTime != creationTimeFileTime) {
                    return Result<void>::err(Error{
                        .code = ErrorCode::StaleTarget,
                        .message = "PID creationTime mismatch (PID reuse detected).",
                        .win32Error = 0,
                        .context = "FakeProcessAdapter::setPriorityClass",
                    });
                }
                p.priority = priority;
                return Result<void>::ok();
            }
        }
        return Result<void>::err(Error{
            .code = ErrorCode::NotFound,
            .message = "Process not found.",
            .win32Error = 0,
            .context = "FakeProcessAdapter::setPriorityClass",
        });
    }

    std::optional<ProcessPriority> priorityOf(uint32_t pid) const {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& p : processes_) {
            if (p.pid == pid) {
                return p.priority;
            }
        }
        return std::nullopt;
    }

    int setPriorityCallCount() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return setPriorityCallCount_;
    }

private:
    mutable std::mutex mutex_;
    std::vector<ProcessInfo> processes_;
    int setPriorityCallCount_{0};
};

ProcessInfo makeProc(
    uint32_t pid,
    uint32_t parentPid,
    uint64_t creationTime,
    std::string name,
    std::string exePath,
    ProcessPriority priority = ProcessPriority::Normal) {
    ProcessInfo p;
    p.pid = pid;
    p.parentPid = parentPid;
    p.creationTimeFileTime = creationTime;
    p.name = std::move(name);
    p.executablePath = std::move(exePath);
    p.priority = priority;
    p.ownedByCurrentUser = true;
    p.isProtectedCritical = false;
    return p;
}

GamingProfileConfig makeProfile(
    std::string id,
    std::optional<std::string> powerPlan,
    std::optional<float> vol,
    std::optional<bool> muted,
    std::optional<ProcessPriority> prio,
    bool hudEnabled = false) {
    GamingProfileConfig cfg;
    cfg.profileId = std::move(id);
    cfg.name = cfg.profileId;
    cfg.powerPlanGuid = std::move(powerPlan);
    cfg.audioDeviceId = "{wasapi-speakers-1}";
    cfg.audioVolumeScalar = vol;
    cfg.audioMuted = muted;
    cfg.gameProcessPriority = prio;
    cfg.hud.enabled = hudEnabled;
    return cfg;
}

} // namespace

// ============================================================================
// 1. Steam VDF/ACF & Epic .item Manifest Parsers
// ============================================================================

TEST(SteamAndEpicParsersTest, ParsesModernAndLegacySteamLibrariesAndEpicManifests) {
    ScopedTempDir tmp("parsers");
    const auto steamRoot = tmp.path / "Steam";
    const auto secondLib = tmp.path / "D_SteamLib";
    const auto epicDir = tmp.path / "EpicManifests";
    const auto epicGameDir = tmp.path / "EpicGames" / "AlanWake2";

    auto escapePath = [](const std::filesystem::path& p) {
        const auto u8 = p.u8string();
        std::string s(reinterpret_cast<const char*>(u8.data()), u8.size());
        std::string out;
        for (char c : s) {
            if (c == '\\') {
                out += "\\\\";
            } else {
                out.push_back(c);
            }
        }
        return out;
    };

    const std::string vdf =
        "\"libraryfolders\"\n{\n"
        "  \"0\" { \"path\" \"" + escapePath(steamRoot) + "\" \"apps\" { \"1091500\" \"1234\" } }\n"
        "  \"1\" \"" + escapePath(secondLib) + "\"\n"
        "}\n";
    writeFileText(steamRoot / "steamapps" / "libraryfolders.vdf", vdf);

    writeFileText(
        steamRoot / "steamapps" / "appmanifest_1091500.acf",
        "\"AppState\"\n{\n"
        "  \"appid\" \"1091500\"\n"
        "  \"name\" \"Cyberpunk 2077\"\n"
        "  \"installdir\" \"Cyberpunk 2077\"\n"
        "}\n");
    // Steamworks Common Redist (228980) must be ignored
    writeFileText(
        steamRoot / "steamapps" / "appmanifest_228980.acf",
        "\"AppState\" { \"appid\" \"228980\" \"name\" \"Steamworks Common Redistributables\" \"installdir\" \"Steamworks Shared\" }\n");

    writeFileText(steamRoot / "steamapps" / "common" / "Cyberpunk 2077" / "bin" / "x64" / "Cyberpunk2077.exe", "MZ");
    writeFileText(steamRoot / "steamapps" / "common" / "Cyberpunk 2077" / "REDprelauncher.exe", "MZ");
    writeFileText(steamRoot / "steamapps" / "common" / "Cyberpunk 2077" / "CrashReporter.exe", "MZ");
    writeFileText(steamRoot / "steamapps" / "common" / "Cyberpunk 2077" / "unins000.exe", "MZ");
    writeFileText(steamRoot / "steamapps" / "common" / "Cyberpunk 2077" / "vc_redist.x64.exe", "MZ");

    writeFileText(
        secondLib / "steamapps" / "appmanifest_730.acf",
        "\"AppState\" { \"appid\" \"730\" \"name\" \"Counter-Strike 2\" \"installdir\" \"Counter-Strike Global Offensive\" }\n");
    writeFileText(
        secondLib / "steamapps" / "common" / "Counter-Strike Global Offensive" / "cs2.exe",
        "MZ");

    auto steamRes = SteamLibraryParser::discoverGames({steamRoot});
    ASSERT_TRUE(steamRes.hasValue()) << steamRes.error().message;
    ASSERT_EQ(steamRes.value().size(), 2u);
    EXPECT_EQ(steamRes.value()[0].id, "steam:730");
    EXPECT_EQ(steamRes.value()[1].id, "steam:1091500");
    // Excluded helper binaries must NOT appear in executablePaths
    for (const auto& exe : steamRes.value()[1].executablePaths) {
        EXPECT_EQ(exe.find("unins000"), std::string::npos);
        EXPECT_EQ(exe.find("vc_redist"), std::string::npos);
        EXPECT_EQ(exe.find("CrashReporter"), std::string::npos);
    }
    EXPECT_GE(steamRes.value()[1].executablePaths.size(), 2u);

    // Epic manifests: valid game + incomplete install (skip) + DLC without exe (skip)
    writeFileText(epicGameDir / "AlanWake2.exe", "MZ");
    writeFileText(
        epicDir / "valid.item",
        "{\n"
        "  \"AppName\": \"AlanWake2App\",\n"
        "  \"MainGameAppName\": \"AlanWake2App\",\n"
        "  \"DisplayName\": \"Alan Wake 2\",\n"
        "  \"InstallLocation\": \"" + escapePath(epicGameDir) + "\",\n"
        "  \"LaunchExecutable\": \"AlanWake2.exe\",\n"
        "  \"bIsIncompleteInstall\": false\n"
        "}\n");
    writeFileText(
        epicDir / "incomplete.item",
        "{\"AppName\":\"Inc\",\"DisplayName\":\"Incomplete\",\"InstallLocation\":\"C:\\\\Tmp\",\"bIsIncompleteInstall\":true}");
    writeFileText(
        epicDir / "dlc.item",
        "{\"AppName\":\"AlanWake2DLC\",\"MainGameAppName\":\"AlanWake2App\",\"DisplayName\":\"DLC\",\"InstallLocation\":\"C:\\\\Tmp\",\"LaunchExecutable\":\"\"}");

    auto epicRes = EpicManifestParser::discoverGames({epicDir});
    ASSERT_TRUE(epicRes.hasValue());
    ASSERT_EQ(epicRes.value().size(), 1u);
    EXPECT_EQ(epicRes.value()[0].id, "epic:AlanWake2App");
    EXPECT_EQ(epicRes.value()[0].source, GameSource::Epic);
    ASSERT_FALSE(epicRes.value()[0].executablePaths.empty());
}

// ============================================================================
// 2. GameDetector: Curated, Manual, Foreground, PID+CreationTime, 10s Grace Period & Callback Safety
// ============================================================================

TEST(GameDetectorTest, ChildProcessHandoffWithinTenSecondGracePeriodPreventsFalseExit) {
    auto procAdapter = std::make_shared<FakeProcessAdapter>();
    std::optional<uint32_t> fgPid = 1001u;
    auto fakeNow = std::chrono::steady_clock::time_point{std::chrono::seconds{1000}};
    int64_t fakeUtc = 1'750'000'000'000LL;

    GameDetectorConfig cfg;
    cfg.useDefaultLibraryRootsIfEmpty = false;
    cfg.enableCuratedSignatures = true;
    cfg.exitGracePeriod = std::chrono::seconds{10};

    GameDetector detector(
        procAdapter,
        cfg,
        [&]() { return fgPid; },
        [&]() { return fakeNow; },
        [&]() { return fakeUtc; });

    GameEntry manualGame;
    manualGame.id = "manual:mygame";
    manualGame.title = "My Launcher Game";
    manualGame.source = GameSource::Manual;
    manualGame.installDir = R"(C:\Games\MyGame)";
    manualGame.executablePaths = {R"(C:\Games\MyGame\Launcher.exe)", R"(C:\Games\MyGame\Bin\GameMain.exe)"};
    ASSERT_TRUE(detector.addManualGame(manualGame).hasValue());

    // Step 1: Launcher starts (PID 1001)
    procAdapter->setProcesses({
        makeProc(1001, 500, 10000, "Launcher.exe", R"(C:\Games\MyGame\Launcher.exe)")
    });
    auto ev1 = detector.pollOnce();
    ASSERT_TRUE(ev1.hasValue());
    ASSERT_EQ(ev1.value().size(), 1u);
    EXPECT_EQ(ev1.value()[0].type, GameSessionEventType::Started);
    EXPECT_EQ(ev1.value()[0].game.id, "manual:mygame");
    EXPECT_EQ(ev1.value()[0].rootPid, 1001u);
    EXPECT_EQ(detector.foregroundGameId(), std::optional<std::string>("manual:mygame"));

    // Step 2: Launcher exits; child has not spawned yet -> enters 10s grace period, NO Exited event!
    procAdapter->setProcesses({});
    fgPid.reset();
    fakeNow += std::chrono::seconds{1};
    auto ev2 = detector.pollOnce();
    ASSERT_TRUE(ev2.hasValue());
    EXPECT_TRUE(ev2.value().empty());
    ASSERT_EQ(detector.activeSessions().size(), 1u);
    EXPECT_TRUE(detector.activeSessions()[0].inExitGracePeriod);

    // Step 3: At +6s (< 10s grace), child binary spawns with parentPid == 1001 -> grace cancelled!
    fakeNow += std::chrono::seconds{5};
    fgPid = 2002u;
    procAdapter->setProcesses({
        makeProc(2002, 1001, 20000, "GameMain.exe", R"(C:\Games\MyGame\Bin\GameMain.exe)")
    });
    auto ev3 = detector.pollOnce();
    ASSERT_TRUE(ev3.hasValue());
    EXPECT_TRUE(ev3.value().empty()); // No duplicate Started, no false Exited!
    ASSERT_EQ(detector.activeSessions().size(), 1u);
    EXPECT_FALSE(detector.activeSessions()[0].inExitGracePeriod);
    EXPECT_EQ(detector.activeSessions()[0].rootPid, 2002u);
    EXPECT_EQ(detector.activeSessions()[0].rootCreationTimeFileTime, 20000u);

    // Step 4: Game exits; verify PID reuse with OLDER creationTime doesn't keep session alive!
    procAdapter->setProcesses({
        makeProc(3003, 2002, 5000, "unrelated.exe", R"(C:\Tools\unrelated.exe)") // older than rootCreationTime!
    });
    fgPid.reset();
    fakeNow += std::chrono::seconds{1};
    auto ev4 = detector.pollOnce();
    ASSERT_TRUE(ev4.hasValue());
    EXPECT_TRUE(ev4.value().empty()); // Still inside 10s grace period

    // Step 5: Advance past 10s grace period -> single Exited event emitted
    fakeNow += std::chrono::seconds{10};
    auto ev5 = detector.pollOnce();
    ASSERT_TRUE(ev5.hasValue());
    ASSERT_EQ(ev5.value().size(), 1u);
    EXPECT_EQ(ev5.value()[0].type, GameSessionEventType::Exited);
    EXPECT_EQ(ev5.value()[0].game.id, "manual:mygame");
    EXPECT_TRUE(detector.activeSessions().empty());
}

TEST(GameDetectorTest, CuratedSignatureAndReentrantStopWatchingDoNotDeadlock) {
    auto procAdapter = std::make_shared<FakeProcessAdapter>();
    procAdapter->setProcesses({
        makeProc(4400, 100, 99999, "cs2.exe", R"(D:\Steam\cs2.exe)")
    });

    GameDetectorConfig cfg;
    cfg.useDefaultLibraryRootsIfEmpty = false;
    cfg.enableCuratedSignatures = true;
    cfg.pollInterval = std::chrono::milliseconds{10};
    cfg.exitGracePeriod = std::chrono::milliseconds{0};

    GameDetector detector(procAdapter, cfg);

    std::atomic<int> callCount{0};
    auto startRes = detector.startWatching([&](const GameSessionEvent& ev) {
        if (ev.type == GameSessionEventType::Started && ev.game.id == "curated:cs2") {
            callCount.fetch_add(1, std::memory_order_acq_rel);
            // Re-entrant stopWatching() from inside callback MUST NOT deadlock!
            detector.stopWatching();
        }
    });
    ASSERT_TRUE(startRes.hasValue());

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{3};
    while (callCount.load(std::memory_order_acquire) == 0 &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    EXPECT_EQ(callCount.load(std::memory_order_acquire), 1);

    // Calling stopWatching() again externally is idempotent and ensures zero callbacks follow
    detector.stopWatching();
}

// ============================================================================
// 3. RS-09 Compliance Guard (No IPolicyConfig / No Default Audio Device Switch)
// ============================================================================

TEST(GameProfileLifecycleTest, RejectsRs09ForbiddenDefaultAudioDeviceFieldsAndRealtimePriority) {
    const auto bad1 = GameProfileLifecycle::parseProfileConfigJson(
        R"({"profileId":"p1","defaultAudioDevice":"{dev-1}","audioVolumeScalar":0.8})");
    ASSERT_FALSE(bad1.hasValue());
    EXPECT_EQ(bad1.error().code, ErrorCode::InvalidArgument);
    EXPECT_NE(bad1.error().message.find("RS-09"), std::string::npos);

    const auto bad2 = GameProfileLifecycle::parseProfileConfigJson(
        R"({"profileId":"p1","setDefaultDevice":true})");
    ASSERT_FALSE(bad2.hasValue());
    EXPECT_EQ(bad2.error().code, ErrorCode::InvalidArgument);

    const auto bad3 = GameProfileLifecycle::parseProfileConfigJson(
        R"({"profileId":"p1","gameProcessPriority":"realtime"})");
    ASSERT_FALSE(bad3.hasValue());
    EXPECT_EQ(bad3.error().code, ErrorCode::InvalidArgument);

    const auto okRes = GameProfileLifecycle::parseProfileConfigJson(
        R"({
            "profileId": "esports",
            "name": "Esports",
            "powerPlanGuid": "{8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c}",
            "audioVolumeScalar": 0.75,
            "audioMuted": false,
            "gameProcessPriority": "high",
            "hud": { "enabled": true, "opacity": 0.9 }
        })");
    ASSERT_TRUE(okRes.hasValue()) << okRes.error().message;
    EXPECT_EQ(okRes.value().profileId, "esports");
    ASSERT_TRUE(okRes.value().audioVolumeScalar.has_value());
    EXPECT_NEAR(*okRes.value().audioVolumeScalar, 0.75f, 1e-4f);
    EXPECT_EQ(okRes.value().gameProcessPriority, ProcessPriority::High);
}

// ============================================================================
// 4. All 6+ Recovery Scenarios (Normal Exit, Crash, Manual Deactivation,
//    Simultaneous/Conflicting Switch, Manual Override VerifyFirst, Clean Shutdown,
//    Stale Crash Recovery on Startup, Windows Reboot Mid-Game + Interrupted Sessions)
// ============================================================================

TEST(GameProfileLifecycleTest, Scenario1And2_NormalExitAndGameCrashWithPidReuseSafety) {
    ScopedTempDir tmp("scen12");
    const auto dbPath = tmp.path / "lcc.db";
    auto db = std::make_shared<Database>(dbPath);
    ASSERT_TRUE(db->open().hasValue());

    auto auditRepo = std::make_shared<SqliteAuditRepository>(db);
    auto store = std::make_shared<SqlitePreGameSnapshotStore>(dbPath);
    ASSERT_TRUE(store->open().hasValue());

    auto power = std::make_shared<FakePowerPlanAdapter>(kPlanBalanced);
    auto audio = std::make_shared<FakeAudioAdapter>("{wasapi-speakers-1}", 0.40f, false);
    auto procs = std::make_shared<FakeProcessAdapter>();

    bool hudVisible = false;
    int64_t fakeBoot = 1'700'000'000'000LL;
    int64_t fakeNow = 1'700'000'100'000LL;

    GameProfileLifecycleDependencies deps;
    deps.snapshotStore = store;
    deps.powerPlanAdapter = power;
    deps.audioAdapter = audio;
    deps.processAdapter = procs;
    deps.auditRepository = auditRepo;
    deps.onHudStateChanged = [&](bool enabled, const HudConfig&) { hudVisible = enabled; };
    deps.bootTimeUtcMsProvider = [&]() { return fakeBoot; };
    deps.utcClockMsProvider = [&]() { return fakeNow; };

    GameProfileLifecycle lifecycle(deps);
    ASSERT_TRUE(lifecycle.registerProfile(
        makeProfile("fps", kPlanHighPerf, 0.85f, false, ProcessPriority::High, true)).hasValue());

    // Scenario 1: Normal game start & exit
    procs->setProcesses({makeProc(5001, 100, 77777, "cs2.exe", R"(D:\Steam\cs2.exe)", ProcessPriority::Normal)});
    GameEntry cs2{"steam:730", "Counter-Strike 2", GameSource::Steam, R"(D:\Steam)", {R"(D:\Steam\cs2.exe)"}, "fps"};

    ASSERT_TRUE(lifecycle.onGameEvent(GameSessionEvent{cs2, GameSessionEventType::Started, 5001, 77777, fakeNow}).hasValue());
    EXPECT_TRUE(lifecycle.isProfileActive());
    EXPECT_TRUE(hudVisible);
    EXPECT_EQ(power->currentGuid(), kPlanHighPerf);
    EXPECT_NEAR(audio->currentState().volumeScalar, 0.85f, 1e-4f);
    EXPECT_EQ(procs->priorityOf(5001), ProcessPriority::High);

    // Snapshot is active in SQLite
    auto activeSnaps = store->findActiveSnapshots();
    ASSERT_TRUE(activeSnaps.hasValue());
    ASSERT_EQ(activeSnaps.value().size(), 1u);

    // Game exits normally (process gone)
    procs->setProcesses({});
    fakeNow += 60'000;
    ASSERT_TRUE(lifecycle.onGameEvent(GameSessionEvent{cs2, GameSessionEventType::Exited, 5001, 77777, fakeNow}).hasValue());
    EXPECT_FALSE(lifecycle.isProfileActive());
    EXPECT_FALSE(hudVisible);
    EXPECT_EQ(power->currentGuid(), kPlanBalanced);
    EXPECT_NEAR(audio->currentState().volumeScalar, 0.40f, 1e-4f);
    EXPECT_TRUE(lifecycle.lastRecoveryReport().powerPlanRestored);
    EXPECT_TRUE(lifecycle.lastRecoveryReport().audioRestored);
    EXPECT_EQ(lifecycle.lastRecoveryReport().processPrioritiesSkippedStaleOrDead, 1u);

    auto afterSnaps = store->findActiveSnapshots();
    ASSERT_TRUE(afterSnaps.hasValue());
    EXPECT_TRUE(afterSnaps.value().empty());

    // Scenario 2: Game crashes unexpectedly AND Windows reuses its PID (5002) with a different CreationTime
    procs->setProcesses({makeProc(5002, 100, 88888, "cs2.exe", R"(D:\Steam\cs2.exe)", ProcessPriority::Normal)});
    ASSERT_TRUE(lifecycle.onGameEvent(GameSessionEvent{cs2, GameSessionEventType::Started, 5002, 88888, fakeNow}).hasValue());
    EXPECT_EQ(procs->priorityOf(5002), ProcessPriority::High);

    // Crash + PID reuse by notepad.exe with creationTime 99999 (and AboveNormal priority)
    procs->setProcesses({makeProc(5002, 100, 99999, "notepad.exe", R"(C:\Windows\notepad.exe)", ProcessPriority::AboveNormal)});
    ASSERT_TRUE(lifecycle.onGameEvent(GameSessionEvent{cs2, GameSessionEventType::Exited, 5002, 88888, fakeNow + 5000}).hasValue());
    EXPECT_EQ(power->currentGuid(), kPlanBalanced);
    EXPECT_NEAR(audio->currentState().volumeScalar, 0.40f, 1e-4f);
    // Reused PID's priority MUST NOT be modified!
    EXPECT_EQ(procs->priorityOf(5002), ProcessPriority::AboveNormal);
    EXPECT_EQ(lifecycle.lastRecoveryReport().processPrioritiesSkippedStaleOrDead, 1u);
    EXPECT_EQ(lifecycle.lastRecoveryReport().processPrioritiesRestored, 0u);
}

TEST(GameProfileLifecycleTest, Scenario3_ManualProfileDeactivationWhileGameStillRunning) {
    ScopedTempDir tmp("scen3");
    auto store = std::make_shared<SqlitePreGameSnapshotStore>(tmp.path / "lcc.db");
    auto power = std::make_shared<FakePowerPlanAdapter>(kPlanBalanced);
    auto audio = std::make_shared<FakeAudioAdapter>("{wasapi-speakers-1}", 0.35f, false);
    auto procs = std::make_shared<FakeProcessAdapter>();
    bool hudVisible = false;

    GameProfileLifecycleDependencies deps;
    deps.snapshotStore = store;
    deps.powerPlanAdapter = power;
    deps.audioAdapter = audio;
    deps.processAdapter = procs;
    deps.onHudStateChanged = [&](bool enabled, const HudConfig&) { hudVisible = enabled; };

    GameProfileLifecycle lifecycle(deps);
    lifecycle.setDefaultProfile(makeProfile("default", kPlanHighPerf, 0.80f, false, ProcessPriority::AboveNormal, true));

    procs->setProcesses({makeProc(6100, 100, 11111, "game.exe", R"(C:\Games\game.exe)", ProcessPriority::Normal)});
    GameEntry game{"manual:g1", "Game 1", GameSource::Manual, R"(C:\Games)", {R"(C:\Games\game.exe)"}, ""};
    ASSERT_TRUE(lifecycle.onGameEvent(GameSessionEvent{game, GameSessionEventType::Started, 6100, 11111, 1000}).hasValue());
    EXPECT_EQ(procs->priorityOf(6100), ProcessPriority::AboveNormal);
    EXPECT_TRUE(hudVisible);

    // User manually deactivates profile while game is STILL RUNNING
    auto deactRes = lifecycle.deactivateActiveProfile();
    ASSERT_TRUE(deactRes.hasValue());
    EXPECT_FALSE(lifecycle.isProfileActive());
    EXPECT_FALSE(hudVisible);
    EXPECT_EQ(power->currentGuid(), kPlanBalanced);
    EXPECT_NEAR(audio->currentState().volumeScalar, 0.35f, 1e-4f);
    // Live running game process priority MUST be restored cleanly back to Normal!
    EXPECT_EQ(procs->priorityOf(6100), ProcessPriority::Normal);
    EXPECT_EQ(deactRes.value().processPrioritiesRestored, 1u);
}

TEST(GameProfileLifecycleTest, Scenario4_SimultaneousGamesRefCountedStackAndConflictingProfileSwitch) {
    ScopedTempDir tmp("scen4");
    auto store = std::make_shared<SqlitePreGameSnapshotStore>(tmp.path / "lcc.db");
    auto power = std::make_shared<FakePowerPlanAdapter>(kPlanBalanced);
    auto audio = std::make_shared<FakeAudioAdapter>("{wasapi-speakers-1}", 0.30f, false);
    auto procs = std::make_shared<FakeProcessAdapter>();

    GameProfileLifecycleDependencies deps;
    deps.snapshotStore = store;
    deps.powerPlanAdapter = power;
    deps.audioAdapter = audio;
    deps.processAdapter = procs;

    GameProfileLifecycle lifecycle(deps);
    ASSERT_TRUE(lifecycle.registerProfile(makeProfile("profA", kPlanHighPerf, 0.70f, false, ProcessPriority::AboveNormal)).hasValue());
    ASSERT_TRUE(lifecycle.registerProfile(makeProfile("profB", kPlanUltimate, 0.95f, false, ProcessPriority::High)).hasValue());
    const auto profC = makeProfile("profC", kPlanHighPerf, 0.60f, true, ProcessPriority::AboveNormal);

    procs->setProcesses({
        makeProc(7001, 100, 10001, "gameA.exe", R"(C:\Games\A\gameA.exe)", ProcessPriority::Normal),
        makeProc(7002, 100, 10002, "gameB.exe", R"(C:\Games\B\gameB.exe)", ProcessPriority::Normal),
    });

    GameEntry gameA{"g:a", "Game A", GameSource::Manual, R"(C:\Games\A)", {R"(C:\Games\A\gameA.exe)"}, "profA"};
    GameEntry gameB{"g:b", "Game B", GameSource::Manual, R"(C:\Games\B)", {R"(C:\Games\B\gameB.exe)"}, "profB"};

    // 0 -> 1 (Game A starts): captures desktop baseline Balanced + 0.30
    ASSERT_TRUE(lifecycle.onGameEvent(GameSessionEvent{gameA, GameSessionEventType::Started, 7001, 10001, 1000}).hasValue());
    EXPECT_EQ(lifecycle.activeGameCount(), 1u);
    EXPECT_EQ(power->currentGuid(), kPlanHighPerf);
    EXPECT_NEAR(audio->currentState().volumeScalar, 0.70f, 1e-4f);

    // 1 -> 2 (Game B starts concurrently): switches to profB WITHOUT overwriting captured desktop baseline!
    ASSERT_TRUE(lifecycle.onGameEvent(GameSessionEvent{gameB, GameSessionEventType::Started, 7002, 10002, 2000}).hasValue());
    EXPECT_EQ(lifecycle.activeGameCount(), 2u);
    EXPECT_EQ(power->currentGuid(), kPlanUltimate);
    EXPECT_NEAR(audio->currentState().volumeScalar, 0.95f, 1e-4f);
    EXPECT_EQ(procs->priorityOf(7002), ProcessPriority::High);

    // Explicit conflicting profile switch while active -> profC
    ASSERT_TRUE(lifecycle.switchActiveProfile(profC).hasValue());
    EXPECT_EQ(power->currentGuid(), kPlanHighPerf);
    EXPECT_NEAR(audio->currentState().volumeScalar, 0.60f, 1e-4f);
    EXPECT_TRUE(audio->currentState().muted);

    // 2 -> 1 (Game B exits): MUST NOT restore desktop yet; switches back to Game A's profA!
    ASSERT_TRUE(lifecycle.onGameEvent(GameSessionEvent{gameB, GameSessionEventType::Exited, 7002, 10002, 3000}).hasValue());
    EXPECT_EQ(lifecycle.activeGameCount(), 1u);
    EXPECT_TRUE(lifecycle.isProfileActive());
    EXPECT_EQ(power->currentGuid(), kPlanHighPerf);
    EXPECT_NEAR(audio->currentState().volumeScalar, 0.70f, 1e-4f);
    EXPECT_FALSE(audio->currentState().muted);

    // 1 -> 0 (Game A exits): NOW restores ORIGINAL desktop baseline Balanced + 0.30 unmuted!
    procs->setProcesses({});
    ASSERT_TRUE(lifecycle.onGameEvent(GameSessionEvent{gameA, GameSessionEventType::Exited, 7001, 10001, 4000}).hasValue());
    EXPECT_EQ(lifecycle.activeGameCount(), 0u);
    EXPECT_FALSE(lifecycle.isProfileActive());
    EXPECT_EQ(power->currentGuid(), kPlanBalanced);
    EXPECT_NEAR(audio->currentState().volumeScalar, 0.30f, 1e-4f);
    EXPECT_FALSE(audio->currentState().muted);
}

TEST(GameProfileLifecycleTest, Scenario5_ManualUserOverridesDuringGameplayAreNeverOverwritten) {
    ScopedTempDir tmp("scen5");
    auto store = std::make_shared<SqlitePreGameSnapshotStore>(tmp.path / "lcc.db");
    auto power = std::make_shared<FakePowerPlanAdapter>(kPlanBalanced);
    auto audio = std::make_shared<FakeAudioAdapter>("{wasapi-speakers-1}", 0.45f, false);

    GameProfileLifecycleDependencies deps;
    deps.snapshotStore = store;
    deps.powerPlanAdapter = power;
    deps.audioAdapter = audio;

    GameProfileLifecycle lifecycle(deps);
    lifecycle.setDefaultProfile(makeProfile("def", kPlanHighPerf, 0.85f, false, std::nullopt));

    GameEntry game{"g:override", "RPG", GameSource::Manual, R"(C:\Games\RPG)", {R"(C:\Games\RPG\rpg.exe)"}, ""};
    ASSERT_TRUE(lifecycle.onGameEvent(GameSessionEvent{game, GameSessionEventType::Started, 8001, 55555, 1000}).hasValue());
    EXPECT_EQ(power->currentGuid(), kPlanHighPerf);
    EXPECT_NEAR(audio->currentState().volumeScalar, 0.85f, 1e-4f);

    // User manually switches power plan to PowerSaver AND adjusts volume to 0.55 during gameplay
    power->simulateManualChange(kPlanPowerSaver);
    audio->simulateManualVolumeAndMute(0.55f, true);

    ASSERT_TRUE(lifecycle.onGameEvent(GameSessionEvent{game, GameSessionEventType::Exited, 8001, 55555, 5000}).hasValue());

    // VerifyFirst MUST preserve the user's manual choices!
    EXPECT_EQ(power->currentGuid(), kPlanPowerSaver);
    EXPECT_NEAR(audio->currentState().volumeScalar, 0.55f, 1e-4f);
    EXPECT_TRUE(audio->currentState().muted);
    EXPECT_TRUE(lifecycle.lastRecoveryReport().powerPlanSkippedManualOverride);
    EXPECT_TRUE(lifecycle.lastRecoveryReport().audioSkippedManualOverride);
    EXPECT_FALSE(lifecycle.lastRecoveryReport().powerPlanRestored);
    EXPECT_FALSE(lifecycle.lastRecoveryReport().audioRestored);
}

TEST(GameProfileLifecycleTest, Scenario6A_AppCleanShutdownRestoresAllSettingsIdempotently) {
    ScopedTempDir tmp("scen6a");
    auto store = std::make_shared<SqlitePreGameSnapshotStore>(tmp.path / "lcc.db");
    auto power = std::make_shared<FakePowerPlanAdapter>(kPlanBalanced);
    auto audio = std::make_shared<FakeAudioAdapter>("{wasapi-speakers-1}", 0.50f, false);
    auto procs = std::make_shared<FakeProcessAdapter>();
    bool hudVisible = false;

    GameProfileLifecycleDependencies deps;
    deps.snapshotStore = store;
    deps.powerPlanAdapter = power;
    deps.audioAdapter = audio;
    deps.processAdapter = procs;
    deps.onHudStateChanged = [&](bool enabled, const HudConfig&) { hudVisible = enabled; };

    GameProfileLifecycle lifecycle(deps);
    lifecycle.setDefaultProfile(makeProfile("def", kPlanHighPerf, 0.90f, false, ProcessPriority::High, true));

    procs->setProcesses({makeProc(8200, 100, 66666, "sim.exe", R"(C:\Games\sim.exe)", ProcessPriority::Normal)});
    GameEntry game{"g:sim", "Sim", GameSource::Manual, R"(C:\Games)", {R"(C:\Games\sim.exe)"}, ""};
    ASSERT_TRUE(lifecycle.onGameEvent(GameSessionEvent{game, GameSessionEventType::Started, 8200, 66666, 1000}).hasValue());
    EXPECT_TRUE(hudVisible);

    // Clean app shutdown while game is still running
    auto shutRes = lifecycle.shutdown();
    ASSERT_TRUE(shutRes.hasValue());
    EXPECT_TRUE(shutRes.value().recoveredAny);
    EXPECT_FALSE(lifecycle.isProfileActive());
    EXPECT_FALSE(hudVisible);
    EXPECT_EQ(power->currentGuid(), kPlanBalanced);
    EXPECT_NEAR(audio->currentState().volumeScalar, 0.50f, 1e-4f);
    EXPECT_EQ(procs->priorityOf(8200), ProcessPriority::Normal);

    // Second shutdown is a clean no-op
    auto shutRes2 = lifecycle.shutdown();
    ASSERT_TRUE(shutRes2.hasValue());
    EXPECT_FALSE(shutRes2.value().recoveredAny);
}

TEST(GameProfileLifecycleTest, Scenario6B_UiCrashRecoveryOnNextStartupClosesInterruptedSession) {
    ScopedTempDir tmp("scen6b");
    const auto dbPath = tmp.path / "lcc.db";

    // Create schema via real lcc::Database
    auto db = std::make_shared<Database>(dbPath);
    ASSERT_TRUE(db->open().hasValue());

    const int64_t bootTime = 1'700'000'000'000LL;
    int64_t utcTime = 1'700'000'500'000LL;

    auto power = std::make_shared<FakePowerPlanAdapter>(kPlanBalanced);
    auto audio = std::make_shared<FakeAudioAdapter>("{wasapi-speakers-1}", 0.42f, false);
    auto procs = std::make_shared<FakeProcessAdapter>();
    procs->setProcesses({makeProc(9001, 100, 44444, "eldenring.exe", R"(C:\Games\eldenring.exe)", ProcessPriority::Normal)});

    // Process 1: starts game, applies profile, then "crashes" without calling shutdown() or Exited!
    {
        auto store1 = std::make_shared<SqlitePreGameSnapshotStore>(dbPath);
        GameProfileLifecycleDependencies deps1;
        deps1.snapshotStore = store1;
        deps1.powerPlanAdapter = power;
        deps1.audioAdapter = audio;
        deps1.processAdapter = procs;
        deps1.bootTimeUtcMsProvider = [&]() { return bootTime; };
        deps1.utcClockMsProvider = [&]() { return utcTime; };

        GameProfileLifecycle lc1(deps1);
        lc1.setDefaultProfile(makeProfile("er", kPlanHighPerf, 0.88f, false, ProcessPriority::High));
        GameEntry er{"g:er", "Elden Ring", GameSource::Manual, R"(C:\Games)", {R"(C:\Games\eldenring.exe)"}, ""};
        ASSERT_TRUE(lc1.onGameEvent(GameSessionEvent{er, GameSessionEventType::Started, 9001, 44444, utcTime}).hasValue());
        // Simulate unclosed game_sessions row left behind by crash (Architecture Scenario 6)
        sqlite3* rawDb = nullptr;
        const auto u8 = dbPath.u8string();
        ASSERT_EQ(sqlite3_open(std::string(reinterpret_cast<const char*>(u8.data()), u8.size()).c_str(), &rawDb), SQLITE_OK);
        ASSERT_EQ(sqlite3_exec(
            rawDb,
            "INSERT INTO game_sessions (game_id, game_title, started_utc_ms, ended_utc_ms, duration_seconds, interrupted) "
            "VALUES ('g:er', 'Elden Ring', 1700000400000, NULL, 0, 0);",
            nullptr, nullptr, nullptr), SQLITE_OK);
        sqlite3_close(rawDb);
    }

    // Verify OS is still in gaming state after crash
    EXPECT_EQ(power->currentGuid(), kPlanHighPerf);
    EXPECT_NEAR(audio->currentState().volumeScalar, 0.88f, 1e-4f);
    EXPECT_EQ(procs->priorityOf(9001), ProcessPriority::High);

    // Process 2: restarts in SAME Windows boot (within jitter tolerance) -> recoverOnStartup()
    auto store2 = std::make_shared<SqlitePreGameSnapshotStore>(dbPath);
    auto auditRepo = std::make_shared<SqliteAuditRepository>(db);
    GameProfileLifecycleDependencies deps2;
    deps2.snapshotStore = store2;
    deps2.powerPlanAdapter = power;
    deps2.audioAdapter = audio;
    deps2.processAdapter = procs;
    deps2.auditRepository = auditRepo;
    deps2.bootTimeUtcMsProvider = [&]() { return bootTime + 250; }; // minor jitter, same boot
    deps2.utcClockMsProvider = [&]() { return utcTime + 10'000; };

    GameProfileLifecycle lc2(deps2);
    auto recRes = lc2.recoverOnStartup();
    ASSERT_TRUE(recRes.hasValue()) << recRes.error().message;
    EXPECT_TRUE(recRes.value().recoveredAny);
    EXPECT_FALSE(recRes.value().rebootDetected);
    EXPECT_EQ(recRes.value().finalSnapshotState, SnapshotSessionState::Restored);
    EXPECT_TRUE(recRes.value().powerPlanRestored);
    EXPECT_TRUE(recRes.value().audioRestored);
    EXPECT_EQ(recRes.value().processPrioritiesRestored, 1u);
    EXPECT_EQ(recRes.value().interruptedSessionsClosed, 1u);

    EXPECT_EQ(power->currentGuid(), kPlanBalanced);
    EXPECT_NEAR(audio->currentState().volumeScalar, 0.42f, 1e-4f);
    EXPECT_EQ(procs->priorityOf(9001), ProcessPriority::Normal);

    // Confirm game_sessions row is now closed with interrupted = 1
    sqlite3* rawDb = nullptr;
    const auto u8 = dbPath.u8string();
    ASSERT_EQ(sqlite3_open(std::string(reinterpret_cast<const char*>(u8.data()), u8.size()).c_str(), &rawDb), SQLITE_OK);
    sqlite3_stmt* stmt = nullptr;
    ASSERT_EQ(sqlite3_prepare_v2(rawDb, "SELECT ended_utc_ms, duration_seconds, interrupted FROM game_sessions;", -1, &stmt, nullptr), SQLITE_OK);
    ASSERT_EQ(sqlite3_step(stmt), SQLITE_ROW);
    EXPECT_EQ(sqlite3_column_int64(stmt, 0), utcTime);
    EXPECT_EQ(sqlite3_column_int64(stmt, 1), 100);
    EXPECT_EQ(sqlite3_column_int(stmt, 2), 1);
    sqlite3_finalize(stmt);
    sqlite3_close(rawDb);
}

TEST(GameProfileLifecycleTest, Scenario6C_WindowsRebootMidGameSkipsPidActionsAndMarksSystemReboot) {
    ScopedTempDir tmp("scen6c");
    const auto dbPath = tmp.path / "lcc.db";
    auto db = std::make_shared<Database>(dbPath);
    ASSERT_TRUE(db->open().hasValue());

    const int64_t bootTime1 = 1'700'000'000'000LL;
    const int64_t bootTime2 = 1'700'003'600'000LL; // 1 hour later -> reboot!

    auto power = std::make_shared<FakePowerPlanAdapter>(kPlanBalanced);
    auto audio = std::make_shared<FakeAudioAdapter>("{wasapi-speakers-1}", 0.50f, false);
    auto procs = std::make_shared<FakeProcessAdapter>();
    procs->setProcesses({makeProc(9500, 100, 12345, "game.exe", R"(C:\Games\game.exe)", ProcessPriority::Normal)});

    // Pre-reboot run activates gaming profile
    {
        auto store1 = std::make_shared<SqlitePreGameSnapshotStore>(dbPath);
        GameProfileLifecycleDependencies deps1;
        deps1.snapshotStore = store1;
        deps1.powerPlanAdapter = power;
        deps1.audioAdapter = audio;
        deps1.processAdapter = procs;
        deps1.bootTimeUtcMsProvider = [&]() { return bootTime1; };
        deps1.utcClockMsProvider = [&]() { return bootTime1 + 50'000; };

        GameProfileLifecycle lc1(deps1);
        lc1.setDefaultProfile(makeProfile("p", kPlanHighPerf, 0.80f, false, ProcessPriority::High));
        GameEntry g{"g:reboot", "Reboot Game", GameSource::Manual, R"(C:\Games)", {R"(C:\Games\game.exe)"}, ""};
        ASSERT_TRUE(lc1.onGameEvent(GameSessionEvent{g, GameSessionEventType::Started, 9500, 12345, bootTime1 + 50'000}).hasValue());
    }

    const int priorPrioCalls = procs->setPriorityCallCount();

    // Post-reboot startup: even if PID 9500 exists on the new boot, reboot recovery MUST skip all PID actions!
    auto store2 = std::make_shared<SqlitePreGameSnapshotStore>(dbPath);
    auto auditRepo = std::make_shared<SqliteAuditRepository>(db);
    GameProfileLifecycleDependencies deps2;
    deps2.snapshotStore = store2;
    deps2.powerPlanAdapter = power;
    deps2.audioAdapter = audio;
    deps2.processAdapter = procs;
    deps2.auditRepository = auditRepo;
    deps2.bootTimeUtcMsProvider = [&]() { return bootTime2; };
    deps2.utcClockMsProvider = [&]() { return bootTime2 + 15'000; };

    GameProfileLifecycle lc2(deps2);
    auto recRes = lc2.recoverOnStartup();
    ASSERT_TRUE(recRes.hasValue());
    EXPECT_TRUE(recRes.value().recoveredAny);
    EXPECT_TRUE(recRes.value().rebootDetected);
    EXPECT_EQ(recRes.value().finalSnapshotState, SnapshotSessionState::SystemReboot);
    EXPECT_TRUE(recRes.value().powerPlanRestored);
    EXPECT_TRUE(recRes.value().audioRestored);
    EXPECT_EQ(recRes.value().processPrioritiesSkippedReboot, 1u);
    EXPECT_EQ(recRes.value().processPrioritiesRestored, 0u);
    // ZERO additional setPriorityClass calls after reboot!
    EXPECT_EQ(procs->setPriorityCallCount(), priorPrioCalls);

    // Persistent settings ARE restored
    EXPECT_EQ(power->currentGuid(), kPlanBalanced);
    EXPECT_NEAR(audio->currentState().volumeScalar, 0.50f, 1e-4f);

    // AuditLog recorded SystemReboot status
    auto recentAudit = auditRepo->queryRecent(5, std::string_view("gaming"));
    ASSERT_TRUE(recentAudit.hasValue());
    ASSERT_FALSE(recentAudit.value().empty());
    EXPECT_EQ(recentAudit.value().front().resultStatus, AuditResult::SystemReboot);
}

// ============================================================================
// 5. End-to-End Integration: GameDetector -> GameProfileLifecycle + SQLite
// ============================================================================

TEST(GameLifecycleIntegrationTest, EndToEndDetectorToLifecycleWithLauncherHandoff) {
    ScopedTempDir tmp("e2e");
    auto store = std::make_shared<SqlitePreGameSnapshotStore>(tmp.path / "lcc.db");
    auto power = std::make_shared<FakePowerPlanAdapter>(kPlanBalanced);
    auto audio = std::make_shared<FakeAudioAdapter>("{wasapi-speakers-1}", 0.50f, false);
    auto procs = std::make_shared<FakeProcessAdapter>();

    auto fakeMono = std::chrono::steady_clock::time_point{std::chrono::seconds{500}};
    int64_t fakeUtc = 1'750'000'000'000LL;

    GameDetectorConfig detCfg;
    detCfg.useDefaultLibraryRootsIfEmpty = false;
    detCfg.enableCuratedSignatures = false;
    detCfg.exitGracePeriod = std::chrono::seconds{10};

    GameDetector detector(
        procs,
        detCfg,
        {},
        [&]() { return fakeMono; },
        [&]() { return fakeUtc; });

    GameEntry witcher{"steam:292030", "The Witcher 3", GameSource::Steam, R"(D:\Steam\Witcher3)",
                      {R"(D:\Steam\Witcher3\REDprelauncher.exe)", R"(D:\Steam\Witcher3\bin\x64\witcher3.exe)"}, "w3"};
    ASSERT_TRUE(detector.addManualGame(witcher).hasValue());

    GameProfileLifecycleDependencies deps;
    deps.snapshotStore = store;
    deps.powerPlanAdapter = power;
    deps.audioAdapter = audio;
    deps.processAdapter = procs;
    GameProfileLifecycle lifecycle(deps);
    ASSERT_TRUE(lifecycle.registerProfile(makeProfile("w3", kPlanHighPerf, 0.80f, false, ProcessPriority::AboveNormal)).hasValue());

    auto pumpDetector = [&]() {
        auto evRes = detector.pollOnce();
        ASSERT_TRUE(evRes.hasValue());
        for (const auto& ev : evRes.value()) {
            ASSERT_TRUE(lifecycle.onGameEvent(ev).hasValue());
        }
    };

    // Launcher starts -> profile activates
    procs->setProcesses({makeProc(1100, 100, 1000, "REDprelauncher.exe", R"(D:\Steam\Witcher3\REDprelauncher.exe)")});
    pumpDetector();
    EXPECT_TRUE(lifecycle.isProfileActive());
    EXPECT_EQ(power->currentGuid(), kPlanHighPerf);

    // Launcher exits; 3s later game binary starts -> profile stays active seamlessly!
    procs->setProcesses({});
    fakeMono += std::chrono::seconds{1};
    pumpDetector();
    EXPECT_TRUE(lifecycle.isProfileActive());

    procs->setProcesses({makeProc(1105, 1100, 2000, "witcher3.exe", R"(D:\Steam\Witcher3\bin\x64\witcher3.exe)")});
    fakeMono += std::chrono::seconds{3};
    pumpDetector();
    EXPECT_TRUE(lifecycle.isProfileActive());
    EXPECT_EQ(power->currentGuid(), kPlanHighPerf);

    // Game exits -> after 10s grace period, profile restores cleanly
    procs->setProcesses({});
    fakeMono += std::chrono::seconds{1};
    pumpDetector();
    EXPECT_TRUE(lifecycle.isProfileActive()); // still in grace period

    fakeMono += std::chrono::seconds{10};
    pumpDetector();
    EXPECT_FALSE(lifecycle.isProfileActive());
    EXPECT_EQ(power->currentGuid(), kPlanBalanced);
    EXPECT_NEAR(audio->currentState().volumeScalar, 0.50f, 1e-4f);
}

// ============================================================================
// 6. Anti-Cheat-Safe Borderless Click-Through Win32 HudOverlayWindow (2 Hz)
// ============================================================================

TEST(HudOverlayWindowTest, PlacementFormattingThrottleAndLiveClickThroughExStyles) {
    using lcc::platform::win32::HudOverlayWindow;
    using lcc::platform::win32::HudRect;

    const HudRect work{0, 0, 1920, 1040};
    EXPECT_EQ(HudOverlayWindow::computePlacement(work, 236, 100, HudPosition::TopLeft, 16), (HudRect{16, 16, 236, 100}));
    EXPECT_EQ(HudOverlayWindow::computePlacement(work, 236, 100, HudPosition::TopRight, 16), (HudRect{1668, 16, 236, 100}));
    EXPECT_EQ(HudOverlayWindow::computePlacement(work, 236, 100, HudPosition::BottomLeft, 16), (HudRect{16, 924, 236, 100}));
    EXPECT_EQ(HudOverlayWindow::computePlacement(work, 236, 100, HudPosition::BottomRight, 16), (HudRect{1668, 924, 236, 100}));

    // 2 Hz (500 ms) throttle check
    EXPECT_FALSE(HudOverlayWindow::shouldRepaintForInterval(1200, 1000, 500));
    EXPECT_FALSE(HudOverlayWindow::shouldRepaintForInterval(1499, 1000, 500));
    EXPECT_TRUE(HudOverlayWindow::shouldRepaintForInterval(1500, 1000, 500));

    HudConfig cfg;
    cfg.enabled = true;
    cfg.position = HudPosition::TopRight;
    cfg.opacity = 0.85;
    cfg.showCpu = true;
    cfg.showGpu = true;
    cfg.showRam = true;
    cfg.showFps = true;
    cfg.showSessionTimer = true;

    HudMetricsSnapshot snap;
    snap.cpuPercent = 34.5;
    snap.cpuTempC = 68.0;
    snap.cpuTempValid = true;
    snap.gpuPercent = 92.0;
    snap.gpuTempC = 71.0;
    snap.gpuTempValid = true;
    snap.gpuClockMhz = 2490;
    snap.ramUsedGb = 14.2;
    snap.fps = 144.0;
    snap.fpsValid = true;
    snap.sessionElapsedSeconds = 3665;

    const auto lines = HudOverlayWindow::formatHudLines(cfg, snap);
    ASSERT_EQ(lines.size(), 5u);
    EXPECT_NE(lines[0].find("CPU"), std::string::npos);
    EXPECT_NE(lines[1].find("2490 MHz"), std::string::npos);
    EXPECT_NE(lines[3].find("144"), std::string::npos);
    EXPECT_EQ(lines[4], "TIME 01:01:05");

    // Live Win32 HWND creation: click-through + no-focus-steal + 2 Hz throttle
    HudOverlayWindow hud;
    EXPECT_FALSE(hud.isVisible());

    auto showRes = hud.show(cfg);
    ASSERT_TRUE(showRes.hasValue()) << showRes.error().message;
    EXPECT_TRUE(hud.isVisible());
    ASSERT_NE(hud.nativeHandle(), 0u);

    const uint32_t exStyle = hud.currentExtendedStyle();
    EXPECT_EQ(exStyle & HudOverlayWindow::kRequiredExStyleMask, HudOverlayWindow::kRequiredExStyleMask)
        << "Overlay HWND must have WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED";

    auto* hwnd = reinterpret_cast<HWND>(hud.nativeHandle());
    EXPECT_NE(::GetForegroundWindow(), hwnd) << "HUD overlay MUST NOT steal foreground focus!";
    EXPECT_EQ(::SendMessageW(hwnd, WM_NCHITTEST, 0, 0), HTTRANSPARENT) << "HUD overlay MUST be click-through!";
    EXPECT_EQ(::SendMessageW(hwnd, WM_MOUSEACTIVATE, 0, 0), MA_NOACTIVATE) << "HUD overlay MUST return MA_NOACTIVATE!";

    const uint64_t paintsAfterShow = hud.repaintCount();
    // Immediate rapid updateMetrics() within <500ms must be throttled at 2 Hz
    hud.updateMetrics(snap);
    hud.updateMetrics(snap);
    EXPECT_EQ(hud.repaintCount(), paintsAfterShow);

    hud.hide();
    EXPECT_FALSE(hud.isVisible());
}

TEST(GameLifecycleIntegrationTest, RealWin32AdaptersWireCleanlyReadOnly) {
    ScopedTempDir tmp("live_wire");
    auto store = std::make_shared<SqlitePreGameSnapshotStore>(tmp.path / "lcc.db");

    GameProfileLifecycleDependencies deps;
    deps.snapshotStore = store;
    deps.powerPlanAdapter = std::make_shared<lcc::platform::win32::PowerPlanWin32>();
    deps.audioAdapter = std::make_shared<lcc::platform::win32::WasapiAudioWin32>();
    deps.processAdapter = std::make_shared<lcc::platform::win32::ProcessWin32Adapter>();
    deps.bootTimeUtcMsProvider = &lcc::platform::win32::HudOverlayWindow::queryWindowsBootTimeUtcMs;

    EXPECT_GT(lcc::platform::win32::HudOverlayWindow::queryWindowsBootTimeUtcMs(), 0);

    GameProfileLifecycle lifecycle(deps);
    auto rec = lifecycle.recoverOnStartup();
    ASSERT_TRUE(rec.hasValue()) << rec.error().message;
    EXPECT_FALSE(rec.value().recoveredAny);
}

} // namespace lcc::gaming::testing_ns

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
