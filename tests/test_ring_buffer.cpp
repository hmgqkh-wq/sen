#include "test_support.hpp"

#include "rift/telemetry/spsc_ring.hpp"

#include <atomic>
#include <cstdint>
#include <thread>

RIFT_TEST(test_spsc_ring_preserves_order_and_reports_drops) {
    rift::telemetry::SpscRing<4U> ring;
    for (std::uint64_t value = 1U; value <= 4U; ++value) {
        RIFT_CHECK(ring.try_push({value, 1U, 0U, value, 0U}));
    }
    RIFT_CHECK(!ring.try_push({5U, 1U, 0U, 5U, 0U}));
    RIFT_CHECK(ring.dropped() == 1U);

    for (std::uint64_t expected = 1U; expected <= 4U; ++expected) {
        rift::telemetry::Event event;
        RIFT_CHECK(ring.try_pop(event));
        RIFT_CHECK(event.arg0 == expected);
    }
    rift::telemetry::Event empty;
    RIFT_CHECK(!ring.try_pop(empty));
}

RIFT_TEST(test_spsc_ring_concurrent_transfer) {
    constexpr std::uint64_t count = 100000U;
    rift::telemetry::SpscRing<1024U> ring;
    std::atomic<bool> producer_done{false};
    std::atomic<bool> failed{false};

    std::thread producer([&ring, &producer_done, &failed]() {
        for (std::uint64_t value = 1U; value <= count; ++value) {
            const rift::telemetry::Event event{value, 2U, 0U, value, 0U};
            while (!ring.try_push(event)) {
                if (failed.load(std::memory_order_relaxed)) {
                    return;
                }
                std::this_thread::yield();
            }
        }
        producer_done.store(true, std::memory_order_release);
    });

    std::uint64_t expected = 1U;
    while (!producer_done.load(std::memory_order_acquire) || expected <= count) {
        rift::telemetry::Event event;
        if (ring.try_pop(event)) {
            if (event.arg0 != expected) {
                failed.store(true, std::memory_order_relaxed);
                break;
            }
            ++expected;
        } else {
            std::this_thread::yield();
        }
    }
    producer.join();
    RIFT_CHECK(!failed.load(std::memory_order_relaxed));
    RIFT_CHECK(expected == count + 1U);
}
