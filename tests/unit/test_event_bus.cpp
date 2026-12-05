#include "lcc/services/EventBus.hpp"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <future>
#include <latch>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

struct IntEvent {
    int value{0};
};

struct TextEvent {
    std::string text;
};

struct TriggerNestedEvent {
    int depth{0};
};

} // namespace

TEST(EventBusTest, SubscribeAndPublishTypeIsolation) {
    lcc::EventBus bus;
    int receivedInt = 0;
    std::string receivedText;

    auto emptyHandle = bus.subscribe<IntEvent>(nullptr);
    EXPECT_FALSE(emptyHandle.valid());
    EXPECT_EQ(bus.subscriberCount(), 0u);

    auto intSub = bus.subscribe<IntEvent>([&](const IntEvent& ev) {
        receivedInt = ev.value;
    });
    auto textSub = bus.subscribe<TextEvent>([&](const TextEvent& ev) {
        receivedText = ev.text;
    });

    EXPECT_TRUE(intSub.valid());
    EXPECT_TRUE(textSub.valid());
    EXPECT_EQ(bus.subscriberCount(), 2u);
    EXPECT_EQ(bus.subscriberCountFor<IntEvent>(), 1u);
    EXPECT_EQ(bus.subscriberCountFor<TextEvent>(), 1u);

    bus.publish(IntEvent{42});
    EXPECT_EQ(receivedInt, 42);
    EXPECT_TRUE(receivedText.empty());

    bus.publish(TextEvent{"hello-utf8-привіт"});
    EXPECT_EQ(receivedInt, 42);
    EXPECT_EQ(receivedText, "hello-utf8-привіт");
}

TEST(EventBusTest, FifoCallbackOrderAndMultipleSubscribers) {
    lcc::EventBus bus;
    std::vector<int> order;

    auto h1 = bus.subscribe<IntEvent>([&](const IntEvent& ev) { order.push_back(ev.value * 10 + 1); });
    auto h2 = bus.subscribe<IntEvent>([&](const IntEvent& ev) { order.push_back(ev.value * 10 + 2); });
    auto h3 = bus.subscribe<IntEvent>([&](const IntEvent& ev) { order.push_back(ev.value * 10 + 3); });
    auto h4 = bus.subscribe<IntEvent>([&](const IntEvent& ev) { order.push_back(ev.value * 10 + 4); });

    bus.publish(IntEvent{1});
    EXPECT_EQ(order, (std::vector<int>{11, 12, 13, 14}));

    // Removing a middle subscriber preserves FIFO order of the remaining ones.
    h2.reset();
    order.clear();
    bus.publish(IntEvent{2});
    EXPECT_EQ(order, (std::vector<int>{21, 23, 24}));
}

TEST(EventBusTest, ExplicitUnsubscribeAndRaiiMoveSemantics) {
    lcc::EventBus bus;
    int countA = 0;
    int countB = 0;

    {
        auto hA = bus.subscribe<IntEvent>([&](const IntEvent&) { ++countA; });
        EXPECT_EQ(bus.subscriberCount(), 1u);
        bus.publish(IntEvent{1});
        EXPECT_EQ(countA, 1);

        // Move construct transfers ownership cleanly.
        lcc::SubscriptionHandle movedA(std::move(hA));
        EXPECT_FALSE(hA.valid());
        EXPECT_TRUE(movedA.valid());
        EXPECT_EQ(bus.subscriberCount(), 1u);

        bus.publish(IntEvent{2});
        EXPECT_EQ(countA, 2);

        // Move assignment releases the previous subscription before taking ownership.
        auto hB = bus.subscribe<IntEvent>([&](const IntEvent&) { ++countB; });
        EXPECT_EQ(bus.subscriberCount(), 2u);
        movedA = std::move(hB);
        EXPECT_FALSE(hB.valid());
        EXPECT_TRUE(movedA.valid());
        EXPECT_EQ(bus.subscriberCount(), 1u);

        bus.publish(IntEvent{3});
        EXPECT_EQ(countA, 2);
        EXPECT_EQ(countB, 1);
    }

    // RAII scope exit automatically unsubscribed movedA.
    EXPECT_EQ(bus.subscriberCount(), 0u);
    bus.publish(IntEvent{4});
    EXPECT_EQ(countA, 2);
    EXPECT_EQ(countB, 1);
}

TEST(EventBusTest, CallbackExceptionIsolation) {
    lcc::EventBus bus;
    std::vector<int> executed;

    auto h1 = bus.subscribe<IntEvent>([&](const IntEvent&) {
        executed.push_back(1);
        throw std::runtime_error("simulated std exception");
    });
    auto h2 = bus.subscribe<IntEvent>([&](const IntEvent&) {
        executed.push_back(2);
        throw 12345; // non-std exception
    });
    auto h3 = bus.subscribe<IntEvent>([&](const IntEvent&) {
        executed.push_back(3);
    });

    EXPECT_NO_THROW(bus.publish(IntEvent{1}));
    EXPECT_EQ(executed, (std::vector<int>{1, 2, 3}));

    // Verify slots remain clean and unsubscribe does not hang after exceptions.
    h1.reset();
    h2.reset();
    h3.reset();
    EXPECT_EQ(bus.subscriberCount(), 0u);
}

TEST(EventBusTest, ReentrantPublishFromInsideCallback) {
    lcc::EventBus bus;
    std::vector<std::string> trace;

    auto hText = bus.subscribe<TextEvent>([&](const TextEvent& ev) {
        trace.push_back("text:" + ev.text);
    });

    auto hNested = bus.subscribe<TriggerNestedEvent>([&](const TriggerNestedEvent& ev) {
        trace.push_back("enter:" + std::to_string(ev.depth));
        if (ev.depth > 0) {
            bus.publish(TextEvent{"from-" + std::to_string(ev.depth)});
            bus.publish(TriggerNestedEvent{ev.depth - 1});
        }
        trace.push_back("exit:" + std::to_string(ev.depth));
    });

    bus.publish(TriggerNestedEvent{2});
    EXPECT_EQ(trace, (std::vector<std::string>{
        "enter:2",
        "text:from-2",
        "enter:1",
        "text:from-1",
        "enter:0",
        "exit:0",
        "exit:1",
        "exit:2"
    }));
}

TEST(EventBusTest, ReentrantSelfUnsubscribeWithoutDeadlock) {
    lcc::EventBus bus;
    int callCount = 0;
    lcc::SubscriptionHandle selfHandle;

    selfHandle = bus.subscribe<IntEvent>([&](const IntEvent&) {
        ++callCount;
        selfHandle.reset();
    });

    bus.publish(IntEvent{1});
    EXPECT_EQ(callCount, 1);
    EXPECT_FALSE(selfHandle.valid());
    EXPECT_EQ(bus.subscriberCount(), 0u);

    bus.publish(IntEvent{2});
    EXPECT_EQ(callCount, 1);
}

TEST(EventBusTest, CallbackUnsubscribingSubsequentSubscriberSkipsIt) {
    lcc::EventBus bus;
    std::vector<int> calls;
    lcc::SubscriptionHandle hSecond;

    auto hFirst = bus.subscribe<IntEvent>([&](const IntEvent&) {
        calls.push_back(1);
        hSecond.reset();
    });
    hSecond = bus.subscribe<IntEvent>([&](const IntEvent&) {
        calls.push_back(2);
    });
    auto hThird = bus.subscribe<IntEvent>([&](const IntEvent&) {
        calls.push_back(3);
    });

    bus.publish(IntEvent{1});
    EXPECT_EQ(calls, (std::vector<int>{1, 3}));
    EXPECT_FALSE(hSecond.valid());
    EXPECT_EQ(bus.subscriberCount(), 2u);
}

TEST(EventBusTest, ConcurrentPublishDeliversAllEvents) {
    lcc::EventBus bus;
    constexpr int kPublisherThreads = 4;
    constexpr int kEventsPerThread = 250;

    std::atomic<int> sumA{0};
    std::atomic<int> sumB{0};

    auto hA = bus.subscribe<IntEvent>([&](const IntEvent& ev) {
        sumA.fetch_add(ev.value, std::memory_order_relaxed);
    });
    auto hB = bus.subscribe<IntEvent>([&](const IntEvent& ev) {
        sumB.fetch_add(ev.value, std::memory_order_relaxed);
    });

    std::latch startLatch(kPublisherThreads);
    std::vector<std::thread> threads;
    threads.reserve(kPublisherThreads);
    for (int t = 0; t < kPublisherThreads; ++t) {
        threads.emplace_back([&]() {
            startLatch.arrive_and_wait();
            for (int i = 0; i < kEventsPerThread; ++i) {
                bus.publish(IntEvent{1});
            }
        });
    }

    for (auto& th : threads) {
        th.join();
    }

    EXPECT_EQ(sumA.load(), kPublisherThreads * kEventsPerThread);
    EXPECT_EQ(sumB.load(), kPublisherThreads * kEventsPerThread);
}

TEST(EventBusTest, ConcurrentSubscribeUnsubscribeAndPublishStress) {
    lcc::EventBus bus;
    constexpr int kWorkers = 6;
    constexpr int kIterations = 200;

    std::atomic<int> totalDelivered{0};
    std::latch startLatch(kWorkers);
    std::vector<std::thread> workers;
    workers.reserve(kWorkers);

    for (int w = 0; w < kWorkers; ++w) {
        workers.emplace_back([&, w]() {
            startLatch.arrive_and_wait();
            for (int i = 0; i < kIterations; ++i) {
                if ((w + i) % 2 == 0) {
                    auto h = bus.subscribe<IntEvent>([&](const IntEvent&) {
                        totalDelivered.fetch_add(1, std::memory_order_relaxed);
                    });
                    bus.publish(IntEvent{i});
                    h.reset();
                } else {
                    auto h = bus.subscribe<TextEvent>([&](const TextEvent&) {
                        totalDelivered.fetch_add(1, std::memory_order_relaxed);
                    });
                    bus.publish(TextEvent{"msg"});
                }
            }
        });
    }

    for (auto& th : workers) {
        th.join();
    }

    EXPECT_EQ(bus.subscriberCount(), 0u);
    EXPECT_GT(totalDelivered.load(), 0);
}

TEST(EventBusTest, ShutdownWaitsForActiveCallbackAndRejectsSubsequentOps) {
    lcc::EventBus bus;

    std::promise<void> callbackEntered;
    std::promise<void> releaseCallback;
    auto enteredFuture = callbackEntered.get_future();
    auto releaseFuture = releaseCallback.get_future().share();

    std::atomic<bool> callbackFinished{false};

    auto activeHandle = bus.subscribe<IntEvent>([&](const IntEvent&) {
        callbackEntered.set_value();
        releaseFuture.wait();
        callbackFinished.store(true, std::memory_order_release);
    });

    std::thread publisher([&]() {
        bus.publish(IntEvent{7});
    });

    enteredFuture.wait();

    std::promise<void> shutdownFinished;
    auto shutdownFuture = shutdownFinished.get_future();
    std::thread stopper([&]() {
        bus.shutdown();
        shutdownFinished.set_value();
    });

    // While callback is still blocked, shutdown() must not have completed yet.
    EXPECT_EQ(shutdownFuture.wait_for(std::chrono::milliseconds(20)), std::future_status::timeout);
    EXPECT_TRUE(bus.isShutdown());

    // Release callback and verify shutdown() completes strictly after callback finishes.
    releaseCallback.set_value();
    shutdownFuture.wait();
    EXPECT_TRUE(callbackFinished.load(std::memory_order_acquire));

    publisher.join();
    stopper.join();

    EXPECT_EQ(bus.subscriberCount(), 0u);
    EXPECT_FALSE(activeHandle.valid());

    // Publish and subscribe after shutdown are strict no-ops.
    int afterShutdownCalls = 0;
    auto postHandle = bus.subscribe<IntEvent>([&](const IntEvent&) {
        ++afterShutdownCalls;
    });
    EXPECT_FALSE(postHandle.valid());
    EXPECT_EQ(bus.subscriberCount(), 0u);

    bus.publish(IntEvent{99});
    EXPECT_EQ(afterShutdownCalls, 0);

    // Late reset/destruction of handles after shutdown is safe.
    EXPECT_NO_THROW(activeHandle.reset());
}

TEST(EventBusTest, SubscriberDestructionNeverObservesDestroyedState) {
    auto sawAlive = std::make_shared<std::atomic<bool>>(false);

    struct GuardedSubscriber {
        std::atomic<bool> alive{true};
        std::shared_ptr<std::atomic<bool>> sawAliveOut;
        std::promise<void> entered;
        std::shared_future<void> release;
        lcc::SubscriptionHandle handle;

        GuardedSubscriber(
            lcc::EventBus& bus,
            std::shared_ptr<std::atomic<bool>> out,
            std::shared_future<void> releaseFut)
            : sawAliveOut(std::move(out))
            , release(std::move(releaseFut))
            , handle(bus.subscribe<IntEvent>([this](const IntEvent&) {
                entered.set_value();
                release.wait();
                sawAliveOut->store(alive.load(std::memory_order_acquire), std::memory_order_release);
            })) {}

        ~GuardedSubscriber() {
            handle.reset();
            alive.store(false, std::memory_order_release);
        }
    };

    lcc::EventBus bus;
    std::promise<void> releasePromise;
    auto sub = std::make_unique<GuardedSubscriber>(bus, sawAlive, releasePromise.get_future().share());
    auto enteredFuture = sub->entered.get_future();

    std::thread publisher([&]() {
        bus.publish(IntEvent{1});
    });

    enteredFuture.wait();

    std::promise<void> destroyedPromise;
    auto destroyedFuture = destroyedPromise.get_future();
    std::thread destroyer([subToDestroy = std::move(sub), &destroyedPromise]() mutable {
        subToDestroy.reset();
        destroyedPromise.set_value();
    });

    EXPECT_EQ(destroyedFuture.wait_for(std::chrono::milliseconds(20)), std::future_status::timeout);
    releasePromise.set_value();
    destroyedFuture.wait();

    publisher.join();
    destroyer.join();

    EXPECT_TRUE(sawAlive->load(std::memory_order_acquire));
}

TEST(EventBusTest, ConcurrentShutdownAndSubscriberDestructionPreservesQuiescence) {
    auto sawAlive = std::make_shared<std::atomic<bool>>(false);

    struct GuardedSubscriber {
        std::atomic<bool> alive{true};
        std::shared_ptr<std::atomic<bool>> sawAliveOut;
        std::promise<void> entered;
        std::shared_future<void> release;
        lcc::SubscriptionHandle handle;

        GuardedSubscriber(
            lcc::EventBus& bus,
            std::shared_ptr<std::atomic<bool>> out,
            std::shared_future<void> releaseFut)
            : sawAliveOut(std::move(out))
            , release(std::move(releaseFut))
            , handle(bus.subscribe<IntEvent>([this](const IntEvent&) {
                entered.set_value();
                release.wait();
                sawAliveOut->store(alive.load(std::memory_order_acquire), std::memory_order_release);
            })) {}

        ~GuardedSubscriber() {
            handle.reset();
            alive.store(false, std::memory_order_release);
        }
    };

    lcc::EventBus bus;
    std::promise<void> releasePromise;
    auto sub = std::make_unique<GuardedSubscriber>(bus, sawAlive, releasePromise.get_future().share());
    auto enteredFuture = sub->entered.get_future();

    std::thread publisher([&]() {
        bus.publish(IntEvent{1});
    });
    enteredFuture.wait();

    // Thread 2 initiates shutdown while callback is in flight.
    std::promise<void> shutdownDone;
    auto shutdownFuture = shutdownDone.get_future();
    std::thread stopper([&]() {
        bus.shutdown();
        shutdownDone.set_value();
    });

    // Wait until shutdown has flipped shuttingDown (draining slots from registry).
    while (!bus.isShutdown()) {
        std::this_thread::yield();
    }

    // Thread 3 destroys subscriber while shutdown is actively draining the slot.
    std::promise<void> destroyedDone;
    auto destroyedFuture = destroyedDone.get_future();
    std::thread destroyer([subToDestroy = std::move(sub), &destroyedDone]() mutable {
        subToDestroy.reset();
        destroyedDone.set_value();
    });

    // Neither shutdown nor subscriber destruction may finish while callback is still blocked.
    EXPECT_EQ(shutdownFuture.wait_for(std::chrono::milliseconds(20)), std::future_status::timeout);
    EXPECT_EQ(destroyedFuture.wait_for(std::chrono::milliseconds(20)), std::future_status::timeout);

    releasePromise.set_value();
    shutdownFuture.wait();
    destroyedFuture.wait();

    publisher.join();
    stopper.join();
    destroyer.join();

    EXPECT_TRUE(sawAlive->load(std::memory_order_acquire));
}

TEST(EventBusTest, LateHandleDestructionAfterBusDestructionIsSafe) {
    lcc::SubscriptionHandle handle;
    {
        lcc::EventBus bus;
        handle = bus.subscribe<IntEvent>([](const IntEvent&) {});
        EXPECT_TRUE(handle.valid());
    }
    EXPECT_FALSE(handle.valid());
    EXPECT_NO_THROW(handle.reset());
}

int main(int argc, char** argv) {
    testing::InitGoogleTest(&argc, argv);
    testing::InitGoogleMock(&argc, argv);
    return RUN_ALL_TESTS();
}
