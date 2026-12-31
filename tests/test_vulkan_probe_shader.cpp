#include "test_support.hpp"

#include "rift/platform/vulkan_probe_shader.hpp"
#include "rift/spirv/module.hpp"

#include <cstdint>

RIFT_TEST(test_vulkan_probe_compute_shader_is_valid_vulkan_spirv) {
    const auto report =
        rift::spirv::validate_module(rift::platform::kVulkanProbeComputeShader);
    RIFT_CHECK(report.valid);
    RIFT_CHECK(rift::platform::kVulkanProbeExpectedValue == 0x0000a840U);
}
