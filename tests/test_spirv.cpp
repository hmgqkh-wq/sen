#include "test_support.hpp"
#include "rift/spirv/module.hpp"
#include <spirv-tools/libspirv.hpp>
#include <cstdint>
#include <string_view>
#include <vector>

namespace {
constexpr std::string_view kMinimalComputeShader = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
%void = OpTypeVoid
%function = OpTypeFunction %void
%main = OpFunction %void None %function
%label = OpLabel
OpReturn
OpFunctionEnd
)";
}

RIFT_TEST(test_spirv_validates_and_summarizes_minimal_compute_module) {
 spvtools::SpirvTools assembler(SPV_ENV_VULKAN_1_4);
 std::vector<std::uint32_t> binary;
 RIFT_CHECK(assembler.Assemble(kMinimalComputeShader.data(),
                               kMinimalComputeShader.size(), &binary));
 const auto report=rift::spirv::validate_module(binary);
 RIFT_CHECK(report.valid);
 RIFT_CHECK(report.version>=0x00010000U);
 RIFT_CHECK(report.id_bound>1U);
 RIFT_CHECK(report.instruction_count==10U);
 RIFT_CHECK(report.diagnostics.empty());
}

RIFT_TEST(test_spirv_rejects_empty_and_malformed_modules) {
 const std::vector<std::uint32_t> empty{};
 const auto empty_report=rift::spirv::validate_module(empty);
 RIFT_CHECK(!empty_report.valid);
 RIFT_CHECK(!empty_report.diagnostics.empty());
 const std::vector<std::uint32_t> bad_magic{0U,0x00010600U,0U,1U,0U};
 const auto malformed_report=rift::spirv::validate_module(bad_magic);
 RIFT_CHECK(!malformed_report.valid);
 RIFT_CHECK(!malformed_report.diagnostics.empty());
}
