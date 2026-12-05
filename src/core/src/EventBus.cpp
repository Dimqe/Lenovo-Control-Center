#include "lcc/services/EventBus.hpp"
#include "lcc/services/Logger.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace lcc {

namespace detail {

struct SubscriptionSlot {
    uint64_t id{0};
    std::function<void(const void*)> callback;

    mutable std::mutex mutex;
    std::condition_variable cv;
    std::atomic<bool> active{true};
    size_t inFlight{0};
    std::vector<std::thread::id> activeThreads;

    [[nodiscard]] size_t countSelfLocked(std::thread::id tid) const noexcept {
        return static_cast<size_t>(std::count(activeThreads.begin(), activeThreads.end(), tid));
    }

    void deactivateAndWait() {
        const auto selfTid = std::this_thread::get_id();
        std::unique_lock<std::mutex> lock(mutex);
        active.store(false, std::memory_order_release);
        // Wait until no OTHER thread is executing this callback.
        // If the current thread is inside this callback (same-thread re-entrant
        // unsubscribe), countSelfLocked(selfTid) == inFlight and wait returns
        // immediately without deadlocking.
        cv.wait(lock, [&]() {
            return inFlight <= countSelfLocked(selfTid);
        });
    }
};

struct EventBusState {
    mutable std::mutex mutex;
    std::atomic<bool> shuttingDown{false};
    uint64_t nextId{0};
    std::unordered_map<std::type_index, std::vector<std::shared_ptr<SubscriptionSlot>>> channels;

    std::shared_ptr<SubscriptionSlot> removeSlot(std::type_index eventType, uint64_t id) {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = channels.find(eventType);
        if (it == channels.end()) {
            return nullptr;
        }
        auto& slots = it->second;
        auto slotIt = std::find_if(slots.begin(), slots.end(), [id](const auto& s) {
            return s->id == id;
        });
        if (slotIt == slots.end()) {
            return nullptr;
        }
        auto removed = std::move(*slotIt);
        slots.erase(slotIt);
        if (slots.empty()) {
            channels.erase(it);
        }
        return removed;
    }
};

} // namespace detail

namespace {

class InFlightGuard {
public:
    InFlightGuard(std::shared_ptr<detail::SubscriptionSlot> slot, std::thread::id tid)
        : slot_(std::move(slot))
        , tid_(tid) {}

    InFlightGuard(const InFlightGuard&) = delete;
    InFlightGuard& operator=(const InFlightGuard&) = delete;

    ~InFlightGuard() {
        std::lock_guard<std::mutex> lock(slot_->mutex);
        if (slot_->inFlight > 0) {
            --slot_->inFlight;
        }
        auto it = std::find(slot_->activeThreads.begin(), slot_->activeThreads.end(), tid_);
        if (it != slot_->activeThreads.end()) {
            slot_->activeThreads.erase(it);
        }
        slot_->cv.notify_all();
    }

private:
    std::shared_ptr<detail::SubscriptionSlot> slot_;
    std::thread::id tid_;
};

} // namespace

// --- SubscriptionHandle ---

SubscriptionHandle::SubscriptionHandle(
    std::weak_ptr<detail::EventBusState> state,
    std::weak_ptr<detail::SubscriptionSlot> slot,
    std::type_index eventType,
    uint64_t id) noexcept
    : state_(std::move(state))
    , slot_(std::move(slot))
    , eventType_(eventType)
    , id_(id) {}

SubscriptionHandle::~SubscriptionHandle() {
    reset();
}

SubscriptionHandle::SubscriptionHandle(SubscriptionHandle&& other) noexcept
    : state_(std::move(other.state_))
    , slot_(std::move(other.slot_))
    , eventType_(other.eventType_)
    , id_(std::exchange(other.id_, 0)) {
    other.state_.reset();
    other.slot_.reset();
    other.eventType_ = std::type_index(typeid(void));
}

SubscriptionHandle& SubscriptionHandle::operator=(SubscriptionHandle&& other) {
    if (this != &other) {
        reset();
        state_ = std::move(other.state_);
        slot_ = std::move(other.slot_);
        eventType_ = other.eventType_;
        id_ = std::exchange(other.id_, 0);
        other.state_.reset();
        other.slot_.reset();
        other.eventType_ = std::type_index(typeid(void));
    }
    return *this;
}

void SubscriptionHandle::reset() {
    const uint64_t id = std::exchange(id_, 0);
    const std::type_index type = eventType_;
    auto stateWeak = std::move(state_);
    auto slotWeak = std::move(slot_);
    eventType_ = std::type_index(typeid(void));

    if (id == 0) {
        return;
    }

    std::shared_ptr<detail::SubscriptionSlot> slot = slotWeak.lock();
    if (auto state = stateWeak.lock()) {
        auto removed = state->removeSlot(type, id);
        if (!slot && removed) {
            slot = std::move(removed);
        }
    }

    // Always deactivate and wait on the slot if still alive — even if shutdown()
    // already removed it from state->channels and is concurrently draining it.
    if (slot) {
        slot->deactivateAndWait();
    }
}

bool SubscriptionHandle::valid() const noexcept {
    if (id_ == 0 || state_.expired()) {
        return false;
    }
    if (auto slot = slot_.lock()) {
        return slot->active.load(std::memory_order_acquire);
    }
    return false;
}

// --- EventBus ---

EventBus::EventBus()
    : state_(std::make_shared<detail::EventBusState>()) {}

EventBus::~EventBus() {
    shutdown();
}

SubscriptionHandle EventBus::subscribeErased(
    std::type_index eventType,
    std::function<void(const void*)> callback) {
    if (!callback) {
        return {};
    }

    auto slot = std::make_shared<detail::SubscriptionSlot>();
    slot->callback = std::move(callback);

    uint64_t assignedId = 0;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->shuttingDown.load(std::memory_order_acquire)) {
            return {};
        }
        assignedId = ++state_->nextId;
        slot->id = assignedId;
        state_->channels[eventType].push_back(slot);
    }

    return SubscriptionHandle(state_, slot, eventType, assignedId);
}

void EventBus::publishErased(std::type_index eventType, const void* eventPtr) const {
    std::vector<std::shared_ptr<detail::SubscriptionSlot>> snapshot;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->shuttingDown.load(std::memory_order_acquire)) {
            return;
        }
        auto it = state_->channels.find(eventType);
        if (it == state_->channels.end() || it->second.empty()) {
            return;
        }
        snapshot = it->second;
    }

    const auto selfTid = std::this_thread::get_id();
    for (const auto& slot : snapshot) {
        {
            std::lock_guard<std::mutex> slotLock(slot->mutex);
            if (!slot->active.load(std::memory_order_acquire)) {
                continue;
            }
            ++slot->inFlight;
            slot->activeThreads.push_back(selfTid);
        }

        // RAII guard ensures inFlight is decremented and waiters are notified even if callback throws.
        InFlightGuard guard(slot, selfTid);
        try {
            slot->callback(eventPtr);
        } catch (const std::exception& ex) {
            if (auto log = Logger::get()) {
                log->error("EventBus subscriber threw exception: {}", ex.what());
            }
        } catch (...) {
            if (auto log = Logger::get()) {
                log->error("EventBus subscriber threw unknown non-std exception");
            }
        }
    }
}

void EventBus::shutdown() {
    std::vector<std::shared_ptr<detail::SubscriptionSlot>> drainedSlots;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->shuttingDown.load(std::memory_order_acquire)) {
            return;
        }
        state_->shuttingDown.store(true, std::memory_order_release);
        for (auto& [type, slots] : state_->channels) {
            for (auto& slot : slots) {
                drainedSlots.push_back(std::move(slot));
            }
        }
        state_->channels.clear();
    }

    // Lock-free of state_->mutex: deactivate every slot and wait for cross-thread callbacks to drain.
    for (const auto& slot : drainedSlots) {
        slot->deactivateAndWait();
    }
}

bool EventBus::isShutdown() const noexcept {
    return state_->shuttingDown.load(std::memory_order_acquire);
}

size_t EventBus::subscriberCount() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    size_t total = 0;
    for (const auto& [type, slots] : state_->channels) {
        total += slots.size();
    }
    return total;
}

size_t EventBus::subscriberCountErased(std::type_index eventType) const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    auto it = state_->channels.find(eventType);
    return (it != state_->channels.end()) ? it->second.size() : 0;
}

} // namespace lcc
