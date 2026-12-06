#include "AutomationActions.hpp"
#include "AutomationEngine.hpp"
#include "AutomationInterfaces.hpp"
#include "AutomationTriggers.hpp"
#include "MacroSenderWin32.hpp"
#include "PowerPlanWin32.hpp"
#include "ScriptApproval.hpp"
#include "WasapiAudioWin32.hpp"

#include "lcc/contracts/AuditTypes.hpp"
#include "lcc/contracts/IAuditRepository.hpp"
#include "lcc/contracts/IProcessAdapter.hpp"
#include "lcc/contracts/ITelemetryHub.hpp"
#include "lcc/services/ActionCoordinator.hpp"
#include "lcc/services/RollbackEngine.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace lcc;
using namespace lcc::automation;

// ============================================================================
// In-Memory Mocks for Deterministic Layer 3 Tests
// ============================================================================

class InMemoryAuditRepo final : public IAuditRepository {
public:
    Result<int64_t> append(const AuditEntry& entry) override {
        std::lock_guard<std::mutex> lock(mutex_);
        AuditEntry copy = entry;
        copy.id = nextId_++;
        entries_[copy.id] = copy;
        return Result<int64_t>::ok(copy.id);
    }

    Result<void> updateResult(int64_t auditId, AuditResult status, std::string_view errorMessage) override {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = entries_.find(auditId);
        if (it == entries_.end()) {
            return Result<void>::err(Error{ErrorCode::NotFound, "Missing audit id", 0, "mock"});
        }
        it->second.resultStatus = status;
        it->second.errorMessage = std::string(errorMessage);
        return Result<void>::ok();
    }

    Result<std::vector<AuditEntry>> queryRecent(size_t limit, std::optional<std::string_view> moduleFilter) override {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<AuditEntry> out;
        for (auto it = entries_.rbegin(); it != entries_.rend() && out.size() < limit; ++it) {
            if (!moduleFilter || it->second.module == *moduleFilter) {
                out.push_back(it->second);
            }
        }
        return Result<std::vector<AuditEntry>>::ok(std::move(out));
    }

    Result<std::optional<AuditEntry>> findById(int64_t auditId) override {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = entries_.find(auditId);
        if (it == entries_.end()) {
            return Result<std::optional<AuditEntry>>::ok(std::nullopt);
        }
        return Result<std::optional<AuditEntry>>::ok(it->second);
    }

    Result<void> markRolledBack(int64_t auditId) override {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = entries_.find(auditId);
        if (it == entries_.end()) {
            return Result<void>::err(Error{ErrorCode::NotFound, "Missing audit id", 0, "mock"});
        }
        it->second.rolledBack = true;
        return Result<void>::ok();
    }

private:
    mutable std::mutex mutex_;
    int64_t nextId_{1};
    std::map<int64_t, AuditEntry> entries_;
};

class MockPowerPlanAdapter final : public IPowerPlanAdapter {
public:
    std::string activeGuid{"{381b4222-f694-41f0-9685-ff5bb260df2e}"}; // Balanced

    Result<std::vector<PowerPlanInfo>> listPowerPlans() const override {
        return Result<std::vector<PowerPlanInfo>>::ok({
            PowerPlanInfo{"{381b4222-f694-41f0-9685-ff5bb260df2e}", "Balanced", activeGuid == "{381b4222-f694-41f0-9685-ff5bb260df2e}"},
            PowerPlanInfo{"{8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c}", "High performance", activeGuid == "{8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c}"},
        });
    }

    Result<std::string> activePowerPlanGuid() const override {
        return Result<std::string>::ok(activeGuid);
    }

    Result<void> setActivePowerPlan(std::string_view guid) override {
        activeGuid = std::string(guid);
        return Result<void>::ok();
    }
};

class MockAudioAdapter final : public IAudioAdapter {
public:
    AudioEndpointState state{
        .deviceId = "{0.0.0.00000000}.{mock-headset}",
        .friendlyName = "Mock Gaming Headset",
        .volumeScalar = 0.40f,
        .muted = false,
        .isActive = true,
    };

    Result<std::vector<AudioEndpointInfo>> listActiveEndpoints(AudioDataFlow flow) const override {
        if (!state.isActive) {
            return Result<std::vector<AudioEndpointInfo>>::ok({});
        }
        return Result<std::vector<AudioEndpointInfo>>::ok({
            AudioEndpointInfo{
                .deviceId = state.deviceId,
                .friendlyName = state.friendlyName,
                .flow = flow,
                .isActive = true,
                .isDefaultConsole = true,
                .isDefaultMultimedia = true,
                .isDefaultCommunications = true,
            },
        });
    }

    Result<AudioEndpointState> readEndpointState(std::string_view, AudioDataFlow, AudioEndpointRole) const override {
        return Result<AudioEndpointState>::ok(state);
    }

    Result<AudioEndpointState> applyEndpointState(
        std::string_view,
        AudioDataFlow,
        AudioEndpointRole,
        std::optional<float> targetVolumeScalar,
        std::optional<bool> targetMuted) override {
        if (!state.isActive) {
            return Result<AudioEndpointState>::err(Error{ErrorCode::StaleTarget, "Endpoint unplugged", 0, "mock"});
        }
        if (targetVolumeScalar) state.volumeScalar = *targetVolumeScalar;
        if (targetMuted) state.muted = *targetMuted;
        return Result<AudioEndpointState>::ok(state);
    }

    Result<uint64_t> subscribeDeviceNotifications(AudioDeviceNotificationCallback) override {
        return Result<uint64_t>::ok(1u);
    }
    void unsubscribeDeviceNotifications(uint64_t) override {}
};

class MockHotkeyBackend final : public launcher::IHotkeyBackend {
public:
    Result<void> registerGlobalHotkey(const launcher::HotkeyChord&, launcher::HotkeyTriggeredCallback cb) override {
        std::lock_guard<std::mutex> lock(mutex_);
        callback_ = std::move(cb);
        registered_ = true;
        return Result<void>::ok();
    }
    void unregisterGlobalHotkey() override {
        std::lock_guard<std::mutex> lock(mutex_);
        callback_ = nullptr;
        registered_ = false;
    }
    bool isRegistered() const noexcept override {
        std::lock_guard<std::mutex> lock(mutex_);
        return registered_;
    }
    void fire() {
        launcher::HotkeyTriggeredCallback cb;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            cb = callback_;
        }
        if (cb) cb();
    }

private:
    mutable std::mutex mutex_;
    launcher::HotkeyTriggeredCallback callback_;
    bool registered_{false};
};

class MockMacroSender final : public IMacroSender {
public:
    std::function<void()> duringSend;
    size_t sendCount{0};

    Result<void> sendMacro(const std::vector<MacroStep>&, std::stop_token) override {
        ++sendCount;
        if (duringSend) {
            duringSend();
        }
        return Result<void>::ok();
    }
};

class MockProcessAdapter final : public IProcessAdapter {
public:
    mutable std::mutex mutex;
    std::vector<ProcessInfo> processes;
    std::vector<std::pair<uint32_t, uint64_t>> terminated;

    Result<std::vector<ProcessInfo>> enumerateProcesses() override {
        std::lock_guard<std::mutex> lock(mutex);
        return Result<std::vector<ProcessInfo>>::ok(processes);
    }

    Result<void> terminateProcess(uint32_t pid, uint64_t creationTimeFileTime, bool) override {
        std::lock_guard<std::mutex> lock(mutex);
        terminated.emplace_back(pid, creationTimeFileTime);
        return Result<void>::ok();
    }

    Result<void> setPriorityClass(uint32_t, uint64_t, ProcessPriority) override {
        return Result<void>::ok();
    }
};

class MockPowerSourceMonitor final : public IPowerSourceMonitor {
public:
    std::atomic<PowerLineState> state{PowerLineState::Battery};

    Result<PowerLineState> readPowerLineState() const override {
        return Result<PowerLineState>::ok(state.load(std::memory_order_acquire));
    }
};

class MockAppLauncher final : public IAutomationAppLauncher {
public:
    std::string lastExe;
    std::string lastArgs;
    Result<void> launchExecutable(std::string_view executablePath, std::string_view arguments) override {
        lastExe = std::string(executablePath);
        lastArgs = std::string(arguments);
        return Result<void>::ok();
    }
};

class MockScriptRunner final : public IScriptJobRunner {
public:
    std::atomic<int> callCount{0};

    Result<ScriptRunResult> runScript(const ScriptRunRequest& req, std::stop_token) override {
        callCount.fetch_add(1, std::memory_order_acq_rel);
        ScriptRunResult r;
        r.exitCode = 0;
        r.stdoutText = "ran:" + req.scriptContent;
        return Result<ScriptRunResult>::ok(std::move(r));
    }
};

} // namespace

// ============================================================================
// 1. SHA-256 & Imported Profile Approval Security Invariants
// ============================================================================

TEST(AutomationApprovalSecurityTest, Sha256NistVectorsAndImportClearsApproval) {
    // Standard FIPS 180-4 test vectors
    EXPECT_EQ(computeSha256Hex(""),
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(computeSha256Hex("abc"),
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_EQ(computeSha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    // Create a profile with an approved PowerShell action and export it
    ActionConfig psAction;
    psAction.actionId = "ps-1";
    psAction.actionType = "powershell";
    psAction.paramsJson = R"({"script":"Write-Output 'hello'"})";
    approveActionContent(psAction);
    ASSERT_TRUE(isActionContentApproved(psAction));

    AutomationProfile exported;
    exported.id = "prof-1";
    exported.name = "Imported Profile";
    exported.rules.push_back(AutomationRule{
        .id = "rule-ps",
        .name = "Run Script",
        .enabled = true,
        .requiresReview = false,
        .triggerType = "manual",
        .actions = {psAction},
    });
    const std::string jsonStr = serializeProfileToJson(exported);

    // Local load preserves valid hash
    auto localRes = deserializeLocalProfileJson(jsonStr);
    ASSERT_TRUE(localRes.hasValue());
    EXPECT_TRUE(localRes.value().rules[0].enabled);
    EXPECT_FALSE(localRes.value().rules[0].requiresReview);
    EXPECT_TRUE(isActionContentApproved(localRes.value().rules[0].actions[0]));

    // External import MUST clear approvedContentSha256 and disable rule until manual review
    auto importedRes = importExternalProfileJson(jsonStr);
    ASSERT_TRUE(importedRes.hasValue());
    ASSERT_EQ(importedRes.value().rules.size(), 1u);
    const auto& importedRule = importedRes.value().rules[0];
    EXPECT_FALSE(importedRule.enabled);
    EXPECT_TRUE(importedRule.requiresReview);
    EXPECT_TRUE(importedRule.actions[0].approvedContentSha256.empty());
    EXPECT_FALSE(isActionContentApproved(importedRule.actions[0]));

    // Even if caller flips enabled=true & requiresReview=false without approving SHA-256,
    // AutomationEngine & PowerShellAction MUST still reject with AccessDenied!
    auto mockRunner = std::make_shared<MockScriptRunner>();
    auto psHandler = std::make_shared<PowerShellAction>(mockRunner);

    AutomationEngine engine;
    ASSERT_TRUE(engine.registerAction(psHandler).hasValue());

    AutomationProfile tampered = importedRes.value();
    tampered.rules[0].enabled = true;
    tampered.rules[0].requiresReview = false;
    engine.setProfile(tampered);

    auto blockedRes = engine.executeRuleSync("rule-ps");
    ASSERT_FALSE(blockedRes.hasValue());
    EXPECT_EQ(blockedRes.error().code, ErrorCode::AccessDenied);
    EXPECT_EQ(mockRunner->callCount.load(), 0);

    // Approve exact content -> executes cleanly
    approveActionContent(tampered.rules[0].actions[0]);
    engine.setProfile(tampered);
    auto okRes = engine.executeRuleSync("rule-ps");
    ASSERT_TRUE(okRes.hasValue());
    EXPECT_EQ(okRes.value().actionsSucceeded, 1u);
    EXPECT_EQ(mockRunner->callCount.load(), 1);

    // Modify 1 character in script without re-approving -> blocked immediately
    tampered.rules[0].actions[0].paramsJson = R"({"script":"Write-Output 'hello!'"})";
    engine.setProfile(tampered);
    auto modifiedBlocked = engine.executeRuleSync("rule-ps");
    ASSERT_FALSE(modifiedBlocked.hasValue());
    EXPECT_EQ(modifiedBlocked.error().code, ErrorCode::AccessDenied);
    EXPECT_EQ(mockRunner->callCount.load(), 1);
}

// ============================================================================
// 2. Sensor Threshold Trigger (Hysteresis + Debounce + Stale Rejection)
// ============================================================================

TEST(AutomationTriggersTest, SensorThresholdEnforcesHysteresisDebounceAndIgnoresStale) {
    SensorThresholdConfig cfg;
    cfg.ruleId = "rule-hot";
    cfg.sensorId = "gpu.nvml.0.temp";
    cfg.direction = ThresholdDirection::AboveOrEqual;
    cfg.triggerThreshold = 85.0;
    cfg.resetThreshold = 75.0;
    cfg.debounce = std::chrono::milliseconds(1000);

    SensorThresholdTrigger trigger(cfg, nullptr);
    int fireCount = 0;
    ASSERT_TRUE(trigger.start([&](const TriggerEvent& ev) {
        EXPECT_EQ(ev.ruleId, "rule-hot");
        EXPECT_EQ(ev.triggerType, "sensor_threshold");
        ++fireCount;
    }).hasValue());

    auto makeSample = [](double val, int64_t ms, SensorAvailability st = SensorAvailability::Available) {
        return std::vector<SensorSample>{SensorSample{
            .sensorId = "gpu.nvml.0.temp",
            .value = val,
            .monotonicTimestampNs = ms * 1'000'000LL,
            .utcTimestampMs = ms,
            .status = st,
            .errorCode = ErrorCode::None,
        }};
    };

    // Stale spike must be ignored
    trigger.evaluateSamples(makeSample(95.0, 1000, SensorAvailability::Stale));
    trigger.evaluateSamples(makeSample(95.0, 2500, SensorAvailability::Stale));
    EXPECT_EQ(fireCount, 0);

    // Crosses threshold at t=3000ms, still below 1000ms debounce at t=3500ms -> no fire yet
    trigger.evaluateSamples(makeSample(86.0, 3000));
    trigger.evaluateSamples(makeSample(87.0, 3500));
    EXPECT_EQ(fireCount, 0);

    // Reaches debounce at t=4000ms -> fires ONCE
    trigger.evaluateSamples(makeSample(86.0, 4000));
    EXPECT_EQ(fireCount, 1);

    // Oscillating between 86 and 78 (> resetThreshold 75) MUST NOT re-fire
    trigger.evaluateSamples(makeSample(78.0, 5000));
    trigger.evaluateSamples(makeSample(88.0, 6000));
    trigger.evaluateSamples(makeSample(89.0, 7500));
    EXPECT_EQ(fireCount, 1);

    // Drops below resetThreshold (74 <= 75) -> re-arms hysteresis
    trigger.evaluateSamples(makeSample(74.0, 8000));
    trigger.evaluateSamples(makeSample(86.0, 9000));
    EXPECT_EQ(fireCount, 1); // debounce not yet met
    trigger.evaluateSamples(makeSample(86.0, 10000));
    EXPECT_EQ(fireCount, 2);

    trigger.stop();
}

// ============================================================================
// 3. ProcessTrigger, PowerTrigger & Macro Anti-Recursion Guard
// ============================================================================

TEST(AutomationTriggersTest, ProcessPowerAndMacroAntiRecursion) {
    // Macro opt-in & anti-recursion test
    auto guard = std::make_shared<MacroRecursionGuard>(std::chrono::milliseconds(100));
    auto hotkeyBackend = std::make_shared<MockHotkeyBackend>();
    HotkeyTrigger hkTrigger("rule-hk", "Ctrl+Shift+F9", hotkeyBackend, guard);

    std::atomic<int> hkFires{0};
    ASSERT_TRUE(hkTrigger.start([&](const TriggerEvent&) {
        hkFires.fetch_add(1, std::memory_order_acq_rel);
    }).hasValue());

    auto macroSender = std::make_shared<MockMacroSender>();
    macroSender->duringSend = [&]() {
        // Simulate macro synthesizing keys that match the hotkey while running
        hotkeyBackend->fire();
    };

    // Opt-in disabled by default -> blocked with AccessDenied
    MacroAction macroAction(macroSender, guard, /*optInEnabled=*/false);
    ActionConfig macroCfg;
    macroCfg.actionId = "m1";
    macroCfg.actionType = "macro";
    macroCfg.paramsJson = R"({"steps":[{"kind":"tap","vk":65}]})";

    auto disabledRes = macroAction.execute(macroCfg, {});
    ASSERT_FALSE(disabledRes.hasValue());
    EXPECT_EQ(disabledRes.error().code, ErrorCode::AccessDenied);

    // Enable opt-in -> executes, and hotkey fired during macro is suppressed!
    macroAction.setOptInEnabled(true);
    ASSERT_TRUE(macroAction.execute(macroCfg, {}).hasValue());
    EXPECT_EQ(macroSender->sendCount, 1u);
    EXPECT_EQ(hkFires.load(), 0);
    EXPECT_EQ(hkTrigger.suppressedCount(), 1u);

    // After post-macro cooldown expires, genuine user hotkey fires normally
    std::this_thread::sleep_for(std::chrono::milliseconds(130));
    hotkeyBackend->fire();
    EXPECT_EQ(hkFires.load(), 1);
    hkTrigger.stop();

    // MacroSenderWin32 virtual key safety check
    EXPECT_FALSE(platform::win32::MacroSenderWin32::isSafeMacroVirtualKey(0x5B)); // VK_LWIN
    EXPECT_FALSE(platform::win32::MacroSenderWin32::isSafeMacroVirtualKey(0x5C)); // VK_RWIN
    EXPECT_TRUE(platform::win32::MacroSenderWin32::isSafeMacroVirtualKey(0x41));  // 'A'

    // PowerTrigger Battery -> AC transition
    auto powerMon = std::make_shared<MockPowerSourceMonitor>();
    PowerTrigger pwrTrig(
        PowerTriggerConfig{
            .ruleId = "rule-ac",
            .targetState = PowerLineState::AcPluggedIn,
            .pollInterval = std::chrono::milliseconds(20),
            .debounce = std::chrono::milliseconds(10),
        },
        powerMon);
    std::atomic<int> powerFires{0};
    ASSERT_TRUE(pwrTrig.start([&](const TriggerEvent&) {
        powerFires.fetch_add(1, std::memory_order_acq_rel);
    }).hasValue());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    powerMon->state.store(PowerLineState::AcPluggedIn, std::memory_order_release);
    for (int i = 0; i < 30 && powerFires.load() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    EXPECT_EQ(powerFires.load(), 1);
    pwrTrig.stop();

    // ProcessTrigger OnStart transition
    auto procAdapter = std::make_shared<MockProcessAdapter>();
    ProcessTrigger procTrig(
        ProcessTriggerConfig{
            .ruleId = "rule-proc",
            .targetProcessName = "GameDemo.exe",
            .mode = ProcessTriggerMode::OnStart,
            .pollInterval = std::chrono::milliseconds(20),
            .debounce = std::chrono::milliseconds(10),
        },
        procAdapter);
    std::atomic<int> procFires{0};
    ASSERT_TRUE(procTrig.start([&](const TriggerEvent&) {
        procFires.fetch_add(1, std::memory_order_acq_rel);
    }).hasValue());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    {
        std::lock_guard<std::mutex> lock(procAdapter->mutex);
        ProcessInfo p;
        p.pid = 4242;
        p.name = "gamedemo.exe";
        procAdapter->processes.push_back(p);
    }
    for (int i = 0; i < 30 && procFires.load() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    EXPECT_EQ(procFires.load(), 1);
    procTrig.stop();
}

// ============================================================================
// 4. PowerPlan & Public WASAPI (RS-09) Actions + Audit + VerifyFirst Rollback
// ============================================================================

TEST(AutomationActionsRollbackTest, PowerPlanAndWasapiAuditVerifyFirstAndConflict) {
    auto auditRepo = std::make_shared<InMemoryAuditRepo>();
    auto coordinator = std::make_shared<ActionCoordinator>(auditRepo);
    RollbackEngine rollback(auditRepo);

    // --- PowerPlan ---
    auto powerAdapter = std::make_shared<MockPowerPlanAdapter>();
    auto powerAction = std::make_shared<PowerPlanAction>(powerAdapter, coordinator);
    ASSERT_TRUE(rollback.registerHandler(std::make_shared<PowerPlanRollbackHandler>(powerAdapter)).hasValue());

    ActionConfig ppCfg;
    ppCfg.actionId = "pp-1";
    ppCfg.actionType = "power_plan";
    ppCfg.paramsJson = R"({"schemeGuid":"{8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c}"})";

    auto ppPreview = powerAction->preview(ppCfg);
    ASSERT_TRUE(ppPreview.hasValue());
    EXPECT_TRUE(ppPreview.value().reversible);
    EXPECT_FALSE(ppPreview.value().requiresElevation);

    ASSERT_TRUE(powerAction->execute(ppCfg, {}).hasValue());
    EXPECT_EQ(powerAdapter->activeGuid, "{8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c}");

    auto recent1 = auditRepo->queryRecent(1, "automation");
    ASSERT_TRUE(recent1.hasValue());
    ASSERT_EQ(recent1.value().size(), 1u);
    const int64_t ppAuditId = recent1.value()[0].id;

    // External modification causes RollbackConflict under VerifyFirst
    powerAdapter->activeGuid = "{a1841308-3541-4fab-bc81-f71556f20b4a}";
    auto conflictRes = rollback.rollback(ppAuditId, RollbackMode::VerifyFirst);
    ASSERT_FALSE(conflictRes.hasValue());
    EXPECT_EQ(conflictRes.error().code, ErrorCode::RollbackConflict);

    // Explicit OverwriteConfirmed restores original Balanced scheme
    ASSERT_TRUE(rollback.rollback(ppAuditId, RollbackMode::OverwriteConfirmed).hasValue());
    EXPECT_EQ(powerAdapter->activeGuid, "{381b4222-f694-41f0-9685-ff5bb260df2e}");

    // --- Public WASAPI Audio (RS-09 VERIFIED DECIDED) ---
    auto audioAdapter = std::make_shared<MockAudioAdapter>();
    auto audioAction = std::make_shared<AudioVolumeAction>(audioAdapter, coordinator);
    ASSERT_TRUE(rollback.registerHandler(std::make_shared<AudioVolumeRollbackHandler>(audioAdapter)).hasValue());

    // RS-09 enforcement: switching default audio device (IPolicyConfig) is explicitly rejected
    ActionConfig forbiddenAudioCfg;
    forbiddenAudioCfg.actionType = "audio_volume";
    forbiddenAudioCfg.paramsJson = R"({"setDefaultDevice":"{0.0.0.00000000}.{other}"})";
    auto forbiddenRes = audioAction->execute(forbiddenAudioCfg, {});
    ASSERT_FALSE(forbiddenRes.hasValue());
    EXPECT_EQ(forbiddenRes.error().code, ErrorCode::InvalidArgument);

    // Valid volume + mute action
    ActionConfig audioCfg;
    audioCfg.actionId = "aud-1";
    audioCfg.actionType = "audio_volume";
    audioCfg.paramsJson = R"({"volumePercent":80,"muted":false})";

    auto audPreview = audioAction->preview(audioCfg);
    ASSERT_TRUE(audPreview.hasValue());
    EXPECT_TRUE(audPreview.value().reversible);

    ASSERT_TRUE(audioAction->execute(audioCfg, {}).hasValue());
    EXPECT_NEAR(audioAdapter->state.volumeScalar, 0.80f, 0.001f);

    auto recentAud = auditRepo->queryRecent(1, "automation");
    ASSERT_TRUE(recentAud.hasValue());
    const int64_t audAuditId = recentAud.value()[0].id;

    // If headset is unplugged, verifyCanRollback returns StaleTarget
    audioAdapter->state.isActive = false;
    auto unpluggedRes = rollback.verifyRollback(audAuditId);
    ASSERT_FALSE(unpluggedRes.hasValue());
    EXPECT_EQ(unpluggedRes.error().code, ErrorCode::StaleTarget);

    // Reconnect and externally change volume -> RollbackConflict
    audioAdapter->state.isActive = true;
    audioAdapter->state.volumeScalar = 0.25f;
    auto audConflict = rollback.rollback(audAuditId, RollbackMode::VerifyFirst);
    ASSERT_FALSE(audConflict.hasValue());
    EXPECT_EQ(audConflict.error().code, ErrorCode::RollbackConflict);

    // Restore live value to applied 0.80 -> VerifyFirst rollback succeeds to 0.40!
    audioAdapter->state.volumeScalar = 0.80f;
    ASSERT_TRUE(rollback.rollback(audAuditId, RollbackMode::VerifyFirst).hasValue());
    EXPECT_NEAR(audioAdapter->state.volumeScalar, 0.40f, 0.001f);
}

// ============================================================================
// 5. LaunchAppAction & CloseAppAction Security (No Shell / ProtectedProcessGuard)
// ============================================================================

TEST(AutomationActionsSecurityTest, BlocksShellInterpretersAndProtectedProcesses) {
    auto launcher = std::make_shared<MockAppLauncher>();
    LaunchAppAction launchAct(launcher);

    ActionConfig badCmd;
    badCmd.actionType = "launch_app";
    badCmd.paramsJson = R"({"executablePath":"C:\\Windows\\System32\\cmd.exe","arguments":"/c calc"})";
    auto r1 = launchAct.execute(badCmd, {});
    ASSERT_FALSE(r1.hasValue());
    EXPECT_EQ(r1.error().code, ErrorCode::ProtectedTarget);

    ActionConfig badMeta;
    badMeta.actionType = "launch_app";
    badMeta.paramsJson = R"({"executablePath":"C:\\Tools\\app.exe","arguments":"--ok & calc"})";
    auto r2 = launchAct.execute(badMeta, {});
    ASSERT_FALSE(r2.hasValue());
    EXPECT_EQ(r2.error().code, ErrorCode::ProtectedTarget);

    ActionConfig goodApp;
    goodApp.actionType = "launch_app";
    goodApp.paramsJson = R"({"executablePath":"C:\\Tools\\benchmark.exe","arguments":"--quiet"})";
    ASSERT_TRUE(launchAct.execute(goodApp, {}).hasValue());
    EXPECT_EQ(launcher->lastExe, "C:\\Tools\\benchmark.exe");

    // CloseAppAction enforces ProtectedProcessGuard + (PID + CreationTime)
    auto procAdapter = std::make_shared<MockProcessAdapter>();
    procAdapter->processes = {
        ProcessInfo{.pid = 700, .creationTimeFileTime = 1111, .name = "lsass.exe", .isProtectedCritical = true},
        ProcessInfo{.pid = 9001, .creationTimeFileTime = 999999, .name = "demo_user_app.exe", .isProtectedCritical = false},
    };
    processes::ProtectedProcessGuard guard(12345u);
    CloseAppAction closeAct(procAdapter, std::move(guard));

    ActionConfig killLsass;
    killLsass.actionType = "close_app";
    killLsass.paramsJson = R"({"processName":"lsass.exe"})";
    auto r3 = closeAct.execute(killLsass, {});
    ASSERT_FALSE(r3.hasValue());
    EXPECT_EQ(r3.error().code, ErrorCode::ProtectedTarget);
    EXPECT_TRUE(procAdapter->terminated.empty());

    ActionConfig killUser;
    killUser.actionType = "close_app";
    killUser.paramsJson = R"({"processName":"demo_user_app.exe"})";
    ASSERT_TRUE(closeAct.execute(killUser, {}).hasValue());
    ASSERT_EQ(procAdapter->terminated.size(), 1u);
    EXPECT_EQ(procAdapter->terminated[0].first, 9001u);
    EXPECT_EQ(procAdapter->terminated[0].second, 999999ULL);
}

// ============================================================================
// 6. Read-Only Live Win11 Adapters Test (Zero Host Mutations)
// ============================================================================

TEST(AutomationWin32LiveReadOnlyTest, PowerPlanAndPublicWasapiReadUnderStandardUser) {
    platform::win32::PowerPlanWin32 powerWin32;
    auto plansRes = powerWin32.listPowerPlans();
    ASSERT_TRUE(plansRes.hasValue()) << plansRes.error().message;
    EXPECT_FALSE(plansRes.value().empty());

    auto activeRes = powerWin32.activePowerPlanGuid();
    ASSERT_TRUE(activeRes.hasValue()) << activeRes.error().message;
    EXPECT_EQ(activeRes.value().size(), 38u);

    auto lineRes = powerWin32.readPowerLineState();
    ASSERT_TRUE(lineRes.hasValue()) << lineRes.error().message;

    // Public WASAPI (RS-09): strictly read-only enumeration, volume read, and notification lifecycle
    platform::win32::WasapiAudioWin32 wasapi;
    auto endpointsRes = wasapi.listActiveEndpoints(AudioDataFlow::Render);
    ASSERT_TRUE(endpointsRes.hasValue()) << endpointsRes.error().message;

    if (!endpointsRes.value().empty()) {
        auto stateRes = wasapi.readEndpointState("", AudioDataFlow::Render, AudioEndpointRole::Console);
        ASSERT_TRUE(stateRes.hasValue()) << stateRes.error().message;
        EXPECT_GE(stateRes.value().volumeScalar, 0.0f);
        EXPECT_LE(stateRes.value().volumeScalar, 1.0f);
        EXPECT_FALSE(stateRes.value().deviceId.empty());
    }

    auto subRes = wasapi.subscribeDeviceNotifications([](const AudioDeviceNotification&) {});
    ASSERT_TRUE(subRes.hasValue()) << subRes.error().message;
    wasapi.unsubscribeDeviceNotifications(subRes.value());
    wasapi.shutdown();
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
