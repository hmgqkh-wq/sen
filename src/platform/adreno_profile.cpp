#include "rift/platform/adreno_profile.hpp"

namespace rift::platform {

std::optional<AdrenoTargetProfile> identify_adreno_target(
    const KgslDeviceInfo& device_info) noexcept {
    if (device_info.chip_id != kAdreno840ChipId) {
        return std::nullopt;
    }

    AdrenoTargetProfile profile;
    profile.chip_id = device_info.chip_id;
    profile.generation = AdrenoGeneration::a8xx_gen2;

    profile.ccu_count = 6U;
    profile.slice_count = 3U;
    profile.shared_memory_per_workgroup_bytes = 32U * 1024U;
    profile.wave_granularity = 2U;
    profile.register_size_vec4 = 128U;
    profile.supports_dual_wave_dispatch = true;
    profile.supports_double_threadsize = false;
    profile.has_salu_int_narrowing_quirk = true;

    profile.vsc_pipe_count = 32U;
    profile.tile_alignment_width = 96U;
    profile.tile_alignment_height = 32U;
    profile.max_surface_width = 16416U;
    profile.max_surface_height = 16384U;

    profile.gmem_gpu_base_address = device_info.gmem_gpu_baseaddr;
    profile.gmem_size_bytes = device_info.gmem_size_bytes;
    profile.gmem_size_known = device_info.gmem_size_bytes != 0U;
    return profile;
}

} // namespace rift::platform
