#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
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
    std::uint64_t mean_ns{0U};
    std::uint64_t median_absolute_deviation_ns{0U};
    std::uint32_t coefficient_of_variation_basis_points{0U};
    std::uint64_t robust_outlier_threshold_ns{0U};
    std::size_t suspicious_outlier_count{0U};
};

inline std::uint64_t median_of_sorted_samples(
    const std::vector<std::uint64_t>& sorted) noexcept {
    const std::size_t middle = sorted.size() / 2U;
    if (sorted.size() % 2U != 0U) return sorted[middle];
    const std::uint64_t lower = sorted[middle - 1U];
    const std::uint64_t upper = sorted[middle];
    return lower + (upper - lower) / 2U;
}

inline bool is_suspicious_timestamp_outlier(
    const std::uint64_t sample_ns,
    const TimestampSummary& summary) noexcept {
    if (!summary.valid) return false;
    const std::uint64_t distance = sample_ns >= summary.median_ns
        ? sample_ns - summary.median_ns
        : summary.median_ns - sample_ns;
    return distance > summary.robust_outlier_threshold_ns;
}

inline TimestampSummary summarize_gpu_timestamps(
    const std::vector<std::uint64_t>& sample_ns) {
    if (sample_ns.empty()) return {};

    std::vector<std::uint64_t> sorted = sample_ns;
    std::sort(sorted.begin(), sorted.end());

    TimestampSummary summary;
    summary.valid = true;
    summary.min_ns = sorted.front();
    summary.median_ns = median_of_sorted_samples(sorted);
    summary.max_ns = sorted.back();
    summary.sample_count = sorted.size();

    std::vector<std::uint64_t> deviations;
    deviations.reserve(sorted.size());
    long double mean = 0.0L;
    long double sum_squared_deviations = 0.0L;
    for (std::size_t index = 0U; index < sample_ns.size(); ++index) {
        const long double value = static_cast<long double>(sample_ns[index]);
        const long double count = static_cast<long double>(index + 1U);
        const long double delta = value - mean;
        mean += delta / count;
        const long double delta_after_update = value - mean;
        sum_squared_deviations += delta * delta_after_update;

        deviations.push_back(sample_ns[index] >= summary.median_ns
            ? sample_ns[index] - summary.median_ns
            : summary.median_ns - sample_ns[index]);
    }
    summary.mean_ns = mean >=
            static_cast<long double>(std::numeric_limits<std::uint64_t>::max())
        ? std::numeric_limits<std::uint64_t>::max()
        : static_cast<std::uint64_t>(mean + 0.5L);

    std::sort(deviations.begin(), deviations.end());
    summary.median_absolute_deviation_ns =
        median_of_sorted_samples(deviations);

    long double standard_deviation = 0.0L;
    if (sample_ns.size() > 1U) {
        standard_deviation = std::sqrt(
            sum_squared_deviations /
            static_cast<long double>(sample_ns.size() - 1U));
    }
    if (mean > 0.0L) {
        const long double variation_basis_points =
            standard_deviation / mean * 10'000.0L;
        summary.coefficient_of_variation_basis_points =
            variation_basis_points >=
                    static_cast<long double>(
                        std::numeric_limits<std::uint32_t>::max())
                ? std::numeric_limits<std::uint32_t>::max()
                : static_cast<std::uint32_t>(
                      variation_basis_points + 0.5L);
    }

    // Conservative Hampel-style diagnostic: flag only samples farther than
    // both a six-sigma robust MAD bound and a 2% median-relative floor.
    // Samples are never removed from the reported data or median.
    const long double mad_bound =
        6.0L * 1.4826L *
        static_cast<long double>(summary.median_absolute_deviation_ns);
    const long double relative_bound =
        0.02L * static_cast<long double>(summary.median_ns);
    const long double threshold = std::ceil(
        std::max(mad_bound, relative_bound));
    summary.robust_outlier_threshold_ns = threshold >=
            static_cast<long double>(
                std::numeric_limits<std::uint64_t>::max())
        ? std::numeric_limits<std::uint64_t>::max()
        : static_cast<std::uint64_t>(threshold);

    for (const std::uint64_t sample : sample_ns) {
        if (is_suspicious_timestamp_outlier(sample, summary)) {
            ++summary.suspicious_outlier_count;
        }
    }
    return summary;
}

}  // namespace rift::platform
