#pragma once

#include <cstdint>
#include <span>

namespace rift::spirv::detail {

inline constexpr std::uint32_t kMaxSpirvIdBound = 1U << 20U;
inline constexpr char kSpirvIdBoundSafetyMessage[] =
    "SPIR-V ID bound exceeds RIFT's configured safety limit of 1048576";

struct HeaderInfo final {
    bool recognized{false};
    std::uint32_t version{0U};
    std::uint32_t id_bound{0U};
};

constexpr std::uint32_t byte_swap32(const std::uint32_t value) noexcept {
    return ((value & 0x000000ffU) << 24U) |
           ((value & 0x0000ff00U) << 8U) |
           ((value & 0x00ff0000U) >> 8U) |
           ((value & 0xff000000U) >> 24U);
}

// Inspect only the five-word header. This must run before SPIRV-Tools
// validation, whose definition table grows with the largest result ID.
inline HeaderInfo inspect_header(
    const std::span<const std::uint32_t> words) noexcept {
    if (words.size() < 5U) {
        return {};
    }

    constexpr std::uint32_t kSpirvMagic = 0x07230203U;
    constexpr std::uint32_t kSpirvSwappedMagic = 0x03022307U;

    if (words[0] == kSpirvMagic) {
        return {true, words[1], words[3]};
    }
    if (words[0] == kSpirvSwappedMagic) {
        return {true, byte_swap32(words[1]), byte_swap32(words[3])};
    }
    return {};
}

} // namespace rift::spirv::detail
