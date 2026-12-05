#include "DashboardViewModel.hpp"
#include "TelemetryHub.hpp"

#include <QCoreApplication>
#include <QSignalSpy>
#include <QTest>
#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace lcc;
using namespace lcc::app;

class FakeTelemetryHub final : public ITelemetryHub {
public:
    void registerProvider(std::shared_ptr<ISensorProvider>) override {}

    [[nodiscard]] std::vector<SensorDescriptor> listSensors() const override { return {}; }

    [[nodiscard]] std::optional<SensorSample> latest(std::string_view sensorId) const override {
        std::scoped_lock lock(mutex_);
        auto it = history_.find(std::string(sensorId));
        if (it == history_.end() || it->second.empty()) {
            return std::nullopt;
        }
        return it->second.back();
    }

    [[nodiscard]] std::vector<SensorSample> history(std::string_view sensorId, size_t maxSamples) const override {
        std::scoped_lock lock(mutex_);
        auto it = history_.find(std::string(sensorId));
        if (it == history_.end()) {
            return {};
        }
        const auto& vec = it->second;
        if (vec.size() <= maxSamples) {
            return vec;
        }
        return std::vector<SensorSample>(vec.end() - static_cast<std::ptrdiff_t>(maxSamples), vec.end());
    }

    [[nodiscard]] std::vector<ProviderHealth> providerHealth() const override {
        std::scoped_lock lock(mutex_);
        return health_;
    }

    [[nodiscard]] uint64_t subscribe(std::function<void(const std::vector<SensorSample>&)> cb) override {
        std::scoped_lock lock(mutex_);
        const uint64_t id = nextId_++;
        subscribers_[id] = std::move(cb);
        return id;
    }

    void unsubscribe(uint64_t subscriptionId) override {
        std::scoped_lock lock(mutex_);
        subscribers_.erase(subscriptionId);
        ++unsubscribeCount;
    }

    void setHealth(std::vector<ProviderHealth> h) {
        std::scoped_lock lock(mutex_);
        health_ = std::move(h);
    }

    void pushBatch(const std::vector<SensorSample>& batch) {
        std::vector<std::function<void(const std::vector<SensorSample>&)>> cbs;
        {
            std::scoped_lock lock(mutex_);
            for (const auto& s : batch) {
                history_[s.sensorId].push_back(s);
            }
            for (const auto& [_, cb] : subscribers_) {
                cbs.push_back(cb);
            }
        }
        for (const auto& cb : cbs) {
            cb(batch);
        }
    }

    [[nodiscard]] size_t subscriberCount() const {
        std::scoped_lock lock(mutex_);
        return subscribers_.size();
    }

    int unsubscribeCount{0};

private:
    mutable std::mutex mutex_;
    uint64_t nextId_{1};
    std::unordered_map<uint64_t, std::function<void(const std::vector<SensorSample>&)>> subscribers_;
    std::unordered_map<std::string, std::vector<SensorSample>> history_;
    std::vector<ProviderHealth> health_;
};

SensorSample makeSample(std::string id, double value, SensorAvailability status = SensorAvailability::Available) {
    SensorSample s;
    s.sensorId = std::move(id);
    s.value = value;
    s.status = status;
    s.errorCode = (status == SensorAvailability::Available) ? ErrorCode::None : ErrorCode::UnsupportedHardware;
    return s;
}

TEST(DashboardViewModelTest, FormatsNvmlAndWinApiMetricsAccurately) {
    auto hub = std::make_shared<FakeTelemetryHub>();
    hub->setHealth({
        ProviderHealth{"winapi.telemetry", true, false, 0, 100, ErrorCode::None},
        ProviderHealth{"nvml.gpu", true, false, 0, 100, ErrorCode::None},
    });

    DashboardViewModel vm(
        hub,
        QStringLiteral("NVIDIA GeForce RTX 4060 Laptop GPU"),
        QStringLiteral("610.47"),
        true,
        50);

    hub->pushBatch({
        makeSample("cpu.pdh.utilization", 34.0),
        makeSample("cpu.ntpower.current_mhz", 3450.0),
        makeSample("memory.winapi.load_pct", 52.0),
        makeSample("memory.winapi.used_mb", 16384.0),
        makeSample("memory.winapi.total_mb", 32768.0),
        makeSample("storage.pdh.active_pct", 7.0),
        makeSample("storage.pdh.read_mbs", 14.5),
        makeSample("storage.pdh.write_mbs", 2.3),
        makeSample("system.pdh.net_recv_mbs", 1.25),
        makeSample("system.pdh.net_sent_mbs", 0.50),
        makeSample("power.winapi.ac_online", 1.0),
        makeSample("power.winapi.battery_pct", 98.0),
        makeSample("gpu.nvml.0.utilization.gpu", 28.0),
        makeSample("gpu.nvml.0.utilization.memory", 9.0),
        makeSample("gpu.nvml.0.temp", 44.0),
        makeSample("gpu.nvml.0.temp.hotspot", std::numeric_limits<double>::quiet_NaN(), SensorAvailability::Unavailable),
        makeSample("gpu.nvml.0.temp.memory", std::numeric_limits<double>::quiet_NaN(), SensorAvailability::Unavailable),
        makeSample("gpu.nvml.0.vram.total", 8188.0),
        makeSample("gpu.nvml.0.vram.used", 1357.0),
        makeSample("gpu.nvml.0.vram.free", 6598.0),
        makeSample("gpu.nvml.0.vram.reserved", 232.0),
        makeSample("gpu.nvml.0.clock.graphics", 1215.0),
        makeSample("gpu.nvml.0.clock.graphics.max", 3105.0),
        makeSample("gpu.nvml.0.clock.memory", 7001.0),
        makeSample("gpu.nvml.0.clock.memory.max", 8001.0),
        makeSample("gpu.nvml.0.clock.sm", 1215.0),
        makeSample("gpu.nvml.0.clock.video", 1140.0),
        makeSample("gpu.nvml.0.power.usage", 18.4),
        makeSample("gpu.nvml.0.power.limit", 120.0),
        makeSample("gpu.nvml.0.power.average", 18.1),
        makeSample("gpu.nvml.0.power.instant", 19.2),
        makeSample("gpu.nvml.0.fan.speed", std::numeric_limits<double>::quiet_NaN(), SensorAvailability::Unavailable),
        makeSample("gpu.nvml.0.pcie.gen", 4.0),
        makeSample("gpu.nvml.0.pcie.width", 8.0),
        makeSample("gpu.nvml.0.pcie.tx", 2048.0),
        makeSample("gpu.nvml.0.pcie.rx", 4096.0),
        makeSample("gpu.nvml.0.pstate", 3.0),
    });
    vm.flushNow();

    EXPECT_EQ(vm.cpuLoadText(), QStringLiteral("34%"));
    EXPECT_EQ(vm.cpuSubText(), QStringLiteral("3.45 GHz"));
    EXPECT_EQ(vm.gpuLoadText(), QStringLiteral("28%"));
    EXPECT_EQ(vm.gpuSubText(), QStringLiteral("44 °C · 18.4 W"));
    EXPECT_EQ(vm.ramLoadText(), QStringLiteral("52%"));
    EXPECT_EQ(vm.ramSubText(), QStringLiteral("16.0 / 32.0 GB"));
    EXPECT_EQ(vm.diskActiveText(), QStringLiteral("7%"));
    EXPECT_EQ(vm.gpuTempText(), QStringLiteral("44 °C"));
    EXPECT_EQ(vm.gpuVramText(), QStringLiteral("1357 / 8188 MiB"));
    EXPECT_EQ(vm.gpuVramDetailText(), QStringLiteral("Free 6598 MiB · Reserved 232 MiB"));
    EXPECT_EQ(vm.gpuClockGraphicsText(), QStringLiteral("1215 MHz (Max 3105)"));
    EXPECT_EQ(vm.gpuClockMemoryText(), QStringLiteral("7001 MHz (Max 8001)"));
    EXPECT_EQ(vm.gpuPowerText(), QStringLiteral("18.4 W / 120 W"));
    EXPECT_EQ(vm.gpuPowerExtraText(), QStringLiteral("Avg 18.1 W · Inst 19.2 W"));
    EXPECT_EQ(vm.gpuPcieText(), QStringLiteral("Gen 4 x8 · TX 2.0 / RX 4.0 MB/s"));
    EXPECT_EQ(vm.gpuPstateText(), QStringLiteral("P3"));
    EXPECT_EQ(vm.powerSourceText(), QStringLiteral("AC Power · 98%"));
    EXPECT_EQ(vm.providerHealthList().size(), 2);

    // Unsupported metrics must never invent zero
    EXPECT_EQ(vm.gpuHotspotText(), QStringLiteral("Unavailable"));
    EXPECT_EQ(vm.gpuHotspotStatus(), QStringLiteral("unavailable"));
    EXPECT_EQ(vm.gpuMemTempText(), QStringLiteral("Unavailable"));
    EXPECT_EQ(vm.gpuFanSpeedText(), QStringLiteral("Unavailable"));
    EXPECT_EQ(vm.gpuFanSpeedStatus(), QStringLiteral("unavailable"));
}

TEST(DashboardViewModelTest, HandlesStaleReadErrorAndPdhGpuFallback) {
    auto hub = std::make_shared<FakeTelemetryHub>();
    DashboardViewModel vm(hub, {}, {}, false, 50);

    hub->pushBatch({
        makeSample("cpu.pdh.utilization", 15.0, SensorAvailability::Stale),
        makeSample("gpu.pdh.utilization", 22.0, SensorAvailability::Available),
        makeSample("gpu.pdh.vram_dedicated_mb", 512.0, SensorAvailability::Available),
        makeSample("gpu.nvml.0.power.usage", std::numeric_limits<double>::quiet_NaN(), SensorAvailability::ReadError),
    });
    vm.flushNow();

    EXPECT_TRUE(vm.hasStaleSensors());
    EXPECT_EQ(vm.cpuStatus(), QStringLiteral("stale"));
    EXPECT_EQ(vm.cpuLoadText(), QStringLiteral("15%"));
    EXPECT_FALSE(vm.nvmlAvailable());
    EXPECT_EQ(vm.gpuLoadText(), QStringLiteral("22%"));
    EXPECT_EQ(vm.gpuSubText(), QStringLiteral("512 MB VRAM (PDH)"));
    EXPECT_EQ(vm.gpuPowerText(), QStringLiteral("Error"));
    EXPECT_EQ(vm.gpuPowerStatus(), QStringLiteral("error"));
}

TEST(DashboardViewModelTest, CoalescesRapidBurstsToAtMostFlushRate) {
    auto hub = std::make_shared<FakeTelemetryHub>();
    DashboardViewModel vm(hub, {}, {}, false, 120);
    QSignalSpy spy(&vm, &DashboardViewModel::telemetryUpdated);

    for (int i = 1; i <= 25; ++i) {
        hub->pushBatch({makeSample("cpu.pdh.utilization", static_cast<double>(i))});
    }

    QCoreApplication::processEvents();
    // First queued flush fires immediately, subsequent burst updates coalesce into the timer
    EXPECT_LE(spy.count(), 2);

    QTest::qWait(180);
    EXPECT_GE(spy.count(), 1);
    EXPECT_LE(spy.count(), 3);
    EXPECT_EQ(vm.cpuLoadText(), QStringLiteral("25%"));
}

TEST(DashboardViewModelTest, HistoryWindowTrimsSamplesCorrectly) {
    auto hub = std::make_shared<FakeTelemetryHub>();
    DashboardViewModel vm(hub, {}, {}, false, 50);

    for (int i = 0; i < 350; ++i) {
        hub->pushBatch({makeSample("cpu.pdh.utilization", static_cast<double>(i % 100))});
    }
    vm.flushNow();

    EXPECT_EQ(vm.historyWindowSeconds(), 60);
    EXPECT_EQ(vm.cpuHistory().size(), 60);

    vm.setHistoryWindowSeconds(300);
    EXPECT_EQ(vm.historyWindowSeconds(), 300);
    EXPECT_EQ(vm.cpuHistory().size(), 300);

    vm.setHistoryWindowSeconds(600);
    EXPECT_EQ(vm.historyWindowSeconds(), 600);
    EXPECT_EQ(vm.cpuHistory().size(), 350);
}

TEST(DashboardViewModelTest, ShutdownUnsubscribesAndIsIdempotent) {
    auto hub = std::make_shared<FakeTelemetryHub>();
    DashboardViewModel vm(hub, {}, {}, false, 50);
    EXPECT_EQ(hub->subscriberCount(), 1u);

    vm.shutdown();
    EXPECT_EQ(hub->subscriberCount(), 0u);
    EXPECT_EQ(hub->unsubscribeCount, 1);

    vm.shutdown();
    EXPECT_EQ(hub->unsubscribeCount, 1);

    // Pushing after shutdown must not crash or emit
    QSignalSpy spy(&vm, &DashboardViewModel::telemetryUpdated);
    hub->pushBatch({makeSample("cpu.pdh.utilization", 99.0)});
    QCoreApplication::processEvents();
    EXPECT_EQ(spy.count(), 0);
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
