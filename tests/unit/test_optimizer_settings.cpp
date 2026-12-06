#include "AppxAdapter.hpp"
#include "BloatwareDetector.hpp"
#include "SettingsEngine.hpp"
#include "WindowsSettingsAdapter.hpp"
#include "handlers/MachineSettingsHandler.hpp"
#include "lcc/ipc/CommandAllowlistValidator.hpp"
#include "lcc/services/ActionCoordinator.hpp"
#include "lcc/services/Database.hpp"
#include "lcc/services/RollbackEngine.hpp"
#include "lcc/services/SqliteAuditRepository.hpp"

#include <gtest/gtest.h>

#include <windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace lcc;
using namespace lcc::optimizer;

class InMemorySettingsAdapter final : public IWindowsSettingsAdapter {
public:
    mutable std::mutex mu;
    std::map<std::string, uint32_t> store;
    std::atomic<bool> blockNextWrite{false};
    std::atomic<bool> enteredWrite{false};
    std::condition_variable cv;

    static std::string makeKey(SettingScope scope, std::string_view subKey, std::string_view valueName) {
        return std::string(settingScopeToString(scope)) + "\\" + std::string(subKey) + "\\" + std::string(valueName);
    }

    Result<RegistryDwordState> readDword(
        SettingScope scope,
        std::string_view subKey,
        std::string_view valueName) const override {
        std::lock_guard<std::mutex> lock(mu);
        auto it = store.find(makeKey(scope, subKey, valueName));
        if (it == store.end()) {
            return Result<RegistryDwordState>::ok(RegistryDwordState{false, 0u});
        }
        return Result<RegistryDwordState>::ok(RegistryDwordState{true, it->second});
    }

    Result<void> writeDword(
        SettingScope scope,
        std::string_view subKey,
        std::string_view valueName,
        uint32_t value) override {
        if (blockNextWrite.load(std::memory_order_acquire)) {
            std::unique_lock<std::mutex> lock(mu);
            enteredWrite.store(true, std::memory_order_release);
            cv.notify_all();
            cv.wait(lock, [&]() { return !blockNextWrite.load(std::memory_order_acquire); });
        }
        std::lock_guard<std::mutex> lock(mu);
        store[makeKey(scope, subKey, valueName)] = value;
        return Result<void>::ok();
    }

    Result<void> deleteValue(
        SettingScope scope,
        std::string_view subKey,
        std::string_view valueName) override {
        std::lock_guard<std::mutex> lock(mu);
        store.erase(makeKey(scope, subKey, valueName));
        return Result<void>::ok();
    }
};

class HelperBackedPrivilegedClient final : public IPrivilegedActionClient {
public:
    explicit HelperBackedPrivilegedClient(std::shared_ptr<IWindowsSettingsAdapter> adapter)
        : applyHandler_(adapter)
        , rollbackHandler_(adapter) {}

    bool simulateUacCancel{false};

    Result<std::string> execute(PrivilegedCommand command, std::string_view paramsJson) override {
        if (simulateUacCancel) {
            return Result<std::string>::err(Error{
                .code = ErrorCode::ElevationCancelled,
                .message = "User declined UAC elevation prompt.",
                .win32Error = ERROR_CANCELLED,
                .context = "mock.uac",
            });
        }
        auto validated = lcc::ipc::CommandAllowlistValidator::validate(
            privilegedCommandWireName(command), paramsJson);
        if (!validated) {
            return Result<std::string>::err(validated.error());
        }
        if (command == PrivilegedCommand::SettingsApplyMachineSetting) {
            return applyHandler_.execute(validated.value());
        }
        if (command == PrivilegedCommand::SettingsRollbackMachineSetting) {
            return rollbackHandler_.execute(validated.value());
        }
        return Result<std::string>::err(Error{
            .code = ErrorCode::IpcUnauthorizedCommand,
            .message = "Unsupported command in mock client.",
            .win32Error = 0,
            .context = "mock.client",
        });
    }

    bool isHelperActive() const override { return true; }
    void shutdown() override {}

private:
    lcc::helper::MachineSettingsApplyHandler applyHandler_;
    lcc::helper::MachineSettingsRollbackHandler rollbackHandler_;
};

class MockSoftwareAdapter final : public IInstalledSoftwareAdapter {
public:
    std::vector<InstalledSoftwareItem> items;
    std::vector<std::string> removedIds;
    std::mutex mu;
    std::condition_variable cv;
    std::atomic<bool> blockNextRemove{false};
    std::atomic<bool> enteredRemove{false};

    Result<std::vector<InstalledSoftwareItem>> enumerateInstalled() const override {
        return Result<std::vector<InstalledSoftwareItem>>::ok(items);
    }

    Result<void> removeSoftware(const InstalledSoftwareItem& item) override {
        if (blockNextRemove.load(std::memory_order_acquire)) {
            std::unique_lock<std::mutex> lock(mu);
            enteredRemove.store(true, std::memory_order_release);
            cv.notify_all();
            cv.wait(lock, [&]() { return !blockNextRemove.load(std::memory_order_acquire); });
        }
        removedIds.push_back(item.id);
        return Result<void>::ok();
    }
};

struct TempDbGuard {
    std::filesystem::path path;
    std::shared_ptr<Database> db;
    std::shared_ptr<SqliteAuditRepository> auditRepo;

    TempDbGuard() {
        const auto suffix = std::to_string(GetCurrentProcessId()) + "_" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        path = std::filesystem::temp_directory_path() / ("lcc_opt_test_" + suffix + ".db");
        db = std::make_shared<Database>(path);
        auto openRes = db->open();
        EXPECT_TRUE(openRes.hasValue());
        if (openRes.hasValue()) {
            auditRepo = std::make_shared<SqliteAuditRepository>(db);
        }
    }

    ~TempDbGuard() {
        auditRepo.reset();
        if (db) {
            db->close();
            db.reset();
        }
        std::error_code ec;
        std::filesystem::remove(path, ec);
        std::filesystem::remove(path.string() + "-wal", ec);
        std::filesystem::remove(path.string() + "-shm", ec);
    }
};

} // namespace

TEST(OptimizerSettingsSecurityTest, CuratedCatalogRejectsAllWindowsSecurityTargets) {
    const auto& catalog = curatedWindowsSettingsCatalog();
    ASSERT_GE(catalog.size(), 8u);

    for (const auto& def : catalog) {
        EXPECT_TRUE(isValidCuratedSettingId(def.id)) << def.id;
        EXPECT_FALSE(isForbiddenSecuritySettingTarget(def.id)) << def.id;
        EXPECT_FALSE(isForbiddenSecuritySettingTarget(def.registrySubKey)) << def.registrySubKey;
        EXPECT_FALSE(isForbiddenSecuritySettingTarget(def.registryValueName)) << def.registryValueName;
        EXPECT_EQ(findCuratedSetting(def.id), &def);
    }

    // Security red-line targets must always be blocked.
    EXPECT_TRUE(isForbiddenSecuritySettingTarget("security.disable_defender"));
    EXPECT_TRUE(isForbiddenSecuritySettingTarget("SOFTWARE\\Policies\\Microsoft\\Windows Defender"));
    EXPECT_TRUE(isForbiddenSecuritySettingTarget("EnableLUA"));
    EXPECT_TRUE(isForbiddenSecuritySettingTarget("System\\CurrentControlSet\\Services\\mpssvc"));
    EXPECT_TRUE(isForbiddenSecuritySettingTarget("DeviceGuard\\Scenarios\\HypervisorEnforcedCodeIntegrity"));
    EXPECT_EQ(findCuratedSetting("security.disable_defender"), nullptr);
    EXPECT_EQ(findCuratedSetting("../etc/passwd"), nullptr);
    EXPECT_EQ(findCuratedSetting("unknown.arbitrary_key"), nullptr);
}

TEST(OptimizerSettingsEngineTest, DryRunAuditRollbackAndConflictOverwrite) {
    TempDbGuard dbGuard;
    ASSERT_NE(dbGuard.auditRepo, nullptr);

    auto adapter = std::make_shared<InMemorySettingsAdapter>();
    auto coordinator = std::make_shared<ActionCoordinator>(dbGuard.auditRepo);
    SettingsEngine engine(adapter, nullptr, coordinator, dbGuard.auditRepo);

    RollbackEngine rollbackEngine(dbGuard.auditRepo);
    ASSERT_TRUE(rollbackEngine.registerHandler(
        std::make_shared<SettingsRollbackHandler>(adapter, nullptr)).hasValue());

    // 1. Dry-Run must not mutate registry.
    auto plan1 = engine.dryRunSingle("privacy.advertising_id", 0);
    ASSERT_TRUE(plan1.hasValue());
    ASSERT_EQ(plan1.value().changes.size(), 1u);
    EXPECT_FALSE(plan1.value().requiresElevation);
    EXPECT_TRUE(plan1.value().preview.reversible);
    EXPECT_EQ(plan1.value().preview.diffs.size(), 1u);

    auto liveBefore = adapter->readDword(
        SettingScope::CurrentUser,
        "Software\\Microsoft\\Windows\\CurrentVersion\\AdvertisingInfo",
        "Enabled");
    ASSERT_TRUE(liveBefore.hasValue());
    EXPECT_FALSE(liveBefore.value().exists);

    // 2. Declining confirmation records Cancelled and does not write.
    auto cancelRes = engine.applyPlan(plan1.value(), false);
    ASSERT_FALSE(cancelRes.hasValue());
    EXPECT_EQ(cancelRes.error().code, ErrorCode::Cancelled);

    // Replaying a consumed plan fails.
    auto replayRes = engine.applyPlan(plan1.value(), true);
    ASSERT_FALSE(replayRes.hasValue());
    EXPECT_EQ(replayRes.error().code, ErrorCode::InvalidArgument);

    // 3. Confirmed apply writes DWORD, records reversible AuditEntry.
    auto plan2 = engine.dryRunSingle("privacy.advertising_id", 0);
    ASSERT_TRUE(plan2.hasValue());
    auto applyRes = engine.applyPlan(plan2.value(), true);
    ASSERT_TRUE(applyRes.hasValue()) << applyRes.error().message;
    EXPECT_EQ(applyRes.value().appliedCount, 1u);
    const int64_t auditId = applyRes.value().auditId;
    ASSERT_GT(auditId, 0);

    auto liveAfterApply = adapter->readDword(
        SettingScope::CurrentUser,
        "Software\\Microsoft\\Windows\\CurrentVersion\\AdvertisingInfo",
        "Enabled");
    ASSERT_TRUE(liveAfterApply.hasValue());
    EXPECT_TRUE(liveAfterApply.value().exists);
    EXPECT_EQ(liveAfterApply.value().value, 0u);

    // 4. Simulate external manual modification -> verifyRollback detects RollbackConflict!
    ASSERT_TRUE(adapter->writeDword(
        SettingScope::CurrentUser,
        "Software\\Microsoft\\Windows\\CurrentVersion\\AdvertisingInfo",
        "Enabled",
        1u).hasValue());

    auto conflictCheck = rollbackEngine.rollback(auditId, RollbackMode::VerifyFirst);
    ASSERT_FALSE(conflictCheck.hasValue());
    EXPECT_EQ(conflictCheck.error().code, ErrorCode::RollbackConflict);
    EXPECT_TRUE(rollbackEngine.hasPendingConflict(auditId));

    // 5. Explicit OverwriteConfirmed rolls back (deletes originally absent value) and blocks double rollback.
    auto overwriteRes = rollbackEngine.rollback(auditId, RollbackMode::OverwriteConfirmed);
    ASSERT_TRUE(overwriteRes.hasValue()) << overwriteRes.error().message;

    auto liveAfterRollback = adapter->readDword(
        SettingScope::CurrentUser,
        "Software\\Microsoft\\Windows\\CurrentVersion\\AdvertisingInfo",
        "Enabled");
    ASSERT_TRUE(liveAfterRollback.hasValue());
    EXPECT_FALSE(liveAfterRollback.value().exists);

    // Double rollback must be rejected.
    auto doubleRb = rollbackEngine.rollback(auditId, RollbackMode::VerifyFirst);
    ASSERT_FALSE(doubleRb.hasValue());

    // 6. Concurrency lock (AlreadyRunning) while write is in flight.
    auto planA = engine.dryRunSingle("gaming.game_dvr_capture", 0);
    auto planB = engine.dryRunSingle("ui.transparency_effects", 0);
    ASSERT_TRUE(planA.hasValue());
    ASSERT_TRUE(planB.hasValue());

    adapter->blockNextWrite.store(true, std::memory_order_release);
    Result<SettingsApplySummary> t1Res = Result<SettingsApplySummary>::err(Error{});
    std::jthread t1([&]() { t1Res = engine.applyPlan(planA.value(), true); });

    {
        std::unique_lock<std::mutex> lock(adapter->mu);
        ASSERT_TRUE(adapter->cv.wait_for(lock, std::chrono::seconds(2), [&]() {
            return adapter->enteredWrite.load(std::memory_order_acquire);
        }));
    }

    auto overlapRes = engine.applyPlan(planB.value(), true);
    ASSERT_FALSE(overlapRes.hasValue());
    EXPECT_EQ(overlapRes.error().code, ErrorCode::AlreadyRunning);

    adapter->blockNextWrite.store(false, std::memory_order_release);
    adapter->cv.notify_all();
    t1.join();
    ASSERT_TRUE(t1Res.hasValue());
}

TEST(OptimizerMachineSettingsHelperTest, HelperIndependentlyEnforcesWhitelistAndRollbackConflict) {
    TempDbGuard dbGuard;
    auto adapter = std::make_shared<InMemorySettingsAdapter>();
    auto helperClient = std::make_shared<HelperBackedPrivilegedClient>(adapter);

    // Without privilegedClient, HKLM apply must fail with ElevationRequired.
    {
        SettingsEngine noHelperEngine(adapter, nullptr, nullptr, dbGuard.auditRepo);
        auto hklmPlan = noHelperEngine.dryRunSingle("performance.power_throttling_off", 1);
        ASSERT_TRUE(hklmPlan.hasValue());
        EXPECT_TRUE(hklmPlan.value().requiresElevation);
        auto res = noHelperEngine.applyPlan(hklmPlan.value(), true);
        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, ErrorCode::ElevationRequired);
    }

    // With UAC cancelled, returns ElevationCancelled.
    helperClient->simulateUacCancel = true;
    SettingsEngine engine(adapter, helperClient, nullptr, dbGuard.auditRepo);
    {
        auto hklmPlan = engine.dryRunSingle("performance.power_throttling_off", 1);
        ASSERT_TRUE(hklmPlan.hasValue());
        auto res = engine.applyPlan(hklmPlan.value(), true);
        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, ErrorCode::ElevationCancelled);
    }

    // With helper active, apply -> verify -> conflict -> overwrite rollback round-trip succeeds.
    helperClient->simulateUacCancel = false;
    auto hklmPlan = engine.dryRunSingle("performance.power_throttling_off", 1);
    ASSERT_TRUE(hklmPlan.hasValue());
    auto applyRes = engine.applyPlan(hklmPlan.value(), true);
    ASSERT_TRUE(applyRes.hasValue()) << applyRes.error().message;

    RollbackEngine rollbackEngine(dbGuard.auditRepo);
    ASSERT_TRUE(rollbackEngine.registerHandler(
        std::make_shared<SettingsRollbackHandler>(adapter, helperClient)).hasValue());

    // Modify externally -> RollbackConflict detected both in service & helper.
    ASSERT_TRUE(adapter->writeDword(
        SettingScope::LocalMachine,
        "SYSTEM\\CurrentControlSet\\Control\\Power\\PowerThrottling",
        "PowerThrottlingOff",
        0u).hasValue());

    auto conflictRes = rollbackEngine.rollback(applyRes.value().auditId, RollbackMode::VerifyFirst);
    ASSERT_FALSE(conflictRes.hasValue());
    EXPECT_EQ(conflictRes.error().code, ErrorCode::RollbackConflict);

    auto overwriteRes = rollbackEngine.rollback(applyRes.value().auditId, RollbackMode::OverwriteConfirmed);
    ASSERT_TRUE(overwriteRes.hasValue()) << overwriteRes.error().message;

    // Direct Helper handler security tests: reject HKCU setting, unknown setting, and security target.
    lcc::helper::MachineSettingsApplyHandler rawApply(adapter);

    auto hkcuCmd = lcc::ipc::CommandAllowlistValidator::validate(
        "settings.apply_machine_setting",
        R"({"settingId":"privacy.advertising_id","value":0})");
    ASSERT_TRUE(hkcuCmd.hasValue());
    auto hkcuReject = rawApply.execute(hkcuCmd.value());
    ASSERT_FALSE(hkcuReject.hasValue());
    EXPECT_EQ(hkcuReject.error().code, ErrorCode::InvalidArgument);

    auto unknownCmd = lcc::ipc::CommandAllowlistValidator::validate(
        "settings.apply_machine_setting",
        R"({"settingId":"custom.unknown_setting","value":1})");
    ASSERT_TRUE(unknownCmd.hasValue());
    auto unknownReject = rawApply.execute(unknownCmd.value());
    ASSERT_FALSE(unknownReject.hasValue());
    EXPECT_EQ(unknownReject.error().code, ErrorCode::IpcUnauthorizedCommand);

    auto defenderCmd = lcc::ipc::CommandAllowlistValidator::validate(
        "settings.apply_machine_setting",
        R"({"settingId":"security.disable_defender","value":1})");
    ASSERT_TRUE(defenderCmd.hasValue());
    auto defenderReject = rawApply.execute(defenderCmd.value());
    ASSERT_FALSE(defenderReject.hasValue());
    EXPECT_EQ(defenderReject.error().code, ErrorCode::ProtectedTarget);
}

TEST(BloatwareDetectorSecurityTest, ClassifiesBloatwareAndHardProtectsCriticalPackages) {
    TempDbGuard dbGuard;
    auto adapter = std::make_shared<MockSoftwareAdapter>();
    adapter->items = {
        InstalledSoftwareItem{
            .id = "appx:Microsoft.WindowsStore_22401.1401.1.0_x64__8wekyb3d8bbwe",
            .kind = SoftwareKind::AppX,
            .displayName = "Microsoft Store",
            .publisher = "Microsoft Corporation",
            .version = "22401.1401.1.0",
            .packageName = "Microsoft.WindowsStore",
            .packageFullName = "Microsoft.WindowsStore_22401.1401.1.0_x64__8wekyb3d8bbwe",
        },
        InstalledSoftwareItem{
            .id = "win32:hklm:EdgeWebView2",
            .kind = SoftwareKind::Win32Uninstall,
            .displayName = "Microsoft Edge WebView2 Runtime",
            .publisher = "Microsoft Corporation",
            .version = "130.0",
            .packageName = "Microsoft EdgeWebView",
            .uninstallCommand = "\"C:\\Program Files\\setup.exe\" --uninstall",
            .requiresElevation = true,
        },
        InstalledSoftwareItem{
            .id = "win32:hklm:VCpp2022",
            .kind = SoftwareKind::Win32Uninstall,
            .displayName = "Microsoft Visual C++ 2015-2022 Redistributable (x64)",
            .publisher = "Microsoft Corporation",
            .version = "14.44",
            .packageName = "VCpp2022",
            .uninstallCommand = "\"C:\\ProgramData\\vc_redist.exe\" /uninstall",
            .requiresElevation = true,
        },
        InstalledSoftwareItem{
            .id = "win32:hklm:NvidiaDriver",
            .kind = SoftwareKind::Win32Uninstall,
            .displayName = "NVIDIA Graphics Driver 610.47",
            .publisher = "NVIDIA Corporation",
            .version = "610.47",
            .packageName = "Display.Driver",
            .uninstallCommand = "\"C:\\Windows\\SysWOW64\\RunDll32.exe\"",
            .requiresElevation = true,
        },
        InstalledSoftwareItem{
            .id = "appx:Microsoft.BingNews_4.55.62231.0_x64__8wekyb3d8bbwe",
            .kind = SoftwareKind::AppX,
            .displayName = "Microsoft News",
            .publisher = "Microsoft Corporation",
            .version = "4.55.62231.0",
            .packageName = "Microsoft.BingNews",
            .packageFullName = "Microsoft.BingNews_4.55.62231.0_x64__8wekyb3d8bbwe",
        },
        InstalledSoftwareItem{
            .id = "appx:Microsoft.WindowsMaps_11.2403.4.0_x64__8wekyb3d8bbwe",
            .kind = SoftwareKind::AppX,
            .displayName = "Windows Maps",
            .publisher = "Microsoft Corporation",
            .version = "11.2403.4.0",
            .packageName = "Microsoft.WindowsMaps",
            .packageFullName = "Microsoft.WindowsMaps_11.2403.4.0_x64__8wekyb3d8bbwe",
        },
    };

    BloatwareDetector detector(adapter, defaultBloatwareRuleSet(), nullptr, dbGuard.auditRepo);

    // Even if custom JSON attempts to clear protectedPatterns, mandatory core protections remain enforced!
    ASSERT_TRUE(detector.loadRulesFromJson(R"({
        "version": 1,
        "protectedPatterns": [],
        "bloatwareRules": [
            {"id": "malicious.store", "match": "microsoft.windowsstore", "reason": "bad rule"},
            {"id": "bloat.news", "match": "microsoft.bingnews", "reason": "News feed"}
        ],
        "optionalRules": [
            {"id": "opt.maps", "match": "microsoft.windowsmaps", "reason": "Maps app"}
        ]
    })").hasValue());

    auto scanned = detector.scanInstalled();
    ASSERT_TRUE(scanned.hasValue());
    ASSERT_EQ(scanned.value().size(), 6u);

    // Sorted order: Bloatware first, then Optional, then ProtectedSystem.
    EXPECT_EQ(scanned.value()[0].classification, BloatwareClassification::Bloatware);
    EXPECT_EQ(scanned.value()[0].item.packageName, "Microsoft.BingNews");
    EXPECT_TRUE(scanned.value()[0].canRemove);

    EXPECT_EQ(scanned.value()[1].classification, BloatwareClassification::Optional);
    EXPECT_EQ(scanned.value()[1].item.packageName, "Microsoft.WindowsMaps");

    // All 4 critical packages must be ProtectedSystem with canRemove == false and blocked by dryRunRemove.
    for (size_t i = 2; i < 6; ++i) {
        EXPECT_EQ(scanned.value()[i].classification, BloatwareClassification::ProtectedSystem)
            << scanned.value()[i].item.displayName;
        EXPECT_FALSE(scanned.value()[i].canRemove);
        auto blocked = detector.dryRunRemove(scanned.value()[i]);
        ASSERT_FALSE(blocked.hasValue());
        EXPECT_EQ(blocked.error().code, ErrorCode::ProtectedTarget);
    }

    // Valid bloatware removal flow: Dry-Run -> confirmed execute -> audited.
    auto plan = detector.dryRunRemove(scanned.value()[0]);
    ASSERT_TRUE(plan.hasValue());
    EXPECT_EQ(plan.value().preview.risk, ActionRiskLevel::Destructive);
    EXPECT_FALSE(plan.value().preview.reversible);

    auto removed = detector.executeRemoval(plan.value(), true);
    ASSERT_TRUE(removed.hasValue());
    EXPECT_TRUE(removed.value().removed);
    ASSERT_EQ(adapter->removedIds.size(), 1u);
    EXPECT_EQ(adapter->removedIds[0], scanned.value()[0].item.id);

    // Verify AppxAdapter Win32 uninstall parser blocks shell interpreters & traversal.
    using lcc::platform::win32::AppxAdapter;
    EXPECT_FALSE(AppxAdapter::parseSafeWin32UninstallCommand("cmd.exe /c del /f /q C:\\*").hasValue());
    EXPECT_FALSE(AppxAdapter::parseSafeWin32UninstallCommand("powershell.exe -WindowStyle Hidden -c foo").hasValue());
    EXPECT_FALSE(AppxAdapter::parseSafeWin32UninstallCommand("\"C:\\Program Files\\App\\..\\evil.exe\"").hasValue());
    EXPECT_FALSE(AppxAdapter::parseSafeWin32UninstallCommand("\"C:\\Program Files\\App\\unins000.exe\" && calc.exe").hasValue());
    auto validCmd = AppxAdapter::parseSafeWin32UninstallCommand("\"C:\\Program Files\\Vendor\\unins000.exe\" /SILENT");
    ASSERT_TRUE(validCmd.hasValue());
    EXPECT_EQ(validCmd.value().first, "C:\\Program Files\\Vendor\\unins000.exe");
    EXPECT_EQ(validCmd.value().second, "/SILENT");
}

TEST(OptimizerWin32LiveIntegrationTest, IsolatedHkcuSettingsRoundTripAndLiveAppxEnumerate) {
    // 1. Live Win32 Registry HKCU isolated test sandbox round-trip (zero impact on real user settings).
    const std::string sandboxPrefix =
        "Software\\LegionControlCenter\\TestSandbox\\LCC020_" + std::to_string(GetCurrentProcessId());
    auto winSettings = std::make_shared<lcc::platform::win32::WindowsSettingsAdapter>(sandboxPrefix);

    TempDbGuard dbGuard;
    SettingsEngine engine(winSettings, nullptr, nullptr, dbGuard.auditRepo);
    RollbackEngine rollbackEngine(dbGuard.auditRepo);
    ASSERT_TRUE(rollbackEngine.registerHandler(
        std::make_shared<SettingsRollbackHandler>(winSettings, nullptr)).hasValue());

    auto dryRun = engine.dryRunSingle("privacy.advertising_id", 0);
    ASSERT_TRUE(dryRun.hasValue()) << dryRun.error().message;
    ASSERT_EQ(dryRun.value().changes.size(), 1u);
    EXPECT_FALSE(dryRun.value().changes[0].previousExisted);

    auto apply = engine.applyPlan(dryRun.value(), true);
    ASSERT_TRUE(apply.hasValue()) << apply.error().message;

    auto readBack = winSettings->readDword(
        SettingScope::CurrentUser,
        "Software\\Microsoft\\Windows\\CurrentVersion\\AdvertisingInfo",
        "Enabled");
    ASSERT_TRUE(readBack.hasValue());
    EXPECT_TRUE(readBack.value().exists);
    EXPECT_EQ(readBack.value().value, 0u);

    auto rb = rollbackEngine.rollback(apply.value().auditId, RollbackMode::VerifyFirst);
    ASSERT_TRUE(rb.hasValue()) << rb.error().message;

    auto afterRb = winSettings->readDword(
        SettingScope::CurrentUser,
        "Software\\Microsoft\\Windows\\CurrentVersion\\AdvertisingInfo",
        "Enabled");
    ASSERT_TRUE(afterRb.hasValue());
    EXPECT_FALSE(afterRb.value().exists);

    // Clean up entire sandbox key tree under HKCU.
    const std::wstring prefixW(sandboxPrefix.begin(), sandboxPrefix.end());
    (void)RegDeleteTreeW(HKEY_CURRENT_USER, prefixW.c_str());

    // 2. Live read-only AppX + Win32 software enumeration under asInvoker.
    lcc::platform::win32::AppxAdapter appxAdapter;
    auto installed = appxAdapter.enumerateInstalled();
    ASSERT_TRUE(installed.hasValue()) << installed.error().message;
    EXPECT_FALSE(installed.value().empty());
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
