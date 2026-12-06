#include "GameProfileLifecycle.hpp"
#include "PresentMonProvider.hpp"
#include "PresentMonWin32Adapter.hpp"
#include "SessionStatsService.hpp"
#include "lcc/contracts/ITelemetryHub.hpp"
#include "lcc/services/Database.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace lcc::gaming::sessions_test {

namespace {

constexpr const char* kPlanBalanced = "{381b4222-f694-41f0-9685-ff5bb260df2e}";
constexpr const char* kPlanHighPerf = "{8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c}";

struct ScopedTempDir {
    std::filesystem::path path;

    explicit ScopedTempDir(std::string_view tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("lcc_sess_test_" + std::string(tag) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~ScopedTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

// ============================================================================
// Mock C ABI state for PresentMonWin32Adapter
// ============================================================================

struct MockPmRuntimeState {
    std::mutex mutex;
    platform::win32::PmStatus openStatus{platform::win32::PmStatus::Success};
    platform::win32::PmStatus startStatus{platform::win32::PmStatus::Success};
    platform::win32::PmStatus pollStatus{platform::win32::PmStatus::Success};
    int openCalls{0};
    int closeCalls{0};
    int startCalls{0};
    int stopCalls{0};
    int pollCalls{0};
    int unloadCalls{0};
    std::unordered_map<uint32_t, std::vector<platform::win32::PmFrameRecord>> queuedFrames;
    int dummyHandleToken{42};
};

MockPmRuntimeState* gMockPmState = nullptr;

platform::win32::PmStatus __cdecl mockPmOpenSession(platform::win32::PmSessionHandle* outHandle) {
    if (!gMockPmState) return platform::win32::PmStatus::Failure;
    std::lock_guard<std::mutex> lock(gMockPmState->mutex);
    ++gMockPmState->openCalls;
    if (gMockPmState->openStatus != platform::win32::PmStatus::Success) {
        return gMockPmState->openStatus;
    }
    if (outHandle) {
        *outHandle = &gMockPmState->dummyHandleToken;
    }
    return platform::win32::PmStatus::Success;
}

platform::win32::PmStatus __cdecl mockPmCloseSession(platform::win32::PmSessionHandle /*handle*/) {
    if (!gMockPmState) return platform::win32::PmStatus::Failure;
    std::lock_guard<std::mutex> lock(gMockPmState->mutex);
    ++gMockPmState->closeCalls;
    return platform::win32::PmStatus::Success;
}

platform::win32::PmStatus __cdecl mockPmStartTracking(
    platform::win32::PmSessionHandle /*handle*/,
    uint32_t /*pid*/) {
    if (!gMockPmState) return platform::win32::PmStatus::Failure;
    std::lock_guard<std::mutex> lock(gMockPmState->mutex);
    ++gMockPmState->startCalls;
    return gMockPmState->startStatus;
}

platform::win32::PmStatus __cdecl mockPmStopTracking(
    platform::win32::PmSessionHandle /*handle*/,
    uint32_t /*pid*/) {
    if (!gMockPmState) return platform::win32::PmStatus::Failure;
    std::lock_guard<std::mutex> lock(gMockPmState->mutex);
    ++gMockPmState->stopCalls;
    return platform::win32::PmStatus::Success;
}

platform::win32::PmStatus __cdecl mockPmPollFrames(
    platform::win32::PmSessionHandle /*handle*/,
    uint32_t pid,
    platform::win32::PmFrameRecord* outFrames,
    uint32_t maxFrames,
    uint32_t* outCount) {
    if (!gMockPmState) return platform::win32::PmStatus::Failure;
    std::lock_guard<std::mutex> lock(gMockPmState->mutex);
    ++gMockPmState->pollCalls;
    if (outCount) *outCount = 0u;
    if (gMockPmState->pollStatus != platform::win32::PmStatus::Success) {
        return gMockPmState->pollStatus;
    }
    auto it = gMockPmState->queuedFrames.find(pid);
    if (it == gMockPmState->queuedFrames.end() || it->second.empty()) {
        return platform::win32::PmStatus::NoData;
    }
    const uint32_t count = static_cast<uint32_t>(
        std::min<size_t>(it->second.size(), static_cast<size_t>(maxFrames)));
    for (uint32_t i = 0u; i < count; ++i) {
        outFrames[i] = it->second[i];
    }
    it->second.erase(it->second.begin(), it->second.begin() + static_cast<std::ptrdiff_t>(count));
    if (outCount) *outCount = count;
    return platform::win32::PmStatus::Success;
}

platform::win32::PresentMonApiTable makeMockApiTable() {
    platform::win32::PresentMonApiTable t;
    t.pmOpenSession = &mockPmOpenSession;
    t.pmCloseSession = &mockPmCloseSession;
    t.pmStartTrackingProcess = &mockPmStartTracking;
    t.pmStopTrackingProcess = &mockPmStopTracking;
    t.pmPollFrameMetrics = &mockPmPollFrames;
    return t;
}

class FakeTelemetryHub final : public ITelemetryHub {
public:
    void setSensor(std::string id, double value, SensorAvailability status = SensorAvailability::Available) {
        std::lock_guard<std::mutex> lock(mutex_);
        SensorSample s;
        s.sensorId = id;
        s.value = value;
        s.status = status;
        samples_[std::move(id)] = s;
    }

    void registerProvider(std::shared_ptr<ISensorProvider> /*provider*/) override {}
    std::vector<SensorDescriptor> listSensors() const override { return {}; }

    std::optional<SensorSample> latest(std::string_view sensorId) const override {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = samples_.find(std::string(sensorId));
        if (it == samples_.end()) {
            return std::nullopt;
        }
        return it->second;
    }

    std::vector<SensorSample> history(std::string_view /*sensorId*/, size_t /*maxSamples*/) const override {
        return {};
    }

    std::vector<ProviderHealth> providerHealth() const override { return {}; }
    uint64_t subscribe(std::function<void(const std::vector<SensorSample>&)> /*cb*/) override { return 0u; }
    void unsubscribe(uint64_t /*subscriptionId*/) override {}

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::string, SensorSample> samples_;
};

class SimplePowerPlanAdapter final : public automation::IPowerPlanAdapter {
public:
    std::string activeGuid{kPlanBalanced};

    Result<std::vector<automation::PowerPlanInfo>> listPowerPlans() const override {
        return Result<std::vector<automation::PowerPlanInfo>>::ok({});
    }
    Result<std::string> activePowerPlanGuid() const override {
        return Result<std::string>::ok(activeGuid);
    }
    Result<void> setActivePowerPlan(std::string_view guid) override {
        activeGuid = std::string(guid);
        return Result<void>::ok();
    }
};

} // namespace

// ============================================================================
// 1. PresentMonWin32Adapter & PresentMonProvider C ABI Scenarios (RS-02)
// ============================================================================

TEST(PresentMonAdapterTest, DegradesCleanlyOnMissingDllServiceStoppedAndAccessDenied) {
    // 1A. Missing PresentMonAPI2.dll
    {
        platform::win32::PresentMonEnvironmentHooks hooks;
        hooks.loadApiTable = []() -> std::optional<platform::win32::PresentMonApiTable> { return std::nullopt; };
        hooks.checkServiceRunning = []() { return true; };
        hooks.checkPerfLogUsersPrivilege = []() { return true; };

        auto adapter = std::make_shared<platform::win32::PresentMonWin32Adapter>(hooks);
        PresentMonProvider provider(adapter);

        const auto st = provider.status();
        EXPECT_EQ(st.availability, PresentMonAvailability::DllMissing);
        EXPECT_FALSE(st.dllLoaded);
        EXPECT_FALSE(provider.isAvailable());
        EXPECT_FALSE(provider.beginTrackingPid(1234u));
        EXPECT_TRUE(provider.pollFrames(1234u).empty());
    }

    // 1B. PresentMon service not running
    {
        MockPmRuntimeState state;
        gMockPmState = &state;
        platform::win32::PresentMonEnvironmentHooks hooks;
        hooks.loadApiTable = []() { return std::make_optional(makeMockApiTable()); };
        hooks.checkServiceRunning = []() { return false; };
        hooks.checkPerfLogUsersPrivilege = []() { return true; };

        auto adapter = std::make_shared<platform::win32::PresentMonWin32Adapter>(hooks);
        PresentMonProvider provider(adapter);

        const auto st = provider.status();
        EXPECT_EQ(st.availability, PresentMonAvailability::ServiceNotRunning);
        EXPECT_TRUE(st.dllLoaded);
        EXPECT_FALSE(st.serviceRunning);
        EXPECT_FALSE(provider.beginTrackingPid(1234u));
        EXPECT_EQ(state.openCalls, 0);
        gMockPmState = nullptr;
    }

    // 1C. Missing Performance Log Users (S-1-5-32-559) permission -> AccessDenied
    {
        MockPmRuntimeState state;
        gMockPmState = &state;
        platform::win32::PresentMonEnvironmentHooks hooks;
        hooks.loadApiTable = []() { return std::make_optional(makeMockApiTable()); };
        hooks.checkServiceRunning = []() { return true; };
        hooks.checkPerfLogUsersPrivilege = []() { return false; };

        auto adapter = std::make_shared<platform::win32::PresentMonWin32Adapter>(hooks);
        PresentMonProvider provider(adapter);

        const auto st = provider.status();
        EXPECT_EQ(st.availability, PresentMonAvailability::AccessDenied);
        EXPECT_FALSE(st.hasPerfLogUsersPrivilege);
        EXPECT_FALSE(provider.beginTrackingPid(1234u));
        EXPECT_EQ(state.openCalls, 0);
        gMockPmState = nullptr;
    }

    // 1D. C ABI pmOpenSession returns InsufficientPrivileges dynamically
    {
        MockPmRuntimeState state;
        state.openStatus = platform::win32::PmStatus::InsufficientPrivileges;
        gMockPmState = &state;

        platform::win32::PresentMonEnvironmentHooks hooks;
        hooks.loadApiTable = []() { return std::make_optional(makeMockApiTable()); };
        hooks.checkServiceRunning = []() { return true; };
        hooks.checkPerfLogUsersPrivilege = []() { return true; };

        auto adapter = std::make_shared<platform::win32::PresentMonWin32Adapter>(hooks);
        auto res = adapter->startTrackingProcess(4567u);
        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, ErrorCode::AccessDenied);
        EXPECT_EQ(state.openCalls, 1);
        gMockPmState = nullptr;
    }
}

TEST(PresentMonAdapterTest, StreamsValidFpsAndFrametimeAndShutsDownCleanly) {
    MockPmRuntimeState state;
    gMockPmState = &state;

    platform::win32::PmFrameRecord f1{};
    f1.frametimeMs = 8.0; // 125 FPS derived
    f1.cpuBusyMs = 4.2;
    f1.gpuBusyMs = 7.1;
    f1.utcTimestampMs = 1'750'000'001'000LL;

    platform::win32::PmFrameRecord f2{};
    f2.fps = 100.0; // 10.0 ms frametime derived
    f2.utcTimestampMs = 1'750'000'002'000LL;

    state.queuedFrames[8888u] = {f1, f2};

    platform::win32::PresentMonEnvironmentHooks hooks;
    hooks.loadApiTable = []() { return std::make_optional(makeMockApiTable()); };
    hooks.checkServiceRunning = []() { return true; };
    hooks.checkPerfLogUsersPrivilege = []() { return true; };
    hooks.unloadApiTable = [&]() { ++state.unloadCalls; };

    auto adapter = std::make_shared<platform::win32::PresentMonWin32Adapter>(hooks);
    PresentMonProvider provider(adapter);

    ASSERT_TRUE(provider.isAvailable());
    ASSERT_TRUE(provider.beginTrackingPid(8888u));
    EXPECT_EQ(state.openCalls, 1);
    EXPECT_EQ(state.startCalls, 1);

    const auto frames = provider.pollFrames(8888u);
    ASSERT_EQ(frames.size(), 2u);
    EXPECT_TRUE(frames[0].valid);
    EXPECT_NEAR(frames[0].frametimeMs, 8.0, 1e-4);
    EXPECT_NEAR(frames[0].fps, 125.0, 1e-4);
    EXPECT_NEAR(frames[1].frametimeMs, 10.0, 1e-4);
    EXPECT_NEAR(frames[1].fps, 100.0, 1e-4);

    // Subsequent poll with no frames returns empty cleanly (PmStatus::NoData)
    EXPECT_TRUE(provider.pollFrames(8888u).empty());

    // Clean shutdown stops PID, closes session, and unloads API table
    provider.shutdown();
    EXPECT_EQ(state.stopCalls, 1);
    EXPECT_EQ(state.closeCalls, 1);
    EXPECT_EQ(state.unloadCalls, 1);

    // Idempotent second shutdown does not double-close session
    provider.shutdown();
    EXPECT_EQ(state.closeCalls, 1);
    gMockPmState = nullptr;
}

// ============================================================================
// 2. FPS / 1% Low FPS / Avg & 99th Percentile Frametime Calculations
// ============================================================================

TEST(GameSessionAnalyticsTest, ComputesExactFpsOnePercentLowAndP99Frametime) {
    // Empty / invalid input -> NaN
    const auto emptyStats = GameSessionAnalytics::computeFramePercentiles({});
    EXPECT_FALSE(emptyStats.valid);
    EXPECT_TRUE(std::isnan(emptyStats.avgFps));
    EXPECT_TRUE(std::isnan(emptyStats.onePercentLowFps));
    EXPECT_TRUE(std::isnan(emptyStats.avgFrametimeMs));
    EXPECT_TRUE(std::isnan(emptyStats.p99FrametimeMs));

    // 99 frames at 10.0 ms (100 FPS) + 1 stutter spike at 50.0 ms (20 FPS)
    std::vector<double> frametimes(99u, 10.0);
    frametimes.push_back(50.0);
    // Include invalid values that must be filtered cleanly
    frametimes.push_back(-5.0);
    frametimes.push_back(std::numeric_limits<double>::quiet_NaN());

    const auto stats = GameSessionAnalytics::computeFramePercentiles(frametimes);
    ASSERT_TRUE(stats.valid);
    EXPECT_EQ(stats.frameCount, 100u);
    EXPECT_NEAR(stats.avgFrametimeMs, 10.4, 1e-4);
    EXPECT_NEAR(stats.avgFps, 1000.0 / 10.4, 1e-4);
    EXPECT_NEAR(stats.p99FrametimeMs, 50.0, 1e-4);
    EXPECT_NEAR(stats.onePercentLowFps, 20.0, 1e-4);
}

// ============================================================================
// 3. SQLite Persistence & Per-Game / Global Aggregations
// ============================================================================

TEST(GameSessionAnalyticsTest, PersistsSessionsAndComputesPerGameAndGlobalSummaries) {
    ScopedTempDir tmp("analytics_agg");
    const auto dbPath = tmp.path / "lcc.db";
    auto db = std::make_shared<Database>(dbPath);
    ASSERT_TRUE(db->open().hasValue());

    auto repo = std::make_shared<SqliteGameSessionRepository>(dbPath);
    ASSERT_TRUE(repo->open().hasValue());

    int64_t fakeUtc = 1'750'000'000'000LL;
    GameSessionAnalytics analytics(repo, nullptr, [&]() { return fakeUtc; });

    GameEntry cs2{"steam:730", "Counter-Strike 2", GameSource::Steam, R"(D:\Steam\cs2)", {R"(D:\Steam\cs2\cs2.exe)"}, "esports"};
    GameEntry cp77{"steam:1091500", "Cyberpunk 2077", GameSource::Steam, R"(D:\Steam\cp77)", {R"(D:\Steam\cp77\Cyberpunk2077.exe)"}, "aaa"};

    // Session 1: CS2 (120 seconds, with FPS + telemetry)
    auto s1Id = analytics.beginSession(cs2, 1001u, "esports", fakeUtc);
    ASSERT_TRUE(s1Id.hasValue());
    for (int i = 0; i < 99; ++i) {
        SessionTelemetrySample s;
        s.utcTimestampMs = fakeUtc + i * 1000;
        s.cpuPercent = 40.0;
        s.cpuTempC = 65.0;
        s.gpuPercent = 80.0;
        s.gpuTempC = 70.0;
        s.gpuClockMhz = 2400.0;
        s.ramUsedGb = 12.0;
        s.frametimeMs = 5.0; // 200 FPS
        analytics.recordTelemetrySample(cs2.id, s);
    }
    {
        SessionTelemetrySample spike;
        spike.utcTimestampMs = fakeUtc + 100'000;
        spike.cpuPercent = 60.0;
        spike.cpuTempC = 75.0;
        spike.gpuPercent = 90.0;
        spike.gpuTempC = 74.0;
        spike.frametimeMs = 20.0; // 50 FPS 1% low
        analytics.recordTelemetrySample(cs2.id, spike);
    }
    fakeUtc += 120'000;
    auto s1End = analytics.endSession(cs2.id, fakeUtc, false);
    ASSERT_TRUE(s1End.hasValue());
    EXPECT_EQ(s1End.value().durationSeconds, 120);
    EXPECT_FALSE(s1End.value().interrupted);
    EXPECT_TRUE(s1End.value().summary.fpsAvailable);
    EXPECT_NEAR(s1End.value().summary.p99FrametimeMs, 20.0, 1e-4);
    EXPECT_NEAR(s1End.value().summary.onePercentLowFps, 50.0, 1e-4);
    EXPECT_EQ(s1End.value().summary.profileId, "esports");

    // Session 2: Cyberpunk 2077 (300 seconds, NO PresentMon FPS -> NaN preserved cleanly as null in SQLite!)
    fakeUtc += 10'000;
    auto s2Id = analytics.beginSession(cp77, 2002u, "aaa", fakeUtc);
    ASSERT_TRUE(s2Id.hasValue());
    SessionTelemetrySample cpSample;
    cpSample.utcTimestampMs = fakeUtc + 60'000;
    cpSample.cpuPercent = 55.0;
    cpSample.cpuTempC = 78.0;
    cpSample.gpuPercent = 98.0;
    cpSample.gpuTempC = 76.0;
    cpSample.gpuClockMhz = 2550.0;
    cpSample.ramUsedGb = 16.5;
    analytics.recordTelemetrySample(cp77.id, cpSample);
    fakeUtc += 300'000;
    auto s2End = analytics.endSession(cp77.id, fakeUtc, false);
    ASSERT_TRUE(s2End.hasValue());
    EXPECT_EQ(s2End.value().durationSeconds, 300);
    EXPECT_FALSE(s2End.value().summary.fpsAvailable);
    EXPECT_TRUE(std::isnan(s2End.value().summary.avgFps));
    EXPECT_TRUE(std::isnan(s2End.value().summary.onePercentLowFps));
    EXPECT_TRUE(std::isnan(s2End.value().summary.p99FrametimeMs));

    // Verify SQLite reload round-trip for Cyberpunk session (NaN -> JSON null -> NaN)
    auto reloadedCp = repo->findById(s2Id.value());
    ASSERT_TRUE(reloadedCp.hasValue());
    ASSERT_TRUE(reloadedCp.value().has_value());
    EXPECT_FALSE(reloadedCp.value()->summary.fpsAvailable);
    EXPECT_TRUE(std::isnan(reloadedCp.value()->summary.avgFps));
    EXPECT_NEAR(reloadedCp.value()->summary.avgGpuTempC, 76.0, 1e-4);
    EXPECT_NEAR(reloadedCp.value()->summary.avgRamUsedGb, 16.5, 1e-4);

    // Per-game summary for CS2
    auto cs2Sum = analytics.computePerGameSummary(cs2.id);
    ASSERT_TRUE(cs2Sum.hasValue());
    EXPECT_EQ(cs2Sum.value().sessionCount, 1u);
    EXPECT_EQ(cs2Sum.value().totalPlaytimeSeconds, 120);
    EXPECT_NEAR(cs2Sum.value().onePercentLowFps, 50.0, 1e-4);

    // Global summary across both games
    auto globalSum = analytics.computeGlobalSummary();
    ASSERT_TRUE(globalSum.hasValue());
    EXPECT_EQ(globalSum.value().totalGamesPlayed, 2u);
    EXPECT_EQ(globalSum.value().totalSessions, 2u);
    EXPECT_EQ(globalSum.value().totalPlaytimeSeconds, 420);
    EXPECT_EQ(globalSum.value().perGame.size(), 2u);
    // Sorted by totalPlaytimeSeconds descending -> Cyberpunk 2077 first (300s > 120s)
    EXPECT_EQ(globalSum.value().perGame[0].gameId, cp77.id);
    EXPECT_EQ(globalSum.value().perGame[1].gameId, cs2.id);
    EXPECT_TRUE(std::isnan(globalSum.value().perGame[0].avgFps));
    EXPECT_FALSE(std::isnan(globalSum.value().perGame[1].avgFps));
}

// ============================================================================
// 4. GameProfileLifecycle Integration: Live Telemetry, PresentMon Fallback & Crash Recovery
// ============================================================================

TEST(GameSessionLifecycleIntegrationTest, RecordsTelemetryAndPresentMonAndDegradesGracefullyWithoutPermissions) {
    ScopedTempDir tmp("lifecycle_analytics");
    const auto dbPath = tmp.path / "lcc.db";
    auto db = std::make_shared<Database>(dbPath);
    ASSERT_TRUE(db->open().hasValue());

    auto snapStore = std::make_shared<SqlitePreGameSnapshotStore>(dbPath);
    auto sessRepo = std::make_shared<SqliteGameSessionRepository>(dbPath);
    auto power = std::make_shared<SimplePowerPlanAdapter>();
    auto hub = std::make_shared<FakeTelemetryHub>();
    hub->setSensor("cpu.pdh.utilization", 45.0);
    hub->setSensor("cpu.bridge.package_temp", 69.0);
    hub->setSensor("gpu.nvml.0.utilization.gpu", 91.0);
    hub->setSensor("gpu.nvml.0.temp", 72.0);
    hub->setSensor("gpu.nvml.0.clock.graphics", 2460.0);
    hub->setSensor("memory.winapi.used_mb", 14336.0); // 14.0 GB

    int64_t fakeUtc = 1'760'000'000'000LL;
    const int64_t fakeBoot = 1'759'990'000'000LL;

    // Part 1: PresentMon available with valid frame stream
    {
        MockPmRuntimeState pmState;
        gMockPmState = &pmState;
        for (int i = 0; i < 99; ++i) {
            platform::win32::PmFrameRecord r{};
            r.frametimeMs = 8.0; // 125 FPS
            r.utcTimestampMs = fakeUtc + 1000;
            pmState.queuedFrames[3333u].push_back(r);
        }
        {
            platform::win32::PmFrameRecord spike{};
            spike.frametimeMs = 25.0; // 40 FPS 1% low
            spike.utcTimestampMs = fakeUtc + 2000;
            pmState.queuedFrames[3333u].push_back(spike);
        }

        platform::win32::PresentMonEnvironmentHooks hooks;
        hooks.loadApiTable = []() { return std::make_optional(makeMockApiTable()); };
        hooks.checkServiceRunning = []() { return true; };
        hooks.checkPerfLogUsersPrivilege = []() { return true; };

        auto pmAdapter = std::make_shared<platform::win32::PresentMonWin32Adapter>(hooks);
        auto pmProvider = std::make_shared<PresentMonProvider>(pmAdapter);
        auto analytics = std::make_shared<GameSessionAnalytics>(sessRepo, pmProvider, [&]() { return fakeUtc; });

        GameProfileLifecycleDependencies deps;
        deps.snapshotStore = snapStore;
        deps.powerPlanAdapter = power;
        deps.sessionAnalytics = analytics;
        deps.telemetryHub = hub;
        deps.bootTimeUtcMsProvider = [&]() { return fakeBoot; };
        deps.utcClockMsProvider = [&]() { return fakeUtc; };

        GameProfileLifecycle lifecycle(deps);
        GamingProfileConfig prof;
        prof.profileId = "perf";
        prof.name = "Performance";
        prof.powerPlanGuid = kPlanHighPerf;
        lifecycle.setDefaultProfile(prof);

        GameEntry game{"steam:100", "Test Shooter", GameSource::Steam, R"(C:\Games\Shooter)", {R"(C:\Games\Shooter\shooter.exe)"}, ""};
        ASSERT_TRUE(lifecycle.onGameEvent(GameSessionEvent{game, GameSessionEventType::Started, 3333u, 10001u, fakeUtc}).hasValue());
        EXPECT_TRUE(analytics->hasActiveSession(game.id));

        fakeUtc += 30'000;
        lifecycle.sampleActiveSessions();

        fakeUtc += 30'000;
        ASSERT_TRUE(lifecycle.onGameEvent(GameSessionEvent{game, GameSessionEventType::Exited, 3333u, 10001u, fakeUtc}).hasValue());
        EXPECT_FALSE(analytics->hasActiveSession(game.id));
        EXPECT_EQ(power->activeGuid, kPlanBalanced);

        auto sessions = analytics->recentSessions(10, game.id);
        ASSERT_TRUE(sessions.hasValue());
        ASSERT_EQ(sessions.value().size(), 1u);
        const auto& rec = sessions.value()[0];
        EXPECT_EQ(rec.durationSeconds, 60);
        EXPECT_FALSE(rec.interrupted);
        EXPECT_TRUE(rec.summary.fpsAvailable);
        EXPECT_NEAR(rec.summary.p99FrametimeMs, 25.0, 1e-4);
        EXPECT_NEAR(rec.summary.onePercentLowFps, 40.0, 1e-4);
        EXPECT_NEAR(rec.summary.avgCpuPercent, 45.0, 1e-4);
        EXPECT_NEAR(rec.summary.avgGpuTempC, 72.0, 1e-4);
        EXPECT_NEAR(rec.summary.avgRamUsedGb, 14.0, 1e-4);
        gMockPmState = nullptr;
    }

    // Part 2: PresentMon AccessDenied (not in Performance Log Users) -> profile + session STILL work!
    {
        platform::win32::PresentMonEnvironmentHooks deniedHooks;
        deniedHooks.loadApiTable = []() { return std::make_optional(makeMockApiTable()); };
        deniedHooks.checkServiceRunning = []() { return true; };
        deniedHooks.checkPerfLogUsersPrivilege = []() { return false; };

        auto pmAdapter = std::make_shared<platform::win32::PresentMonWin32Adapter>(deniedHooks);
        auto pmProvider = std::make_shared<PresentMonProvider>(pmAdapter);
        auto analytics = std::make_shared<GameSessionAnalytics>(sessRepo, pmProvider, [&]() { return fakeUtc; });

        GameProfileLifecycleDependencies deps;
        deps.snapshotStore = snapStore;
        deps.powerPlanAdapter = power;
        deps.sessionAnalytics = analytics;
        deps.telemetryHub = hub;
        deps.bootTimeUtcMsProvider = [&]() { return fakeBoot; };
        deps.utcClockMsProvider = [&]() { return fakeUtc; };

        GameProfileLifecycle lifecycle(deps);
        GamingProfileConfig prof;
        prof.profileId = "rpg";
        prof.name = "RPG";
        prof.powerPlanGuid = kPlanHighPerf;
        lifecycle.setDefaultProfile(prof);

        GameEntry game{"epic:rpg1", "Open World RPG", GameSource::Epic, R"(C:\Games\RPG)", {R"(C:\Games\RPG\rpg.exe)"}, ""};
        ASSERT_TRUE(lifecycle.onGameEvent(GameSessionEvent{game, GameSessionEventType::Started, 4444u, 20002u, fakeUtc}).hasValue());
        EXPECT_EQ(power->activeGuid, kPlanHighPerf);

        fakeUtc += 45'000;
        lifecycle.sampleActiveSessions();

        // Manual shutdown finalizes session cleanly and restores profile
        auto shutRes = lifecycle.shutdown();
        ASSERT_TRUE(shutRes.hasValue());
        EXPECT_EQ(power->activeGuid, kPlanBalanced);

        auto sessions = analytics->recentSessions(10, game.id);
        ASSERT_TRUE(sessions.hasValue());
        ASSERT_EQ(sessions.value().size(), 1u);
        const auto& rec = sessions.value()[0];
        EXPECT_EQ(rec.durationSeconds, 45);
        EXPECT_FALSE(rec.summary.fpsAvailable);
        EXPECT_TRUE(std::isnan(rec.summary.avgFps));
        EXPECT_TRUE(std::isnan(rec.summary.onePercentLowFps));
        EXPECT_TRUE(std::isnan(rec.summary.p99FrametimeMs));
        EXPECT_EQ(rec.summary.presentMonStatus, "access_denied");
        EXPECT_NEAR(rec.summary.avgGpuTempC, 72.0, 1e-4);
    }

    // Part 3: UI Crash mid-session -> recoverOnStartup closes unfinished session with interrupted = true
    {
        auto analytics1 = std::make_shared<GameSessionAnalytics>(sessRepo, nullptr, [&]() { return fakeUtc; });
        GameProfileLifecycleDependencies deps1;
        deps1.snapshotStore = snapStore;
        deps1.powerPlanAdapter = power;
        deps1.sessionAnalytics = analytics1;
        deps1.telemetryHub = hub;
        deps1.bootTimeUtcMsProvider = [&]() { return fakeBoot; };
        deps1.utcClockMsProvider = [&]() { return fakeUtc; };

        GameProfileLifecycle lc1(deps1);
        GamingProfileConfig prof;
        prof.profileId = "crash_prof";
        prof.name = "Crash Prof";
        prof.powerPlanGuid = kPlanHighPerf;
        lc1.setDefaultProfile(prof);

        GameEntry crashGame{"manual:crash", "Crash Test Game", GameSource::Manual, R"(C:\Games\Crash)", {R"(C:\Games\Crash\c.exe)"}, ""};
        ASSERT_TRUE(lc1.onGameEvent(GameSessionEvent{crashGame, GameSessionEventType::Started, 5555u, 30003u, fakeUtc}).hasValue());
        fakeUtc += 90'000;
        lc1.sampleActiveSessions();
        // Simulate abrupt crash: destroy lc1 & analytics1 without calling shutdown() or Exited!
    }

    // Next startup recovers both pre_game_snapshot AND interrupted game_sessions row!
    {
        auto analytics2 = std::make_shared<GameSessionAnalytics>(sessRepo, nullptr, [&]() { return fakeUtc; });
        GameProfileLifecycleDependencies deps2;
        deps2.snapshotStore = snapStore;
        deps2.powerPlanAdapter = power;
        deps2.sessionAnalytics = analytics2;
        deps2.bootTimeUtcMsProvider = [&]() { return fakeBoot; };
        deps2.utcClockMsProvider = [&]() { return fakeUtc; };

        GameProfileLifecycle lc2(deps2);
        auto recRes = lc2.recoverOnStartup();
        ASSERT_TRUE(recRes.hasValue());
        EXPECT_TRUE(recRes.value().recoveredAny);
        EXPECT_EQ(recRes.value().interruptedSessionsClosed, 1u);
        EXPECT_EQ(power->activeGuid, kPlanBalanced);

        auto crashSessions = analytics2->recentSessions(5, std::string_view("manual:crash"));
        ASSERT_TRUE(crashSessions.hasValue());
        ASSERT_EQ(crashSessions.value().size(), 1u);
        EXPECT_TRUE(crashSessions.value()[0].interrupted);
        EXPECT_TRUE(crashSessions.value()[0].endedUtcMs.has_value());
        EXPECT_EQ(crashSessions.value()[0].durationSeconds, 90);
        EXPECT_NEAR(crashSessions.value()[0].summary.avgGpuTempC, 72.0, 1e-4);
    }
}

// ============================================================================
// 5. Conditional Live PresentMon Probe (skips cleanly via GTEST_SKIP if absent)
// ============================================================================

TEST(PresentMonLiveProbeTest, ProbesRealSystemPresentMonOrSkipsCleanly) {
    platform::win32::PresentMonWin32Adapter liveAdapter;
    const auto status = liveAdapter.probeAvailability();

    if (status.availability != PresentMonAvailability::Available) {
        GTEST_SKIP() << "Optional Intel PresentMon runtime/permissions unavailable on this host ("
                     << presentMonAvailabilityToString(status.availability) << "): "
                     << status.detail;
    }

    // If Intel PresentMon IS installed and user has ETW permissions, verify clean open/shutdown cycle
    PresentMonProvider provider(std::make_shared<platform::win32::PresentMonWin32Adapter>());
    EXPECT_TRUE(provider.isAvailable());
    provider.shutdown();
}

} // namespace lcc::gaming::sessions_test

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
