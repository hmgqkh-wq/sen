#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rift::platform {

enum class DotProductVariant : std::uint8_t {
    packed_udot,
    scalar_reference,
};

// Balanced ABBA order limits simple first-run/last-run bias without assuming
// a particular thermal, clock, or foreground-application state.
inline constexpr std::array<DotProductVariant, 4U> kDotProductPairedOrder{
    DotProductVariant::packed_udot,
    DotProductVariant::scalar_reference,
    DotProductVariant::scalar_reference,
    DotProductVariant::packed_udot,
};

struct TimestampSummary final {
    bool valid{false};
    std::uint64_t min_ns{0U};
    std::uint64_t median_ns{0U};
    std::uint64_t max_ns{0U};
    std::size_t sample_count{0U};
};

inline TimestampSummary summarize_gpu_timestamps(
    const std::vector<std::uint64_t>& sample_ns) {
    if (sample_ns.empty()) return {};

    std::vector<std::uint64_t> sorted = sample_ns;
    std::sort(sorted.begin(), sorted.end());
    const std::size_t middle = sorted.size() / 2U;
    std::uint64_t median = sorted[middle];
    if (sorted.size() % 2U == 0U) {
        const std::uint64_t lower = sorted[middle - 1U];
        const std::uint64_t upper = sorted[middle];
        median = lower + (upper - lower) / 2U;
    }
    return TimestampSummary{
        true, sorted.front(), median, sorted.back(), sorted.size()};
}

}  // namespace rift::platform
