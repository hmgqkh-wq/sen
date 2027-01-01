#include "test_support.hpp"

#include "rift/spirv/lower_cfg.hpp"
#include "rift/spirv/memory_dependencies.hpp"

#include <cstdint>
#include <iostream>
#include <string_view>
#include <vector>

#include <spirv-tools/libspirv.hpp>

namespace {

constexpr std::string_view kMemoryDependencyModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main" %buffer
OpExecutionMode %main LocalSize 64 1 1
OpName %main "main"
OpName %read_pair "read_pair"
OpName %write_then_read "write_then_read"
OpName %write_disjoint "write_disjoint"
OpDecorate %buffer DescriptorSet 2
OpDecorate %buffer Binding 7
OpDecorate %block Block
OpMemberDecorate %block 0 Offset 16
OpDecorate %runtime_u32 ArrayStride 4
%void = OpTypeVoid
%u32 = OpTypeInt 32 0
%runtime_u32 = OpTypeRuntimeArray %u32
%block = OpTypeStruct %runtime_u32
%ptr_storage_block = OpTypePointer StorageBuffer %block
%ptr_storage_u32 = OpTypePointer StorageBuffer %u32
%void_fn = OpTypeFunction %void
%read_pair_fn = OpTypeFunction %u32 %u32 %u32
%disjoint_fn = OpTypeFunction %u32 %u32
%zero = OpConstant %u32 0
%one = OpConstant %u32 1
%scope_workgroup = OpConstant %u32 2
%semantics_release_uniform_memory = OpConstant %u32 68
%buffer = OpVariable %ptr_storage_block StorageBuffer
%main = OpFunction %void None %void_fn
%main_entry = OpLabel
OpReturn
OpFunctionEnd

; Two ordinary reads in one block have no read/read dependency.
%read_pair = OpFunction %u32 None %read_pair_fn
%index_a = OpFunctionParameter %u32
%index_b = OpFunctionParameter %u32
%read_pair_entry = OpLabel
%pointer_a = OpAccessChain %ptr_storage_u32 %buffer %zero %index_a
%value_a = OpLoad %u32 %pointer_a
%pointer_b = OpAccessChain %ptr_storage_u32 %buffer %zero %index_b
%value_b = OpLoad %u32 %pointer_b
%sum = OpIAdd %u32 %value_a %value_b
OpReturnValue %sum
OpFunctionEnd

; An aliasing store, memory barrier, and later load must remain ordered.
%write_then_read = OpFunction %u32 None %read_pair_fn
%write_index = OpFunctionParameter %u32
%payload = OpFunctionParameter %u32
%write_entry = OpLabel
%write_pointer = OpAccessChain %ptr_storage_u32 %buffer %zero %write_index
OpStore %write_pointer %payload
OpMemoryBarrier %scope_workgroup %semantics_release_uniform_memory
%read_pointer = OpAccessChain %ptr_storage_u32 %buffer %zero %write_index
%read_value = OpLoad %u32 %read_pointer
OpReturnValue %read_value
OpFunctionEnd

; Distinct constant array elements in the same descriptor are disjoint.
%write_disjoint = OpFunction %u32 None %disjoint_fn
%disjoint_payload = OpFunctionParameter %u32
%disjoint_entry = OpLabel
%element_zero = OpAccessChain %ptr_storage_u32 %buffer %zero %zero
OpStore %element_zero %disjoint_payload
%element_one = OpAccessChain %ptr_storage_u32 %buffer %zero %one
%other_value = OpLoad %u32 %element_one
OpReturnValue %other_value
OpFunctionEnd
)";

std::vector<std::uint32_t> assemble(const std::string_view source) {
    spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_4);
    std::vector<std::uint32_t> words;
    if (!tools.Assemble(source.data(), source.size(), &words)) return {};
    return words;
}

} // namespace

RIFT_TEST(test_spirv_memory_dependencies_allow_independent_reads) {
    const auto words = assemble(kMemoryDependencyModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "read_pair");
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.buffer_loads.size() == 2U);
    RIFT_CHECK(lowered.buffer_stores.empty());
    RIFT_CHECK(rift::spirv::verify_memory_effect_ssa(lowered).empty());

    const auto plan = rift::spirv::analyze_memory_dependencies(lowered);
    RIFT_CHECK(plan.valid);
    RIFT_CHECK(plan.block_local_only);
    RIFT_CHECK(plan.accesses.size() == 2U);
    RIFT_CHECK(plan.dependencies.empty());
    RIFT_CHECK(plan.accesses[0U].kind == rift::spirv::MemoryAccessKind::load);
    RIFT_CHECK(plan.accesses[1U].kind == rift::spirv::MemoryAccessKind::load);
}

RIFT_TEST(test_spirv_memory_dependencies_preserve_write_barrier_read_order) {
    const auto words = assemble(kMemoryDependencyModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "write_then_read");
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.buffer_stores.size() == 1U);
    RIFT_CHECK(lowered.memory_barriers.size() == 1U);
    RIFT_CHECK(lowered.buffer_loads.size() == 1U);

    const auto plan = rift::spirv::analyze_memory_dependencies(lowered);
    RIFT_CHECK(plan.valid);
    RIFT_CHECK(plan.accesses.size() == 3U);
    RIFT_CHECK(plan.dependencies.size() == 3U);
    RIFT_CHECK(plan.dependencies[0U].reason ==
               rift::spirv::MemoryDependencyReason::barrier_order);
    RIFT_CHECK(plan.dependencies[1U].reason ==
               rift::spirv::MemoryDependencyReason::read_after_write);
    RIFT_CHECK(plan.dependencies[2U].reason ==
               rift::spirv::MemoryDependencyReason::barrier_order);
}

RIFT_TEST(test_spirv_memory_dependencies_prove_disjoint_static_elements) {
    const auto words = assemble(kMemoryDependencyModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "write_disjoint");
    if (!lowered.success) {
        for (const auto& diagnostic : lowered.diagnostics)
            std::cerr << "disjoint-memory lowering: " << diagnostic.message << '\n';
    }
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.buffer_stores.size() == 1U);
    RIFT_CHECK(lowered.buffer_loads.size() == 1U);
    RIFT_CHECK(lowered.buffer_stores[0U].dynamic_index ==
               rift::ir::kInvalidValue);
    RIFT_CHECK(lowered.buffer_loads[0U].dynamic_index ==
               rift::ir::kInvalidValue);
    RIFT_CHECK(lowered.buffer_stores[0U].base_offset_bytes !=
               lowered.buffer_loads[0U].base_offset_bytes);

    const auto plan = rift::spirv::analyze_memory_dependencies(lowered);
    RIFT_CHECK(plan.valid);
    RIFT_CHECK(plan.accesses.size() == 2U);
    RIFT_CHECK(plan.dependencies.empty());
}

RIFT_TEST(test_spirv_memory_dependencies_fail_closed_on_analysis_budget) {
    const auto words = assemble(kMemoryDependencyModule);
    RIFT_CHECK(!words.empty());
    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "read_pair");
    RIFT_CHECK(lowered.success);

    rift::spirv::MemoryDependencyLimits limits;
    limits.max_hazard_comparisons = 0U;
    const auto plan =
        rift::spirv::analyze_memory_dependencies(lowered, limits);
    RIFT_CHECK(!plan.valid);
    RIFT_CHECK(!plan.diagnostics.empty());
    RIFT_CHECK(plan.dependencies.empty());
}

RIFT_TEST(test_spirv_memory_dependencies_discards_partial_edges_on_edge_limit) {
    const auto words = assemble(kMemoryDependencyModule);
    RIFT_CHECK(!words.empty());
    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "write_then_read");
    RIFT_CHECK(lowered.success);

    rift::spirv::MemoryDependencyLimits limits;
    limits.max_dependencies = 1U;
    const auto plan =
        rift::spirv::analyze_memory_dependencies(lowered, limits);
    RIFT_CHECK(!plan.valid);
    RIFT_CHECK(!plan.diagnostics.empty());
    RIFT_CHECK(plan.dependencies.empty());
}

RIFT_TEST(test_spirv_memory_dependencies_fail_closed_on_invalid_effect_ssa) {
    const auto words = assemble(kMemoryDependencyModule);
    RIFT_CHECK(!words.empty());

    auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "write_then_read");
    RIFT_CHECK(lowered.success);
    lowered.buffer_loads[0U].effect_in =
        rift::spirv::kInvalidMemoryEffectToken;

    const auto plan = rift::spirv::analyze_memory_dependencies(lowered);
    RIFT_CHECK(!plan.valid);
    RIFT_CHECK(!plan.diagnostics.empty());
}
