#include "test_support.hpp"
#include "rift/spirv/module.hpp"
#include <spirv-tools/libspirv.hpp>
#include <spirv/unified1/spirv.h>
#include <cstdint>
#include <cstdio>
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


constexpr std::string_view kDescriptorArrayReflection = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
OpDecorate %images DescriptorSet 2
OpDecorate %images Binding 5
%void = OpTypeVoid
%function = OpTypeFunction %void
%float = OpTypeFloat 32
%u32 = OpTypeInt 32 0
%three = OpConstant %u32 3
%image = OpTypeImage %float 2D 0 0 0 1 Unknown
%array = OpTypeArray %image %three
%ptr = OpTypePointer UniformConstant %array
%images = OpVariable %ptr UniformConstant
%main = OpFunction %void None %function
%label = OpLabel
OpReturn
OpFunctionEnd
)";

constexpr std::string_view kStorageBufferAndPushConstantReflection = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main" %data %push
OpExecutionMode %main LocalSize 1 1 1
OpDecorate %block Block
OpMemberDecorate %block 0 Offset 0
OpDecorate %data DescriptorSet 0
OpDecorate %data Binding 3
OpDecorate %data NonWritable
OpDecorate %push_block Block
OpMemberDecorate %push_block 0 Offset 0
%void = OpTypeVoid
%u32 = OpTypeInt 32 0
%block = OpTypeStruct %u32
%ptr_storage_block = OpTypePointer StorageBuffer %block
%data = OpVariable %ptr_storage_block StorageBuffer
%push_block = OpTypeStruct %u32
%ptr_push_block = OpTypePointer PushConstant %push_block
%push = OpVariable %ptr_push_block PushConstant
%function = OpTypeFunction %void
%main = OpFunction %void None %function
%label = OpLabel
OpReturn
OpFunctionEnd
)";

constexpr std::string_view kComputeShaderWithBuiltIns = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main" %global_id %local_id %workgroup_id
OpExecutionMode %main LocalSize 1 1 1
OpDecorate %global_id BuiltIn GlobalInvocationId
OpDecorate %local_id BuiltIn LocalInvocationId
OpDecorate %workgroup_id BuiltIn WorkgroupId
%void = OpTypeVoid
%function = OpTypeFunction %void
%u32 = OpTypeInt 32 0
%v3u32 = OpTypeVector %u32 3
%ptr_input_v3u32 = OpTypePointer Input %v3u32
%global_id = OpVariable %ptr_input_v3u32 Input
%local_id = OpVariable %ptr_input_v3u32 Input
%workgroup_id = OpVariable %ptr_input_v3u32 Input
%main = OpFunction %void None %function
%label = OpLabel
OpReturn
OpFunctionEnd
)";

constexpr std::string_view kVertexShaderWithBuiltInBlock = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint Vertex %main "main" %per_vertex
OpDecorate %per_vertex_struct Block
OpMemberDecorate %per_vertex_struct 0 BuiltIn Position
%void = OpTypeVoid
%function = OpTypeFunction %void
%float = OpTypeFloat 32
%v4float = OpTypeVector %float 4
%per_vertex_struct = OpTypeStruct %v4float
%ptr_output_per_vertex = OpTypePointer Output %per_vertex_struct
%per_vertex = OpVariable %ptr_output_per_vertex Output
%main = OpFunction %void None %function
%label = OpLabel
OpReturn
OpFunctionEnd
)";

void print_spirv_diagnostics(const rift::spirv::ModuleReport& report) {
    for (const auto& diagnostic : report.diagnostics) {
        std::fprintf(stderr, "SPIR-V diagnostic at %zu: %s\\n",
                     diagnostic.source_offset, diagnostic.message.c_str());
    }
}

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
 RIFT_CHECK(!entry.workgroup_size.uses_id_operands);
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


RIFT_TEST(test_spirv_rejects_excessive_id_bound_before_validator) {
 spvtools::SpirvTools assembler(SPV_ENV_VULKAN_1_4);
 std::vector<std::uint32_t> words;
 RIFT_CHECK(assembler.Assemble(kMinimalComputeShader.data(),
                               kMinimalComputeShader.size(), &words));
 RIFT_CHECK(words.size()>5U);

 constexpr std::uint32_t kLargeId=1'048'577U;
 words[3]=kLargeId+1U;
 bool changed=false;
 for(std::size_t offset=5U;offset<words.size();) {
  const std::uint32_t first=words[offset];
  const std::size_t count=static_cast<std::size_t>(first>>16U);
  const std::uint32_t opcode=first&0xffffU;
  if(opcode==19U) { // OpTypeVoid: result ID is the first operand.
   words[offset+1U]=kLargeId;
   changed=true;
   break;
  }
  if(count==0U||count>words.size()-offset) break;
  offset+=count;
 }
 RIFT_CHECK(changed);

 const auto report=rift::spirv::validate_module(words);
 RIFT_CHECK(!report.valid);
 RIFT_CHECK(!report.diagnostics.empty());
 RIFT_CHECK(report.diagnostics.front().message.find("safety limit")!=
            std::string::npos);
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

RIFT_TEST(test_spirv_reflects_storage_buffer_binding_and_push_constants) {
    spvtools::SpirvTools assembler(SPV_ENV_VULKAN_1_4);
    std::vector<std::uint32_t> binary;
    RIFT_CHECK(assembler.Assemble(
        kStorageBufferAndPushConstantReflection.data(),
        kStorageBufferAndPushConstantReflection.size(), &binary));
    const auto report = rift::spirv::validate_module(binary);
    RIFT_CHECK(report.valid);
    RIFT_CHECK(report.descriptor_bindings.size() == 1U);
    const auto& descriptor = report.descriptor_bindings.front();
    RIFT_CHECK(descriptor.descriptor_set == 0U);
    RIFT_CHECK(descriptor.binding == 3U);
    RIFT_CHECK(descriptor.kind == rift::spirv::DescriptorKind::storage_buffer);
    RIFT_CHECK(descriptor.array_rank == 0U);
    RIFT_CHECK(descriptor.descriptor_count == 1U);
    RIFT_CHECK(descriptor.readable);
    RIFT_CHECK(!descriptor.writable);
    RIFT_CHECK(report.push_constants.size() == 1U);
    RIFT_CHECK(report.push_constants.front().base_pointer_subgroup_uniform);
}

RIFT_TEST(test_spirv_reflects_descriptor_array_shape_and_image_kind) {
    spvtools::SpirvTools assembler(SPV_ENV_VULKAN_1_4);
    std::vector<std::uint32_t> binary;
    RIFT_CHECK(assembler.Assemble(
        kDescriptorArrayReflection.data(),
        kDescriptorArrayReflection.size(), &binary));
    const auto report = rift::spirv::validate_module(binary);
    RIFT_CHECK(report.valid);
    RIFT_CHECK(report.descriptor_bindings.size() == 1U);
    const auto& descriptor = report.descriptor_bindings.front();
    RIFT_CHECK(descriptor.descriptor_set == 2U);
    RIFT_CHECK(descriptor.binding == 5U);
    RIFT_CHECK(descriptor.kind == rift::spirv::DescriptorKind::sampled_image);
    RIFT_CHECK(descriptor.array_rank == 1U);
    RIFT_CHECK(descriptor.descriptor_count == 3U);
    RIFT_CHECK(!descriptor.runtime_sized);
}

RIFT_TEST(test_spirv_reflects_compute_builtin_uniformity) {
    spvtools::SpirvTools assembler(SPV_ENV_VULKAN_1_4);
    std::vector<std::uint32_t> binary;
    RIFT_CHECK(assembler.Assemble(
        kComputeShaderWithBuiltIns.data(),
        kComputeShaderWithBuiltIns.size(), &binary));
    const auto report = rift::spirv::validate_module(binary);
    if (!report.valid) print_spirv_diagnostics(report);
    RIFT_CHECK(report.valid);
    RIFT_CHECK(report.built_ins.size() == 3U);

    std::size_t divergent_count = 0U;
    std::size_t uniform_count = 0U;
    bool saw_global_id = false;
    bool saw_local_id = false;
    bool saw_workgroup_id = false;
    for (const auto& builtin : report.built_ins) {
        if (builtin.uniformity ==
            rift::spirv::BuiltInUniformity::subgroup_divergent) {
            ++divergent_count;
        }
        if (builtin.uniformity ==
            rift::spirv::BuiltInUniformity::subgroup_uniform) {
            ++uniform_count;
        }
        if (builtin.builtin_raw == SpvBuiltInGlobalInvocationId) {
            saw_global_id = true;
            RIFT_CHECK(builtin.member_index == rift::spirv::kNoBuiltInMember);
            RIFT_CHECK(builtin.uniformity ==
                       rift::spirv::BuiltInUniformity::subgroup_divergent);
        } else if (builtin.builtin_raw == SpvBuiltInLocalInvocationId) {
            saw_local_id = true;
            RIFT_CHECK(builtin.uniformity ==
                       rift::spirv::BuiltInUniformity::subgroup_divergent);
        } else if (builtin.builtin_raw == SpvBuiltInWorkgroupId) {
            saw_workgroup_id = true;
            RIFT_CHECK(builtin.uniformity ==
                       rift::spirv::BuiltInUniformity::subgroup_uniform);
        }
    }
    RIFT_CHECK(divergent_count == 2U);
    RIFT_CHECK(uniform_count == 1U);
    RIFT_CHECK(saw_global_id);
    RIFT_CHECK(saw_local_id);
    RIFT_CHECK(saw_workgroup_id);
}

RIFT_TEST(test_spirv_reflects_builtin_interface_block_member) {
    spvtools::SpirvTools assembler(SPV_ENV_VULKAN_1_4);
    std::vector<std::uint32_t> binary;
    RIFT_CHECK(assembler.Assemble(
        kVertexShaderWithBuiltInBlock.data(),
        kVertexShaderWithBuiltInBlock.size(), &binary));
    const auto report = rift::spirv::validate_module(binary);
    if (!report.valid) print_spirv_diagnostics(report);
    RIFT_CHECK(report.valid);
    RIFT_CHECK(report.built_ins.size() == 1U);
    const auto& builtin = report.built_ins.front();
    RIFT_CHECK(builtin.builtin_raw == SpvBuiltInPosition);
    RIFT_CHECK(builtin.member_index == 0U);
    RIFT_CHECK(builtin.storage_class == SpvStorageClassOutput);
    RIFT_CHECK(builtin.uniformity == rift::spirv::BuiltInUniformity::unknown);
}
