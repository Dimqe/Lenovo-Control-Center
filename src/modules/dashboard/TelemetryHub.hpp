#pragma once

#include "lcc/contracts/ITelemetryHub.hpp"
#include "lcc/services/ITelemetryControl.hpp"
#include "lcc/services/RingBuffer.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace lcc {

/// Tuning parameters for TelemetryHub. Defaults match production architecture.
struct TelemetryHubConfig {
    size_t historyCapacity{600};
    std::chrono::milliseconds providerTimeout{1500};
    uint32_t circuitBreakerThreshold{3};
    std::chrono::milliseconds circuitBreakerCooldown{30000};
    uint32_t staleIntervalMultiplier{3};
    std::chrono::milliseconds stopJoinGrace{15};
    /// Optional override for non-paused polling interval (primarily for deterministic unit tests).
    std::optional<std::chrono::milliseconds> pollingIntervalOverride{std::nullopt};
};

/// Central telemetry aggregator with per-provider thread isolation, watchdog timeouts,
/// circuit breaker protection, per-sensor bounded history, staleness detection, and
/// deadlock-free subscription dispatch.
class TelemetryHub final : public ITelemetryHub, public ITelemetryControl {
public:
    explicit TelemetryHub(TelemetryHubConfig config = {});
    ~TelemetryHub() override;

    TelemetryHub(const TelemetryHub&) = delete;
    TelemetryHub& operator=(const TelemetryHub&) = delete;
    TelemetryHub(TelemetryHub&&) = delete;
    TelemetryHub& operator=(TelemetryHub&&) = delete;

    // ITelemetryHub
    void registerProvider(std::shared_ptr<ISensorProvider> provider) override;
    [[nodiscard]] std::vector<SensorDescriptor> listSensors() const override;
    [[nodiscard]] std::optional<SensorSample> latest(std::string_view sensorId) const override;
    [[nodiscard]] std::vector<SensorSample> history(std::string_view sensorId, size_t maxSamples) const override;
    [[nodiscard]] std::vector<ProviderHealth> providerHealth() const override;
    [[nodiscard]] uint64_t subscribe(std::function<void(const std::vector<SensorSample>&)> cb) override;
    void unsubscribe(uint64_t subscriptionId) override;

    // ITelemetryControl
    Result<void> start() override;
    void stop() override;
    [[nodiscard]] bool isRunning() const noexcept override;
    void setProfile(TelemetryPollingProfile profile) override;
    [[nodiscard]] TelemetryPollingProfile profile() const noexcept override;
    [[nodiscard]] std::chrono::milliseconds currentInterval() const noexcept override;

private:
    struct TransparentStringHash {
        using is_transparent = void;
        [[nodiscard]] size_t operator()(std::string_view sv) const noexcept {
            return std::hash<std::string_view>{}(sv);
        }
        [[nodiscard]] size_t operator()(const std::string& s) const noexcept {
            return std::hash<std::string_view>{}(s);
        }
    };

    struct SensorEntry {
        explicit SensorEntry(size_t capacity, std::string ownerProviderId)
            : buffer(capacity)
            , providerId(std::move(ownerProviderId)) {}

        RingBuffer<SensorSample> buffer;
        std::string providerId;
        bool staleNotified{false};
    };

    struct SubscriberSlot {
        uint64_t id{0};
        std::function<void(const std::vector<SensorSample>&)> callback;
        std::mutex mutex;
        std::condition_variable cv;
        bool active{true};
        std::vector<std::thread::id> inFlightThreads;
    };

    struct SlotExecutor;
    struct ProviderSlot;

    static int64_t nowMonotonicNs() noexcept;
    static int64_t nowUtcMs() noexcept;

    [[nodiscard]] bool isSampleStale(const SensorSample& sample, int64_t nowNs) const noexcept;
    void startSlotLocked(const std::shared_ptr<ProviderSlot>& slot);
    void runProviderLoop(const std::shared_ptr<ProviderSlot>& slot, std::stop_token stopToken);

    void recordDescriptors(const std::string& providerId, const std::vector<SensorDescriptor>& descriptors);
    std::vector<SensorSample> recordSamples(const std::string& providerId, std::vector<SensorSample> samples);
    void checkAndNotifyStaleSensors(const std::string& providerId, ErrorCode lastError);
    void notifySubscribers(const std::vector<SensorSample>& samples) const;

    TelemetryHubConfig config_;
    std::atomic<bool> running_{false};
    std::atomic<TelemetryPollingProfile> profile_{TelemetryPollingProfile::Active};

    mutable std::mutex lifecycleMutex_;
    mutable std::mutex providersMutex_;
    std::vector<std::shared_ptr<ProviderSlot>> providers_;

    mutable std::mutex sensorsMutex_;
    std::vector<std::string> descriptorOrder_;
    std::unordered_map<std::string, SensorDescriptor, TransparentStringHash, std::equal_to<>> descriptors_;
    std::unordered_map<std::string, std::shared_ptr<SensorEntry>, TransparentStringHash, std::equal_to<>> sensors_;

    mutable std::mutex subscribersMutex_;
    uint64_t nextSubscriptionId_{1};
    std::unordered_map<uint64_t, std::shared_ptr<SubscriberSlot>> subscribers_;
};

} // namespace lcc
