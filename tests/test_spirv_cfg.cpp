#include "test_support.hpp"

#include "rift/ir/cfg.hpp"
#include "rift/ir/cfg_passes.hpp"
#include "rift/ir/uniformity.hpp"
#include "rift/spirv/lower_cfg.hpp"
#include "rift/spirv/emit_cfg.hpp"
#include "rift/spirv/compile_cfg.hpp"

#include <algorithm>

#include <cstdint>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <spirv-tools/libspirv.hpp>

namespace {

constexpr std::string_view kDiamondModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
OpName %main "main"
OpName %choose "choose"
%void = OpTypeVoid
%u32 = OpTypeInt 32 0
%bool = OpTypeBool
%void_fn = OpTypeFunction %void
%choose_fn = OpTypeFunction %u32 %bool %u32 %u32
%main = OpFunction %void None %void_fn
%main_entry = OpLabel
OpReturn
OpFunctionEnd
%choose = OpFunction %u32 None %choose_fn
%condition = OpFunctionParameter %bool
%left_value = OpFunctionParameter %u32
%right_value = OpFunctionParameter %u32
%entry = OpLabel
OpSelectionMerge %merge None
OpBranchConditional %condition %left %right
%left = OpLabel
%dead_left = OpIAdd %u32 %left_value %left_value
OpBranch %merge
%right = OpLabel
%dead_right = OpIMul %u32 %right_value %right_value
OpBranch %merge
%merge = OpLabel
%result = OpPhi %u32 %left_value %left %right_value %right
OpReturnValue %result
OpFunctionEnd
)";

constexpr std::string_view kLoopModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
OpName %main "main"
OpName %loop "loop"
%void = OpTypeVoid
%u32 = OpTypeInt 32 0
%bool = OpTypeBool
%void_fn = OpTypeFunction %void
%loop_fn = OpTypeFunction %u32 %u32 %u32
%one = OpConstant %u32 1
%main = OpFunction %void None %void_fn
%main_entry = OpLabel
OpReturn
OpFunctionEnd
%loop = OpFunction %u32 None %loop_fn
%initial = OpFunctionParameter %u32
%limit = OpFunctionParameter %u32
%entry = OpLabel
OpBranch %header
%header = OpLabel
%value = OpPhi %u32 %initial %entry %next %continue
%condition = OpULessThan %bool %value %limit
OpLoopMerge %merge %continue None
OpBranchConditional %condition %continue %merge
%continue = OpLabel
%dead_loop = OpIMul %u32 %value %one
%next = OpIAdd %u32 %value %one
OpBranch %header
%merge = OpLabel
OpReturnValue %value
OpFunctionEnd
)";

constexpr std::string_view kUnsupportedModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
OpName %main "main"
OpName %copy_function "copy_function"
%void = OpTypeVoid
%u32 = OpTypeInt 32 0
%void_fn = OpTypeFunction %void
%copy_fn = OpTypeFunction %u32 %u32
%main = OpFunction %void None %void_fn
%main_entry = OpLabel
OpReturn
OpFunctionEnd
%copy_function = OpFunction %u32 None %copy_fn
%value = OpFunctionParameter %u32
%copy_entry = OpLabel
%copy = OpCopyObject %u32 %value
OpReturnValue %copy
OpFunctionEnd
)";

std::uint32_t execute_scalar_cfg(
    const rift::ir::GraphFunction& function,
    const std::vector<std::uint32_t>& arguments,
    const std::size_t max_steps = 4096U) {
    using rift::ir::Opcode;
    using rift::ir::TerminatorKind;
    using rift::ir::ValueId;

    std::unordered_map<ValueId, std::uint32_t> values;
    const auto get = [&values](const ValueId id) -> std::uint32_t {
        const auto found = values.find(id);
        if (found == values.end()) {
            throw std::runtime_error("CFG evaluator observed an undefined value");
        }
        return found->second;
    };
    const auto block_index = [&function](const rift::ir::BlockId id) {
        for (std::size_t index = 0U; index < function.blocks.size(); ++index) {
            if (function.blocks[index].id == id) {
                return index;
            }
        }
        throw std::runtime_error("CFG evaluator observed an unknown block");
    };

    std::size_t current_index = 0U;
    rift::ir::BlockId predecessor = rift::ir::kInvalidBlock;
    for (std::size_t step = 0U; step < max_steps; ++step) {
        const rift::ir::BasicBlock& block = function.blocks.at(current_index);

        std::vector<std::pair<ValueId, std::uint32_t>> phi_results;
        phi_results.reserve(block.phis.size());
        for (const rift::ir::PhiNode& phi : block.phis) {
            const auto incoming = std::find_if(
                phi.incoming.begin(), phi.incoming.end(),
                [predecessor](const rift::ir::PhiIncoming& item) {
                    return item.predecessor == predecessor;
                });
            if (incoming == phi.incoming.end()) {
                throw std::runtime_error("CFG evaluator found no phi input for edge");
            }
            phi_results.emplace_back(phi.result, get(incoming->value));
        }
        for (const auto& [id, value] : phi_results) {
            values.insert_or_assign(id, value);
        }

        for (const rift::ir::Instruction& instruction : block.instructions) {
            const auto a = [&]() { return get(instruction.src0); };
            const auto b = [&]() { return get(instruction.src1); };
            std::uint32_t value = 0U;
            switch (instruction.opcode) {
            case Opcode::parameter_u32:
            case Opcode::parameter_bool:
                value = arguments.at(instruction.immediate);
                break;
            case Opcode::constant_u32:
            case Opcode::constant_bool:
                value = instruction.immediate;
                break;
            case Opcode::add_u32: value = a() + b(); break;
            case Opcode::subtract_u32: value = a() - b(); break;
            case Opcode::multiply_u32: value = a() * b(); break;
            case Opcode::xor_u32: value = a() ^ b(); break;
            case Opcode::and_u32: value = a() & b(); break;
            case Opcode::or_u32: value = a() | b(); break;
            case Opcode::dot_u8x4_unsigned:
            case Opcode::dot_u8x4_unsigned_scalar: {
                const std::uint32_t lhs = a();
                const std::uint32_t rhs = b();
                value = (lhs & 0xffU) * (rhs & 0xffU) +
                        ((lhs >> 8U) & 0xffU) * ((rhs >> 8U) & 0xffU) +
                        ((lhs >> 16U) & 0xffU) * ((rhs >> 16U) & 0xffU) +
                        ((lhs >> 24U) & 0xffU) * ((rhs >> 24U) & 0xffU);
                break;
            }
            case Opcode::equal_u32: value = a() == b() ? 1U : 0U; break;
            case Opcode::unsigned_less_than_u32:
                value = a() < b() ? 1U : 0U;
                break;
            case Opcode::logical_not: value = a() == 0U ? 1U : 0U; break;
            case Opcode::logical_and: value = (a() != 0U && b() != 0U) ? 1U : 0U; break;
            case Opcode::logical_or: value = (a() != 0U || b() != 0U) ? 1U : 0U; break;
            case Opcode::select_u32:
                value = a() != 0U ? b() : get(instruction.src2);
                break;
            case Opcode::parameter_f32:
            case Opcode::constant_f32:
            case Opcode::add_f32:
            case Opcode::subtract_f32:
            case Opcode::multiply_f32:
            case Opcode::negate_f32:
                throw std::runtime_error("f32 is outside this integer CFG evaluator");
            }
            values.insert_or_assign(instruction.result, value);
        }

        const rift::ir::Terminator& terminator = block.terminator;
        switch (terminator.kind) {
        case TerminatorKind::branch:
            predecessor = block.id;
            current_index = block_index(terminator.target);
            break;
        case TerminatorKind::conditional_branch:
            predecessor = block.id;
            current_index = block_index(
                get(terminator.condition) != 0U
                    ? terminator.true_target : terminator.false_target);
            break;
        case TerminatorKind::switch_branch: {
            const std::uint32_t selector = get(terminator.selector);
            rift::ir::BlockId target = terminator.target;
            for (const rift::ir::SwitchCase& switch_case :
                 terminator.switch_cases) {
                if (switch_case.literal == selector) {
                    target = switch_case.target;
                    break;
                }
            }
            predecessor = block.id;
            current_index = block_index(target);
            break;
        }
        case TerminatorKind::return_value:
            return get(terminator.return_value);
        case TerminatorKind::return_void:
        case TerminatorKind::unreachable:
            throw std::runtime_error("CFG did not return a scalar value");
        }
    }
    throw std::runtime_error("CFG evaluator exceeded its step budget");
}

constexpr std::string_view kSwitchSharedTargetModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
OpName %main "main"
OpName %switch_shared "switch_shared"
%void = OpTypeVoid
%u32 = OpTypeInt 32 0
%void_fn = OpTypeFunction %void
%switch_fn = OpTypeFunction %u32 %u32
%eleven = OpConstant %u32 11
%thirty_three = OpConstant %u32 33
%main = OpFunction %void None %void_fn
%main_entry = OpLabel
OpReturn
OpFunctionEnd
%switch_shared = OpFunction %u32 None %switch_fn
%selector = OpFunctionParameter %u32
%entry = OpLabel
OpSelectionMerge %merge None
OpSwitch %selector %default 1 %case 2 %case
%case = OpLabel
OpBranch %merge
%default = OpLabel
OpBranch %merge
%merge = OpLabel
%result = OpPhi %u32 %eleven %case %thirty_three %default
OpReturnValue %result
OpFunctionEnd
)";

constexpr std::string_view kSwitchModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
OpName %main "main"
OpName %switch_calc "switch_calc"
%void = OpTypeVoid
%u32 = OpTypeInt 32 0
%void_fn = OpTypeFunction %void
%switch_fn = OpTypeFunction %u32 %u32
%eleven = OpConstant %u32 11
%twenty_two = OpConstant %u32 22
%thirty_three = OpConstant %u32 33
%main = OpFunction %void None %void_fn
%main_entry = OpLabel
OpReturn
OpFunctionEnd
%switch_calc = OpFunction %u32 None %switch_fn
%selector = OpFunctionParameter %u32
%entry = OpLabel
OpSelectionMerge %merge None
OpSwitch %selector %default 1 %case_one 2 %case_two
%case_one = OpLabel
OpBranch %merge
%case_two = OpLabel
OpBranch %merge
%default = OpLabel
OpBranch %merge
%merge = OpLabel
%result = OpPhi %u32 %eleven %case_one %twenty_two %case_two %thirty_three %default
OpReturnValue %result
OpFunctionEnd
)";

constexpr std::string_view kStorageBufferLoadModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main" %buffer %workgroup_id %global_id
OpExecutionMode %main LocalSize 64 1 1
OpName %main "main"
OpName %load_element "load_element"
OpName %load_element_divergent "load_element_divergent"
OpName %load_element_unknown "load_element_unknown"
OpName %modify_element "modify_element"
OpName %store_diamond "store_diamond"
OpDecorate %buffer DescriptorSet 2
OpDecorate %buffer Binding 7
OpDecorate %workgroup_id BuiltIn WorkgroupId
OpDecorate %global_id BuiltIn GlobalInvocationId
OpDecorate %block Block
OpMemberDecorate %block 0 Offset 16
OpDecorate %runtime_u32 ArrayStride 4
%void = OpTypeVoid
%bool = OpTypeBool
%u32 = OpTypeInt 32 0
%v3u32 = OpTypeVector %u32 3
%ptr_input_v3u32 = OpTypePointer Input %v3u32
%ptr_input_u32 = OpTypePointer Input %u32
%runtime_u32 = OpTypeRuntimeArray %u32
%block = OpTypeStruct %runtime_u32
%ptr_storage_block = OpTypePointer StorageBuffer %block
%ptr_storage_u32 = OpTypePointer StorageBuffer %u32
%void_fn = OpTypeFunction %void
%load_fn = OpTypeFunction %u32
%load_param_fn = OpTypeFunction %u32 %u32
%store_diamond_fn = OpTypeFunction %void %bool %u32
%zero = OpConstant %u32 0
%scope_workgroup = OpConstant %u32 2
%semantics_release_uniform_memory = OpConstant %u32 68
%buffer = OpVariable %ptr_storage_block StorageBuffer
%workgroup_id = OpVariable %ptr_input_v3u32 Input
%global_id = OpVariable %ptr_input_v3u32 Input
%main = OpFunction %void None %void_fn
%main_entry = OpLabel
OpReturn
OpFunctionEnd

; A workgroup-uniform index must yield a uniform address, not a uniform load value.
%load_element = OpFunction %u32 None %load_fn
%entry = OpLabel
%workgroup_x_ptr = OpAccessChain %ptr_input_u32 %workgroup_id %zero
%index = OpLoad %u32 %workgroup_x_ptr
%element_ptr = OpAccessChain %ptr_storage_u32 %buffer %zero %index
%element = OpLoad %u32 %element_ptr
OpReturnValue %element
OpFunctionEnd

; A per-invocation index makes the address divergent.
%load_element_divergent = OpFunction %u32 None %load_fn
%div_entry = OpLabel
%global_x_ptr = OpAccessChain %ptr_input_u32 %global_id %zero
%div_index = OpLoad %u32 %global_x_ptr
%div_element_ptr = OpAccessChain %ptr_storage_u32 %buffer %zero %div_index
%div_element = OpLoad %u32 %div_element_ptr
OpReturnValue %div_element
OpFunctionEnd

; An ordinary function parameter carries no uniformity proof.
%load_element_unknown = OpFunction %u32 None %load_param_fn
%external_index = OpFunctionParameter %u32
%unknown_entry = OpLabel
%unknown_element_ptr = OpAccessChain %ptr_storage_u32 %buffer %zero %external_index
%unknown_element = OpLoad %u32 %unknown_element_ptr
OpReturnValue %unknown_element
OpFunctionEnd

; A write and a later read must be connected by one effect-token chain.
%modify_element = OpFunction %u32 None %load_param_fn
%payload = OpFunctionParameter %u32
%modify_entry = OpLabel
%modify_index_ptr = OpAccessChain %ptr_input_u32 %workgroup_id %zero
%modify_index = OpLoad %u32 %modify_index_ptr
%modify_pointer = OpAccessChain %ptr_storage_u32 %buffer %zero %modify_index
OpStore %modify_pointer %payload
OpMemoryBarrier %scope_workgroup %semantics_release_uniform_memory
%modified_value = OpLoad %u32 %modify_pointer
OpReturnValue %modified_value
OpFunctionEnd

; The join's memory-effect phi must merge both mutually exclusive store paths.
%store_diamond = OpFunction %void None %store_diamond_fn
%condition = OpFunctionParameter %bool
%diamond_payload = OpFunctionParameter %u32
%diamond_entry = OpLabel
OpSelectionMerge %diamond_merge None
OpBranchConditional %condition %store_left %store_right
%store_left = OpLabel
%left_pointer = OpAccessChain %ptr_storage_u32 %buffer %zero %zero
OpStore %left_pointer %diamond_payload
OpBranch %diamond_merge
%store_right = OpLabel
%right_pointer = OpAccessChain %ptr_storage_u32 %buffer %zero %zero
OpStore %right_pointer %diamond_payload
OpBranch %diamond_merge
%diamond_merge = OpLabel
OpReturn
OpFunctionEnd
)";

constexpr std::string_view kMemoryBarrierModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %barrier_main "main"
OpExecutionMode %barrier_main LocalSize 64 1 1
OpName %barrier_main "barrier_main"
%void = OpTypeVoid
%u32 = OpTypeInt 32 0
%void_fn = OpTypeFunction %void
%scope_workgroup = OpConstant %u32 2
%semantics_release_workgroup = OpConstant %u32 260
%semantics_acquire_release_workgroup = OpConstant %u32 264
%barrier_main = OpFunction %void None %void_fn
%entry = OpLabel
OpMemoryBarrier %scope_workgroup %semantics_release_workgroup
OpControlBarrier %scope_workgroup %scope_workgroup %semantics_acquire_release_workgroup
OpReturn
OpFunctionEnd
)";

constexpr std::string_view kUniformBufferLoadModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main" %ubo
OpExecutionMode %main LocalSize 64 1 1
OpName %main "main"
OpName %read_ubo "read_ubo"
OpDecorate %ubo DescriptorSet 3
OpDecorate %ubo Binding 9
OpDecorate %ubo_block Block
OpMemberDecorate %ubo_block 0 Offset 32
OpMemberDecorate %ubo_block 0 NonWritable
%void = OpTypeVoid
%u32 = OpTypeInt 32 0
%ubo_block = OpTypeStruct %u32
%ptr_uniform_block = OpTypePointer Uniform %ubo_block
%ptr_uniform_u32 = OpTypePointer Uniform %u32
%void_fn = OpTypeFunction %void
%read_fn = OpTypeFunction %u32
%zero = OpConstant %u32 0
%ubo = OpVariable %ptr_uniform_block Uniform
%main = OpFunction %void None %void_fn
%main_entry = OpLabel
OpReturn
OpFunctionEnd
%read_ubo = OpFunction %u32 None %read_fn
%entry = OpLabel
%member_ptr = OpAccessChain %ptr_uniform_u32 %ubo %zero
%value = OpLoad %u32 %member_ptr
OpReturnValue %value
OpFunctionEnd
)";

constexpr std::string_view kF32Module = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
OpName %main "main"
OpName %float_calc "float_calc"
%void = OpTypeVoid
%float = OpTypeFloat 32
%void_fn = OpTypeFunction %void
%float_fn = OpTypeFunction %float %float
%one = OpConstant %float 1.0
%main = OpFunction %void None %void_fn
%main_entry = OpLabel
OpReturn
OpFunctionEnd
%float_calc = OpFunction %float None %float_fn
%a = OpFunctionParameter %float
%float_entry = OpLabel
%sum = OpFAdd %float %a %one
%negated = OpFNegate %float %sum
OpReturnValue %negated
OpFunctionEnd
)";

constexpr std::string_view kBuiltinInputModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main" %global_id %workgroup_id
OpExecutionMode %main LocalSize 64 1 1
OpName %main "main"
OpName %read_ids "read_ids"
OpDecorate %global_id BuiltIn GlobalInvocationId
OpDecorate %workgroup_id BuiltIn WorkgroupId
%void = OpTypeVoid
%u32 = OpTypeInt 32 0
%v3u32 = OpTypeVector %u32 3
%ptr_input_v3u32 = OpTypePointer Input %v3u32
%ptr_input_u32 = OpTypePointer Input %u32
%void_fn = OpTypeFunction %void
%read_ids_fn = OpTypeFunction %u32
%zero = OpConstant %u32 0
%global_id = OpVariable %ptr_input_v3u32 Input
%workgroup_id = OpVariable %ptr_input_v3u32 Input
%main = OpFunction %void None %void_fn
%main_entry = OpLabel
OpReturn
OpFunctionEnd
%read_ids = OpFunction %u32 None %read_ids_fn
%entry = OpLabel
%global_x_pointer = OpAccessChain %ptr_input_u32 %global_id %zero
%global_x = OpLoad %u32 %global_x_pointer
%workgroup_x_pointer = OpAccessChain %ptr_input_u32 %workgroup_id %zero
%workgroup_x = OpLoad %u32 %workgroup_x_pointer
%sum = OpIAdd %u32 %global_x %workgroup_x
OpReturnValue %sum
OpFunctionEnd
)";

std::vector<std::uint32_t> assemble(const std::string_view source) {
    spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_4);
    std::vector<std::uint32_t> words;
    if (!tools.Assemble(source.data(), source.size(), &words)) {
        return {};
    }
    return words;
}

} // namespace

RIFT_TEST(test_spirv_cfg_lowers_diamond_and_typed_phi) {
    const std::vector<std::uint32_t> words = assemble(kDiamondModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "choose");
    if (!lowered.success) {
        for (const auto& diagnostic : lowered.diagnostics) {
            std::cerr << "diamond CFG lowering diagnostic: "
                      << diagnostic.message << '\n';
        }
    }
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.diagnostics.empty());
    RIFT_CHECK(lowered.function.blocks.size() == 4U);
    RIFT_CHECK(lowered.function.parameters.size() == 3U);
    RIFT_CHECK(lowered.function.blocks[0].terminator.kind ==
               rift::ir::TerminatorKind::conditional_branch);
    RIFT_CHECK(lowered.function.blocks[3].phis.size() == 1U);
    RIFT_CHECK(lowered.function.blocks[3].phis[0].incoming.size() == 2U);
    RIFT_CHECK(rift::ir::verify_cfg(lowered.function).empty());
    RIFT_CHECK(execute_scalar_cfg(lowered.function, {1U, 123U, 456U}) == 123U);
    RIFT_CHECK(execute_scalar_cfg(lowered.function, {0U, 123U, 456U}) == 456U);

    rift::ir::GraphFunction optimized = lowered.function;
    rift::ir::CfgOptimizationStats stats;
    std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize_cfg(optimized, stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(stats.instructions_removed == 2U);
    RIFT_CHECK(stats.phis_removed == 0U);
    RIFT_CHECK(stats.instructions_folded == 0U);
    RIFT_CHECK(execute_scalar_cfg(optimized, {1U, 123U, 456U}) == 123U);
    RIFT_CHECK(execute_scalar_cfg(optimized, {0U, 123U, 456U}) == 456U);

    const auto emitted = rift::spirv::emit_cfg_module(optimized);
    RIFT_CHECK(emitted.success);
    RIFT_CHECK(!emitted.words.empty());
    const auto round_trip =
        rift::spirv::lower_scalar_cfg_function(emitted.words, "choose");
    RIFT_CHECK(round_trip.success);
    RIFT_CHECK(rift::ir::verify_cfg(round_trip.function).empty());
    RIFT_CHECK(execute_scalar_cfg(round_trip.function, {1U, 123U, 456U}) == 123U);
    RIFT_CHECK(execute_scalar_cfg(round_trip.function, {0U, 123U, 456U}) == 456U);

    const auto main = rift::spirv::lower_scalar_cfg_function(words, "main");
    RIFT_CHECK(main.success);
    RIFT_CHECK(main.function.returns_void);
    RIFT_CHECK(main.function.blocks.size() == 1U);
}

RIFT_TEST(test_spirv_cfg_lowers_loop_carried_phi_and_merges) {
    const std::vector<std::uint32_t> words = assemble(kLoopModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "loop");
    if (!lowered.success) {
        for (const auto& diagnostic : lowered.diagnostics) {
            std::cerr << "loop CFG lowering diagnostic: "
                      << diagnostic.message << '\n';
        }
    }
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.diagnostics.empty());
    RIFT_CHECK(lowered.function.blocks.size() == 4U);
    RIFT_CHECK(lowered.function.blocks[1].phis.size() == 1U);
    RIFT_CHECK(lowered.function.blocks[1].merge_block != rift::ir::kInvalidBlock);
    RIFT_CHECK(lowered.function.blocks[1].continue_block != rift::ir::kInvalidBlock);
    RIFT_CHECK(rift::ir::verify_cfg(lowered.function).empty());
    RIFT_CHECK(execute_scalar_cfg(lowered.function, {0U, 0U}) == 0U);
    RIFT_CHECK(execute_scalar_cfg(lowered.function, {2U, 7U}) == 7U);
    RIFT_CHECK(execute_scalar_cfg(lowered.function, {13U, 7U}) == 13U);

    rift::ir::GraphFunction optimized = lowered.function;
    rift::ir::CfgOptimizationStats stats;
    std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize_cfg(optimized, stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(stats.instructions_removed == 1U);
    RIFT_CHECK(stats.phis_removed == 0U);
    RIFT_CHECK(stats.instructions_folded == 0U);
    RIFT_CHECK(execute_scalar_cfg(optimized, {0U, 0U}) == 0U);
    RIFT_CHECK(execute_scalar_cfg(optimized, {2U, 7U}) == 7U);
    RIFT_CHECK(execute_scalar_cfg(optimized, {13U, 7U}) == 13U);

    const auto emitted = rift::spirv::emit_cfg_module(optimized);
    RIFT_CHECK(emitted.success);
    RIFT_CHECK(!emitted.words.empty());
    const auto round_trip =
        rift::spirv::lower_scalar_cfg_function(emitted.words, "loop");
    RIFT_CHECK(round_trip.success);
    RIFT_CHECK(rift::ir::verify_cfg(round_trip.function).empty());
    RIFT_CHECK(execute_scalar_cfg(round_trip.function, {0U, 0U}) == 0U);
    RIFT_CHECK(execute_scalar_cfg(round_trip.function, {2U, 7U}) == 7U);
    RIFT_CHECK(execute_scalar_cfg(round_trip.function, {13U, 7U}) == 13U);
}

RIFT_TEST(test_spirv_cfg_rejects_unsupported_opcode_without_partial_graph) {
    const std::vector<std::uint32_t> words = assemble(kUnsupportedModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "copy_function");
    RIFT_CHECK(!lowered.success);
    RIFT_CHECK(!lowered.diagnostics.empty());
    RIFT_CHECK(lowered.function.blocks.empty());
}

RIFT_TEST(test_spirv_cfg_emission_rejects_invalid_graph) {
    const std::vector<std::uint32_t> words = assemble(kDiamondModule);
    RIFT_CHECK(!words.empty());
    auto lowered = rift::spirv::lower_scalar_cfg_function(words, "choose");
    RIFT_CHECK(lowered.success);

    lowered.function.blocks[0].terminator.true_target = 0xfffffff0U;
    const auto emitted = rift::spirv::emit_cfg_module(lowered.function);
    RIFT_CHECK(!emitted.success);
    RIFT_CHECK(emitted.words.empty());
    RIFT_CHECK(!emitted.diagnostics.empty());
}

RIFT_TEST(test_spirv_cfg_switch_distinct_literals_share_one_phi_predecessor) {
    const std::vector<std::uint32_t> words = assemble(kSwitchSharedTargetModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "switch_shared");
    if (!lowered.success) {
        for (const auto& diagnostic : lowered.diagnostics) {
            std::cerr << "shared-target switch diagnostic: "
                      << diagnostic.message << '\n';
        }
    }
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.function.blocks.size() == 4U);
    RIFT_CHECK(lowered.function.blocks[0].terminator.kind ==
               rift::ir::TerminatorKind::switch_branch);
    RIFT_CHECK(lowered.function.blocks[0].terminator.switch_cases.size() == 2U);
    RIFT_CHECK(lowered.function.blocks[0].terminator.switch_cases[0].target ==
               lowered.function.blocks[0].terminator.switch_cases[1].target);
    RIFT_CHECK(lowered.function.blocks[3].phis.size() == 1U);
    RIFT_CHECK(lowered.function.blocks[3].phis[0].incoming.size() == 2U);
    RIFT_CHECK(rift::ir::verify_cfg(lowered.function).empty());
    RIFT_CHECK(execute_scalar_cfg(lowered.function, {1U}) == 11U);
    RIFT_CHECK(execute_scalar_cfg(lowered.function, {2U}) == 11U);
    RIFT_CHECK(execute_scalar_cfg(lowered.function, {9U}) == 33U);

    auto optimized = lowered.function;
    rift::ir::CfgOptimizationStats stats;
    std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize_cfg(optimized, stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(execute_scalar_cfg(optimized, {1U}) == 11U);
    RIFT_CHECK(execute_scalar_cfg(optimized, {2U}) == 11U);
    RIFT_CHECK(execute_scalar_cfg(optimized, {9U}) == 33U);

    const auto emitted = rift::spirv::emit_cfg_module(optimized);
    RIFT_CHECK(emitted.success);
    const auto round_trip =
        rift::spirv::lower_scalar_cfg_function(emitted.words, "switch_shared");
    RIFT_CHECK(round_trip.success);
    RIFT_CHECK(rift::ir::verify_cfg(round_trip.function).empty());
    RIFT_CHECK(execute_scalar_cfg(round_trip.function, {1U}) == 11U);
    RIFT_CHECK(execute_scalar_cfg(round_trip.function, {2U}) == 11U);
    RIFT_CHECK(execute_scalar_cfg(round_trip.function, {9U}) == 33U);
}

RIFT_TEST(test_spirv_cfg_compile_pipeline_validates_and_round_trips_switch) {
    const std::vector<std::uint32_t> words = assemble(kSwitchSharedTargetModule);
    RIFT_CHECK(!words.empty());

    const auto compiled =
        rift::spirv::compile_scalar_cfg_module(words, "switch_shared");
    if (!compiled.success) {
        for (const auto& diagnostic : compiled.diagnostics) {
            std::cerr << "CFG compile pipeline diagnostic: "
                      << diagnostic << '\n';
        }
    }
    RIFT_CHECK(compiled.success);
    RIFT_CHECK(compiled.diagnostics.empty());
    RIFT_CHECK(!compiled.words.empty());
    RIFT_CHECK(compiled.stats.input_blocks == 4U);
    RIFT_CHECK(compiled.stats.optimized_blocks == 4U);
    RIFT_CHECK(compiled.stats.input_phis == 1U);
    RIFT_CHECK(compiled.stats.optimized_phis == 1U);
    RIFT_CHECK(compiled.stats.emitted_words == compiled.words.size());

    const auto round_trip =
        rift::spirv::lower_scalar_cfg_function(compiled.words, "switch_shared");
    RIFT_CHECK(round_trip.success);
    RIFT_CHECK(rift::ir::verify_cfg(round_trip.function).empty());
    RIFT_CHECK(execute_scalar_cfg(round_trip.function, {1U}) == 11U);
    RIFT_CHECK(execute_scalar_cfg(round_trip.function, {2U}) == 11U);
    RIFT_CHECK(execute_scalar_cfg(round_trip.function, {9U}) == 33U);
}

RIFT_TEST(test_spirv_cfg_compile_pipeline_fails_atomically_for_unknown_function) {
    const std::vector<std::uint32_t> words = assemble(kSwitchModule);
    RIFT_CHECK(!words.empty());

    const auto compiled =
        rift::spirv::compile_scalar_cfg_module(words, "missing_function");
    RIFT_CHECK(!compiled.success);
    RIFT_CHECK(compiled.words.empty());
    RIFT_CHECK(!compiled.diagnostics.empty());
}

RIFT_TEST(test_spirv_cfg_lowers_switch_phi_and_round_trips_emitter) {
    const std::vector<std::uint32_t> words = assemble(kSwitchModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "switch_calc");
    if (!lowered.success) {
        for (const auto& diagnostic : lowered.diagnostics) {
            std::cerr << "switch CFG lowering diagnostic: "
                      << diagnostic.message << '\n';
        }
    }
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.function.blocks.size() == 5U);
    RIFT_CHECK(lowered.function.blocks[0].terminator.kind ==
               rift::ir::TerminatorKind::switch_branch);
    RIFT_CHECK(lowered.function.blocks[0].terminator.switch_cases.size() == 2U);
    RIFT_CHECK(lowered.function.blocks[4].phis.size() == 1U);
    RIFT_CHECK(lowered.function.blocks[4].phis[0].incoming.size() == 3U);
    RIFT_CHECK(rift::ir::verify_cfg(lowered.function).empty());
    RIFT_CHECK(execute_scalar_cfg(lowered.function, {1U}) == 11U);
    RIFT_CHECK(execute_scalar_cfg(lowered.function, {2U}) == 22U);
    RIFT_CHECK(execute_scalar_cfg(lowered.function, {9U}) == 33U);

    auto optimized = lowered.function;
    rift::ir::CfgOptimizationStats stats;
    std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize_cfg(optimized, stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(stats.instructions_folded == 0U);
    RIFT_CHECK(execute_scalar_cfg(optimized, {1U}) == 11U);
    RIFT_CHECK(execute_scalar_cfg(optimized, {2U}) == 22U);
    RIFT_CHECK(execute_scalar_cfg(optimized, {9U}) == 33U);

    const auto emitted = rift::spirv::emit_cfg_module(optimized);
    RIFT_CHECK(emitted.success);
    RIFT_CHECK(!emitted.words.empty());
    const auto round_trip =
        rift::spirv::lower_scalar_cfg_function(emitted.words, "switch_calc");
    RIFT_CHECK(round_trip.success);
    RIFT_CHECK(rift::ir::verify_cfg(round_trip.function).empty());
    RIFT_CHECK(execute_scalar_cfg(round_trip.function, {1U}) == 11U);
    RIFT_CHECK(execute_scalar_cfg(round_trip.function, {2U}) == 22U);
    RIFT_CHECK(execute_scalar_cfg(round_trip.function, {9U}) == 33U);
}

RIFT_TEST(test_spirv_cfg_f32_round_trips_without_rewriting_float_ops) {
    const std::vector<std::uint32_t> words = assemble(kF32Module);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "float_calc");
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.function.parameters.size() == 1U);
    RIFT_CHECK(lowered.function.parameters[0] == rift::ir::ValueType::f32);
    RIFT_CHECK(rift::ir::verify_cfg(lowered.function).empty());

    rift::ir::GraphFunction optimized = lowered.function;
    rift::ir::CfgOptimizationStats stats;
    std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize_cfg(optimized, stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(stats.instructions_folded == 0U);

    const auto emitted = rift::spirv::emit_cfg_module(optimized);
    RIFT_CHECK(emitted.success);
    RIFT_CHECK(!emitted.words.empty());

    const auto round_trip =
        rift::spirv::lower_scalar_cfg_function(emitted.words, "float_calc");
    RIFT_CHECK(round_trip.success);
    RIFT_CHECK(rift::ir::verify_cfg(round_trip.function).empty());
    RIFT_CHECK(round_trip.function.parameters.size() == 1U);
    RIFT_CHECK(round_trip.function.parameters[0] == rift::ir::ValueType::f32);

    const auto& instructions = round_trip.function.blocks[0].instructions;
    RIFT_CHECK(instructions.size() == 4U);
    RIFT_CHECK(instructions[0].opcode == rift::ir::Opcode::parameter_f32);
    RIFT_CHECK(instructions[1].opcode == rift::ir::Opcode::constant_f32);
    RIFT_CHECK(instructions[1].immediate == 0x3f800000U);
    RIFT_CHECK(instructions[2].opcode == rift::ir::Opcode::add_f32);
    RIFT_CHECK(instructions[3].opcode == rift::ir::Opcode::negate_f32);
    RIFT_CHECK(round_trip.function.blocks[0].terminator.kind ==
               rift::ir::TerminatorKind::return_value);
    RIFT_CHECK(round_trip.function.blocks[0].terminator.return_value ==
               instructions[3].result);
}

RIFT_TEST(test_spirv_cfg_rejects_unknown_function_name) {
    const std::vector<std::uint32_t> words = assemble(kDiamondModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "unknown");
    RIFT_CHECK(!lowered.success);
    RIFT_CHECK(!lowered.diagnostics.empty());
    RIFT_CHECK(lowered.function.blocks.empty());
}

RIFT_TEST(test_cfg_optimizer_eliminates_u32_algebraic_identities) {
    using rift::ir::BasicBlock;
    using rift::ir::GraphFunction;
    using rift::ir::Opcode;
    using rift::ir::Terminator;
    using rift::ir::TerminatorKind;
    using rift::ir::ValueType;

    GraphFunction identity;
    identity.name = "u32_identity_chain";
    identity.parameters = {ValueType::u32};
    identity.return_type = ValueType::u32;
    BasicBlock identity_block;
    identity_block.id = 1U;
    identity_block.instructions.emplace_back(
        1U, Opcode::parameter_u32, rift::ir::kInvalidValue,
        rift::ir::kInvalidValue, 0U);
    identity_block.instructions.emplace_back(
        2U, Opcode::constant_u32, rift::ir::kInvalidValue,
        rift::ir::kInvalidValue, 0U);
    identity_block.instructions.emplace_back(
        3U, Opcode::constant_u32, rift::ir::kInvalidValue,
        rift::ir::kInvalidValue, 1U);
    identity_block.instructions.emplace_back(
        4U, Opcode::constant_u32, rift::ir::kInvalidValue,
        rift::ir::kInvalidValue, UINT32_MAX);
    identity_block.instructions.emplace_back(
        5U, Opcode::add_u32, 1U, 2U, 0U);
    identity_block.instructions.emplace_back(
        6U, Opcode::multiply_u32, 5U, 3U, 0U);
    identity_block.instructions.emplace_back(
        7U, Opcode::and_u32, 6U, 4U, 0U);
    identity_block.instructions.emplace_back(
        8U, Opcode::or_u32, 7U, 2U, 0U);
    identity_block.instructions.emplace_back(
        9U, Opcode::xor_u32, 8U, 2U, 0U);
    identity_block.terminator = Terminator{
        TerminatorKind::return_value, rift::ir::kInvalidBlock,
        rift::ir::kInvalidBlock, rift::ir::kInvalidBlock,
        rift::ir::kInvalidValue, 9U};
    identity.blocks.push_back(std::move(identity_block));
    RIFT_CHECK(rift::ir::verify_cfg(identity).empty());

    for (const std::uint32_t value :
         {0U, 1U, 17U, 0x7fffffffU, UINT32_MAX}) {
        RIFT_CHECK(execute_scalar_cfg(identity, {value}) == value);
    }

    GraphFunction optimized_identity = identity;
    rift::ir::CfgOptimizationStats identity_stats;
    std::vector<rift::ir::CfgDiagnostic> identity_diagnostics;
    RIFT_CHECK(rift::ir::optimize_cfg(
        optimized_identity, identity_stats, identity_diagnostics));
    RIFT_CHECK(identity_diagnostics.empty());
    RIFT_CHECK(rift::ir::verify_cfg(optimized_identity).empty());
    RIFT_CHECK(optimized_identity.blocks[0].instructions.size() == 1U);
    RIFT_CHECK(optimized_identity.blocks[0].instructions[0].opcode ==
               Opcode::parameter_u32);
    RIFT_CHECK(optimized_identity.blocks[0].terminator.return_value == 1U);
    RIFT_CHECK(identity_stats.instructions_removed >= 8U);
    for (const std::uint32_t value :
         {0U, 1U, 17U, 0x7fffffffU, UINT32_MAX}) {
        RIFT_CHECK(execute_scalar_cfg(optimized_identity, {value}) == value);
    }

    GraphFunction folded;
    folded.name = "u32_self_xor_constant_fold";
    folded.parameters = {ValueType::u32};
    folded.return_type = ValueType::u32;
    BasicBlock folded_block;
    folded_block.id = 1U;
    folded_block.instructions.emplace_back(
        1U, Opcode::parameter_u32, rift::ir::kInvalidValue,
        rift::ir::kInvalidValue, 0U);
    folded_block.instructions.emplace_back(
        2U, Opcode::xor_u32, 1U, 1U, 0U);
    folded_block.instructions.emplace_back(
        3U, Opcode::constant_u32, rift::ir::kInvalidValue,
        rift::ir::kInvalidValue, 9U);
    folded_block.instructions.emplace_back(
        4U, Opcode::add_u32, 2U, 3U, 0U);
    folded_block.terminator = Terminator{
        TerminatorKind::return_value, rift::ir::kInvalidBlock,
        rift::ir::kInvalidBlock, rift::ir::kInvalidBlock,
        rift::ir::kInvalidValue, 4U};
    folded.blocks.push_back(std::move(folded_block));
    RIFT_CHECK(rift::ir::verify_cfg(folded).empty());

    GraphFunction optimized_folded = folded;
    rift::ir::CfgOptimizationStats folded_stats;
    std::vector<rift::ir::CfgDiagnostic> folded_diagnostics;
    RIFT_CHECK(rift::ir::optimize_cfg(
        optimized_folded, folded_stats, folded_diagnostics));
    RIFT_CHECK(folded_diagnostics.empty());
    RIFT_CHECK(rift::ir::verify_cfg(optimized_folded).empty());
    RIFT_CHECK(optimized_folded.blocks[0].terminator.return_value == 4U);
    RIFT_CHECK(folded_stats.instructions_folded >= 2U);
    for (const std::uint32_t value : {0U, 7U, 17U, UINT32_MAX}) {
        RIFT_CHECK(execute_scalar_cfg(folded, {value}) == 9U);
        RIFT_CHECK(execute_scalar_cfg(optimized_folded, {value}) == 9U);
    }
}

RIFT_TEST(test_spirv_cfg_emits_void_helper_without_duplicate_function_type) {
    rift::ir::GraphFunction function;
    function.name = "void_helper";
    function.returns_void = true;
    function.return_type = rift::ir::ValueType::u32;

    rift::ir::BasicBlock block;
    block.id = 1U;
    block.terminator = rift::ir::Terminator{
        rift::ir::TerminatorKind::return_void};
    function.blocks.push_back(std::move(block));

    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
    const auto emitted = rift::spirv::emit_cfg_module(function);
    RIFT_CHECK(emitted.success);
    RIFT_CHECK(!emitted.words.empty());

    std::size_t function_type_count = 0U;
    for (std::size_t offset = 5U; offset < emitted.words.size();) {
        const std::uint32_t header = emitted.words[offset];
        const std::size_t word_count =
            static_cast<std::size_t>(header >> 16U);
        RIFT_CHECK(word_count > 0U);
        RIFT_CHECK(word_count <= emitted.words.size() - offset);
        // SPIR-V core opcode 33 is OpTypeFunction. Keep this test
        // independent of the optional generated SPIR-V enum headers.
        constexpr std::uint32_t kOpTypeFunction = 33U;
        if ((header & 0xffffU) == kOpTypeFunction) {
            ++function_type_count;
        }
        offset += word_count;
    }
    RIFT_CHECK(function_type_count == 1U);

    spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_4);
    RIFT_CHECK(tools.Validate(emitted.words));
}

RIFT_TEST(test_spirv_cfg_emits_executable_vulkan11_compute_wrapper) {
    using rift::ir::BasicBlock;
    using rift::ir::GraphFunction;
    using rift::ir::Instruction;
    using rift::ir::Opcode;
    using rift::ir::Terminator;
    using rift::ir::TerminatorKind;
    using rift::ir::ValueType;

    GraphFunction function;
    function.name = "multiply_add";
    function.parameters = {ValueType::u32};
    function.return_type = ValueType::u32;

    BasicBlock block;
    block.id = 1U;
    block.instructions.emplace_back(
        1U, Opcode::parameter_u32, rift::ir::kInvalidValue,
        rift::ir::kInvalidValue, 0U);
    block.instructions.emplace_back(
        2U, Opcode::constant_u32, rift::ir::kInvalidValue,
        rift::ir::kInvalidValue, 3U);
    block.instructions.emplace_back(
        3U, Opcode::constant_u32, rift::ir::kInvalidValue,
        rift::ir::kInvalidValue, 5U);
    block.instructions.emplace_back(4U, Opcode::multiply_u32, 1U, 2U, 0U);
    block.instructions.emplace_back(5U, Opcode::add_u32, 4U, 3U, 0U);
    block.terminator = Terminator{
        TerminatorKind::return_value,
        rift::ir::kInvalidBlock, rift::ir::kInvalidBlock,
        rift::ir::kInvalidBlock, rift::ir::kInvalidValue, 5U};
    function.blocks.push_back(block);

    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
    rift::ir::CfgOptimizationStats optimization_stats;
    std::vector<rift::ir::CfgDiagnostic> optimization_diagnostics;
    RIFT_CHECK(rift::ir::optimize_cfg(
        function, optimization_stats, optimization_diagnostics));
    RIFT_CHECK(optimization_diagnostics.empty());

    const auto emitted =
        rift::spirv::emit_cfg_compute_module(function, 17U);
    if (!emitted.success) {
        for (const std::string& diagnostic : emitted.diagnostics) {
            std::cerr << "executable CFG emission diagnostic: "
                      << diagnostic << '\n';
        }
    }
    RIFT_CHECK(emitted.success);
    RIFT_CHECK(!emitted.words.empty());
    RIFT_CHECK(emitted.words[1U] == 0x00010300U);

    spvtools::SpirvTools vulkan11(SPV_ENV_VULKAN_1_1);
    RIFT_CHECK(vulkan11.Validate(emitted.words.data(), emitted.words.size()));

    bool has_function_call = false;
    bool has_storage_variable = false;
    for (std::size_t offset = 5U; offset < emitted.words.size();) {
        const std::uint32_t header = emitted.words[offset];
        const std::size_t word_count = static_cast<std::size_t>(header >> 16U);
        // SPIR-V core opcode/storage-class numeric values:
        // OpFunctionCall=57, OpVariable=59, StorageBuffer=12.
        const std::uint32_t opcode = header & 0xffffU;
        if (opcode == 57U) has_function_call = true;
        if (opcode == 59U && word_count == 4U &&
            emitted.words[offset + 3U] == 12U) {
            has_storage_variable = true;
        }
        RIFT_CHECK(word_count > 0U);
        RIFT_CHECK(word_count <= emitted.words.size() - offset);
        offset += word_count;
    }
    RIFT_CHECK(has_function_call);
    RIFT_CHECK(has_storage_variable);

    const auto dynamic_emitted =
        rift::spirv::emit_cfg_compute_module(function, 17U, true);
    if (!dynamic_emitted.success) {
        for (const std::string& diagnostic : dynamic_emitted.diagnostics) {
            std::cerr << "dynamic-input CFG emission diagnostic: "
                      << diagnostic << '\n';
        }
    }
    RIFT_CHECK(dynamic_emitted.success);
    RIFT_CHECK(!dynamic_emitted.words.empty());
    RIFT_CHECK(vulkan11.Validate(
        dynamic_emitted.words.data(), dynamic_emitted.words.size()));

    bool has_storage_load = false;
    bool has_function_call_dynamic = false;
    for (std::size_t offset = 5U; offset < dynamic_emitted.words.size();) {
        const std::uint32_t header = dynamic_emitted.words[offset];
        const std::size_t word_count = static_cast<std::size_t>(header >> 16U);
        const std::uint32_t opcode = header & 0xffffU;
        if (opcode == 61U) has_storage_load = true; // OpLoad
        if (opcode == 57U) has_function_call_dynamic = true; // OpFunctionCall
        RIFT_CHECK(word_count > 0U);
        RIFT_CHECK(word_count <= dynamic_emitted.words.size() - offset);
        offset += word_count;
    }
    RIFT_CHECK(has_storage_load);
    RIFT_CHECK(has_function_call_dynamic);
}



RIFT_TEST(test_emit_cfg_compute_array_module_supports_global_invocation_id) {
    using rift::ir::BasicBlock;
    using rift::ir::GraphFunction;
    using rift::ir::Opcode;
    using rift::ir::Terminator;
    using rift::ir::TerminatorKind;
    using rift::ir::ValueType;
    using rift::ir::kInvalidBlock;
    using rift::ir::kInvalidValue;

    BasicBlock entry{
        1U, {},
        {{1U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
         {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 1664525U},
         {3U, Opcode::multiply_u32, 1U, 2U, 0U},
         {4U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 1013904223U},
         {5U, Opcode::add_u32, 3U, 4U, 0U}},
        Terminator{TerminatorKind::return_value, kInvalidBlock,
                   kInvalidBlock, kInvalidBlock, kInvalidValue, 5U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction function{
        "parallel_invocation_test", {ValueType::u32}, false,
        ValueType::u32, {std::move(entry)}};

    const auto emitted =
        rift::spirv::emit_cfg_compute_array_module(function, 64U);
    RIFT_CHECK(emitted.success);
    RIFT_CHECK(emitted.diagnostics.empty());
    RIFT_CHECK(!emitted.words.empty());

    const auto invalid_size =
        rift::spirv::emit_cfg_compute_array_module(function, 0U);
    RIFT_CHECK(!invalid_size.success);
    RIFT_CHECK(!invalid_size.diagnostics.empty());
}


RIFT_TEST(test_emit_cfg_compute_array_module_emits_packed_u8x4_dot_product) {
    using rift::ir::BasicBlock;
    using rift::ir::GraphFunction;
    using rift::ir::Opcode;
    using rift::ir::Terminator;
    using rift::ir::TerminatorKind;
    using rift::ir::ValueType;
    using rift::ir::kInvalidBlock;
    using rift::ir::kInvalidValue;

    BasicBlock entry{
        1U, {},
        {{1U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
         {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 0x04030201U},
         {3U, Opcode::dot_u8x4_unsigned, 1U, 2U, 0U}},
        Terminator{TerminatorKind::return_value, kInvalidBlock,
                   kInvalidBlock, kInvalidBlock, kInvalidValue, 3U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction function{
        "packed_u8x4_dot_compute", {ValueType::u32}, false,
        ValueType::u32, {std::move(entry)}};

    const auto emitted =
        rift::spirv::emit_cfg_compute_array_module(function, 64U, true);
    if (!emitted.success) {
        for (const std::string& diagnostic : emitted.diagnostics) {
            std::cerr << "packed dot SPIR-V emission diagnostic: "
                      << diagnostic << '\n';
        }
    }
    RIFT_CHECK(emitted.success);
    RIFT_CHECK(emitted.diagnostics.empty());

    spvtools::SpirvTools vulkan11(SPV_ENV_VULKAN_1_1);
    RIFT_CHECK(vulkan11.Validate(
        emitted.words.data(), emitted.words.size()));

    bool has_integer_dot_extension = false;
    bool has_dot_product_capability = false;
    bool has_packed_input_capability = false;
    bool has_unsigned_dot_instruction = false;
    for (std::size_t offset = 5U; offset < emitted.words.size();) {
        const std::uint32_t header = emitted.words[offset];
        const std::size_t word_count =
            static_cast<std::size_t>(header >> 16U);
        const std::uint32_t opcode = header & 0xffffU;
        RIFT_CHECK(word_count > 0U);
        RIFT_CHECK(word_count <= emitted.words.size() - offset);
        if (opcode == 10U &&
            word_count >= 2U) {
            has_integer_dot_extension = true;
        }
        if (opcode == 17U &&
            word_count == 2U) {
            const std::uint32_t capability = emitted.words[offset + 1U];
            has_dot_product_capability =
                has_dot_product_capability ||
                capability == 6019U;
            has_packed_input_capability =
                has_packed_input_capability ||
                capability == 6018U;
        }
        if (opcode == 4451U) {
            has_unsigned_dot_instruction = true;
        }
        offset += word_count;
    }
    RIFT_CHECK(has_integer_dot_extension);
    RIFT_CHECK(has_dot_product_capability);
    RIFT_CHECK(has_packed_input_capability);
    RIFT_CHECK(has_unsigned_dot_instruction);
}


RIFT_TEST(test_emit_cfg_compute_array_module_emits_scalar_u8x4_dot_reference) {
    using rift::ir::BasicBlock; using rift::ir::GraphFunction; using rift::ir::Opcode;
    using rift::ir::Terminator; using rift::ir::TerminatorKind; using rift::ir::ValueType;
    using rift::ir::kInvalidBlock; using rift::ir::kInvalidValue;
    BasicBlock entry{1U,{},{{1U,Opcode::parameter_u32,kInvalidValue,kInvalidValue,0U},
      {2U,Opcode::constant_u32,kInvalidValue,kInvalidValue,0x04030201U},
      {3U,Opcode::dot_u8x4_unsigned_scalar,1U,2U,0U}},
      Terminator{TerminatorKind::return_value,kInvalidBlock,kInvalidBlock,kInvalidBlock,kInvalidValue,3U},
      kInvalidBlock,kInvalidBlock};
    GraphFunction function{"scalar_u8x4_dot_compute",{ValueType::u32},false,ValueType::u32,{std::move(entry)}};
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
    RIFT_CHECK(execute_scalar_cfg(function,{0x08070605U})==70U);
    rift::ir::CfgOptimizationStats stats; std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize_cfg(function,stats,diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(execute_scalar_cfg(function,{0x08070605U})==70U);
    const auto emitted=rift::spirv::emit_cfg_compute_array_module(function,64U,true);
    RIFT_CHECK(emitted.success); RIFT_CHECK(emitted.diagnostics.empty());
    spvtools::SpirvTools vulkan11(SPV_ENV_VULKAN_1_1);
    RIFT_CHECK(vulkan11.Validate(emitted.words.data(),emitted.words.size()));
    std::uint32_t adds=0U,muls=0U,shifts=0U,ands=0U;
    bool ext=false,cap=false,udot=false;
    for(std::size_t off=5U;off<emitted.words.size();) {
      const auto h=emitted.words[off]; const std::size_t wc=h>>16U; const auto op=h&0xffffU;
      RIFT_CHECK(wc>0U); RIFT_CHECK(wc<=emitted.words.size()-off);
      if(op==10U)ext=true;
      if(op==17U&&wc==2U&&emitted.words[off+1U]==6019U)cap=true;
      if(op==4451U)udot=true;
      if(op==128U)++adds; if(op==132U)++muls; if(op==194U)++shifts; if(op==199U)++ands;
      off+=wc;
    }
    RIFT_CHECK(!ext); RIFT_CHECK(!cap); RIFT_CHECK(!udot);
    RIFT_CHECK(adds>=3U); RIFT_CHECK(muls>=4U); RIFT_CHECK(shifts>=6U); RIFT_CHECK(ands>=8U);
}
RIFT_TEST(test_emit_cfg_compute_array_module_separates_storage_read_and_write) {
    using rift::ir::BasicBlock;
    using rift::ir::GraphFunction;
    using rift::ir::Opcode;
    using rift::ir::Terminator;
    using rift::ir::TerminatorKind;
    using rift::ir::ValueType;
    using rift::ir::kInvalidBlock;
    using rift::ir::kInvalidValue;

    BasicBlock entry{
        1U, {},
        {{1U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
         {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 1664525U},
         {3U, Opcode::multiply_u32, 1U, 2U, 0U},
         {4U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 1013904223U},
         {5U, Opcode::add_u32, 3U, 4U, 0U}},
        Terminator{TerminatorKind::return_value, kInvalidBlock,
                   kInvalidBlock, kInvalidBlock, kInvalidValue, 5U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction function{
        "parallel_split_buffer_test", {ValueType::u32}, false,
        ValueType::u32, {std::move(entry)}};

    const auto emitted =
        rift::spirv::emit_cfg_compute_array_module(function, 64U, true);
    RIFT_CHECK(emitted.success);
    RIFT_CHECK(emitted.diagnostics.empty());

    spvtools::SpirvTools vulkan11(SPV_ENV_VULKAN_1_1);
    RIFT_CHECK(vulkan11.Validate(
        emitted.words.data(), emitted.words.size()));

    constexpr std::uint32_t kOpDecorate = 71U;
    constexpr std::uint32_t kOpVariable = 59U;
    constexpr std::uint32_t kOpAccessChain = 65U;
    constexpr std::uint32_t kOpLoad = 61U;
    constexpr std::uint32_t kOpStore = 62U;
    constexpr std::uint32_t kDecorationBinding = 33U;
    constexpr std::uint32_t kStorageBuffer = 12U;

    std::uint32_t input_variable = 0U;
    std::uint32_t output_variable = 0U;
    std::uint32_t input_pointer = 0U;
    std::uint32_t output_pointer = 0U;
    std::uint32_t loaded_pointer = 0U;
    std::uint32_t stored_pointer = 0U;
    std::uint32_t storage_variables = 0U;

    for (std::size_t offset = 5U; offset < emitted.words.size();) {
        const std::uint32_t header = emitted.words[offset];
        const std::size_t word_count =
            static_cast<std::size_t>(header >> 16U);
        const std::uint32_t opcode = header & 0xffffU;
        RIFT_CHECK(word_count > 0U);
        RIFT_CHECK(word_count <= emitted.words.size() - offset);

        if (opcode == kOpVariable && word_count >= 4U &&
            emitted.words[offset + 3U] == kStorageBuffer) {
            ++storage_variables;
        }
        if (opcode == kOpDecorate && word_count == 4U &&
            emitted.words[offset + 2U] == kDecorationBinding) {
            const std::uint32_t variable = emitted.words[offset + 1U];
            const std::uint32_t binding = emitted.words[offset + 3U];
            if (binding == 0U) input_variable = variable;
            if (binding == 1U) output_variable = variable;
        }
        if (opcode == kOpAccessChain && word_count == 6U) {
            const std::uint32_t result_id = emitted.words[offset + 2U];
            const std::uint32_t base_id = emitted.words[offset + 3U];
            if (base_id == input_variable) input_pointer = result_id;
            if (base_id == output_variable) output_pointer = result_id;
        }
        if (opcode == kOpLoad && word_count >= 4U &&
            emitted.words[offset + 3U] == input_pointer &&
            input_pointer != 0U) {
            loaded_pointer = emitted.words[offset + 3U];
        }
        if (opcode == kOpStore && word_count >= 3U) {
            const std::uint32_t pointer = emitted.words[offset + 1U];
            if (pointer == output_pointer && output_pointer != 0U) {
                stored_pointer = pointer;
            }
        }
        offset += word_count;
    }

    RIFT_CHECK(storage_variables == 2U);
    RIFT_CHECK(input_variable != 0U);
    RIFT_CHECK(output_variable != 0U);
    RIFT_CHECK(input_variable != output_variable);
    RIFT_CHECK(input_pointer != 0U);
    RIFT_CHECK(output_pointer != 0U);
    RIFT_CHECK(input_pointer != output_pointer);
    RIFT_CHECK(loaded_pointer == input_pointer);
    RIFT_CHECK(stored_pointer == output_pointer);
}
RIFT_TEST(test_spirv_cfg_lowers_compute_builtin_components_with_uniformity_seeds) {
    const std::vector<std::uint32_t> words = assemble(kBuiltinInputModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "read_ids");
    if (!lowered.success) {
        for (const auto& diagnostic : lowered.diagnostics) {
            std::cerr << "BuiltIn CFG lowering diagnostic: "
                      << diagnostic.message << '\n';
        }
    }
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.function.parameters.size() == 2U);
    RIFT_CHECK(lowered.parameter_uniformity.size() == 2U);
    RIFT_CHECK(lowered.parameter_uniformity[0U] ==
               rift::ir::Uniformity::divergent);
    RIFT_CHECK(lowered.parameter_uniformity[1U] ==
               rift::ir::Uniformity::uniform);

    const auto uniformity = rift::ir::analyze_uniformity(
        lowered.function, lowered.parameter_uniformity);
    RIFT_CHECK(uniformity.valid);
    const auto& entry = lowered.function.blocks.front();
    RIFT_CHECK(entry.instructions.size() == 3U);
    RIFT_CHECK(entry.instructions[0U].opcode == rift::ir::Opcode::parameter_u32);
    RIFT_CHECK(entry.instructions[1U].opcode == rift::ir::Opcode::parameter_u32);
    RIFT_CHECK(entry.instructions[2U].opcode == rift::ir::Opcode::add_u32);
    RIFT_CHECK(uniformity.value_of(entry.instructions[0U].result) ==
               rift::ir::Uniformity::divergent);
    RIFT_CHECK(uniformity.value_of(entry.instructions[1U].result) ==
               rift::ir::Uniformity::uniform);
    RIFT_CHECK(uniformity.value_of(
                   lowered.function.blocks.front().terminator.return_value) ==
               rift::ir::Uniformity::divergent);

    const auto emitted = rift::spirv::emit_cfg_module(lowered.function);
    RIFT_CHECK(emitted.success);
}
RIFT_TEST(test_spirv_cfg_extracts_storage_buffer_load_provenance) {
    const std::vector<std::uint32_t> words = assemble(kStorageBufferLoadModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "load_element");
    if (!lowered.success) {
        for (const auto& diagnostic : lowered.diagnostics) {
            std::cerr << "StorageBuffer CFG lowering diagnostic: "
                      << diagnostic.message << '\n';
        }
    }
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.function.parameters.size() == 2U);
    RIFT_CHECK(lowered.parameter_uniformity.size() == 2U);
    RIFT_CHECK(lowered.parameter_uniformity[0U] ==
               rift::ir::Uniformity::uniform);
    RIFT_CHECK(lowered.parameter_uniformity[1U] ==
               rift::ir::Uniformity::unknown);
    RIFT_CHECK(lowered.buffer_loads.size() == 1U);

    const auto& load = lowered.buffer_loads.front();
    RIFT_CHECK(load.result != rift::ir::kInvalidValue);
    RIFT_CHECK(load.parameter_index == 1U);
    RIFT_CHECK(load.descriptor_set == 2U);
    RIFT_CHECK(load.binding == 7U);
    RIFT_CHECK(load.resource_class ==
               rift::spirv::BufferResourceClass::storage_buffer);
    RIFT_CHECK(load.base_offset_bytes == 16U);
    RIFT_CHECK(load.dynamic_index == lowered.function.blocks.front().instructions[0U].result);
    RIFT_CHECK(load.array_stride_bytes == 4U);
    RIFT_CHECK(load.address_uniformity == rift::ir::Uniformity::uniform);
    RIFT_CHECK(load.array_length == 0U);
    RIFT_CHECK(load.access_size_bytes == 4U);
    RIFT_CHECK(load.alignment_bytes == 0U);

    const auto analysis = rift::ir::analyze_uniformity(
        lowered.function, lowered.parameter_uniformity);
    RIFT_CHECK(analysis.valid);
    const auto& block = lowered.function.blocks.front();
    RIFT_CHECK(block.instructions.size() == 2U);
    RIFT_CHECK(analysis.value_of(block.instructions[0U].result) ==
               rift::ir::Uniformity::uniform);
    RIFT_CHECK(analysis.value_of(block.instructions[1U].result) ==
               rift::ir::Uniformity::unknown);
    RIFT_CHECK(analysis.value_of(block.terminator.return_value) ==
               rift::ir::Uniformity::unknown);

    const auto divergent =
        rift::spirv::lower_scalar_cfg_function(words, "load_element_divergent");
    RIFT_CHECK(divergent.success);
    RIFT_CHECK(divergent.buffer_loads.size() == 1U);
    RIFT_CHECK(divergent.parameter_uniformity.size() == 2U);
    RIFT_CHECK(divergent.parameter_uniformity[0U] ==
               rift::ir::Uniformity::divergent);
    RIFT_CHECK(divergent.buffer_loads[0U].address_uniformity ==
               rift::ir::Uniformity::divergent);
    const auto divergent_analysis = rift::ir::analyze_uniformity(
        divergent.function, divergent.parameter_uniformity);
    RIFT_CHECK(divergent_analysis.valid);
    RIFT_CHECK(divergent_analysis.value_of(
                   divergent.buffer_loads[0U].result) ==
               rift::ir::Uniformity::unknown);

    const auto unknown =
        rift::spirv::lower_scalar_cfg_function(words, "load_element_unknown");
    RIFT_CHECK(unknown.success);
    RIFT_CHECK(unknown.buffer_loads.size() == 1U);
    RIFT_CHECK(unknown.parameter_uniformity.size() == 2U);
    RIFT_CHECK(unknown.parameter_uniformity[0U] ==
               rift::ir::Uniformity::unknown);
    RIFT_CHECK(unknown.buffer_loads[0U].address_uniformity ==
               rift::ir::Uniformity::unknown);
}
RIFT_TEST(test_spirv_cfg_builds_ordered_memory_effect_chain) {
    const std::vector<std::uint32_t> words = assemble(kStorageBufferLoadModule);
    RIFT_CHECK(!words.empty());
    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "modify_element");
    if (!lowered.success) {
        for (const auto& diagnostic : lowered.diagnostics) {
            std::cerr << "memory effect chain lowering diagnostic: "
                      << diagnostic.message << '\n';
        }
    }
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.buffer_stores.size() == 1U);
    RIFT_CHECK(lowered.buffer_loads.size() == 1U);
    RIFT_CHECK(lowered.memory_barriers.size() == 1U);
    const auto& store = lowered.buffer_stores[0U];
    const auto& barrier = lowered.memory_barriers[0U];
    const auto& load = lowered.buffer_loads[0U];
    RIFT_CHECK(store.stored_value ==
               lowered.function.blocks.front().instructions[0U].result);
    RIFT_CHECK(store.descriptor_set == 2U);
    RIFT_CHECK(store.binding == 7U);
    RIFT_CHECK(store.resource_class ==
               rift::spirv::BufferResourceClass::storage_buffer);
    RIFT_CHECK(store.base_offset_bytes == 16U);
    RIFT_CHECK(store.address_uniformity == rift::ir::Uniformity::uniform);
    RIFT_CHECK(store.effect_in == rift::spirv::kInitialMemoryEffectToken);
    RIFT_CHECK(store.effect_out != rift::spirv::kInvalidMemoryEffectToken);
    RIFT_CHECK(barrier.kind == rift::spirv::MemoryBarrierKind::memory);
    RIFT_CHECK(barrier.execution_scope == UINT32_MAX);
    RIFT_CHECK(barrier.memory_scope == 2U);
    RIFT_CHECK(barrier.memory_semantics == 260U);
    RIFT_CHECK(barrier.effect_in == store.effect_out);
    RIFT_CHECK(barrier.effect_out != rift::spirv::kInvalidMemoryEffectToken);
    RIFT_CHECK(load.effect_in == barrier.effect_out);
    RIFT_CHECK(load.effect_out != rift::spirv::kInvalidMemoryEffectToken);
    RIFT_CHECK(lowered.block_memory_effects.size() == 1U);
    RIFT_CHECK(lowered.block_memory_effects[0U].entry ==
               rift::spirv::kInitialMemoryEffectToken);
    RIFT_CHECK(lowered.block_memory_effects[0U].exit == load.effect_out);
    RIFT_CHECK(store.source_instruction_index < load.source_instruction_index);
    RIFT_CHECK(load.result != store.stored_value);
    RIFT_CHECK(rift::spirv::verify_memory_effect_ssa(lowered).empty());

    auto corrupted = lowered;
    corrupted.buffer_loads[0U].effect_in =
        rift::spirv::kInvalidMemoryEffectToken;
    RIFT_CHECK(!rift::spirv::verify_memory_effect_ssa(corrupted).empty());
}

RIFT_TEST(test_spirv_cfg_merges_memory_effects_at_control_flow_join) {
    const std::vector<std::uint32_t> words = assemble(kStorageBufferLoadModule);
    RIFT_CHECK(!words.empty());
    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "store_diamond");
    if (!lowered.success) {
        for (const auto& diagnostic : lowered.diagnostics) {
            std::cerr << "memory effect phi lowering diagnostic: "
                      << diagnostic.message << '\n';
        }
    }
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.buffer_stores.size() == 2U);
    RIFT_CHECK(lowered.buffer_loads.empty());
    RIFT_CHECK(lowered.memory_effect_phis.size() == 3U);
    RIFT_CHECK(lowered.block_memory_effects.size() == 4U);

    const auto find_phi = [&lowered](const rift::ir::BlockId block) {
        for (const auto& phi : lowered.memory_effect_phis)
            if (phi.block == block) return &phi;
        return static_cast<const rift::spirv::MemoryEffectPhi*>(nullptr);
    };
    const auto* join_phi = find_phi(lowered.function.blocks[3U].id);
    RIFT_CHECK(join_phi != nullptr);
    RIFT_CHECK(join_phi->incoming.size() == 2U);
    RIFT_CHECK(lowered.buffer_stores[0U].effect_out !=
               lowered.buffer_stores[1U].effect_out);
    bool saw_left = false;
    bool saw_right = false;
    for (const auto& incoming : join_phi->incoming) {
        if (incoming.predecessor == lowered.buffer_stores[0U].source_block)
            saw_left = incoming.token == lowered.buffer_stores[0U].effect_out;
        if (incoming.predecessor == lowered.buffer_stores[1U].source_block)
            saw_right = incoming.token == lowered.buffer_stores[1U].effect_out;
    }
    RIFT_CHECK(saw_left);
    RIFT_CHECK(saw_right);
    RIFT_CHECK(rift::spirv::verify_memory_effect_ssa(lowered).empty());
}

RIFT_TEST(test_spirv_cfg_lowers_memory_and_control_barriers) {
    const std::vector<std::uint32_t> words = assemble(kMemoryBarrierModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "barrier_main");
    if (!lowered.success) {
        for (const auto& diagnostic : lowered.diagnostics) {
            std::cerr << "barrier CFG lowering diagnostic: "
                      << diagnostic.message << '\n';
        }
    }
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.buffer_loads.empty());
    RIFT_CHECK(lowered.buffer_stores.empty());
    RIFT_CHECK(lowered.memory_barriers.size() == 2U);
    RIFT_CHECK(lowered.memory_effect_phis.empty());
    RIFT_CHECK(lowered.block_memory_effects.size() == 1U);

    const auto& memory = lowered.memory_barriers[0U];
    const auto& control = lowered.memory_barriers[1U];
    RIFT_CHECK(memory.kind == rift::spirv::MemoryBarrierKind::memory);
    RIFT_CHECK(memory.execution_scope == UINT32_MAX);
    RIFT_CHECK(memory.memory_scope == 2U);
    RIFT_CHECK(memory.memory_semantics == 260U);
    RIFT_CHECK(control.kind == rift::spirv::MemoryBarrierKind::control);
    RIFT_CHECK(control.execution_scope == 2U);
    RIFT_CHECK(control.memory_scope == 2U);
    RIFT_CHECK(control.memory_semantics == 264U);
    RIFT_CHECK(memory.source_instruction_index <
               control.source_instruction_index);
    RIFT_CHECK(memory.effect_in ==
               rift::spirv::kInitialMemoryEffectToken);
    RIFT_CHECK(memory.effect_out !=
               rift::spirv::kInvalidMemoryEffectToken);
    RIFT_CHECK(control.effect_in == memory.effect_out);
    RIFT_CHECK(control.effect_out !=
               rift::spirv::kInvalidMemoryEffectToken);
    RIFT_CHECK(lowered.block_memory_effects[0U].entry ==
               rift::spirv::kInitialMemoryEffectToken);
    RIFT_CHECK(lowered.block_memory_effects[0U].exit ==
               control.effect_out);
    RIFT_CHECK(rift::spirv::verify_memory_effect_ssa(lowered).empty());

    auto corrupted = lowered;
    corrupted.memory_barriers[1U].effect_in =
        rift::spirv::kInvalidMemoryEffectToken;
    RIFT_CHECK(!rift::spirv::verify_memory_effect_ssa(corrupted).empty());
}

RIFT_TEST(test_spirv_cfg_extracts_uniform_buffer_load_provenance) {
    const std::vector<std::uint32_t> words = assemble(kUniformBufferLoadModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "read_ubo");
    if (!lowered.success) {
        for (const auto& diagnostic : lowered.diagnostics) {
            std::cerr << "UniformBuffer CFG lowering diagnostic: "
                      << diagnostic.message << '\n';
        }
    }
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.function.parameters.size() == 1U);
    RIFT_CHECK(lowered.parameter_uniformity.size() == 1U);
    RIFT_CHECK(lowered.parameter_uniformity[0U] ==
               rift::ir::Uniformity::unknown);
    RIFT_CHECK(lowered.buffer_loads.size() == 1U);

    const auto& load = lowered.buffer_loads.front();
    RIFT_CHECK(load.parameter_index == 0U);
    RIFT_CHECK(load.descriptor_set == 3U);
    RIFT_CHECK(load.binding == 9U);
    RIFT_CHECK(load.resource_class ==
               rift::spirv::BufferResourceClass::uniform_buffer);
    RIFT_CHECK(load.base_offset_bytes == 32U);
    RIFT_CHECK(load.dynamic_index == rift::ir::kInvalidValue);
    RIFT_CHECK(load.array_stride_bytes == 0U);
    RIFT_CHECK(load.address_uniformity == rift::ir::Uniformity::uniform);
    RIFT_CHECK(load.descriptor_non_writable);

    const auto analysis = rift::ir::analyze_uniformity(
        lowered.function, lowered.parameter_uniformity);
    RIFT_CHECK(analysis.valid);
    RIFT_CHECK(analysis.value_of(load.result) == rift::ir::Uniformity::unknown);
    RIFT_CHECK(rift::spirv::verify_memory_effect_ssa(lowered).empty());
}
