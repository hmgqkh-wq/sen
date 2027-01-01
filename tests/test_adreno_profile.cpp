#include "test_support.hpp"

#include "rift/platform/adreno_profile.hpp"

#include <cstdint>

RIFT_TEST(test_adreno840_profile_matches_chip_and_exposes_compute_topology) {
    rift::platform::KgslDeviceInfo device{};
    device.device_id = 1U;
    device.chip_id = rift::platform::kAdreno840ChipId;
    device.mmu_enabled = 1U;
    device.gmem_gpu_baseaddr = 0x80000000ULL;
    device.gmem_size_bytes = 18ULL * 1024ULL * 1024ULL;

    const auto profile = rift::platform::identify_adreno_target(device);
    RIFT_CHECK(profile.has_value());
    RIFT_CHECK(profile->chip_id == 0x44050A31U);
    RIFT_CHECK(profile->generation == rift::platform::AdrenoGeneration::a8xx_gen2);
    RIFT_CHECK(profile->ccu_count == 6U);
    RIFT_CHECK(profile->slice_count == 3U);
    RIFT_CHECK(profile->shared_memory_per_workgroup_bytes == 32768U);
    RIFT_CHECK(profile->wave_granularity == 2U);
    RIFT_CHECK(profile->register_size_vec4 == 128U);
    RIFT_CHECK(profile->supports_dual_wave_dispatch);
    RIFT_CHECK(!profile->supports_double_threadsize);
    RIFT_CHECK(profile->has_salu_int_narrowing_quirk);
    RIFT_CHECK(profile->vsc_pipe_count == 32U);
    RIFT_CHECK(profile->tile_alignment_width == 96U);
    RIFT_CHECK(profile->tile_alignment_height == 32U);
    RIFT_CHECK(profile->max_surface_width == 16416U);
    RIFT_CHECK(profile->max_surface_height == 16384U);
}

RIFT_TEST(test_adreno840_profile_uses_runtime_kgsl_gmem_not_a_hardcoded_capacity) {
    rift::platform::KgslDeviceInfo device{};
    device.chip_id = rift::platform::kAdreno840ChipId;
    device.gmem_gpu_baseaddr = 0x10000000ULL;
    device.gmem_size_bytes = 17ULL * 1024ULL * 1024ULL;

    const auto profile = rift::platform::identify_adreno_target(device);
    RIFT_CHECK(profile.has_value());
    RIFT_CHECK(profile->gmem_size_known);
    RIFT_CHECK(profile->gmem_gpu_base_address == 0x10000000ULL);
    RIFT_CHECK(profile->gmem_size_bytes == 17ULL * 1024ULL * 1024ULL);

    device.gmem_size_bytes = 0U;
    const auto unknown_gmem = rift::platform::identify_adreno_target(device);
    RIFT_CHECK(unknown_gmem.has_value());
    RIFT_CHECK(!unknown_gmem->gmem_size_known);
    RIFT_CHECK(unknown_gmem->gmem_size_bytes == 0U);
}

RIFT_TEST(test_adreno_target_profile_rejects_unknown_chip_ids) {
    rift::platform::KgslDeviceInfo device{};
    device.chip_id = 0x43050A31U;
    RIFT_CHECK(!rift::platform::identify_adreno_target(device).has_value());
}

