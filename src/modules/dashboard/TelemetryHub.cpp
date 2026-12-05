#include "TelemetryHub.hpp"

#include <algorithm>
#include <exception>
#include <utility>

namespace lcc {

namespace {

enum class ExecutorWorkKind {
    None,
    Enumerate,
    Sample
};

enum class DispatchOutcome {
    Completed,
    TimedOut,
    Stopped
};

} // namespace

struct TelemetryHub::SlotExecutor {
    explicit SlotExecutor(std::shared_ptr<ISensorProvider> prov)
        : provider(std::move(prov)) {}

    static void launch(const std::shared_ptr<SlotExecutor>& exec) {
        exec->worker = std::thread([exec]() {
            for (;;) {
                ExecutorWorkKind kind = ExecutorWorkKind::None;
                uint64_t seq = 0;
                std::stop_token token;
                {
                    std::unique_lock<std::mutex> lock(exec->mutex);
                    exec->cv.wait(lock, [&] { return exec->hasWork || exec->shutdown; });
                    if (exec->shutdown) {
                        return;
                    }
                    kind = exec->workKind;
                    seq = exec->requestSeq;
                    token = exec->activeStopSource.get_token();
                    exec->hasWork = false;
                    exec->busy = true;
                }

                if (kind == ExecutorWorkKind::Enumerate) {
                    auto res = Result<std::vector<SensorDescriptor>>::err(
                        Error{ErrorCode::InternalError, "enumerateSensors failed", 0, "TelemetryHub::SlotExecutor"});
                    try {
                        res = exec->provider->enumerateSensors();
                    } catch (const std::exception& ex) {
                        res = Result<std::vector<SensorDescriptor>>::err(
                            Error{ErrorCode::InternalError, ex.what(), 0, "enumerateSensors exception"});
                    } catch (...) {
                        res = Result<std::vector<SensorDescriptor>>::err(
                            Error{ErrorCode::InternalError, "Unknown exception in enumerateSensors", 0, "enumerateSensors"});
                    }
                    {
                        std::lock_guard<std::mutex> lock(exec->mutex);
                        exec->enumResult = std::move(res);
                        exec->completedSeq = seq;
                        exec->busy = false;
                    }
                    exec->doneCv.notify_all();
                } else if (kind == ExecutorWorkKind::Sample) {
                    auto res = Result<std::vector<SensorSample>>::err(
                        Error{ErrorCode::InternalError, "sample failed", 0, "TelemetryHub::SlotExecutor"});
                    try {
                        res = exec->provider->sample(token);
                    } catch (const std::exception& ex) {
                        res = Result<std::vector<SensorSample>>::err(
                            Error{ErrorCode::InternalError, ex.what(), 0, "sample exception"});
                    } catch (...) {
                        res = Result<std::vector<SensorSample>>::err(
                            Error{ErrorCode::InternalError, "Unknown exception in sample", 0, "sample"});
                    }
                    {
                        std::lock_guard<std::mutex> lock(exec->mutex);
                        exec->sampleResult = std::move(res);
                        exec->completedSeq = seq;
                        exec->busy = false;
                    }
                    exec->doneCv.notify_all();
                }
            }
        });
    }

    static DispatchOutcome invokeOrAwait(
        const std::shared_ptr<SlotExecutor>& exec,
        ExecutorWorkKind kind,
        std::chrono::milliseconds timeout,
        std::stop_token schedulerStopToken,
        uint64_t& targetSeq) {
        if (!exec || schedulerStopToken.stop_requested()) {
            return DispatchOutcome::Stopped;
        }

        std::unique_lock<std::mutex> lock(exec->mutex);
        if (exec->shutdown) {
            return DispatchOutcome::Stopped;
        }

        if (!exec->busy && !exec->hasWork) {
            ++exec->requestSeq;
            targetSeq = exec->requestSeq;
            exec->workKind = kind;
            exec->activeStopSource = std::stop_source{};
            exec->hasWork = true;
            exec->cv.notify_one();
        } else {
            // A previous invocation is still stuck; wait on its existing sequence rather than
            // spawning overlapping re-entrant calls into the same provider.
            targetSeq = exec->requestSeq;
        }

        const bool done = exec->doneCv.wait_for(
            lock,
            schedulerStopToken,
            timeout,
            [&] { return exec->completedSeq >= targetSeq && !exec->busy; });

        if (schedulerStopToken.stop_requested() || exec->shutdown) {
            exec->activeStopSource.request_stop();
            return DispatchOutcome::Stopped;
        }

        if (!done) {
            exec->activeStopSource.request_stop();
            return DispatchOutcome::TimedOut;
        }

        return DispatchOutcome::Completed;
    }

    static DispatchOutcome waitWhileDetachedBusy(
        const std::shared_ptr<SlotExecutor>& detached,
        std::chrono::milliseconds timeout,
        std::stop_token schedulerStopToken) {
        if (!detached) {
            return DispatchOutcome::Completed;
        }
        if (schedulerStopToken.stop_requested()) {
            return DispatchOutcome::Stopped;
        }
        std::unique_lock<std::mutex> lock(detached->mutex);
        if (!detached->busy) {
            return DispatchOutcome::Completed;
        }
        const bool finished = detached->doneCv.wait_for(
            lock,
            schedulerStopToken,
            timeout,
            [&] { return !detached->busy; });
        if (schedulerStopToken.stop_requested()) {
            return DispatchOutcome::Stopped;
        }
        return finished ? DispatchOutcome::Completed : DispatchOutcome::TimedOut;
    }

    std::shared_ptr<ISensorProvider> provider;
    std::mutex mutex;
    std::condition_variable cv;
    std::condition_variable_any doneCv;
    bool shutdown{false};
    bool hasWork{false};
    bool busy{false};
    ExecutorWorkKind workKind{ExecutorWorkKind::None};
    uint64_t requestSeq{0};
    uint64_t completedSeq{0};
    std::stop_source activeStopSource;
    std::optional<Result<std::vector<SensorDescriptor>>> enumResult;
    std::optional<Result<std::vector<SensorSample>>> sampleResult;
    std::thread worker;
};

struct TelemetryHub::ProviderSlot {
    explicit ProviderSlot(std::shared_ptr<ISensorProvider> prov)
        : provider(std::move(prov))
        , providerId(provider ? provider->id() : std::string{}) {
        health.providerId = providerId;
        health.available = provider ? provider->isAvailable() : false;
    }

    std::shared_ptr<ISensorProvider> provider;
    std::string providerId;

    mutable std::mutex healthMutex;
    ProviderHealth health;
    std::chrono::steady_clock::time_point circuitOpenUntil{};
    bool enumerated{false};

    std::mutex wakeMutex;
    std::condition_variable_any wakeCv;
    bool wakeRequested{false};

    std::shared_ptr<SlotExecutor> executor;
    std::weak_ptr<SlotExecutor> detachedExecutor;
    std::jthread schedulerThread;
};

TelemetryHub::TelemetryHub(TelemetryHubConfig config)
    : config_(config) {
    if (config_.historyCapacity == 0) {
        config_.historyCapacity = 600;
    }
    if (config_.providerTimeout.count() <= 0) {
        config_.providerTimeout = std::chrono::milliseconds{1500};
    }
    if (config_.circuitBreakerThreshold == 0) {
        config_.circuitBreakerThreshold = 3;
    }
    if (config_.circuitBreakerCooldown.count() <= 0) {
        config_.circuitBreakerCooldown = std::chrono::milliseconds{30000};
    }
}

TelemetryHub::~TelemetryHub() {
    stop();
}

int64_t TelemetryHub::nowMonotonicNs() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

int64_t TelemetryHub::nowUtcMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool TelemetryHub::isSampleStale(const SensorSample& sample, int64_t nowNs) const noexcept {
    const auto interval = currentInterval();
    if (interval.count() <= 0 || config_.staleIntervalMultiplier == 0) {
        return false;
    }
    if (sample.status != SensorAvailability::Available) {
        return false;
    }
    const int64_t thresholdNs =
        std::chrono::duration_cast<std::chrono::nanoseconds>(interval).count() *
        static_cast<int64_t>(config_.staleIntervalMultiplier);
    return (nowNs - sample.monotonicTimestampNs) > thresholdNs;
}

void TelemetryHub::registerProvider(std::shared_ptr<ISensorProvider> provider) {
    if (!provider) {
        return;
    }

    std::lock_guard<std::mutex> lifecycleLock(lifecycleMutex_);
    std::lock_guard<std::mutex> providersLock(providersMutex_);

    const std::string newId = provider->id();
    for (const auto& existing : providers_) {
        if (existing->providerId == newId) {
            return;
        }
    }

    auto slot = std::make_shared<ProviderSlot>(std::move(provider));
    providers_.push_back(slot);

    if (running_.load(std::memory_order_acquire)) {
        startSlotLocked(slot);
    }
}

std::vector<SensorDescriptor> TelemetryHub::listSensors() const {
    std::lock_guard<std::mutex> lock(sensorsMutex_);
    std::vector<SensorDescriptor> result;
    result.reserve(descriptorOrder_.size());
    for (const auto& id : descriptorOrder_) {
        const auto it = descriptors_.find(id);
        if (it != descriptors_.end()) {
            result.push_back(it->second);
        }
    }
    return result;
}

std::optional<SensorSample> TelemetryHub::latest(std::string_view sensorId) const {
    std::shared_ptr<SensorEntry> entry;
    {
        std::lock_guard<std::mutex> lock(sensorsMutex_);
        const auto it = sensors_.find(sensorId);
        if (it == sensors_.end()) {
            return std::nullopt;
        }
        entry = it->second;
    }

    auto sample = entry->buffer.latest();
    if (!sample.has_value()) {
        return std::nullopt;
    }

    if (isSampleStale(*sample, nowMonotonicNs())) {
        sample->status = SensorAvailability::Stale;
    }
    return sample;
}

std::vector<SensorSample> TelemetryHub::history(std::string_view sensorId, size_t maxSamples) const {
    if (maxSamples == 0) {
        return {};
    }

    std::shared_ptr<SensorEntry> entry;
    {
        std::lock_guard<std::mutex> lock(sensorsMutex_);
        const auto it = sensors_.find(sensorId);
        if (it == sensors_.end()) {
            return {};
        }
        entry = it->second;
    }

    return entry->buffer.snapshotRecent(maxSamples);
}

std::vector<ProviderHealth> TelemetryHub::providerHealth() const {
    std::vector<std::shared_ptr<ProviderSlot>> snapshot;
    {
        std::lock_guard<std::mutex> lock(providersMutex_);
        snapshot = providers_;
    }

    std::vector<ProviderHealth> result;
    result.reserve(snapshot.size());
    for (const auto& slot : snapshot) {
        std::lock_guard<std::mutex> healthLock(slot->healthMutex);
        result.push_back(slot->health);
    }
    return result;
}

uint64_t TelemetryHub::subscribe(std::function<void(const std::vector<SensorSample>&)> cb) {
    if (!cb) {
        return 0;
    }

    std::lock_guard<std::mutex> lock(subscribersMutex_);
    const uint64_t id = nextSubscriptionId_++;
    auto slot = std::make_shared<SubscriberSlot>();
    slot->id = id;
    slot->callback = std::move(cb);
    subscribers_.emplace(id, std::move(slot));
    return id;
}

void TelemetryHub::unsubscribe(uint64_t subscriptionId) {
    if (subscriptionId == 0) {
        return;
    }

    std::shared_ptr<SubscriberSlot> slot;
    {
        std::lock_guard<std::mutex> lock(subscribersMutex_);
        const auto it = subscribers_.find(subscriptionId);
        if (it == subscribers_.end()) {
            return;
        }
        slot = std::move(it->second);
        subscribers_.erase(it);
    }

    if (!slot) {
        return;
    }

    const auto selfThreadId = std::this_thread::get_id();
    std::unique_lock<std::mutex> slotLock(slot->mutex);
    slot->active = false;
    slot->cv.wait(slotLock, [&] {
        return std::all_of(
            slot->inFlightThreads.begin(),
            slot->inFlightThreads.end(),
            [selfThreadId](std::thread::id tid) { return tid == selfThreadId; });
    });
}

Result<void> TelemetryHub::start() {
    std::lock_guard<std::mutex> lifecycleLock(lifecycleMutex_);
    if (running_.load(std::memory_order_acquire)) {
        return Result<void>::ok();
    }

    running_.store(true, std::memory_order_release);

    std::lock_guard<std::mutex> providersLock(providersMutex_);
    for (const auto& slot : providers_) {
        startSlotLocked(slot);
    }
    return Result<void>::ok();
}

void TelemetryHub::stop() {
    std::lock_guard<std::mutex> lifecycleLock(lifecycleMutex_);
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }

    std::vector<std::shared_ptr<ProviderSlot>> snapshot;
    {
        std::lock_guard<std::mutex> providersLock(providersMutex_);
        snapshot = providers_;
    }

    // 1. Signal all scheduler threads and all executors concurrently for minimal stop latency.
    for (const auto& slot : snapshot) {
        slot->schedulerThread.request_stop();
        {
            std::lock_guard<std::mutex> wakeLock(slot->wakeMutex);
            slot->wakeRequested = true;
        }
        slot->wakeCv.notify_all();

        if (slot->executor) {
            {
                std::lock_guard<std::mutex> execLock(slot->executor->mutex);
                slot->executor->shutdown = true;
                slot->executor->hasWork = false;
                slot->executor->activeStopSource.request_stop();
            }
            slot->executor->cv.notify_all();
            slot->executor->doneCv.notify_all();
        }
    }

    // 2. Join all scheduler threads (they exit immediately upon stop_token).
    for (const auto& slot : snapshot) {
        if (slot->schedulerThread.joinable()) {
            slot->schedulerThread.join();
        }
        slot->schedulerThread = std::jthread{};
    }

    // 3. Join cooperative executors up to a shared grace deadline; detach any hung ones safely.
    const auto sharedDeadline = std::chrono::steady_clock::now() + config_.stopJoinGrace;
    for (const auto& slot : snapshot) {
        auto exec = std::move(slot->executor);
        if (!exec || !exec->worker.joinable()) {
            continue;
        }

        bool finished = false;
        {
            std::unique_lock<std::mutex> execLock(exec->mutex);
            if (!exec->busy) {
                finished = true;
            } else {
                finished = exec->doneCv.wait_until(
                    execLock,
                    sharedDeadline,
                    [&] { return !exec->busy; });
            }
        }

        if (finished) {
            exec->worker.join();
        } else {
            slot->detachedExecutor = exec;
            exec->worker.detach();
        }
    }
}

bool TelemetryHub::isRunning() const noexcept {
    return running_.load(std::memory_order_acquire);
}

void TelemetryHub::setProfile(TelemetryPollingProfile newProfile) {
    profile_.store(newProfile, std::memory_order_release);

    // If switching to a slower profile or TrayPaused makes previously-stale sensors
    // fresh again under the new threshold, clear staleNotified so future staleness
    // transitions under the new profile still notify subscribers.
    {
        const int64_t nowNs = nowMonotonicNs();
        std::lock_guard<std::mutex> lock(sensorsMutex_);
        for (auto& [sensorId, entry] : sensors_) {
            (void)sensorId;
            if (!entry || !entry->staleNotified) {
                continue;
            }
            const auto sample = entry->buffer.latest();
            if (!sample.has_value() || !isSampleStale(*sample, nowNs)) {
                entry->staleNotified = false;
            }
        }
    }

    std::vector<std::shared_ptr<ProviderSlot>> snapshot;
    {
        std::lock_guard<std::mutex> lock(providersMutex_);
        snapshot = providers_;
    }

    for (const auto& slot : snapshot) {
        {
            std::lock_guard<std::mutex> wakeLock(slot->wakeMutex);
            slot->wakeRequested = true;
        }
        slot->wakeCv.notify_all();
    }
}

TelemetryPollingProfile TelemetryHub::profile() const noexcept {
    return profile_.load(std::memory_order_acquire);
}

std::chrono::milliseconds TelemetryHub::currentInterval() const noexcept {
    const auto prof = profile_.load(std::memory_order_acquire);
    if (prof == TelemetryPollingProfile::TrayPaused) {
        return std::chrono::milliseconds{0};
    }
    if (config_.pollingIntervalOverride.has_value()) {
        return *config_.pollingIntervalOverride;
    }
    return telemetryProfileInterval(prof);
}

void TelemetryHub::startSlotLocked(const std::shared_ptr<ProviderSlot>& slot) {
    if (!slot || !slot->provider) {
        return;
    }

    {
        std::lock_guard<std::mutex> healthLock(slot->healthMutex);
        slot->health.circuitOpen = false;
        slot->health.consecutiveTimeouts = 0;
        slot->circuitOpenUntil = {};
    }

    {
        std::lock_guard<std::mutex> wakeLock(slot->wakeMutex);
        slot->wakeRequested = false;
    }

    slot->executor = std::make_shared<SlotExecutor>(slot->provider);
    SlotExecutor::launch(slot->executor);

    slot->schedulerThread = std::jthread([this, slot](std::stop_token stopToken) {
        runProviderLoop(slot, stopToken);
    });
}

void TelemetryHub::runProviderLoop(
    const std::shared_ptr<ProviderSlot>& slot,
    std::stop_token stopToken) {
    auto exec = slot->executor;
    if (!exec) {
        return;
    }

    const auto handleTimeout = [&](const std::chrono::steady_clock::time_point now) {
        ErrorCode lastErr = ErrorCode::ProviderTimeout;
        {
            std::lock_guard<std::mutex> healthLock(slot->healthMutex);
            ++slot->health.consecutiveTimeouts;
            slot->health.lastError = ErrorCode::ProviderTimeout;
            if (slot->health.consecutiveTimeouts >= config_.circuitBreakerThreshold) {
                slot->health.circuitOpen = true;
                slot->circuitOpenUntil = now + config_.circuitBreakerCooldown;
            }
            lastErr = slot->health.lastError;
        }
        checkAndNotifyStaleSensors(slot->providerId, lastErr);
    };

    const auto ensureNoDetachedCallInFlight = [&]() -> DispatchOutcome {
        auto prev = slot->detachedExecutor.lock();
        if (!prev) {
            return DispatchOutcome::Completed;
        }
        const auto waitOutcome = SlotExecutor::waitWhileDetachedBusy(
            prev,
            config_.providerTimeout,
            stopToken);
        if (waitOutcome == DispatchOutcome::Completed) {
            slot->detachedExecutor.reset();
        }
        return waitOutcome;
    };

    // Initial enumeration on the isolated worker thread (never on the UI thread).
    if (!stopToken.stop_requested()) {
        bool needEnum = false;
        {
            std::lock_guard<std::mutex> healthLock(slot->healthMutex);
            needEnum = !slot->enumerated;
        }
        if (needEnum && slot->provider->isAvailable()) {
            const auto prevOutcome = ensureNoDetachedCallInFlight();
            if (prevOutcome == DispatchOutcome::Stopped) {
                return;
            }
            if (prevOutcome == DispatchOutcome::TimedOut) {
                handleTimeout(std::chrono::steady_clock::now());
            } else {
                uint64_t seq = 0;
                const auto outcome = SlotExecutor::invokeOrAwait(
                    exec,
                    ExecutorWorkKind::Enumerate,
                    config_.providerTimeout,
                    stopToken,
                    seq);
                if (outcome == DispatchOutcome::Stopped) {
                    return;
                }
                if (outcome == DispatchOutcome::TimedOut) {
                    handleTimeout(std::chrono::steady_clock::now());
                } else {
                    std::optional<Result<std::vector<SensorDescriptor>>> enumRes;
                    {
                        std::lock_guard<std::mutex> execLock(exec->mutex);
                        enumRes = std::move(exec->enumResult);
                        exec->enumResult.reset();
                    }
                    if (enumRes.has_value() && enumRes->hasValue()) {
                        recordDescriptors(slot->providerId, enumRes->value());
                        std::lock_guard<std::mutex> healthLock(slot->healthMutex);
                        slot->enumerated = true;
                        slot->health.available = true;
                    } else if (enumRes.has_value()) {
                        std::lock_guard<std::mutex> healthLock(slot->healthMutex);
                        slot->health.lastError = enumRes->error().code;
                    }
                }
            }
        }
    }

    while (!stopToken.stop_requested()) {
        const auto interval = currentInterval();
        if (interval.count() <= 0) {
            // TrayPaused: wait indefinitely until profile changes or stop is requested.
            std::unique_lock<std::mutex> wakeLock(slot->wakeMutex);
            slot->wakeCv.wait(wakeLock, stopToken, [&] { return slot->wakeRequested; });
            slot->wakeRequested = false;
            continue;
        }

        const auto tickStart = std::chrono::steady_clock::now();

        bool skipForCircuit = false;
        ErrorCode currentLastError = ErrorCode::None;
        {
            std::lock_guard<std::mutex> healthLock(slot->healthMutex);
            if (slot->health.circuitOpen) {
                if (tickStart < slot->circuitOpenUntil) {
                    skipForCircuit = true;
                    currentLastError = slot->health.lastError;
                }
            }
        }

        if (skipForCircuit) {
            checkAndNotifyStaleSensors(slot->providerId, currentLastError);
        } else {
            // Retry enumeration if provider was unavailable on startup.
            bool needEnum = false;
            {
                std::lock_guard<std::mutex> healthLock(slot->healthMutex);
                needEnum = !slot->enumerated;
            }
            bool skipSampleThisTick = false;
            if (needEnum && slot->provider->isAvailable()) {
                const auto prevEnumOutcome = ensureNoDetachedCallInFlight();
                if (prevEnumOutcome == DispatchOutcome::Stopped) {
                    return;
                }
                if (prevEnumOutcome == DispatchOutcome::TimedOut) {
                    handleTimeout(std::chrono::steady_clock::now());
                    skipSampleThisTick = true;
                } else {
                    uint64_t enumSeq = 0;
                    const auto enumOutcome = SlotExecutor::invokeOrAwait(
                        exec,
                        ExecutorWorkKind::Enumerate,
                        config_.providerTimeout,
                        stopToken,
                        enumSeq);
                    if (enumOutcome == DispatchOutcome::Stopped) {
                        return;
                    }
                    if (enumOutcome == DispatchOutcome::TimedOut) {
                        handleTimeout(std::chrono::steady_clock::now());
                        skipSampleThisTick = true;
                    } else if (enumOutcome == DispatchOutcome::Completed) {
                        std::optional<Result<std::vector<SensorDescriptor>>> enumRes;
                        {
                            std::lock_guard<std::mutex> execLock(exec->mutex);
                            enumRes = std::move(exec->enumResult);
                            exec->enumResult.reset();
                        }
                        if (enumRes.has_value() && enumRes->hasValue()) {
                            recordDescriptors(slot->providerId, enumRes->value());
                            std::lock_guard<std::mutex> healthLock(slot->healthMutex);
                            slot->enumerated = true;
                            slot->health.available = true;
                        }
                    }
                }
            }

            if (stopToken.stop_requested()) {
                return;
            }

            if (skipSampleThisTick) {
                // Previous detached call or enumeration timed out; skip sample() this tick.
            } else if (!slot->provider->isAvailable()) {
                ErrorCode err = ErrorCode::UnsupportedHardware;
                {
                    std::lock_guard<std::mutex> healthLock(slot->healthMutex);
                    slot->health.available = false;
                    slot->health.lastError = err;
                }
                checkAndNotifyStaleSensors(slot->providerId, err);
            } else {
                const auto prevOutcome = ensureNoDetachedCallInFlight();
                if (prevOutcome == DispatchOutcome::Stopped) {
                    return;
                }
                if (prevOutcome == DispatchOutcome::TimedOut) {
                    handleTimeout(std::chrono::steady_clock::now());
                } else {
                    uint64_t sampleSeq = 0;
                    const auto outcome = SlotExecutor::invokeOrAwait(
                        exec,
                        ExecutorWorkKind::Sample,
                        config_.providerTimeout,
                        stopToken,
                        sampleSeq);

                    if (outcome == DispatchOutcome::Stopped) {
                        return;
                    }

                    if (outcome == DispatchOutcome::TimedOut) {
                        handleTimeout(std::chrono::steady_clock::now());
                    } else {
                        std::optional<Result<std::vector<SensorSample>>> sampleRes;
                        {
                            std::lock_guard<std::mutex> execLock(exec->mutex);
                            sampleRes = std::move(exec->sampleResult);
                            exec->sampleResult.reset();
                        }

                        if (sampleRes.has_value() && sampleRes->hasValue()) {
                            const int64_t successNowNs = nowMonotonicNs();
                            {
                                std::lock_guard<std::mutex> healthLock(slot->healthMutex);
                                slot->health.available = true;
                                slot->health.circuitOpen = false;
                                slot->health.consecutiveTimeouts = 0;
                                slot->health.lastSuccessMonotonicNs = successNowNs;
                                slot->health.lastError = ErrorCode::None;
                            }

                            auto recorded = recordSamples(slot->providerId, std::move(sampleRes->value()));
                            if (!recorded.empty()) {
                                notifySubscribers(recorded);
                            }
                            checkAndNotifyStaleSensors(slot->providerId, ErrorCode::None);
                        } else if (sampleRes.has_value()) {
                            const ErrorCode errCode = sampleRes->error().code;
                            if (errCode == ErrorCode::ProviderTimeout) {
                                handleTimeout(std::chrono::steady_clock::now());
                            } else {
                                {
                                    std::lock_guard<std::mutex> healthLock(slot->healthMutex);
                                    slot->health.circuitOpen = false;
                                    slot->health.consecutiveTimeouts = 0;
                                    slot->health.lastError = errCode;
                                }
                                checkAndNotifyStaleSensors(slot->providerId, errCode);
                            }
                        }
                    }
                }
            }
        }

        if (stopToken.stop_requested()) {
            return;
        }

        const auto nextInterval = currentInterval();
        if (nextInterval.count() <= 0) {
            continue;
        }

        std::unique_lock<std::mutex> wakeLock(slot->wakeMutex);
        slot->wakeCv.wait_for(
            wakeLock,
            stopToken,
            nextInterval,
            [&] { return slot->wakeRequested; });
        slot->wakeRequested = false;
    }
}

void TelemetryHub::recordDescriptors(
    const std::string& providerId,
    const std::vector<SensorDescriptor>& descriptors) {
    std::lock_guard<std::mutex> lock(sensorsMutex_);
    for (const auto& desc : descriptors) {
        if (desc.id.empty()) {
            continue;
        }
        if (descriptors_.find(desc.id) == descriptors_.end()) {
            descriptorOrder_.push_back(desc.id);
        }
        descriptors_[desc.id] = desc;

        if (sensors_.find(desc.id) == sensors_.end()) {
            sensors_.emplace(
                desc.id,
                std::make_shared<SensorEntry>(config_.historyCapacity, providerId));
        }
    }
}

std::vector<SensorSample> TelemetryHub::recordSamples(
    const std::string& providerId,
    std::vector<SensorSample> samples) {
    const int64_t fallbackMonoNs = nowMonotonicNs();
    const int64_t fallbackUtcMs = nowUtcMs();

    std::vector<SensorSample> accepted;
    accepted.reserve(samples.size());

    std::lock_guard<std::mutex> lock(sensorsMutex_);
    for (auto& sample : samples) {
        if (sample.sensorId.empty()) {
            continue;
        }
        if (sample.monotonicTimestampNs <= 0) {
            sample.monotonicTimestampNs = fallbackMonoNs;
        }
        if (sample.utcTimestampMs <= 0) {
            sample.utcTimestampMs = fallbackUtcMs;
        }

        auto it = sensors_.find(sample.sensorId);
        if (it == sensors_.end()) {
            auto inserted = sensors_.emplace(
                sample.sensorId,
                std::make_shared<SensorEntry>(config_.historyCapacity, providerId));
            it = inserted.first;
        }

        if (sample.status == SensorAvailability::Available) {
            it->second->staleNotified = false;
        }
        it->second->buffer.push(sample);
        accepted.push_back(sample);
    }

    return accepted;
}

void TelemetryHub::checkAndNotifyStaleSensors(const std::string& providerId, ErrorCode lastError) {
    const int64_t nowNs = nowMonotonicNs();
    std::vector<SensorSample> staleUpdates;

    {
        std::lock_guard<std::mutex> lock(sensorsMutex_);
        for (auto& [sensorId, entry] : sensors_) {
            (void)sensorId;
            if (!entry || entry->providerId != providerId || entry->staleNotified) {
                continue;
            }
            auto sample = entry->buffer.latest();
            if (!sample.has_value()) {
                continue;
            }
            if (isSampleStale(*sample, nowNs)) {
                entry->staleNotified = true;
                sample->status = SensorAvailability::Stale;
                if (sample->errorCode == ErrorCode::None && lastError != ErrorCode::None) {
                    sample->errorCode = lastError;
                }
                staleUpdates.push_back(std::move(*sample));
            }
        }
    }

    if (!staleUpdates.empty()) {
        notifySubscribers(staleUpdates);
    }
}

void TelemetryHub::notifySubscribers(const std::vector<SensorSample>& samples) const {
    if (samples.empty()) {
        return;
    }

    std::vector<std::shared_ptr<SubscriberSlot>> snapshot;
    {
        std::lock_guard<std::mutex> lock(subscribersMutex_);
        snapshot.reserve(subscribers_.size());
        for (const auto& [id, slot] : subscribers_) {
            (void)id;
            snapshot.push_back(slot);
        }
    }

    const auto selfThreadId = std::this_thread::get_id();
    for (const auto& slot : snapshot) {
        {
            std::lock_guard<std::mutex> slotLock(slot->mutex);
            if (!slot->active) {
                continue;
            }
            slot->inFlightThreads.push_back(selfThreadId);
        }

        try {
            slot->callback(samples);
        } catch (...) {
            // Isolate subscriber exceptions so remaining subscribers and polling continue safely.
        }

        {
            std::lock_guard<std::mutex> slotLock(slot->mutex);
            const auto it = std::find(
                slot->inFlightThreads.begin(),
                slot->inFlightThreads.end(),
                selfThreadId);
            if (it != slot->inFlightThreads.end()) {
                slot->inFlightThreads.erase(it);
            }
            if (!slot->active || slot->inFlightThreads.empty()) {
                slot->cv.notify_all();
            }
        }
    }
}

} // namespace lcc
