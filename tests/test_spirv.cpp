#include "test_support.hpp"
#include "rift/spirv/module.hpp"
#include <spirv-tools/libspirv.hpp>
#include <cstdint>
#include <string_view>
#include <vector>

namespace {
constexpr std::string_view kComputeShaderWithIdLocalSize = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionModeId %main LocalSizeId %one %two %three
%void = OpTypeVoid
%function = OpTypeFunction %void
%u32 = OpTypeInt 32 0
%one = OpConstant %u32 1
%two = OpConstant %u32 2
%three = OpConstant %u32 3
%main = OpFunction %void None %function
%label = OpLabel
OpReturn
OpFunctionEnd
)";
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
 RIFT_CHECK(report.entry_points.size()==1U);
 const auto& entry=report.entry_points.front();
 RIFT_CHECK(entry.execution_model==rift::spirv::ExecutionModel::GLCompute);
 RIFT_CHECK(entry.execution_model_raw==5U);
 RIFT_CHECK(entry.function_id>0U);
 RIFT_CHECK(entry.name=="main");
 RIFT_CHECK(entry.interface_ids.empty());
 RIFT_CHECK(entry.workgroup_size.present);
 RIFT_CHECK(!entry.workgroup_size.uses_specialization_ids);
 RIFT_CHECK(entry.workgroup_size.x==1U);
 RIFT_CHECK(entry.workgroup_size.y==1U);
 RIFT_CHECK(entry.workgroup_size.z==1U);
 RIFT_CHECK(report.capabilities.size()==1U);
 RIFT_CHECK(report.capabilities.front()==1U);
 RIFT_CHECK(report.diagnostics.empty());
}

RIFT_TEST(test_spirv_reflects_id_based_local_size_without_resolving_it) {
 spvtools::SpirvTools assembler(SPV_ENV_VULKAN_1_4);
 std::vector<std::uint32_t> binary;
 RIFT_CHECK(assembler.Assemble(kComputeShaderWithIdLocalSize.data(),
                               kComputeShaderWithIdLocalSize.size(), &binary));
 const auto report=rift::spirv::validate_module(binary);
 RIFT_CHECK(report.valid);
 RIFT_CHECK(report.entry_points.size()==1U);
 const auto& workgroup=report.entry_points.front().workgroup_size;
 RIFT_CHECK(workgroup.present);
 RIFT_CHECK(workgroup.uses_id_operands);
 RIFT_CHECK(workgroup.x_id>0U);
 RIFT_CHECK(workgroup.y_id>0U);
 RIFT_CHECK(workgroup.z_id>0U);
 RIFT_CHECK(workgroup.x==0U);
 RIFT_CHECK(workgroup.y==0U);
 RIFT_CHECK(workgroup.z==0U);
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
