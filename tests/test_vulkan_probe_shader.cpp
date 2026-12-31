#include "test_support.hpp"

#include "rift/platform/vulkan_probe_shader.hpp"
#include "rift/spirv/module.hpp"

#include <spirv-tools/libspirv.hpp>

#include <cstdint>

RIFT_TEST(test_vulkan_probe_compute_shader_is_valid_vulkan_spirv) {
    const auto report =
        rift::spirv::validate_module(rift::platform::kVulkanProbeComputeShader);
    RIFT_CHECK(report.valid);

    spvtools::SpirvTools vulkan11(SPV_ENV_VULKAN_1_1);
    RIFT_CHECK(vulkan11.Validate(
        rift::platform::kVulkanProbeComputeShader.data(),
        rift::platform::kVulkanProbeComputeShader.size()));
    RIFT_CHECK(rift::platform::kVulkanProbeComputeShader[1] == 0x00010300U);
    RIFT_CHECK(rift::platform::kVulkanProbeExpectedValue == 0x0000a840U);
}
