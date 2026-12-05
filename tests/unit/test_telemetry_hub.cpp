#include "TelemetryHub.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace lcc {
namespace {

using namespace std::chrono_literals;

int64_t steadyNowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

int64_t utcNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch())
        .count();
}

template <typename Pred>
bool waitUntil(Pred&& pred, std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!pred()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(5ms);
    }
    return true;
}

class FakeSensorProvider final : public ISensorProvider {
public:
    using SampleFn = std::function<Result<std::vector<SensorSample>>(std::stop_token)>;

    FakeSensorProvider(
        std::string providerId,
        std::vector<SensorDescriptor> descriptors,
        SampleFn sampleFn)
        : id_(std::move(providerId))
        , descriptors_(std::move(descriptors))
        , sampleFn_(std::move(sampleFn)) {}

    std::string id() const override { return id_; }
    PrivilegeTier tier() const override { return PrivilegeTier::StandardUser; }
    bool isAvailable() const override { return available_.load(std::memory_order_acquire); }

    Result<std::vector<SensorDescriptor>> enumerateSensors() override {
        return Result<std::vector<SensorDescriptor>>::ok(descriptors_);
    }

    Result<std::vector<SensorSample>> sample(std::stop_token stopToken) override {
        sampleCalls_.fetch_add(1, std::memory_order_acq_rel);
        std::function<Result<std::vector<SensorSample>>(std::stop_token)> fn;
        {
            std::lock_guard<std::mutex> lock(fnMutex_);
            fn = sampleFn_;
        }
        return fn(stopToken);
    }

    void setSampleFn(SampleFn fn) {
        std::lock_guard<std::mutex> lock(fnMutex_);
        sampleFn_ = std::move(fn);
    }

    void setAvailable(bool avail) {
        available_.store(avail, std::memory_order_release);
    }

    uint32_t sampleCalls() const {
        return sampleCalls_.load(std::memory_order_acquire);
    }

private:
    std::string id_;
    std::vector<SensorDescriptor> descriptors_;
    std::mutex fnMutex_;
    SampleFn sampleFn_;
    std::atomic<bool> available_{true};
    std::atomic<uint32_t> sampleCalls_{0};
};

SensorDescriptor makeTestDesc(std::string id, std::string name) {
    SensorDescriptor d;
    d.id = std::move(id);
    d.name = std::move(name);
    d.category = SensorCategory::Cpu;
    d.unit = "%";
    d.sourceTier = PrivilegeTier::StandardUser;
    d.supportsHistory = true;
    return d;
}

SensorSample makeTestSample(std::string id, double value) {
    SensorSample s;
    s.sensorId = std::move(id);
    s.value = value;
    s.monotonicTimestampNs = steadyNowNs();
    s.utcTimestampMs = utcNowMs();
    s.status = SensorAvailability::Available;
    s.errorCode = ErrorCode::None;
    return s;
}

TEST(TelemetryHubTest, PollingProfileIntervalsMatchSpecification) {
    EXPECT_EQ(telemetryProfileInterval(TelemetryPollingProfile::Active), 1000ms);
    EXPECT_EQ(telemetryProfileInterval(TelemetryPollingProfile::GamingHud), 500ms);
    EXPECT_EQ(telemetryProfileInterval(TelemetryPollingProfile::Background), 2000ms);
    EXPECT_EQ(telemetryProfileInterval(TelemetryPollingProfile::TrayLowRate), 10000ms);
    EXPECT_EQ(telemetryProfileInterval(TelemetryPollingProfile::TrayPaused), 0ms);

    TelemetryHub hub;
    EXPECT_EQ(hub.profile(), TelemetryPollingProfile::Active);
    EXPECT_EQ(hub.currentInterval(), 1000ms);

    hub.setProfile(TelemetryPollingProfile::GamingHud);
    EXPECT_EQ(hub.profile(), TelemetryPollingProfile::GamingHud);
    EXPECT_EQ(hub.currentInterval(), 500ms);

    hub.setProfile(TelemetryPollingProfile::Background);
    EXPECT_EQ(hub.currentInterval(), 2000ms);

    hub.setProfile(TelemetryPollingProfile::TrayLowRate);
    EXPECT_EQ(hub.currentInterval(), 10000ms);

    hub.setProfile(TelemetryPollingProfile::TrayPaused);
    EXPECT_EQ(hub.currentInterval(), 0ms);
}

TEST(TelemetryHubTest, RingBufferRetainsUpTo600SamplesInChronologicalOrder) {
    TelemetryHubConfig cfg;
    cfg.historyCapacity = 600;
    cfg.pollingIntervalOverride = 10ms;

    TelemetryHub hub(cfg);

    std::atomic<bool> emittedBatch{false};
    auto provider = std::make_shared<FakeSensorProvider>(
        "batch.provider",
        std::vector<SensorDescriptor>{makeTestDesc("cpu.test.util", "CPU Util")},
        [&](std::stop_token) -> Result<std::vector<SensorSample>> {
            if (emittedBatch.exchange(true)) {
                return Result<std::vector<SensorSample>>::ok({});
            }
            std::vector<SensorSample> batch;
            batch.reserve(650);
            const int64_t baseNs = steadyNowNs();
            const int64_t baseUtc = utcNowMs();
            for (int i = 0; i < 650; ++i) {
                SensorSample s;
                s.sensorId = "cpu.test.util";
                s.value = static_cast<double>(i);
                s.monotonicTimestampNs = baseNs + i;
                s.utcTimestampMs = baseUtc + i;
                s.status = SensorAvailability::Available;
                batch.push_back(std::move(s));
            }
            return Result<std::vector<SensorSample>>::ok(std::move(batch));
        });

    hub.registerProvider(provider);
    ASSERT_TRUE(hub.start().hasValue());

    ASSERT_TRUE(waitUntil([&] {
        return hub.history("cpu.test.util", 700).size() == 600;
    }, 1000ms));

    const auto sensors = hub.listSensors();
    ASSERT_EQ(sensors.size(), 1U);
    EXPECT_EQ(sensors[0].id, "cpu.test.util");

    const auto allHistory = hub.history("cpu.test.util", 1000);
    ASSERT_EQ(allHistory.size(), 600U);
    EXPECT_DOUBLE_EQ(allHistory.front().value, 50.0);
    EXPECT_DOUBLE_EQ(allHistory.back().value, 649.0);

    const auto recent5 = hub.history("cpu.test.util", 5);
    ASSERT_EQ(recent5.size(), 5U);
    EXPECT_DOUBLE_EQ(recent5.front().value, 645.0);
    EXPECT_DOUBLE_EQ(recent5.back().value, 649.0);

    const auto latestSample = hub.latest("cpu.test.util");
    ASSERT_TRUE(latestSample.has_value());
    EXPECT_DOUBLE_EQ(latestSample->value, 649.0);

    hub.stop();
}

TEST(TelemetryHubTest, ProfileChangeWakesWaitingThreadImmediately) {
    TelemetryHub hub;
    hub.setProfile(TelemetryPollingProfile::TrayLowRate); // 10,000 ms

    auto provider = std::make_shared<FakeSensorProvider>(
        "wake.provider",
        std::vector<SensorDescriptor>{makeTestDesc("wake.sensor", "Wake")},
        [](std::stop_token) {
            return Result<std::vector<SensorSample>>::ok({makeTestSample("wake.sensor", 1.0)});
        });

    hub.registerProvider(provider);
    ASSERT_TRUE(hub.start().hasValue());

    // Wait for initial sample so the scheduler thread enters the 10s wait.
    ASSERT_TRUE(waitUntil([&] { return provider->sampleCalls() >= 1; }, 1000ms));
    const uint32_t callsBeforeSwitch = provider->sampleCalls();

    // Give the thread a moment to enter wait_for(10s).
    std::this_thread::sleep_for(20ms);

    const auto switchStart = std::chrono::steady_clock::now();
    hub.setProfile(TelemetryPollingProfile::GamingHud);

    ASSERT_TRUE(waitUntil([&] { return provider->sampleCalls() > callsBeforeSwitch; }, 200ms));
    const auto wakeLatencyMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - switchStart);
    EXPECT_LT(wakeLatencyMs.count(), 100);

    // Switching to TrayPaused suspends polling.
    hub.setProfile(TelemetryPollingProfile::TrayPaused);
    std::this_thread::sleep_for(30ms);
    const uint32_t pausedBaseline = provider->sampleCalls();
    std::this_thread::sleep_for(80ms);
    EXPECT_EQ(provider->sampleCalls(), pausedBaseline);

    hub.stop();
}

TEST(TelemetryHubTest, SlowProviderDoesNotBlockFastProvider) {
    TelemetryHubConfig cfg;
    cfg.providerTimeout = 150ms;
    cfg.pollingIntervalOverride = 20ms;

    TelemetryHub hub(cfg);

    std::atomic<int> fastCounter{0};
    auto fastProvider = std::make_shared<FakeSensorProvider>(
        "fast.provider",
        std::vector<SensorDescriptor>{makeTestDesc("fast.metric", "Fast")},
        [&](std::stop_token) {
            const int v = fastCounter.fetch_add(1, std::memory_order_acq_rel) + 1;
            return Result<std::vector<SensorSample>>::ok({makeTestSample("fast.metric", static_cast<double>(v))});
        });

    std::mutex slowMtx;
    std::condition_variable_any slowCv;
    auto slowProvider = std::make_shared<FakeSensorProvider>(
        "slow.provider",
        std::vector<SensorDescriptor>{makeTestDesc("slow.metric", "Slow")},
        [&](std::stop_token st) {
            std::unique_lock<std::mutex> lock(slowMtx);
            slowCv.wait_for(lock, st, 2000ms, [&] { return st.stop_requested(); });
            return Result<std::vector<SensorSample>>::err(
                Error{ErrorCode::Cancelled, "stopped", 0, "slow.provider"});
        });

    hub.registerProvider(slowProvider);
    hub.registerProvider(fastProvider);
    ASSERT_TRUE(hub.start().hasValue());

    ASSERT_TRUE(waitUntil([&] { return fastCounter.load() >= 5; }, 500ms));
    const auto latestFast = hub.latest("fast.metric");
    ASSERT_TRUE(latestFast.has_value());
    EXPECT_GE(latestFast->value, 5.0);
    EXPECT_EQ(latestFast->status, SensorAvailability::Available);

    hub.stop();
}

TEST(TelemetryHubTest, WatchdogTimeoutTripsCircuitBreakerAndRecoversAfterCooldown) {
    TelemetryHubConfig cfg;
    cfg.providerTimeout = 60ms;
    cfg.circuitBreakerThreshold = 3;
    cfg.circuitBreakerCooldown = 200ms;
    cfg.pollingIntervalOverride = 15ms;

    TelemetryHub hub(cfg);

    std::atomic<bool> shouldHang{true};
    std::mutex hangMtx;
    std::condition_variable_any hangCv;

    auto flakyProvider = std::make_shared<FakeSensorProvider>(
        "flaky.provider",
        std::vector<SensorDescriptor>{makeTestDesc("flaky.metric", "Flaky")},
        [&](std::stop_token st) -> Result<std::vector<SensorSample>> {
            if (shouldHang.load(std::memory_order_acquire)) {
                std::unique_lock<std::mutex> lock(hangMtx);
                hangCv.wait_for(lock, st, 5000ms, [&] { return st.stop_requested(); });
                return Result<std::vector<SensorSample>>::err(
                    Error{ErrorCode::Cancelled, "timed out", 0, "flaky"});
            }
            return Result<std::vector<SensorSample>>::ok({makeTestSample("flaky.metric", 42.0)});
        });

    hub.registerProvider(flakyProvider);
    ASSERT_TRUE(hub.start().hasValue());

    // Wait for 3 consecutive timeouts to open the circuit breaker.
    ASSERT_TRUE(waitUntil([&] {
        const auto health = hub.providerHealth();
        for (const auto& h : health) {
            if (h.providerId == "flaky.provider") {
                return h.circuitOpen &&
                    h.consecutiveTimeouts >= 3 &&
                    h.lastError == ErrorCode::ProviderTimeout;
            }
        }
        return false;
    }, 1500ms));

    // Verify no additional sample() calls happen during cooldown.
    const uint32_t callsWhenCircuitOpened = flakyProvider->sampleCalls();
    std::this_thread::sleep_for(80ms);
    EXPECT_EQ(flakyProvider->sampleCalls(), callsWhenCircuitOpened);

    // Allow provider to recover; once 200ms cooldown elapses, half-open probe succeeds.
    shouldHang.store(false, std::memory_order_release);

    ASSERT_TRUE(waitUntil([&] {
        const auto health = hub.providerHealth();
        for (const auto& h : health) {
            if (h.providerId == "flaky.provider") {
                return !h.circuitOpen &&
                    h.consecutiveTimeouts == 0 &&
                    h.lastError == ErrorCode::None &&
                    h.lastSuccessMonotonicNs > 0;
            }
        }
        return false;
    }, 1500ms));

    const auto recovered = hub.latest("flaky.metric");
    ASSERT_TRUE(recovered.has_value());
    EXPECT_DOUBLE_EQ(recovered->value, 42.0);
    EXPECT_EQ(recovered->status, SensorAvailability::Available);

    hub.stop();
}

TEST(TelemetryHubTest, MarksSensorStaleWhenAgeExceedsThreeIntervalsAndNotifiesSubscribers) {
    TelemetryHubConfig cfg;
    cfg.pollingIntervalOverride = 35ms;
    cfg.staleIntervalMultiplier = 3; // > 105 ms -> Stale

    TelemetryHub hub(cfg);

    std::atomic<int> mode{0}; // 0 = succeed once, 1 = fail, 2 = succeed again
    auto provider = std::make_shared<FakeSensorProvider>(
        "stale.provider",
        std::vector<SensorDescriptor>{makeTestDesc("stale.sensor", "Stale Sensor")},
        [&](std::stop_token) -> Result<std::vector<SensorSample>> {
            const int currentMode = mode.load(std::memory_order_acquire);
            if (currentMode == 0) {
                mode.store(1, std::memory_order_release);
                return Result<std::vector<SensorSample>>::ok({makeTestSample("stale.sensor", 77.5)});
            }
            if (currentMode == 1) {
                return Result<std::vector<SensorSample>>::err(
                    Error{ErrorCode::SystemApiFailed, "read failure", 0, "stale.provider"});
            }
            return Result<std::vector<SensorSample>>::ok({makeTestSample("stale.sensor", 88.0)});
        });

    std::atomic<bool> sawStaleNotification{false};
    const uint64_t subId = hub.subscribe([&](const std::vector<SensorSample>& samples) {
        for (const auto& s : samples) {
            if (s.sensorId == "stale.sensor" && s.status == SensorAvailability::Stale) {
                sawStaleNotification.store(true, std::memory_order_release);
            }
        }
    });

    hub.registerProvider(provider);
    ASSERT_TRUE(hub.start().hasValue());

    ASSERT_TRUE(waitUntil([&] {
        const auto s = hub.latest("stale.sensor");
        return s.has_value() && s->status == SensorAvailability::Available;
    }, 500ms));

    // Wait for age > 3 * 35 ms (105 ms).
    ASSERT_TRUE(waitUntil([&] {
        const auto s = hub.latest("stale.sensor");
        return s.has_value() && s->status == SensorAvailability::Stale;
    }, 1000ms));

    const auto staleSample = hub.latest("stale.sensor");
    ASSERT_TRUE(staleSample.has_value());
    EXPECT_EQ(staleSample->status, SensorAvailability::Stale);
    EXPECT_DOUBLE_EQ(staleSample->value, 77.5);

    ASSERT_TRUE(waitUntil([&] { return sawStaleNotification.load(std::memory_order_acquire); }, 500ms));

    // Recovery transitions back to Available.
    mode.store(2, std::memory_order_release);
    ASSERT_TRUE(waitUntil([&] {
        const auto s = hub.latest("stale.sensor");
        return s.has_value() && s->status == SensorAvailability::Available && s->value == 88.0;
    }, 1000ms));

    hub.unsubscribe(subId);
    hub.stop();
}

TEST(TelemetryHubTest, StopCompletesUnder50msEvenWithHangingProvider) {
    TelemetryHubConfig cfg;
    cfg.providerTimeout = 1500ms;
    cfg.stopJoinGrace = 10ms;
    cfg.pollingIntervalOverride = 20ms;

    TelemetryHub hub(cfg);

    std::atomic<bool> enteredSample{false};
    auto releaseFlag = std::make_shared<std::atomic<bool>>(false);
    auto releaseMtx = std::make_shared<std::mutex>();
    auto releaseCv = std::make_shared<std::condition_variable>();

    // Intentionally ignores stop_token to test hard watchdog stop latency < 50 ms.
    auto uncooperativeProvider = std::make_shared<FakeSensorProvider>(
        "hung.provider",
        std::vector<SensorDescriptor>{makeTestDesc("hung.metric", "Hung")},
        [&enteredSample, releaseFlag, releaseMtx, releaseCv](std::stop_token) {
            enteredSample.store(true, std::memory_order_release);
            std::unique_lock<std::mutex> lock(*releaseMtx);
            releaseCv->wait_for(lock, 500ms, [&] { return releaseFlag->load(std::memory_order_acquire); });
            return Result<std::vector<SensorSample>>::ok({});
        });

    hub.registerProvider(uncooperativeProvider);
    ASSERT_TRUE(hub.start().hasValue());

    ASSERT_TRUE(waitUntil([&] { return enteredSample.load(std::memory_order_acquire); }, 500ms));

    const auto t0 = std::chrono::steady_clock::now();
    hub.stop();
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0);

    EXPECT_LT(elapsedMs.count(), 50);
    EXPECT_FALSE(hub.isRunning());

    // Release the detached mock call cleanly so process shutdown is tidy.
    releaseFlag->store(true, std::memory_order_release);
    releaseCv->notify_all();
    std::this_thread::sleep_for(20ms);
}

TEST(TelemetryHubTest, CallbackUnsubscribeFromInsideCallbackDoesNotDeadlockAndEnsuresQuiescence) {
    TelemetryHubConfig cfg;
    cfg.pollingIntervalOverride = 15ms;

    TelemetryHub hub(cfg);

    std::atomic<int> tick{0};
    auto provider = std::make_shared<FakeSensorProvider>(
        "sub.provider",
        std::vector<SensorDescriptor>{makeTestDesc("sub.metric", "Sub")},
        [&](std::stop_token) {
            const int v = tick.fetch_add(1, std::memory_order_acq_rel) + 1;
            return Result<std::vector<SensorSample>>::ok({makeTestSample("sub.metric", static_cast<double>(v))});
        });

    // 1. Self-unsubscribe + re-entrant hub queries inside callback.
    std::atomic<uint64_t> selfSubId{0};
    std::atomic<int> selfCallCount{0};
    std::atomic<bool> reentrantCallsSucceeded{false};

    const uint64_t id1 = hub.subscribe([&](const std::vector<SensorSample>&) {
        const int n = selfCallCount.fetch_add(1, std::memory_order_acq_rel) + 1;
        // Call hub APIs from inside callback to prove no internal hub mutex is held.
        const auto s = hub.latest("sub.metric");
        const auto d = hub.listSensors();
        const auto h = hub.providerHealth();
        if (s.has_value() && !d.empty() && !h.empty()) {
            reentrantCallsSucceeded.store(true, std::memory_order_release);
        }
        if (n == 1) {
            const uint64_t id = selfSubId.load(std::memory_order_acquire);
            if (id != 0) {
                hub.unsubscribe(id);
            }
        }
    });
    selfSubId.store(id1, std::memory_order_release);

    // 2. Cross-thread unsubscribe quiescence: unsubscribe() must wait for in-flight callback to exit.
    std::atomic<bool> enteredSlowCb{false};
    std::atomic<bool> exitedSlowCb{false};
    std::atomic<int> slowCbInvocationsAfterUnsub{0};
    std::atomic<bool> unsubReturned{false};

    const uint64_t id2 = hub.subscribe([&](const std::vector<SensorSample>&) {
        if (unsubReturned.load(std::memory_order_acquire)) {
            slowCbInvocationsAfterUnsub.fetch_add(1, std::memory_order_acq_rel);
            return;
        }
        if (!enteredSlowCb.exchange(true, std::memory_order_acq_rel)) {
            std::this_thread::sleep_for(60ms);
            exitedSlowCb.store(true, std::memory_order_release);
        }
    });

    hub.registerProvider(provider);
    ASSERT_TRUE(hub.start().hasValue());

    ASSERT_TRUE(waitUntil([&] { return selfCallCount.load(std::memory_order_acquire) >= 1; }, 1000ms));
    ASSERT_TRUE(waitUntil([&] { return enteredSlowCb.load(std::memory_order_acquire); }, 1000ms));

    // Must block until the in-flight slow callback finishes its 60ms body.
    hub.unsubscribe(id2);
    unsubReturned.store(true, std::memory_order_release);
    EXPECT_TRUE(exitedSlowCb.load(std::memory_order_acquire));

    // Let several more ticks pass and verify neither unsubscribed callback runs again.
    std::this_thread::sleep_for(80ms);
    EXPECT_EQ(selfCallCount.load(std::memory_order_acquire), 1);
    EXPECT_TRUE(reentrantCallsSucceeded.load(std::memory_order_acquire));
    EXPECT_EQ(slowCbInvocationsAfterUnsub.load(std::memory_order_acquire), 0);

    hub.stop();
}

TEST(TelemetryHubTest, DestroyingHubWhileProviderStillBlockedIsSafe) {
    TelemetryHubConfig cfg;
    cfg.providerTimeout = 1500ms;
    cfg.stopJoinGrace = 10ms;
    cfg.pollingIntervalOverride = 20ms;

    auto enteredSample = std::make_shared<std::atomic<bool>>(false);
    auto completedAfterDestroy = std::make_shared<std::atomic<bool>>(false);
    auto releaseFlag = std::make_shared<std::atomic<bool>>(false);
    auto releaseMtx = std::make_shared<std::mutex>();
    auto releaseCv = std::make_shared<std::condition_variable>();

    {
        auto hub = std::make_unique<TelemetryHub>(cfg);
        auto uncooperativeProvider = std::make_shared<FakeSensorProvider>(
            "destroy.hung.provider",
            std::vector<SensorDescriptor>{makeTestDesc("destroy.metric", "Destroy")},
            [enteredSample, completedAfterDestroy, releaseFlag, releaseMtx, releaseCv](std::stop_token) {
                enteredSample->store(true, std::memory_order_release);
                std::unique_lock<std::mutex> lock(*releaseMtx);
                releaseCv->wait_for(lock, 1000ms, [&] {
                    return releaseFlag->load(std::memory_order_acquire);
                });
                completedAfterDestroy->store(true, std::memory_order_release);
                return Result<std::vector<SensorSample>>::ok({makeTestSample("destroy.metric", 99.0)});
            });

        hub->registerProvider(uncooperativeProvider);
        ASSERT_TRUE(hub->start().hasValue());
        ASSERT_TRUE(waitUntil([&] { return enteredSample->load(std::memory_order_acquire); }, 500ms));

        const auto t0 = std::chrono::steady_clock::now();
        hub->stop();
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0);
        EXPECT_LT(elapsedMs.count(), 50);

        // Destroy TelemetryHub while the detached provider thread is still blocked inside sample().
        hub.reset();
    }

    // Provider must still be blocked until we release it, then finish cleanly with zero UAF.
    EXPECT_FALSE(completedAfterDestroy->load(std::memory_order_acquire));
    releaseFlag->store(true, std::memory_order_release);
    releaseCv->notify_all();
    ASSERT_TRUE(waitUntil([&] { return completedAfterDestroy->load(std::memory_order_acquire); }, 500ms));
}

TEST(TelemetryHubTest, RepeatedStartAfterStopCleanlyReinitializesWorkers) {
    TelemetryHubConfig cfg;
    cfg.providerTimeout = 80ms;
    cfg.stopJoinGrace = 10ms;
    cfg.pollingIntervalOverride = 15ms;

    TelemetryHub hub(cfg);

    std::atomic<int> valueCounter{0};
    std::atomic<int> inFlight{0};
    std::atomic<int> maxConcurrent{0};

    auto provider = std::make_shared<FakeSensorProvider>(
        "restart.provider",
        std::vector<SensorDescriptor>{makeTestDesc("restart.metric", "Restart")},
        [&](std::stop_token) {
            const int cur = inFlight.fetch_add(1, std::memory_order_acq_rel) + 1;
            int prevMax = maxConcurrent.load(std::memory_order_acquire);
            while (cur > prevMax && !maxConcurrent.compare_exchange_weak(prevMax, cur)) {}

            const int val = valueCounter.fetch_add(1, std::memory_order_acq_rel) + 1;
            inFlight.fetch_sub(1, std::memory_order_acq_rel);
            return Result<std::vector<SensorSample>>::ok({makeTestSample("restart.metric", static_cast<double>(val))});
        });

    std::atomic<int> subscriberBatches{0};
    const uint64_t subId = hub.subscribe([&](const std::vector<SensorSample>& batch) {
        if (!batch.empty()) {
            subscriberBatches.fetch_add(1, std::memory_order_acq_rel);
        }
    });

    hub.registerProvider(provider);

    for (int cycle = 0; cycle < 3; ++cycle) {
        const int beforeSamples = valueCounter.load(std::memory_order_acquire);
        const int beforeBatches = subscriberBatches.load(std::memory_order_acquire);

        ASSERT_TRUE(hub.start().hasValue());
        EXPECT_TRUE(hub.isRunning());
        ASSERT_TRUE(waitUntil([&] {
            return valueCounter.load(std::memory_order_acquire) >= beforeSamples + 2 &&
                subscriberBatches.load(std::memory_order_acquire) >= beforeBatches + 2;
        }, 1000ms));

        const auto stopStart = std::chrono::steady_clock::now();
        hub.stop();
        const auto stopMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - stopStart);
        EXPECT_LT(stopMs.count(), 50);
        EXPECT_FALSE(hub.isRunning());
    }

    EXPECT_EQ(maxConcurrent.load(std::memory_order_acquire), 1);
    hub.unsubscribe(subId);
}

TEST(TelemetryHubTest, RestartWhileDetachedCallStillRunningSkipsOverlappingCall) {
    TelemetryHubConfig cfg;
    cfg.providerTimeout = 50ms;
    cfg.circuitBreakerThreshold = 3;
    cfg.circuitBreakerCooldown = 150ms;
    cfg.pollingIntervalOverride = 15ms;
    cfg.stopJoinGrace = 10ms;

    TelemetryHub hub(cfg);

    auto enteredFirst = std::make_shared<std::atomic<bool>>(false);
    auto releaseFlag = std::make_shared<std::atomic<bool>>(false);
    auto releaseMtx = std::make_shared<std::mutex>();
    auto releaseCv = std::make_shared<std::condition_variable>();

    std::atomic<int> inFlight{0};
    std::atomic<int> maxConcurrent{0};
    std::atomic<int> totalSampleEntries{0};

    auto provider = std::make_shared<FakeSensorProvider>(
        "detached.restart.provider",
        std::vector<SensorDescriptor>{makeTestDesc("detached.restart.metric", "Detached Restart")},
        [enteredFirst, releaseFlag, releaseMtx, releaseCv, &inFlight, &maxConcurrent, &totalSampleEntries](std::stop_token) {
            const int cur = inFlight.fetch_add(1, std::memory_order_acq_rel) + 1;
            int prevMax = maxConcurrent.load(std::memory_order_acquire);
            while (cur > prevMax && !maxConcurrent.compare_exchange_weak(prevMax, cur)) {}

            const int entry = totalSampleEntries.fetch_add(1, std::memory_order_acq_rel) + 1;
            if (entry == 1) {
                enteredFirst->store(true, std::memory_order_release);
                std::unique_lock<std::mutex> lock(*releaseMtx);
                releaseCv->wait_for(lock, 2000ms, [&] {
                    return releaseFlag->load(std::memory_order_acquire);
                });
            }

            inFlight.fetch_sub(1, std::memory_order_acq_rel);
            return Result<std::vector<SensorSample>>::ok({makeTestSample("detached.restart.metric", static_cast<double>(entry))});
        });

    hub.registerProvider(provider);
    ASSERT_TRUE(hub.start().hasValue());
    ASSERT_TRUE(waitUntil([&] { return enteredFirst->load(std::memory_order_acquire); }, 500ms));

    // Stop while call #1 is still blocked -> detaches old worker.
    hub.stop();

    // Immediately restart while call #1 is STILL blocked -> waitWhileDetachedBusy() times out,
    // must record timeout and SKIP spawning a second parallel sample() call.
    ASSERT_TRUE(hub.start().hasValue());
    ASSERT_TRUE(waitUntil([&] {
        const auto health = hub.providerHealth();
        for (const auto& h : health) {
            if (h.providerId == "detached.restart.provider") {
                return h.consecutiveTimeouts >= 2 && h.lastError == ErrorCode::ProviderTimeout;
            }
        }
        return false;
    }, 1000ms));

    EXPECT_EQ(totalSampleEntries.load(std::memory_order_acquire), 1);
    EXPECT_EQ(maxConcurrent.load(std::memory_order_acquire), 1);

    // Unblock call #1; restarted hub must resume normal sampling without overlap.
    releaseFlag->store(true, std::memory_order_release);
    releaseCv->notify_all();

    ASSERT_TRUE(waitUntil([&] {
        return totalSampleEntries.load(std::memory_order_acquire) >= 2;
    }, 1500ms));

    EXPECT_EQ(maxConcurrent.load(std::memory_order_acquire), 1);
    const auto latestSample = hub.latest("detached.restart.metric");
    ASSERT_TRUE(latestSample.has_value());
    EXPECT_EQ(latestSample->status, SensorAvailability::Available);

    hub.stop();
}

TEST(TelemetryHubTest, CircuitBreakerNeverSpawnsOverlappingSampleCallsWhileTimedOutCallInFlight) {
    TelemetryHubConfig cfg;
    cfg.providerTimeout = 50ms;
    cfg.circuitBreakerThreshold = 3;
    cfg.circuitBreakerCooldown = 180ms;
    cfg.pollingIntervalOverride = 10ms;
    cfg.stopJoinGrace = 10ms;

    TelemetryHub hub(cfg);

    auto releaseFlag = std::make_shared<std::atomic<bool>>(false);
    auto releaseMtx = std::make_shared<std::mutex>();
    auto releaseCv = std::make_shared<std::condition_variable>();

    std::atomic<int> inFlight{0};
    std::atomic<int> maxConcurrent{0};
    std::atomic<int> totalSampleEntries{0};

    // First call ignores stop_token and stays blocked across 3+ watchdog timeouts.
    auto stuckProvider = std::make_shared<FakeSensorProvider>(
        "overlap.provider",
        std::vector<SensorDescriptor>{makeTestDesc("overlap.metric", "Overlap")},
        [releaseFlag, releaseMtx, releaseCv, &inFlight, &maxConcurrent, &totalSampleEntries](std::stop_token) {
            const int cur = inFlight.fetch_add(1, std::memory_order_acq_rel) + 1;
            int prevMax = maxConcurrent.load(std::memory_order_acquire);
            while (cur > prevMax && !maxConcurrent.compare_exchange_weak(prevMax, cur)) {}

            const int entryNum = totalSampleEntries.fetch_add(1, std::memory_order_acq_rel) + 1;
            if (entryNum == 1) {
                std::unique_lock<std::mutex> lock(*releaseMtx);
                releaseCv->wait_for(lock, 2000ms, [&] {
                    return releaseFlag->load(std::memory_order_acquire);
                });
            }

            inFlight.fetch_sub(1, std::memory_order_acq_rel);
            return Result<std::vector<SensorSample>>::ok({makeTestSample("overlap.metric", static_cast<double>(entryNum))});
        });

    hub.registerProvider(stuckProvider);
    ASSERT_TRUE(hub.start().hasValue());

    // Wait until 3 consecutive watchdog timeouts trip the circuit breaker while call #1 is still blocked.
    ASSERT_TRUE(waitUntil([&] {
        const auto health = hub.providerHealth();
        for (const auto& h : health) {
            if (h.providerId == "overlap.provider") {
                return h.circuitOpen &&
                    h.consecutiveTimeouts >= 3 &&
                    h.lastError == ErrorCode::ProviderTimeout;
            }
        }
        return false;
    }, 1500ms));

    // Strictly 1 call was ever entered and max concurrency is 1 (zero overlapping invocations).
    EXPECT_EQ(totalSampleEntries.load(std::memory_order_acquire), 1);
    EXPECT_EQ(maxConcurrent.load(std::memory_order_acquire), 1);

    // Unblock call #1; after cooldown expires, a fresh half-open probe succeeds cleanly.
    releaseFlag->store(true, std::memory_order_release);
    releaseCv->notify_all();

    ASSERT_TRUE(waitUntil([&] {
        const auto health = hub.providerHealth();
        for (const auto& h : health) {
            if (h.providerId == "overlap.provider") {
                return !h.circuitOpen &&
                    h.consecutiveTimeouts == 0 &&
                    h.lastError == ErrorCode::None;
            }
        }
        return false;
    }, 1500ms));

    EXPECT_EQ(maxConcurrent.load(std::memory_order_acquire), 1);
    EXPECT_GE(totalSampleEntries.load(std::memory_order_acquire), 2);
    const auto latestSample = hub.latest("overlap.metric");
    ASSERT_TRUE(latestSample.has_value());
    EXPECT_EQ(latestSample->status, SensorAvailability::Available);

    hub.stop();
}

TEST(TelemetryHubTest, StaleEvaluationAndNotificationsAcrossAllPollingProfiles) {
    // No pollingIntervalOverride: tests canonical Active (1000ms), GamingHud (500ms),
    // Background (2000ms), TrayLowRate (10000ms), and TrayPaused (0ms) thresholds directly.
    TelemetryHub hub;
    hub.setProfile(TelemetryPollingProfile::Background); // 2000 ms -> stale > 6000 ms

    std::atomic<bool> emittedInitial{false};
    auto provider = std::make_shared<FakeSensorProvider>(
        "profile.stale.provider",
        std::vector<SensorDescriptor>{makeTestDesc("profile.stale.sensor", "Profile Stale")},
        [&](std::stop_token) -> Result<std::vector<SensorSample>> {
            if (!emittedInitial.exchange(true, std::memory_order_acq_rel)) {
                // Seed a sample that is 2200 ms old:
                // - GamingHud (500ms * 3 = 1500ms) -> Stale
                // - Active (1000ms * 3 = 3000ms) -> Available
                // - Background (2000ms * 3 = 6000ms) -> Available
                // - TrayLowRate (10000ms * 3 = 30000ms) -> Available
                // - TrayPaused (0ms) -> Available (paused)
                SensorSample s;
                s.sensorId = "profile.stale.sensor";
                s.value = 55.0;
                s.monotonicTimestampNs = steadyNowNs() -
                    std::chrono::duration_cast<std::chrono::nanoseconds>(2200ms).count();
                s.utcTimestampMs = utcNowMs() - 2200;
                s.status = SensorAvailability::Available;
                return Result<std::vector<SensorSample>>::ok({std::move(s)});
            }
            return Result<std::vector<SensorSample>>::err(
                Error{ErrorCode::SystemApiFailed, "provider stalled", 0, "profile.stale"});
        });

    std::atomic<int> staleNotifications{0};
    const uint64_t subId = hub.subscribe([&](const std::vector<SensorSample>& batch) {
        for (const auto& s : batch) {
            if (s.sensorId == "profile.stale.sensor" && s.status == SensorAvailability::Stale) {
                staleNotifications.fetch_add(1, std::memory_order_acq_rel);
            }
        }
    });

    hub.registerProvider(provider);
    ASSERT_TRUE(hub.start().hasValue());

    ASSERT_TRUE(waitUntil([&] {
        return hub.latest("profile.stale.sensor").has_value();
    }, 1000ms));

    // Under Background (2000ms -> 6000ms threshold), 2200ms-old sample is Available.
    auto s = hub.latest("profile.stale.sensor");
    ASSERT_TRUE(s.has_value());
    EXPECT_EQ(s->status, SensorAvailability::Available);
    EXPECT_EQ(staleNotifications.load(std::memory_order_acquire), 0);

    // Under Active (1000ms -> 3000ms threshold), ~2200ms-old sample is still Available.
    hub.setProfile(TelemetryPollingProfile::Active);
    s = hub.latest("profile.stale.sensor");
    ASSERT_TRUE(s.has_value());
    EXPECT_EQ(s->status, SensorAvailability::Available);

    // Under TrayLowRate (10000ms -> 30000ms threshold), still Available.
    hub.setProfile(TelemetryPollingProfile::TrayLowRate);
    s = hub.latest("profile.stale.sensor");
    ASSERT_TRUE(s.has_value());
    EXPECT_EQ(s->status, SensorAvailability::Available);

    // Under GamingHud (500ms -> 1500ms threshold), > 2200ms-old sample is immediately Stale
    // and wakes the polling thread to emit a Stale notification to subscribers.
    hub.setProfile(TelemetryPollingProfile::GamingHud);
    s = hub.latest("profile.stale.sensor");
    ASSERT_TRUE(s.has_value());
    EXPECT_EQ(s->status, SensorAvailability::Stale);
    ASSERT_TRUE(waitUntil([&] {
        return staleNotifications.load(std::memory_order_acquire) >= 1;
    }, 500ms));

    // Under TrayPaused (0ms), staleness is suspended (not spuriously marked Stale).
    hub.setProfile(TelemetryPollingProfile::TrayPaused);
    s = hub.latest("profile.stale.sensor");
    ASSERT_TRUE(s.has_value());
    EXPECT_EQ(s->status, SensorAvailability::Available);

    // Switching back from TrayPaused -> GamingHud re-triggers Stale notification cleanly.
    const int prevNotifs = staleNotifications.load(std::memory_order_acquire);
    hub.setProfile(TelemetryPollingProfile::GamingHud);
    ASSERT_TRUE(waitUntil([&] {
        return staleNotifications.load(std::memory_order_acquire) > prevNotifs;
    }, 500ms));

    hub.unsubscribe(subId);
    hub.stop();
}

} // namespace
} // namespace lcc

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
