#include "rift/spirv/emit_cfg.hpp"

#include <spirv-tools/libspirv.hpp>
#include <spirv/unified1/spirv.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rift::spirv {
namespace {

using rift::ir::BlockId;
using rift::ir::GraphFunction;
using rift::ir::Instruction;
using rift::ir::Opcode;
using rift::ir::ValueId;
using rift::ir::ValueType;

constexpr std::uint32_t kSpirvVersion16 = 0x00010600U;
constexpr std::uint32_t kMaxInstructionWordCount = 0xffffU;
constexpr char kEntryPointName[] = "rift_probe_entry";

bool allocate_id(std::uint32_t& next_id, std::uint32_t& id) noexcept {
    if (next_id == 0U || next_id >= std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }
    id = next_id;
    ++next_id;
    return true;
}

bool append_instruction(std::vector<std::uint32_t>& words,
                        const SpvOp opcode,
                        const std::span<const std::uint32_t> operands) {
    const std::size_t word_count = operands.size() + 1U;
    if (word_count > static_cast<std::size_t>(kMaxInstructionWordCount)) {
        return false;
    }
    const std::uint32_t count = static_cast<std::uint32_t>(word_count);
    const std::uint32_t operation = static_cast<std::uint32_t>(opcode);
    words.push_back((count << 16U) | operation);
    words.insert(words.end(), operands.begin(), operands.end());
    return true;
}

std::vector<std::uint32_t> pack_string(const std::string& value) {
    const std::size_t byte_count = value.size() + 1U;
    const std::size_t word_count = (byte_count + 3U) / 4U;
    std::vector<std::uint32_t> packed(word_count, 0U);
    for (std::size_t index = 0U; index < value.size(); ++index) {
        const auto byte = static_cast<std::uint32_t>(
            static_cast<unsigned char>(value[index]));
        const unsigned int shift =
            static_cast<unsigned int>((index % 4U) * 8U);
        packed[index / 4U] |= byte << shift;
    }
    return packed;
}

bool is_parameter(const Opcode opcode) noexcept {
    return opcode == Opcode::parameter_u32 ||
           opcode == Opcode::parameter_bool ||
           opcode == Opcode::parameter_f32;
}

bool is_constant(const Opcode opcode) noexcept {
    return opcode == Opcode::constant_u32 ||
           opcode == Opcode::constant_bool ||
           opcode == Opcode::constant_f32;
}

bool result_type(const Opcode opcode, ValueType& type) noexcept {
    switch (opcode) {
    case Opcode::parameter_u32:
    case Opcode::constant_u32:
    case Opcode::add_u32:
    case Opcode::subtract_u32:
    case Opcode::multiply_u32:
    case Opcode::xor_u32:
    case Opcode::and_u32:
    case Opcode::or_u32:
    case Opcode::select_u32:
        type = ValueType::u32;
        return true;
    case Opcode::parameter_bool:
    case Opcode::constant_bool:
    case Opcode::equal_u32:
    case Opcode::unsigned_less_than_u32:
    case Opcode::logical_not:
    case Opcode::logical_and:
    case Opcode::logical_or:
        type = ValueType::boolean;
        return true;
    case Opcode::parameter_f32:
    case Opcode::constant_f32:
    case Opcode::add_f32:
    case Opcode::subtract_f32:
    case Opcode::multiply_f32:
    case Opcode::negate_f32:
        type = ValueType::f32;
        return true;
    }
    return false;
}

struct TypeIds final {
    std::uint32_t void_type{0U};
    std::uint32_t u32_type{0U};
    std::uint32_t bool_type{0U};
    std::uint32_t f32_type{0U};
};

} // namespace

CfgEmissionResult emit_cfg_module(const GraphFunction& function) {
    CfgEmissionResult result;
    const auto fail = [&result](std::string message) {
        result.diagnostics.push_back(std::move(message));
    };

    const std::vector<rift::ir::CfgDiagnostic> graph_diagnostics =
        rift::ir::verify_cfg(function);
    if (!graph_diagnostics.empty()) {
        for (const rift::ir::CfgDiagnostic& diagnostic : graph_diagnostics) {
            fail("GraphFunction validation failed in block " +
                 std::to_string(diagnostic.block_id) + ": " +
                 diagnostic.message);
        }
        return result;
    }

    std::uint32_t next_id = 1U;
    TypeIds types;
    std::uint32_t stub_function_type = 0U;
    std::uint32_t helper_function_type = 0U;
    std::uint32_t stub_function_id = 0U;
    std::uint32_t helper_function_id = 0U;
    std::uint32_t stub_block_id = 0U;

    const auto allocate = [&next_id, &fail](std::uint32_t& id,
                                            const char* description) {
        if (!allocate_id(next_id, id)) {
            fail(std::string{"SPIR-V ID space exhausted while allocating "} +
                 description);
            return false;
        }
        return true;
    };

    if (!allocate(types.void_type, "void type") ||
        !allocate(types.u32_type, "u32 type") ||
        !allocate(types.bool_type, "bool type") ||
        !allocate(types.f32_type, "f32 type") ||
        !allocate(stub_function_type, "entry function type") ||
        !allocate(helper_function_type, "helper function type") ||
        !allocate(stub_function_id, "entry function") ||
        !allocate(helper_function_id, "helper function") ||
        !allocate(stub_block_id, "entry basic block")) {
        return result;
    }

    std::string entry_name{kEntryPointName};
    while (entry_name == function.name) {
        entry_name.push_back('_');
    }

    std::unordered_map<BlockId, std::uint32_t> block_ids;
    std::unordered_map<ValueId, std::uint32_t> value_ids;
    block_ids.reserve(function.blocks.size());

    for (const rift::ir::BasicBlock& block : function.blocks) {
        std::uint32_t id = 0U;
        if (!allocate(id, "basic block ID")) {
            return result;
        }
        block_ids.emplace(block.id, id);
    }

    std::size_t value_count = 0U;
    for (const rift::ir::BasicBlock& block : function.blocks) {
        value_count += block.phis.size() + block.instructions.size();
    }
    value_ids.reserve(value_count);
    for (const rift::ir::BasicBlock& block : function.blocks) {
        for (const rift::ir::PhiNode& phi : block.phis) {
            std::uint32_t id = 0U;
            if (!allocate(id, "phi result ID")) {
                return result;
            }
            value_ids.emplace(phi.result, id);
        }
        for (const Instruction& instruction : block.instructions) {
            std::uint32_t id = 0U;
            if (!allocate(id, "instruction result ID")) {
                return result;
            }
            value_ids.emplace(instruction.result, id);
        }
    }

    const auto type_id = [&types](const ValueType type) {
        switch (type) {
        case ValueType::u32: return types.u32_type;
        case ValueType::boolean: return types.bool_type;
        case ValueType::f32: return types.f32_type;
        }
        return 0U;
    };
    const auto lookup_value = [&value_ids, &fail](const ValueId value,
                                                  std::uint32_t& id) {
        const auto found = value_ids.find(value);
        if (found == value_ids.end()) {
            fail("GraphFunction operand has no SPIR-V value mapping");
            return false;
        }
        id = found->second;
        return true;
    };
    const auto lookup_block = [&block_ids, &fail](const BlockId block,
                                                  std::uint32_t& id) {
        const auto found = block_ids.find(block);
        if (found == block_ids.end()) {
            fail("GraphFunction branch/phi block has no SPIR-V mapping");
            return false;
        }
        id = found->second;
        return true;
    };
    const auto emit = [&result, &fail](const SpvOp opcode,
                                       const std::vector<std::uint32_t>& operands) {
        if (!append_instruction(result.words, opcode, operands)) {
            fail("SPIR-V instruction exceeds the 16-bit word-count limit");
            return false;
        }
        return true;
    };

    result.words = {0x07230203U, kSpirvVersion16, 0U, 0U, 0U};
    if (!emit(SpvOpCapability,
              {static_cast<std::uint32_t>(SpvCapabilityShader)}) ||
        !emit(SpvOpMemoryModel,
              {static_cast<std::uint32_t>(SpvAddressingModelLogical),
               static_cast<std::uint32_t>(SpvMemoryModelGLSL450)})) {
        result.words.clear();
        return result;
    }

    std::vector<std::uint32_t> entry_operands{
        static_cast<std::uint32_t>(SpvExecutionModelGLCompute),
        stub_function_id};
    const std::vector<std::uint32_t> packed_entry_name = pack_string(entry_name);
    entry_operands.insert(entry_operands.end(), packed_entry_name.begin(),
                          packed_entry_name.end());
    if (!emit(SpvOpEntryPoint, entry_operands) ||
        !emit(SpvOpExecutionMode,
              {stub_function_id,
               static_cast<std::uint32_t>(SpvExecutionModeLocalSize),
               1U, 1U, 1U})) {
        result.words.clear();
        return result;
    }

    const auto emit_name = [&](const std::uint32_t target,
                               const std::string& name) {
        std::vector<std::uint32_t> operands{target};
        const std::vector<std::uint32_t> packed = pack_string(name);
        operands.insert(operands.end(), packed.begin(), packed.end());
        return emit(SpvOpName, operands);
    };

    if (!emit_name(stub_function_id, entry_name) ||
        !emit_name(helper_function_id, function.name) ||
        !emit(SpvOpTypeVoid, {types.void_type}) ||
        !emit(SpvOpTypeInt, {types.u32_type, 32U, 0U}) ||
        !emit(SpvOpTypeBool, {types.bool_type}) ||
        !emit(SpvOpTypeFloat, {types.f32_type, 32U}) ||
        !emit(SpvOpTypeFunction, {stub_function_type, types.void_type})) {
        result.words.clear();
        return result;
    }

    std::vector<std::uint32_t> helper_type_operands{
        helper_function_type,
        function.returns_void ? types.void_type : type_id(function.return_type)};
    for (const ValueType parameter_type : function.parameters) {
        helper_type_operands.push_back(type_id(parameter_type));
    }
    if (!emit(SpvOpTypeFunction, helper_type_operands)) {
        result.words.clear();
        return result;
    }

    // SPIR-V constants belong to the module-level type/constant section,
    // even when the corresponding IR definitions were attached to a block.
    for (const rift::ir::BasicBlock& block : function.blocks) {
        for (const Instruction& instruction : block.instructions) {
            if (!is_constant(instruction.opcode)) {
                continue;
            }

            ValueType constant_type{};
            std::uint32_t result_id = 0U;
            if (!result_type(instruction.opcode, constant_type) ||
                !lookup_value(instruction.result, result_id)) {
                result.words.clear();
                return result;
            }
            const std::uint32_t spirv_type = type_id(constant_type);
            if (instruction.opcode == Opcode::constant_bool) {
                const SpvOp constant_opcode = instruction.immediate == 0U
                    ? SpvOpConstantFalse : SpvOpConstantTrue;
                if (!emit(constant_opcode, {spirv_type, result_id})) {
                    result.words.clear();
                    return result;
                }
            } else if (!emit(SpvOpConstant,
                             {spirv_type, result_id, instruction.immediate})) {
                result.words.clear();
                return result;
            }
        }
    }

    // This small independent entry point makes the emitted helper module
    // valid for Vulkan's execution environment without calling the helper.
    if (!emit(SpvOpFunction,
              {types.void_type, stub_function_id,
               static_cast<std::uint32_t>(SpvFunctionControlMaskNone),
               stub_function_type}) ||
        !emit(SpvOpLabel, {stub_block_id}) ||
        !emit(SpvOpReturn, {}) ||
        !emit(SpvOpFunctionEnd, {})) {
        result.words.clear();
        return result;
    }

    std::vector<const Instruction*> parameter_instructions(
        function.parameters.size(), nullptr);
    for (const Instruction& instruction : function.blocks.front().instructions) {
        if (!is_parameter(instruction.opcode)) {
            continue;
        }
        const std::size_t index =
            static_cast<std::size_t>(instruction.immediate);
        if (index >= parameter_instructions.size() ||
            parameter_instructions[index] != nullptr) {
            fail("GraphFunction parameter definitions do not match its signature");
            result.words.clear();
            return result;
        }
        parameter_instructions[index] = &instruction;
    }

    if (!emit(SpvOpFunction,
              {function.returns_void ? types.void_type : type_id(function.return_type),
               helper_function_id,
               static_cast<std::uint32_t>(SpvFunctionControlMaskNone),
               helper_function_type})) {
        result.words.clear();
        return result;
    }

    for (const Instruction* parameter : parameter_instructions) {
        if (parameter == nullptr) {
            fail("GraphFunction signature parameter is missing during SPIR-V emission");
            result.words.clear();
            return result;
        }
        ValueType parameter_type{};
        std::uint32_t parameter_id = 0U;
        if (!result_type(parameter->opcode, parameter_type) ||
            !lookup_value(parameter->result, parameter_id) ||
            !emit(SpvOpFunctionParameter,
                  {type_id(parameter_type), parameter_id})) {
            result.words.clear();
            return result;
        }
    }

    const auto emit_value_instruction = [&](const Instruction& instruction) {
        if (is_parameter(instruction.opcode) || is_constant(instruction.opcode)) {
            return true;
        }

        ValueType output_type{};
        std::uint32_t output_id = 0U;
        if (!result_type(instruction.opcode, output_type) ||
            !lookup_value(instruction.result, output_id)) {
            return false;
        }

        const auto operand_id = [&](const ValueId value,
                                    std::uint32_t& mapped) {
            return lookup_value(value, mapped);
        };
        std::uint32_t src0 = 0U;
        std::uint32_t src1 = 0U;
        std::uint32_t src2 = 0U;
        const std::uint32_t output_type_id = type_id(output_type);

        switch (instruction.opcode) {
        case Opcode::add_u32:
            if (!operand_id(instruction.src0, src0) ||
                !operand_id(instruction.src1, src1)) return false;
            return emit(SpvOpIAdd, {output_type_id, output_id, src0, src1});
        case Opcode::subtract_u32:
            if (!operand_id(instruction.src0, src0) ||
                !operand_id(instruction.src1, src1)) return false;
            return emit(SpvOpISub, {output_type_id, output_id, src0, src1});
        case Opcode::multiply_u32:
            if (!operand_id(instruction.src0, src0) ||
                !operand_id(instruction.src1, src1)) return false;
            return emit(SpvOpIMul, {output_type_id, output_id, src0, src1});
        case Opcode::xor_u32:
            if (!operand_id(instruction.src0, src0) ||
                !operand_id(instruction.src1, src1)) return false;
            return emit(SpvOpBitwiseXor, {output_type_id, output_id, src0, src1});
        case Opcode::and_u32:
            if (!operand_id(instruction.src0, src0) ||
                !operand_id(instruction.src1, src1)) return false;
            return emit(SpvOpBitwiseAnd, {output_type_id, output_id, src0, src1});
        case Opcode::or_u32:
            if (!operand_id(instruction.src0, src0) ||
                !operand_id(instruction.src1, src1)) return false;
            return emit(SpvOpBitwiseOr, {output_type_id, output_id, src0, src1});
        case Opcode::equal_u32:
            if (!operand_id(instruction.src0, src0) ||
                !operand_id(instruction.src1, src1)) return false;
            return emit(SpvOpIEqual, {output_type_id, output_id, src0, src1});
        case Opcode::unsigned_less_than_u32:
            if (!operand_id(instruction.src0, src0) ||
                !operand_id(instruction.src1, src1)) return false;
            return emit(SpvOpULessThan,
                        {output_type_id, output_id, src0, src1});
        case Opcode::logical_not:
            if (!operand_id(instruction.src0, src0)) return false;
            return emit(SpvOpLogicalNot, {output_type_id, output_id, src0});
        case Opcode::logical_and:
            if (!operand_id(instruction.src0, src0) ||
                !operand_id(instruction.src1, src1)) return false;
            return emit(SpvOpLogicalAnd,
                        {output_type_id, output_id, src0, src1});
        case Opcode::logical_or:
            if (!operand_id(instruction.src0, src0) ||
                !operand_id(instruction.src1, src1)) return false;
            return emit(SpvOpLogicalOr,
                        {output_type_id, output_id, src0, src1});
        case Opcode::select_u32:
            if (!operand_id(instruction.src0, src0) ||
                !operand_id(instruction.src1, src1) ||
                !operand_id(instruction.src2, src2)) return false;
            return emit(SpvOpSelect,
                        {output_type_id, output_id, src0, src1, src2});
        case Opcode::add_f32:
            if (!operand_id(instruction.src0, src0) ||
                !operand_id(instruction.src1, src1)) return false;
            return emit(SpvOpFAdd, {output_type_id, output_id, src0, src1});
        case Opcode::subtract_f32:
            if (!operand_id(instruction.src0, src0) ||
                !operand_id(instruction.src1, src1)) return false;
            return emit(SpvOpFSub, {output_type_id, output_id, src0, src1});
        case Opcode::multiply_f32:
            if (!operand_id(instruction.src0, src0) ||
                !operand_id(instruction.src1, src1)) return false;
            return emit(SpvOpFMul, {output_type_id, output_id, src0, src1});
        case Opcode::negate_f32:
            if (!operand_id(instruction.src0, src0)) return false;
            return emit(SpvOpFNegate, {output_type_id, output_id, src0});
        case Opcode::parameter_u32:
        case Opcode::parameter_bool:
        case Opcode::constant_u32:
        case Opcode::constant_bool:
        case Opcode::parameter_f32:
        case Opcode::constant_f32:
            return true;
        }
        return false;
    };

    for (const rift::ir::BasicBlock& block : function.blocks) {
        std::uint32_t block_id = 0U;
        if (!lookup_block(block.id, block_id) ||
            !emit(SpvOpLabel, {block_id})) {
            result.words.clear();
            return result;
        }

        for (const rift::ir::PhiNode& phi : block.phis) {
            std::uint32_t phi_result = 0U;
            if (!lookup_value(phi.result, phi_result)) {
                result.words.clear();
                return result;
            }
            std::vector<std::uint32_t> operands{
                type_id(phi.type), phi_result};
            for (const rift::ir::PhiIncoming& incoming : phi.incoming) {
                std::uint32_t incoming_value = 0U;
                std::uint32_t incoming_block = 0U;
                if (!lookup_value(incoming.value, incoming_value) ||
                    !lookup_block(incoming.predecessor, incoming_block)) {
                    result.words.clear();
                    return result;
                }
                operands.push_back(incoming_value);
                operands.push_back(incoming_block);
            }
            if (!emit(SpvOpPhi, operands)) {
                result.words.clear();
                return result;
            }
        }

        for (const Instruction& instruction : block.instructions) {
            if (!emit_value_instruction(instruction)) {
                if (result.diagnostics.empty()) {
                    fail("failed to emit a GraphFunction scalar instruction");
                }
                result.words.clear();
                return result;
            }
        }

        if (block.merge_block != rift::ir::kInvalidBlock) {
            std::uint32_t merge = 0U;
            if (!lookup_block(block.merge_block, merge)) {
                result.words.clear();
                return result;
            }
            if (block.continue_block == rift::ir::kInvalidBlock) {
                if (!emit(SpvOpSelectionMerge,
                          {merge,
                           static_cast<std::uint32_t>(
                               SpvSelectionControlMaskNone)})) {
                    result.words.clear();
                    return result;
                }
            } else {
                std::uint32_t continue_target = 0U;
                if (!lookup_block(block.continue_block, continue_target) ||
                    !emit(SpvOpLoopMerge,
                          {merge, continue_target,
                           static_cast<std::uint32_t>(SpvLoopControlMaskNone)})) {
                    result.words.clear();
                    return result;
                }
            }
        }

        const rift::ir::Terminator& terminator = block.terminator;
        switch (terminator.kind) {
        case rift::ir::TerminatorKind::branch: {
            std::uint32_t target = 0U;
            if (!lookup_block(terminator.target, target) ||
                !emit(SpvOpBranch, {target})) {
                result.words.clear();
                return result;
            }
            break;
        }
        case rift::ir::TerminatorKind::conditional_branch: {
            std::uint32_t condition = 0U;
            std::uint32_t true_target = 0U;
            std::uint32_t false_target = 0U;
            if (!lookup_value(terminator.condition, condition) ||
                !lookup_block(terminator.true_target, true_target) ||
                !lookup_block(terminator.false_target, false_target) ||
                !emit(SpvOpBranchConditional,
                      {condition, true_target, false_target})) {
                result.words.clear();
                return result;
            }
            break;
        }
        case rift::ir::TerminatorKind::switch_branch: {
            std::uint32_t selector = 0U;
            std::uint32_t default_target = 0U;
            if (!lookup_value(terminator.selector, selector) ||
                !lookup_block(terminator.target, default_target)) {
                result.words.clear();
                return result;
            }
            std::vector<std::uint32_t> operands{selector, default_target};
            operands.reserve(2U + terminator.switch_cases.size() * 2U);
            for (const rift::ir::SwitchCase& switch_case :
                 terminator.switch_cases) {
                std::uint32_t case_target = 0U;
                if (!lookup_block(switch_case.target, case_target)) {
                    result.words.clear();
                    return result;
                }
                operands.push_back(switch_case.literal);
                operands.push_back(case_target);
            }
            if (!emit(SpvOpSwitch, operands)) {
                result.words.clear();
                return result;
            }
            break;
        }
        case rift::ir::TerminatorKind::return_value: {
            std::uint32_t value = 0U;
            if (!lookup_value(terminator.return_value, value) ||
                !emit(SpvOpReturnValue, {value})) {
                result.words.clear();
                return result;
            }
            break;
        }
        case rift::ir::TerminatorKind::return_void:
            if (!emit(SpvOpReturn, {})) {
                result.words.clear();
                return result;
            }
            break;
        case rift::ir::TerminatorKind::unreachable:
            if (!emit(SpvOpUnreachable, {})) {
                result.words.clear();
                return result;
            }
            break;
        }
    }

    if (!emit(SpvOpFunctionEnd, {})) {
        result.words.clear();
        return result;
    }

    result.words[3] = next_id;

    spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_4);
    tools.SetMessageConsumer(
        [&result](const spv_message_level_t,
                  const char*,
                  const spv_position_t& position,
                  const char* message) {
            result.diagnostics.push_back(
                "emitted SPIR-V validation at word " +
                std::to_string(position.index) + ": " +
                (message == nullptr ? "unknown diagnostic" : message));
        });
    if (!tools.Validate(result.words)) {
        if (result.diagnostics.empty()) {
            fail("SPIRV-Tools rejected the emitted module");
        }
        result.words.clear();
        return result;
    }

    result.success = true;
    return result;
}

} // namespace rift::spirv
