#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <typeindex>
#include <utility>

namespace lcc {

namespace detail {
struct EventBusState;
struct SubscriptionSlot;
} // namespace detail

/// Movable, non-copyable RAII subscription token returned by EventBus::subscribe().
///
/// Lifetime & quiescence guarantees:
/// - Destroying the handle or calling reset() unsubscribes the handler from the bus.
/// - When reset() / ~SubscriptionHandle() returns on a thread that is NOT currently
///   executing that handle's callback, no invocation of that callback is in flight
///   and none will ever start again — the subscriber object may be safely destroyed
///   immediately afterward (store SubscriptionHandle as the last member of the
///   subscriber, or call reset() at the top of the subscriber destructor).
/// - Calling reset() from inside the handle's own callback on the same thread
///   marks the subscription inactive and returns immediately without deadlocking.
/// - Safe to destroy after EventBus::shutdown() or after EventBus has been destroyed.
class [[nodiscard]] SubscriptionHandle {
public:
    SubscriptionHandle() noexcept = default;
    ~SubscriptionHandle();

    SubscriptionHandle(const SubscriptionHandle&) = delete;
    SubscriptionHandle& operator=(const SubscriptionHandle&) = delete;

    SubscriptionHandle(SubscriptionHandle&& other) noexcept;
    SubscriptionHandle& operator=(SubscriptionHandle&& other);

    /// Unsubscribes and waits for cross-thread in-flight invocations of this
    /// subscription to finish (does not wait on the calling thread itself).
    void reset();

    /// Returns true if this handle currently refers to an active subscription on
    /// a live EventBus.
    [[nodiscard]] bool valid() const noexcept;
    [[nodiscard]] explicit operator bool() const noexcept { return valid(); }

private:
    friend class EventBus;

    SubscriptionHandle(
        std::weak_ptr<detail::EventBusState> state,
        std::weak_ptr<detail::SubscriptionSlot> slot,
        std::type_index eventType,
        uint64_t id) noexcept;

    std::weak_ptr<detail::EventBusState> state_;
    std::weak_ptr<detail::SubscriptionSlot> slot_;
    std::type_index eventType_{typeid(void)};
    uint64_t id_{0};
};

/// Thread-safe, type-safe synchronous in-process EventBus (Layer 3 pure C++20).
///
/// Ordering, concurrency & safety guarantees:
/// - Type-safe delivery: subscribe<EventT>() receives only EventT publications
///   as `const EventT&` (caller retains payload ownership for the call duration).
/// - Synchronous FIFO dispatch: publish<EventT>() delivers to all active
///   subscribers present in the channel snapshot at publish start, in strict
///   registration (FIFO) order on the publisher's thread.
/// - No lock held during callbacks: internal subscription-management locks are
///   released before any subscriber callback is invoked.
/// - Re-entrancy:
///   - A callback may safely call publish() (synchronous depth-first delivery).
///   - A callback may safely subscribe new handlers (visible to subsequent
///     publish() calls, not retroactively to the already-snapshotted call).
///   - A callback may safely unsubscribe itself on the same thread without deadlock.
///   - A callback may unsubscribe another subscriber; note that mutually cyclic
///     cross-thread synchronous unsubscribes (Thread A inside callback 1 waiting
///     on callback 2 while Thread B inside callback 2 waits on callback 1) must
///     be avoided by callers.
/// - Exception isolation: any exception thrown by a subscriber is caught and
///   logged (without dumping event payloads) so remaining subscribers still
///   receive the event.
/// - Shutdown semantics: shutdown() (also called by ~EventBus()) prevents new
///   subscriptions and publications, cancels all pending dispatches, and waits
///   for in-flight callbacks on other threads to complete before returning.
class EventBus {
public:
    EventBus();
    ~EventBus();

    EventBus(const EventBus&) = delete;
    EventBus& operator=(const EventBus&) = delete;
    EventBus(EventBus&&) = delete;
    EventBus& operator=(EventBus&&) = delete;

    /// Registers a typed handler. Returns an empty handle if `handler` is empty
    /// or if the bus has already been shut down.
    template <typename EventT>
    [[nodiscard]] SubscriptionHandle subscribe(std::function<void(const EventT&)> handler) {
        if (!handler) {
            return {};
        }
        auto erased = [fn = std::move(handler)](const void* rawEvent) {
            fn(*static_cast<const EventT*>(rawEvent));
        };
        return subscribeErased(std::type_index(typeid(EventT)), std::move(erased));
    }

    /// Synchronously delivers `event` in FIFO order to all active subscribers of EventT.
    /// No-op if the bus has been shut down.
    template <typename EventT>
    void publish(const EventT& event) const {
        publishErased(std::type_index(typeid(EventT)), static_cast<const void*>(&event));
    }

    /// Gracefully shuts down the bus, rejecting further subscribe/publish calls
    /// and waiting for in-flight callbacks on other threads to finish. Idempotent.
    void shutdown();

    [[nodiscard]] bool isShutdown() const noexcept;

    /// Returns total number of currently registered active subscriptions across all event types.
    [[nodiscard]] size_t subscriberCount() const;

    /// Returns number of currently registered active subscriptions for EventT.
    template <typename EventT>
    [[nodiscard]] size_t subscriberCountFor() const {
        return subscriberCountErased(std::type_index(typeid(EventT)));
    }

private:
    SubscriptionHandle subscribeErased(
        std::type_index eventType,
        std::function<void(const void*)> callback);

    void publishErased(std::type_index eventType, const void* eventPtr) const;
    size_t subscriberCountErased(std::type_index eventType) const;

    std::shared_ptr<detail::EventBusState> state_;
};

} // namespace lcc
