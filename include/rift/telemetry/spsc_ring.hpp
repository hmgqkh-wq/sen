#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace rift::telemetry {

struct Event final {
    std::uint64_t timestamp_ns{0};
    std::uint32_t type{0};
    std::uint32_t flags{0};
    std::uint64_t arg0{0};
    std::uint64_t arg1{0};
};

// Single-producer/single-consumer queue. Each instance must have exactly one
// producer thread and one consumer thread. A full queue drops the new event.
template <std::size_t Capacity>
class SpscRing final {
    static_assert(Capacity >= 2U, "SPSC capacity must be at least two");
    static_assert((Capacity & (Capacity - 1U)) == 0U,
                  "SPSC capacity must be a power of two");
    static_assert(std::is_trivially_copyable_v<Event>);

public:
    [[nodiscard]] bool try_push(const Event& event) noexcept {
        const std::uint64_t head = head_.load(std::memory_order_relaxed);
        const std::uint64_t tail = tail_.load(std::memory_order_acquire);
        if ((head - tail) >= Capacity) {
            dropped_.fetch_add(1U, std::memory_order_relaxed);
            return false;
        }
        slots_[static_cast<std::size_t>(head & (Capacity - 1U))] = event;
        head_.store(head + 1U, std::memory_order_release);
        return true;
    }

    [[nodiscard]] bool try_pop(Event& event) noexcept {
        const std::uint64_t tail = tail_.load(std::memory_order_relaxed);
        const std::uint64_t head = head_.load(std::memory_order_acquire);
        if (tail == head) {
            return false;
        }
        event = slots_[static_cast<std::size_t>(tail & (Capacity - 1U))];
        tail_.store(tail + 1U, std::memory_order_release);
        return true;
    }

    [[nodiscard]] std::uint64_t dropped() const noexcept {
        return dropped_.load(std::memory_order_relaxed);
    }

private:
    alignas(64) std::array<Event, Capacity> slots_{};
    alignas(64) std::atomic<std::uint64_t> head_{0};
    alignas(64) std::atomic<std::uint64_t> tail_{0};
    std::atomic<std::uint64_t> dropped_{0};
};

}  // namespace rift::telemetry
