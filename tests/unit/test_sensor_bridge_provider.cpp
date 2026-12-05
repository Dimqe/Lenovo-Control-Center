#include "SensorBridgeProvider.hpp"
#include "handlers/SensorBridgeServiceHandler.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <stop_token>
#include <string>

namespace {

using namespace lcc;
using namespace lcc::platform::win32;
using namespace lcc::helper;

TEST(SensorBridgeProviderTest, NotInstalledBridgeDegradesCleanlyWithoutCrash) {
    SensorBridgeConfig cfg;
    cfg.pipeName = R"(\\.\pipe\LegionSensorBridge_NonExistent_Test_v1)";
    cfg.timeout = std::chrono::milliseconds(50);

    SensorBridgeProvider provider(std::move(cfg));
    EXPECT_EQ(provider.id(), "sensor.bridge");
    EXPECT_EQ(provider.tier(), PrivilegeTier::OptionalSensorBridge);
    EXPECT_FALSE(provider.isAvailable());

    auto descRes = provider.enumerateSensors();
    ASSERT_FALSE(descRes.hasValue());
    EXPECT_TRUE(descRes.error().code == ErrorCode::UnsupportedHardware
                || descRes.error().code == ErrorCode::IpcConnectionFailed);

    std::stop_source stop;
    auto sampleRes = provider.sample(stop.get_token());
    ASSERT_FALSE(sampleRes.hasValue());
}

TEST(SensorBridgeProviderTest, ParsesValidAndUnavailableSensorsWithoutFabricatingZeros) {
    constexpr const char* kPayload = R"({
        "version": 1,
        "sensors": [
            {"id":"cpu.temp.package","name":"CPU Package","category":"cpu","unit":"°C","status":"available","value":63.5},
            {"id":"fan.chassis.1","name":"Chassis Fan 1","category":"fan","unit":"RPM","status":"unavailable","value":null},
            {"id":"mobo.vrm.temp","name":"VRM Temp","category":"motherboard","unit":"°C","status":"error","value":null}
        ]
    })";

    SensorBridgeConfig cfg;
    cfg.customAvailabilityProbe = []() { return true; };
    cfg.customTransport = [](std::string_view req, std::chrono::milliseconds, std::stop_token) {
        EXPECT_NE(req.find(R"("op":"snapshot")"), std::string_view::npos);
        return Result<std::string>::ok(kPayload);
    };

    SensorBridgeProvider provider(std::move(cfg));
    EXPECT_TRUE(provider.isAvailable());

    auto descRes = provider.enumerateSensors();
    ASSERT_TRUE(descRes.hasValue());
    ASSERT_EQ(descRes.value().size(), 3u);
    EXPECT_EQ(descRes.value()[0].id, "bridge.cpu.temp.package");
    EXPECT_EQ(descRes.value()[0].sourceTier, PrivilegeTier::OptionalSensorBridge);

    std::stop_source stop;
    auto sampleRes = provider.sample(stop.get_token());
    ASSERT_TRUE(sampleRes.hasValue());
    ASSERT_EQ(sampleRes.value().size(), 3u);

    EXPECT_EQ(sampleRes.value()[0].status, SensorAvailability::Available);
    EXPECT_DOUBLE_EQ(sampleRes.value()[0].value, 63.5);

    EXPECT_EQ(sampleRes.value()[1].status, SensorAvailability::Unavailable);
    EXPECT_TRUE(std::isnan(sampleRes.value()[1].value));

    EXPECT_EQ(sampleRes.value()[2].status, SensorAvailability::ReadError);
    EXPECT_TRUE(std::isnan(sampleRes.value()[2].value));
}

TEST(SensorBridgeProviderTest, RejectsOversizedAndMalformedPayloads) {
    // Oversized > 256 KiB
    const std::string huge(SensorBridgeConfig::kMaxFrameBytes + 16u, 'x');
    auto overRes = SensorBridgeProvider::parseSnapshotPayload(huge);
    ASSERT_FALSE(overRes.hasValue());
    EXPECT_EQ(overRes.error().code, ErrorCode::IpcSecurityViolation);

    // Malformed JSON
    auto badJson = SensorBridgeProvider::parseSnapshotPayload("{invalid");
    ASSERT_FALSE(badJson.hasValue());
    EXPECT_EQ(badJson.error().code, ErrorCode::InvalidArgument);

    // Wrong schema version
    auto badSchema = SensorBridgeProvider::parseSnapshotPayload(R"({"version":99,"sensors":[]})");
    ASSERT_FALSE(badSchema.hasValue());
    EXPECT_EQ(badSchema.error().code, ErrorCode::InvalidArgument);
}

TEST(SensorBridgeProviderTest, HandlesTimeoutCrashAndCleanRecovery) {
    std::atomic<int> phase{0};
    SensorBridgeConfig cfg;
    cfg.customTransport = [&phase](std::string_view, std::chrono::milliseconds, std::stop_token) -> Result<std::string> {
        const int p = phase.load();
        if (p == 0) {
            return Result<std::string>::err(Error{ErrorCode::ProviderTimeout, "Bridge timed out", 0, "mock"});
        }
        if (p == 1) {
            return Result<std::string>::err(Error{ErrorCode::IpcConnectionFailed, "Bridge crashed", 109, "mock"});
        }
        return Result<std::string>::ok(
            R"({"version":1,"sensors":[{"id":"cpu.temp.package","name":"CPU","category":"cpu","unit":"°C","status":"available","value":55.0}]})");
    };

    SensorBridgeProvider provider(std::move(cfg));
    std::stop_source stop;

    auto r0 = provider.sample(stop.get_token());
    ASSERT_FALSE(r0.hasValue());
    EXPECT_EQ(r0.error().code, ErrorCode::ProviderTimeout);

    phase.store(1);
    auto r1 = provider.sample(stop.get_token());
    ASSERT_FALSE(r1.hasValue());
    EXPECT_EQ(r1.error().code, ErrorCode::IpcConnectionFailed);

    // Recovery after Bridge restarts
    phase.store(2);
    auto r2 = provider.sample(stop.get_token());
    ASSERT_TRUE(r2.hasValue());
    ASSERT_EQ(r2.value().size(), 1u);
    EXPECT_DOUBLE_EQ(r2.value()[0].value, 55.0);
}

TEST(SensorBridgeProviderTest, StopTokenCancelsBeforeTransport) {
    bool called = false;
    SensorBridgeConfig cfg;
    cfg.customTransport = [&called](std::string_view, std::chrono::milliseconds, std::stop_token) {
        called = true;
        return Result<std::string>::ok("{}");
    };
    SensorBridgeProvider provider(std::move(cfg));
    std::stop_source stop;
    stop.request_stop();

    auto res = provider.sample(stop.get_token());
    ASSERT_FALSE(res.hasValue());
    EXPECT_EQ(res.error().code, ErrorCode::Cancelled);
    EXPECT_FALSE(called);
}

TEST(SensorBridgeServiceHandlerTest, EnforcesRs01OptInLockAndAllowlist) {
    const auto optIn = SensorBridgeProvider::optInInfo();
    EXPECT_FALSE(optIn.rs01Verified);
    EXPECT_FALSE(optIn.optInUnlocked);
    EXPECT_NE(optIn.warningSummary.find("HVCI"), std::string::npos);
    EXPECT_NE(optIn.warningSummary.find("Defender"), std::string::npos);
    EXPECT_NE(optIn.warningSummary.find("anti-cheat"), std::string::npos);
    EXPECT_NE(optIn.warningSummary.find("MPL-2.0"), std::string::npos);

    int uninstallCalls = 0;
    BridgeServiceControlBackend backend;
    backend.queryStatus = []() { return Result<BridgeServiceState>::ok(BridgeServiceState::NotInstalled); };
    backend.stopService = []() { return Result<void>::ok(); };
    backend.uninstallService = [&uninstallCalls]() {
        ++uninstallCalls;
        return Result<void>::ok();
    };

    SensorBridgeServiceHandler handler(std::move(backend));
    EXPECT_EQ(handler.supportedCommand(), PrivilegedCommand::SensorBridgeManageService);
    EXPECT_FALSE(SensorBridgeServiceHandler::isRs01InstallUnlocked());

    // install & start are strictly blocked by RS-01
    lcc::ipc::ValidatedCommand installCmd{
        PrivilegedCommand::SensorBridgeManageService,
        "sensor_bridge.manage_service",
        lcc::ipc::SensorBridgeManageServiceParams{lcc::ipc::SensorBridgeOperation::Install}};
    auto installRes = handler.execute(installCmd);
    ASSERT_FALSE(installRes.hasValue());
    EXPECT_EQ(installRes.error().code, ErrorCode::UnsupportedHardware);

    lcc::ipc::ValidatedCommand startCmd{
        PrivilegedCommand::SensorBridgeManageService,
        "sensor_bridge.manage_service",
        lcc::ipc::SensorBridgeManageServiceParams{lcc::ipc::SensorBridgeOperation::Start}};
    auto startRes = handler.execute(startCmd);
    ASSERT_FALSE(startRes.hasValue());
    EXPECT_EQ(startRes.error().code, ErrorCode::UnsupportedHardware);

    // wrong command rejected
    lcc::ipc::ValidatedCommand wrongCmd{
        PrivilegedCommand::CleanerPurgeWindowsTemp,
        "cleaner.purge_windows_temp",
        lcc::ipc::CleanerPurgeWindowsTempParams{}};
    auto badRes = handler.execute(wrongCmd);
    ASSERT_FALSE(badRes.hasValue());
    EXPECT_EQ(badRes.error().code, ErrorCode::IpcUnauthorizedCommand);

    // query & safe uninstall work
    lcc::ipc::ValidatedCommand queryCmd{
        PrivilegedCommand::SensorBridgeManageService,
        "sensor_bridge.manage_service",
        lcc::ipc::SensorBridgeManageServiceParams{lcc::ipc::SensorBridgeOperation::Query}};
    auto statusRes = handler.execute(queryCmd);
    ASSERT_TRUE(statusRes.hasValue());
    EXPECT_NE(statusRes.value().find("not_installed"), std::string::npos);

    lcc::ipc::ValidatedCommand uninstallCmd{
        PrivilegedCommand::SensorBridgeManageService,
        "sensor_bridge.manage_service",
        lcc::ipc::SensorBridgeManageServiceParams{lcc::ipc::SensorBridgeOperation::Uninstall}};
    auto uninstallRes = handler.execute(uninstallCmd);
    ASSERT_TRUE(uninstallRes.hasValue());
    EXPECT_EQ(uninstallCalls, 1);
}

} // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
