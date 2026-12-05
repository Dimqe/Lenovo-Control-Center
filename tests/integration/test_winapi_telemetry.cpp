#include "TelemetryHub.hpp"
#include "WinApiTelemetryProvider.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <stop_token>
#include <string>
#include <thread>
#include <unordered_map>

namespace lcc {
namespace {

using namespace std::chrono_literals;

TEST(WinApiTelemetryIntegrationTest, EnumeratesAndSamplesCoreWindowsTelemetry) {
    WinApiTelemetryProvider provider;
    EXPECT_EQ(provider.id(), "winapi.telemetry");
    EXPECT_EQ(provider.tier(), PrivilegeTier::StandardUser);
    EXPECT_TRUE(provider.isAvailable());

    const auto enumRes = provider.enumerateSensors();
    ASSERT_TRUE(enumRes.hasValue()) << enumRes.error().message;
    ASSERT_FALSE(enumRes.value().empty());

    // First sample + short pause + second sample so PDH rate counters compute a valid delta.
    std::stop_source stopSource;
    const auto firstSample = provider.sample(stopSource.get_token());
    ASSERT_TRUE(firstSample.hasValue()) << firstSample.error().message;

    std::this_thread::sleep_for(120ms);

    const auto secondSample = provider.sample(stopSource.get_token());
    ASSERT_TRUE(secondSample.hasValue()) << secondSample.error().message;
    ASSERT_FALSE(secondSample.value().empty());

    std::unordered_map<std::string, SensorSample> byId;
    for (const auto& s : secondSample.value()) {
        EXPECT_GT(s.monotonicTimestampNs, 0) << s.sensorId;
        EXPECT_GT(s.utcTimestampMs, 0) << s.sensorId;
        EXPECT_EQ(s.status, SensorAvailability::Available) << s.sensorId;
        EXPECT_EQ(s.errorCode, ErrorCode::None) << s.sensorId;
        EXPECT_TRUE(std::isfinite(s.value)) << s.sensorId;
        byId[s.sensorId] = s;
    }

    // GlobalMemoryStatusEx sensors
    ASSERT_TRUE(byId.contains("memory.winapi.total_mb"));
    ASSERT_TRUE(byId.contains("memory.winapi.used_mb"));
    ASSERT_TRUE(byId.contains("memory.winapi.available_mb"));
    ASSERT_TRUE(byId.contains("memory.winapi.load_pct"));
    EXPECT_GT(byId["memory.winapi.total_mb"].value, 0.0);
    EXPECT_GE(byId["memory.winapi.used_mb"].value, 0.0);
    EXPECT_GE(byId["memory.winapi.load_pct"].value, 0.0);
    EXPECT_LE(byId["memory.winapi.load_pct"].value, 100.0);

    // PDH English CPU counter
    ASSERT_TRUE(byId.contains("cpu.pdh.utilization"));
    EXPECT_GE(byId["cpu.pdh.utilization"].value, 0.0);
    EXPECT_LE(byId["cpu.pdh.utilization"].value, 100.0);

    // CallNtPowerInformation(ProcessorInformation)
    ASSERT_TRUE(byId.contains("cpu.ntpower.max_mhz"));
    ASSERT_TRUE(byId.contains("cpu.ntpower.current_mhz"));
    EXPECT_GT(byId["cpu.ntpower.max_mhz"].value, 0.0);
    EXPECT_GT(byId["cpu.ntpower.current_mhz"].value, 0.0);

    // PDH Disk & Network counters (non-negative if available on host)
    if (byId.contains("storage.pdh.read_mbs")) {
        EXPECT_GE(byId["storage.pdh.read_mbs"].value, 0.0);
    }
    if (byId.contains("storage.pdh.write_mbs")) {
        EXPECT_GE(byId["storage.pdh.write_mbs"].value, 0.0);
    }
    if (byId.contains("system.pdh.net_recv_mbs")) {
        EXPECT_GE(byId["system.pdh.net_recv_mbs"].value, 0.0);
    }
    if (byId.contains("system.pdh.net_sent_mbs")) {
        EXPECT_GE(byId["system.pdh.net_sent_mbs"].value, 0.0);
    }

    // DXGI 1.4 adapter inventory & process budget
    const auto adapters = provider.dxgiAdapters();
    ASSERT_FALSE(adapters.empty());
    EXPECT_FALSE(adapters[0].name.empty());
    ASSERT_TRUE(byId.contains("gpu.dxgi.0.vram_total_mb"));
    EXPECT_GE(byId["gpu.dxgi.0.vram_total_mb"].value, 0.0);
    ASSERT_TRUE(byId.contains("gpu.dxgi.0.process_budget_mb"));
    EXPECT_GE(byId["gpu.dxgi.0.process_budget_mb"].value, 0.0);

    // PDH GPU Engine & Adapter Memory counters (when reported by WDDM 2.0+ GPU)
    if (byId.contains("gpu.pdh.utilization")) {
        EXPECT_GE(byId["gpu.pdh.utilization"].value, 0.0);
        EXPECT_LE(byId["gpu.pdh.utilization"].value, 100.0);
    }
    if (byId.contains("gpu.pdh.vram_dedicated_mb")) {
        EXPECT_GE(byId["gpu.pdh.vram_dedicated_mb"].value, 0.0);
    }
    if (byId.contains("gpu.pdh.vram_shared_mb")) {
        EXPECT_GE(byId["gpu.pdh.vram_shared_mb"].value, 0.0);
    }

    // GetSystemPowerStatus
    if (byId.contains("power.winapi.ac_online")) {
        const double ac = byId["power.winapi.ac_online"].value;
        EXPECT_TRUE(ac == 0.0 || ac == 1.0);
    }
}

TEST(WinApiTelemetryIntegrationTest, SampleHonorsStopToken) {
    WinApiTelemetryProvider provider;
    std::stop_source stopSource;
    stopSource.request_stop();

    const auto res = provider.sample(stopSource.get_token());
    ASSERT_FALSE(res.hasValue());
    EXPECT_EQ(res.error().code, ErrorCode::Cancelled);
}

TEST(WinApiTelemetryIntegrationTest, IntegratesEndToEndWithTelemetryHub) {
    TelemetryHubConfig cfg;
    cfg.pollingIntervalOverride = 100ms;

    TelemetryHub hub(cfg);
    auto provider = std::make_shared<WinApiTelemetryProvider>();
    hub.registerProvider(provider);

    std::atomic<int> batchesReceived{0};
    const uint64_t subId = hub.subscribe([&](const std::vector<SensorSample>& batch) {
        if (!batch.empty()) {
            batchesReceived.fetch_add(1, std::memory_order_acq_rel);
        }
    });

    ASSERT_TRUE(hub.start().hasValue());

    const auto deadline = std::chrono::steady_clock::now() + 2000ms;
    while (batchesReceived.load(std::memory_order_acquire) < 2 &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(20ms);
    }

    EXPECT_GE(batchesReceived.load(std::memory_order_acquire), 2);
    EXPECT_FALSE(hub.listSensors().empty());

    const auto memLatest = hub.latest("memory.winapi.load_pct");
    ASSERT_TRUE(memLatest.has_value());
    EXPECT_EQ(memLatest->status, SensorAvailability::Available);

    const auto cpuLatest = hub.latest("cpu.pdh.utilization");
    ASSERT_TRUE(cpuLatest.has_value());
    EXPECT_EQ(cpuLatest->status, SensorAvailability::Available);

    const auto health = hub.providerHealth();
    ASSERT_EQ(health.size(), 1U);
    EXPECT_EQ(health[0].providerId, "winapi.telemetry");
    EXPECT_TRUE(health[0].available);
    EXPECT_FALSE(health[0].circuitOpen);
    EXPECT_EQ(health[0].consecutiveTimeouts, 0U);
    EXPECT_GT(health[0].lastSuccessMonotonicNs, 0);

    hub.unsubscribe(subId);

    const auto stopStart = std::chrono::steady_clock::now();
    hub.stop();
    const auto stopMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - stopStart);
    EXPECT_LT(stopMs.count(), 50);
}

} // namespace
} // namespace lcc

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
