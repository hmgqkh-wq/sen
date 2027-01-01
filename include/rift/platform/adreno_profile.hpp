#pragma once

#include "rift/platform/kgsl_probe.hpp"

#include <cstdint>
#include <optional>

namespace rift::platform {

inline constexpr std::uint32_t kAdreno840ChipId = 0x44050A31U;

enum class AdrenoGeneration : std::uint8_t {
    unknown = 0U,
    a8xx_gen2 = 1U
};

struct AdrenoTargetProfile final {
    std::uint32_t chip_id{0U};
    AdrenoGeneration generation{AdrenoGeneration::unknown};

    // Compute topology and compiler-relevant limits from the A840 target table.
    std::uint32_t ccu_count{0U};
    std::uint32_t slice_count{0U};
    std::uint32_t shared_memory_per_workgroup_bytes{0U};
    std::uint32_t wave_granularity{0U};
    // Preserve the source table's vec4 register-unit value; do not reinterpret
    // it as scalar components or a complete occupancy limit.
    std::uint32_t register_size_vec4{0U};
    bool supports_dual_wave_dispatch{false};
    bool supports_double_threadsize{false};
    bool has_salu_int_narrowing_quirk{false};

    // Graphics tiling limits; these are alignment and dimension constraints,
    // not recommendations for a fixed render-target size.
    std::uint32_t vsc_pipe_count{0U};
    std::uint32_t tile_alignment_width{0U};
    std::uint32_t tile_alignment_height{0U};
    std::uint32_t max_surface_width{0U};
    std::uint32_t max_surface_height{0U};

    // GMEM is queried from the active KGSL device at runtime. Zero means the
    // kernel did not report a size; this profile never hardcodes 18 MiB.
    std::uint64_t gmem_gpu_base_address{0U};
    std::uint64_t gmem_size_bytes{0U};
    bool gmem_size_known{false};
};

// Returns a profile only for an explicitly recognized chip. The A840 static
// characteristics are transcribed from the public Freedreno device table;
// runtime GMEM values always come from this KGSL_DEVICE_INFO result.
[[nodiscard]] std::optional<AdrenoTargetProfile> identify_adreno_target(
    const KgslDeviceInfo& device_info) noexcept;

} // namespace rift::platform
