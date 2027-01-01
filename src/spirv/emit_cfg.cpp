#include "rift/spirv/emit_cfg.hpp"

#include <spirv-tools/libspirv.hpp>
#include <spirv/unified1/spirv.h>

#include <array>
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
    case Opcode::dot_u8x4_unsigned:
    case Opcode::dot_u8x4_unsigned_scalar:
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

bool uses_packed_unsigned_dot_product(const GraphFunction& function) {
    for (const rift::ir::BasicBlock& block : function.blocks) {
        for (const Instruction& instruction : block.instructions) {
            if (instruction.opcode == Opcode::dot_u8x4_unsigned) return true;
        }
    }
    return false;
}

bool uses_scalar_unsigned_dot_product(const GraphFunction& function) {
    for (const rift::ir::BasicBlock& block : function.blocks) {
        for (const Instruction& instruction : block.instructions) {
            if (instruction.opcode == Opcode::dot_u8x4_unsigned_scalar) return true;
        }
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
        !allocate(stub_function_id, "entry function") ||
        !allocate(helper_function_id, "helper function") ||
        !allocate(stub_block_id, "entry basic block")) {
        return result;
    }
    // The no-argument void helper has the exact same function type as the
    // compute entry stub. SPIR-V requires unique non-aggregate type declarations,
    // so share one result ID instead of emitting duplicate OpTypeFunction types.
    if (function.returns_void && function.parameters.empty()) {
        helper_function_type = stub_function_type;
    } else if (!allocate(helper_function_type, "helper function type")) {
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

    std::array<std::uint32_t, 4U> scalar_dot_constant_ids{};
    const bool has_scalar_dot = uses_scalar_unsigned_dot_product(function);
    if (has_scalar_dot) {
        for (std::uint32_t& id : scalar_dot_constant_ids) {
            if (!allocate(id, "scalar packed-dot constant ID")) return result;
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
              {static_cast<std::uint32_t>(SpvCapabilityShader)})) {
        result.words.clear();
        return result;
    }
    if (uses_packed_unsigned_dot_product(function)) {
        const std::vector<std::uint32_t> extension_name =
            pack_string("SPV_KHR_integer_dot_product");
        if (!emit(SpvOpCapability,
                  {static_cast<std::uint32_t>(SpvCapabilityDotProductKHR)}) ||
            !emit(SpvOpCapability,
                  {static_cast<std::uint32_t>(
                      SpvCapabilityDotProductInput4x8BitPackedKHR)}) ||
            !emit(SpvOpExtension, extension_name)) {
            result.words.clear();
            return result;
        }
    }
    if (!emit(SpvOpMemoryModel,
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
    if (helper_function_type != stub_function_type &&
        !emit(SpvOpTypeFunction, helper_type_operands)) {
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

    if (has_scalar_dot) {
        constexpr std::array<std::uint32_t, 4U> constants{0xffU, 8U, 16U, 24U};
        for (std::size_t i=0U;i<scalar_dot_constant_ids.size();++i) {
            if (!emit(SpvOpConstant,{types.u32_type,scalar_dot_constant_ids[i],constants[i]})) { result.words.clear(); return result; }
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
        case Opcode::dot_u8x4_unsigned_scalar: {
            if (!operand_id(instruction.src0,src0) || !operand_id(instruction.src1,src1)) return false;
            std::array<std::uint32_t,4U> products{};
            const std::array<std::uint32_t,4U> shifts{0U,scalar_dot_constant_ids[1],scalar_dot_constant_ids[2],scalar_dot_constant_ids[3]};
            for(std::size_t lane=0U;lane<4U;++lane) {
                std::uint32_t lhs=src0,rhs=src1;
                if(lane!=0U) {
                    std::uint32_t ls=0U,rs=0U;
                    if(!allocate(ls,"scalar dot lhs shift") || !allocate(rs,"scalar dot rhs shift") ||
                       !emit(SpvOpShiftRightLogical,{types.u32_type,ls,src0,shifts[lane]}) ||
                       !emit(SpvOpShiftRightLogical,{types.u32_type,rs,src1,shifts[lane]})) return false;
                    lhs=ls; rhs=rs;
                }
                std::uint32_t lb=0U,rb=0U;
                if(!allocate(lb,"scalar dot lhs byte") || !allocate(rb,"scalar dot rhs byte") ||
                   !emit(SpvOpBitwiseAnd,{types.u32_type,lb,lhs,scalar_dot_constant_ids[0]}) ||
                   !emit(SpvOpBitwiseAnd,{types.u32_type,rb,rhs,scalar_dot_constant_ids[0]}) ||
                   !allocate(products[lane],"scalar dot product") ||
                   !emit(SpvOpIMul,{types.u32_type,products[lane],lb,rb})) return false;
            }
            std::uint32_t a=0U,b=0U;
            if(!allocate(a,"scalar dot sum 0") || !allocate(b,"scalar dot sum 1") ||
               !emit(SpvOpIAdd,{types.u32_type,a,products[0],products[1]}) ||
               !emit(SpvOpIAdd,{types.u32_type,b,products[2],products[3]})) return false;
            return emit(SpvOpIAdd,{output_type_id,output_id,a,b});
        }
        case Opcode::dot_u8x4_unsigned:
            if (!operand_id(instruction.src0, src0) ||
                !operand_id(instruction.src1, src1)) return false;
            return emit(SpvOpUDotKHR,
                        {output_type_id, output_id, src0, src1,
                         static_cast<std::uint32_t>(
                             SpvPackedVectorFormatPackedVectorFormat4x8BitKHR)});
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
        case Opcode::dot_u8x4_unsigned_scalar:
            return false;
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

CfgEmissionResult emit_cfg_compute_module(
    const GraphFunction& function,
    const std::uint32_t input_value,
    const bool input_from_storage_buffer) {
    CfgEmissionResult result;
    if (function.returns_void || function.return_type != ValueType::u32 ||
        function.parameters.size() != 1U ||
        function.parameters.front() != ValueType::u32) {
        result.diagnostics.emplace_back(
            "compute wrapper requires exactly one u32 parameter and a u32 return value");
        return result;
    }

    CfgEmissionResult base = emit_cfg_module(function);
    if (!base.success || base.words.size() < 5U) return base;

    std::uint32_t u32_type_id = 0U;
    std::uint32_t helper_function_id = 0U;
    std::size_t function_count = 0U;
    std::size_t first_type_offset = 0U;
    std::size_t first_constant_offset = 0U;
    std::size_t first_function_offset = 0U;

    for (std::size_t offset = 5U; offset < base.words.size();) {
        const std::uint32_t header = base.words[offset];
        const std::uint32_t word_count = header >> 16U;
        const auto opcode = static_cast<SpvOp>(header & 0xffffU);
        if (word_count == 0U ||
            static_cast<std::size_t>(word_count) > base.words.size() - offset) {
            result.diagnostics.emplace_back("malformed instruction in base SPIR-V module");
            return result;
        }
        if (first_type_offset == 0U &&
            (opcode == SpvOpTypeVoid || opcode == SpvOpTypeInt ||
             opcode == SpvOpTypeBool || opcode == SpvOpTypeFloat ||
             opcode == SpvOpTypeFunction)) {
            first_type_offset = offset;
        }
        if (first_constant_offset == 0U &&
            (opcode == SpvOpConstant || opcode == SpvOpConstantTrue ||
             opcode == SpvOpConstantFalse)) {
            first_constant_offset = offset;
        }
        if (opcode == SpvOpTypeInt && word_count == 4U &&
            base.words[offset + 2U] == 32U &&
            base.words[offset + 3U] == 0U) {
            u32_type_id = base.words[offset + 1U];
        }
        if (opcode == SpvOpFunction && word_count == 5U) {
            ++function_count;
            if (function_count == 2U) {
                helper_function_id = base.words[offset + 2U];
            } else if (function_count == 1U) {
                first_function_offset = offset;
            }
        }
        offset += static_cast<std::size_t>(word_count);
    }

    if (u32_type_id == 0U || helper_function_id == 0U ||
        function_count != 2U || first_type_offset == 0U ||
        first_function_offset == 0U) {
        result.diagnostics.emplace_back(
            "could not locate u32 type and helper function in base SPIR-V");
        return result;
    }
    if (first_constant_offset == 0U) first_constant_offset = first_function_offset;

    std::uint32_t next_id = base.words[3U];
    std::uint32_t block_type_id = 0U;
    std::uint32_t block_pointer_type_id = 0U;
    std::uint32_t member_pointer_type_id = 0U;
    std::uint32_t buffer_variable_id = 0U;
    std::uint32_t member_index_id = 0U;
    std::uint32_t argument_id = 0U;
    std::uint32_t output_pointer_id = 0U;
    std::uint32_t call_result_id = 0U;
    std::uint32_t loaded_argument_id = 0U;
    const auto allocate = [&next_id, &result](std::uint32_t& id,
                                               const char* description) {
        if (!allocate_id(next_id, id)) {
            result.diagnostics.push_back(
                std::string{"SPIR-V ID space exhausted while allocating "} +
                description);
            return false;
        }
        return true;
    };
    if (!allocate(block_type_id, "storage block type") ||
        !allocate(block_pointer_type_id, "storage block pointer type") ||
        !allocate(member_pointer_type_id, "storage member pointer type") ||
        !allocate(buffer_variable_id, "storage buffer variable") ||
        !allocate(member_index_id, "storage member index") ||
        !allocate(argument_id, "compute helper argument") ||
        !allocate(output_pointer_id, "storage output pointer") ||
        !allocate(call_result_id, "compute helper call result")) {
        return result;
    }
    if (input_from_storage_buffer &&
        !allocate(loaded_argument_id, "storage buffer input value")) {
        return result;
    }

    const auto make_instruction = [](const SpvOp opcode,
                                     const std::vector<std::uint32_t>& operands) {
        std::vector<std::uint32_t> words;
        const std::size_t count = operands.size() + 1U;
        if (count > static_cast<std::size_t>(kMaxInstructionWordCount)) return words;
        words.reserve(count);
        words.push_back((static_cast<std::uint32_t>(count) << 16U) |
                        static_cast<std::uint32_t>(opcode));
        words.insert(words.end(), operands.begin(), operands.end());
        return words;
    };

    std::vector<std::uint32_t> annotations;
    const auto append_annotation = [&annotations, &make_instruction](
        const SpvOp opcode, const std::vector<std::uint32_t>& operands) {
        const std::vector<std::uint32_t> words = make_instruction(opcode, operands);
        if (words.empty()) return false;
        annotations.insert(annotations.end(), words.begin(), words.end());
        return true;
    };
    if (!append_annotation(SpvOpDecorate,
                           {block_type_id,
                            static_cast<std::uint32_t>(SpvDecorationBlock)}) ||
        !append_annotation(SpvOpMemberDecorate,
                           {block_type_id, 0U,
                            static_cast<std::uint32_t>(SpvDecorationOffset), 0U}) ||
        !append_annotation(SpvOpDecorate,
                           {buffer_variable_id,
                            static_cast<std::uint32_t>(SpvDecorationDescriptorSet), 0U}) ||
        !append_annotation(SpvOpDecorate,
                           {buffer_variable_id,
                            static_cast<std::uint32_t>(SpvDecorationBinding), 0U})) {
        result.diagnostics.emplace_back("failed to encode storage buffer decorations");
        return result;
    }

    std::vector<std::uint32_t> extra_types;
    const auto append_type = [&extra_types, &make_instruction](
        const SpvOp opcode, const std::vector<std::uint32_t>& operands) {
        const std::vector<std::uint32_t> words = make_instruction(opcode, operands);
        if (words.empty()) return false;
        extra_types.insert(extra_types.end(), words.begin(), words.end());
        return true;
    };
    if (!append_type(SpvOpTypeStruct, {block_type_id, u32_type_id}) ||
        !append_type(SpvOpTypePointer,
                     {block_pointer_type_id,
                      static_cast<std::uint32_t>(SpvStorageClassStorageBuffer),
                      block_type_id}) ||
        !append_type(SpvOpTypePointer,
                     {member_pointer_type_id,
                      static_cast<std::uint32_t>(SpvStorageClassStorageBuffer),
                      u32_type_id})) {
        result.diagnostics.emplace_back("failed to encode storage buffer types");
        return result;
    }

    std::vector<std::uint32_t> globals;
    const auto append_global = [&globals, &make_instruction](
        const SpvOp opcode, const std::vector<std::uint32_t>& operands) {
        const std::vector<std::uint32_t> words = make_instruction(opcode, operands);
        if (words.empty()) return false;
        globals.insert(globals.end(), words.begin(), words.end());
        return true;
    };
    if (!append_global(SpvOpConstant, {u32_type_id, member_index_id, 0U}) ||
        (!input_from_storage_buffer &&
         !append_global(SpvOpConstant, {u32_type_id, argument_id, input_value})) ||
        !append_global(SpvOpVariable,
                       {block_pointer_type_id, buffer_variable_id,
                        static_cast<std::uint32_t>(SpvStorageClassStorageBuffer)})) {
        result.diagnostics.emplace_back("failed to encode storage buffer globals");
        return result;
    }

    const std::vector<std::uint32_t> access_chain =
        make_instruction(SpvOpAccessChain,
                         {member_pointer_type_id, output_pointer_id,
                          buffer_variable_id, member_index_id});
    const std::vector<std::uint32_t> load_argument = input_from_storage_buffer
        ? make_instruction(SpvOpLoad,
                           {u32_type_id, loaded_argument_id, output_pointer_id})
        : std::vector<std::uint32_t>{};
    const std::uint32_t function_argument_id =
        input_from_storage_buffer ? loaded_argument_id : argument_id;
    const std::vector<std::uint32_t> function_call =
        make_instruction(SpvOpFunctionCall,
                         {u32_type_id, call_result_id, helper_function_id,
                          function_argument_id});
    const std::vector<std::uint32_t> store =
        make_instruction(SpvOpStore, {output_pointer_id, call_result_id});
    const std::vector<std::uint32_t> return_instruction =
        make_instruction(SpvOpReturn, {});
    if (access_chain.empty() ||
        (input_from_storage_buffer && load_argument.empty()) ||
        function_call.empty() || store.empty() || return_instruction.empty()) {
        result.diagnostics.emplace_back("failed to encode executable compute entry body");
        return result;
    }

    result.words.reserve(base.words.size() + annotations.size() +
                         extra_types.size() + globals.size() +
                         access_chain.size() + load_argument.size() +
                         function_call.size() + store.size());
    result.words.insert(result.words.end(), base.words.begin(), base.words.begin() + 5);

    bool annotations_inserted = false;
    bool types_inserted = false;
    bool globals_inserted = false;
    bool in_entry = false;
    bool entry_return_replaced = false;
    std::size_t function_index = 0U;

    for (std::size_t offset = 5U; offset < base.words.size();) {
        const std::uint32_t header = base.words[offset];
        const std::uint32_t word_count = header >> 16U;
        const auto opcode = static_cast<SpvOp>(header & 0xffffU);
        if (word_count == 0U ||
            static_cast<std::size_t>(word_count) > base.words.size() - offset) {
            result.diagnostics.emplace_back("malformed instruction while rebuilding compute module");
            result.words.clear();
            return result;
        }
        const std::size_t count = static_cast<std::size_t>(word_count);

        if (!annotations_inserted && offset == first_type_offset) {
            result.words.insert(result.words.end(), annotations.begin(), annotations.end());
            annotations_inserted = true;
        }
        if (!types_inserted && offset == first_constant_offset) {
            result.words.insert(result.words.end(), extra_types.begin(), extra_types.end());
            types_inserted = true;
        }
        if (!globals_inserted && opcode == SpvOpFunction) {
            if (!types_inserted) {
                result.words.insert(result.words.end(), extra_types.begin(), extra_types.end());
                types_inserted = true;
            }
            result.words.insert(result.words.end(), globals.begin(), globals.end());
            globals_inserted = true;
        }
        if (opcode == SpvOpFunction) {
            ++function_index;
            if (function_index == 1U) in_entry = true;
        }
        if (opcode == SpvOpReturn && in_entry && !entry_return_replaced) {
            result.words.insert(result.words.end(), access_chain.begin(), access_chain.end());
            if (input_from_storage_buffer) {
                result.words.insert(
                    result.words.end(), load_argument.begin(), load_argument.end());
            }
            result.words.insert(result.words.end(), function_call.begin(), function_call.end());
            result.words.insert(result.words.end(), store.begin(), store.end());
            result.words.insert(result.words.end(), return_instruction.begin(), return_instruction.end());
            entry_return_replaced = true;
            offset += count;
            continue;
        }
        result.words.insert(result.words.end(),
                            base.words.begin() + static_cast<std::ptrdiff_t>(offset),
                            base.words.begin() + static_cast<std::ptrdiff_t>(offset + count));
        if (opcode == SpvOpFunctionEnd && in_entry) in_entry = false;
        offset += count;
    }

    if (!annotations_inserted || !types_inserted ||
        !globals_inserted || !entry_return_replaced) {
        result.diagnostics.emplace_back(
            "could not inject executable compute wrapper into SPIR-V module");
        result.words.clear();
        return result;
    }

    result.words[1U] = 0x00010300U;
    result.words[3U] = next_id;

    spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_1);
    tools.SetMessageConsumer(
        [&result](const spv_message_level_t, const char*,
                  const spv_position_t& position, const char* message) {
            result.diagnostics.push_back(
                "Vulkan 1.1 compute SPIR-V validation at word " +
                std::to_string(position.index) + ": " +
                (message == nullptr ? "unknown diagnostic" : message));
        });
    if (!tools.Validate(result.words)) {
        if (result.diagnostics.empty()) {
            result.diagnostics.emplace_back(
                "SPIRV-Tools rejected executable Vulkan 1.1 compute module");
        }
        result.words.clear();
        return result;
    }

    result.success = true;
    return result;
}


CfgEmissionResult emit_cfg_compute_array_module(
    const GraphFunction& function,
    const std::uint32_t local_size_x,
    const bool separate_input_output_bindings) {
    CfgEmissionResult result;
    if (local_size_x == 0U || local_size_x > 1024U) {
        result.diagnostics.emplace_back(
            "compute array wrapper local_size_x must be in [1, 1024]");
        return result;
    }

    result = emit_cfg_compute_module(function, 0U, true);
    if (!result.success || result.words.size() < 5U) return result;

    std::uint32_t u32_type_id = 0U;
    std::uint32_t block_type_id = 0U;
    std::uint32_t buffer_variable_id = 0U;
    std::uint32_t buffer_pointer_type_id = 0U;
    std::uint32_t member_index_id = 0U;
    std::uint32_t separate_output_buffer_variable_id = 0U;
    std::uint32_t separate_output_pointer_id = 0U;
    std::uint32_t output_pointer_type_id = 0U;
    std::uint32_t output_pointer_id = 0U;
    std::uint32_t entry_point_id = 0U;
    std::size_t first_type_offset = 0U;
    std::size_t block_type_offset = 0U;
    std::size_t first_function_offset = 0U;
    std::size_t output_access_offset = 0U;
    std::size_t output_store_offset = 0U;

    for (std::size_t offset = 5U; offset < result.words.size();) {
        const std::uint32_t count = result.words[offset] >> 16U;
        const auto opcode =
            static_cast<SpvOp>(result.words[offset] & 0xffffU);
        if (count == 0U ||
            static_cast<std::size_t>(count) > result.words.size() - offset) {
            result.diagnostics.emplace_back(
                "malformed instruction while extending compute wrapper");
            result.words.clear();
            result.success = false;
            return result;
        }
        if (first_type_offset == 0U &&
            (opcode == SpvOpTypeVoid || opcode == SpvOpTypeInt ||
             opcode == SpvOpTypeBool || opcode == SpvOpTypeFloat ||
             opcode == SpvOpTypeFunction)) {
            first_type_offset = offset;
        }
        if (opcode == SpvOpTypeInt && count == 4U &&
            result.words[offset + 2U] == 32U &&
            result.words[offset + 3U] == 0U) {
            u32_type_id = result.words[offset + 1U];
        }
        if (opcode == SpvOpTypeStruct && count == 3U &&
            result.words[offset + 2U] == u32_type_id) {
            block_type_id = result.words[offset + 1U];
            block_type_offset = offset;
        }
        if (opcode == SpvOpVariable && count == 4U &&
            result.words[offset + 3U] ==
                static_cast<std::uint32_t>(SpvStorageClassStorageBuffer)) {
            buffer_pointer_type_id = result.words[offset + 1U];
            buffer_variable_id = result.words[offset + 2U];
        }
        if (opcode == SpvOpEntryPoint && count >= 4U) {
            entry_point_id = result.words[offset + 2U];
        }
        if (opcode == SpvOpFunction && first_function_offset == 0U) {
            first_function_offset = offset;
        }
        if (opcode == SpvOpAccessChain && count == 5U &&
            result.words[offset + 3U] == buffer_variable_id &&
            buffer_variable_id != 0U) {
            output_pointer_type_id = result.words[offset + 1U];
            output_pointer_id = result.words[offset + 2U];
            member_index_id = result.words[offset + 4U];
            output_access_offset = offset;
        }
        if (opcode == SpvOpStore && count >= 3U &&
            result.words[offset + 1U] == output_pointer_id &&
            output_pointer_id != 0U) {
            output_store_offset = offset;
        }
        offset += static_cast<std::size_t>(count);
    }

    // The global variable and access chain can appear after their declarations
    // in the instruction stream, so resolve the access chain in a second pass.
    if (u32_type_id == 0U || block_type_id == 0U ||
        block_type_offset == 0U || buffer_variable_id == 0U ||
        buffer_pointer_type_id == 0U || entry_point_id == 0U ||
        first_type_offset == 0U || first_function_offset == 0U ||
        output_access_offset == 0U || output_pointer_type_id == 0U ||
        output_pointer_id == 0U ||
        (separate_input_output_bindings && output_store_offset == 0U)) {
        result.diagnostics.emplace_back(
            "could not locate scalar storage wrapper declarations");
        result.words.clear();
        result.success = false;
        return result;
    }

    std::uint32_t next_id = result.words[3U];
    const auto allocate = [&next_id](std::uint32_t& id) {
        if (next_id == 0U ||
            next_id >= std::numeric_limits<std::uint32_t>::max()) {
            return false;
        }
        id = next_id++;
        return true;
    };
    std::uint32_t runtime_array_type_id = 0U;
    std::uint32_t vector_type_id = 0U;
    std::uint32_t input_vector_pointer_type_id = 0U;
    std::uint32_t input_u32_pointer_type_id = 0U;
    std::uint32_t global_id_variable_id = 0U;
    std::uint32_t global_x_pointer_id = 0U;
    std::uint32_t global_x_value_id = 0U;
    if (!allocate(runtime_array_type_id) ||
        !allocate(vector_type_id) ||
        !allocate(input_vector_pointer_type_id) ||
        !allocate(input_u32_pointer_type_id) ||
        !allocate(global_id_variable_id) ||
        !allocate(global_x_pointer_id) ||
        !allocate(global_x_value_id) ||
        (separate_input_output_bindings &&
         (!allocate(separate_output_buffer_variable_id) ||
          !allocate(separate_output_pointer_id)))) {
        result.diagnostics.emplace_back(
            "SPIR-V ID space exhausted while building invocation-indexed wrapper");
        result.words.clear();
        result.success = false;
        return result;
    }

    const auto make_instruction = [](
        const SpvOp opcode, const std::vector<std::uint32_t>& operands) {
        std::vector<std::uint32_t> words;
        const std::size_t count = operands.size() + 1U;
        if (count > static_cast<std::size_t>(kMaxInstructionWordCount)) {
            return words;
        }
        words.reserve(count);
        words.push_back(
            (static_cast<std::uint32_t>(count) << 16U) |
            static_cast<std::uint32_t>(opcode));
        words.insert(words.end(), operands.begin(), operands.end());
        return words;
    };

    std::vector<std::uint32_t> annotations;
    const auto append_annotation = [&](
        const SpvOp opcode, const std::vector<std::uint32_t>& operands) {
        const auto words = make_instruction(opcode, operands);
        if (words.empty()) return false;
        annotations.insert(annotations.end(), words.begin(), words.end());
        return true;
    };
    if (!append_annotation(
            SpvOpDecorate,
            {runtime_array_type_id,
             static_cast<std::uint32_t>(SpvDecorationArrayStride), 4U}) ||
        !append_annotation(
            SpvOpDecorate,
            {global_id_variable_id,
             static_cast<std::uint32_t>(SpvDecorationBuiltIn),
             static_cast<std::uint32_t>(SpvBuiltInGlobalInvocationId)})) {
        result.diagnostics.emplace_back(
            "failed to encode invocation-indexed decorations");
        result.words.clear();
        result.success = false;
        return result;
    }
    if (separate_input_output_bindings &&
        (!append_annotation(
             SpvOpDecorate,
             {buffer_variable_id,
              static_cast<std::uint32_t>(SpvDecorationNonWritable)}) ||
         !append_annotation(
             SpvOpDecorate,
             {separate_output_buffer_variable_id,
              static_cast<std::uint32_t>(SpvDecorationDescriptorSet), 0U}) ||
         !append_annotation(
             SpvOpDecorate,
             {separate_output_buffer_variable_id,
              static_cast<std::uint32_t>(SpvDecorationBinding), 1U}) ||
         !append_annotation(
             SpvOpDecorate,
             {separate_output_buffer_variable_id,
              static_cast<std::uint32_t>(SpvDecorationNonReadable)}))) {
        result.diagnostics.emplace_back(
            "failed to encode separate input/output storage decorations");
        result.words.clear();
        result.success = false;
        return result;
    }

    std::vector<std::uint32_t> types;
    const auto append_type = [&](
        const SpvOp opcode, const std::vector<std::uint32_t>& operands) {
        const auto words = make_instruction(opcode, operands);
        if (words.empty()) return false;
        types.insert(types.end(), words.begin(), words.end());
        return true;
    };
    if (!append_type(SpvOpTypeRuntimeArray,
                     {runtime_array_type_id, u32_type_id}) ||
        !append_type(SpvOpTypeVector,
                     {vector_type_id, u32_type_id, 3U}) ||
        !append_type(SpvOpTypePointer,
                     {input_vector_pointer_type_id,
                      static_cast<std::uint32_t>(SpvStorageClassInput),
                      vector_type_id}) ||
        !append_type(SpvOpTypePointer,
                     {input_u32_pointer_type_id,
                      static_cast<std::uint32_t>(SpvStorageClassInput),
                      u32_type_id})) {
        result.diagnostics.emplace_back(
            "failed to encode invocation-indexed types");
        result.words.clear();
        result.success = false;
        return result;
    }

    const auto global_id_variable = make_instruction(
        SpvOpVariable,
        {input_vector_pointer_type_id, global_id_variable_id,
         static_cast<std::uint32_t>(SpvStorageClassInput)});
    const auto global_x_access = make_instruction(
        SpvOpAccessChain,
        {input_u32_pointer_type_id, global_x_pointer_id,
         global_id_variable_id, member_index_id});
    const auto global_x_load = make_instruction(
        SpvOpLoad,
        {u32_type_id, global_x_value_id, global_x_pointer_id});
    const auto separate_output_buffer_variable = separate_input_output_bindings
        ? make_instruction(
              SpvOpVariable,
              {buffer_pointer_type_id, separate_output_buffer_variable_id,
               static_cast<std::uint32_t>(SpvStorageClassStorageBuffer)})
        : std::vector<std::uint32_t>{};
    const auto separate_output_access = separate_input_output_bindings
        ? make_instruction(
              SpvOpAccessChain,
              {output_pointer_type_id, separate_output_pointer_id,
               separate_output_buffer_variable_id, member_index_id,
               global_x_value_id})
        : std::vector<std::uint32_t>{};
    if (global_id_variable.empty() || global_x_access.empty() ||
        global_x_load.empty() ||
        (separate_input_output_bindings &&
         (separate_output_buffer_variable.empty() ||
          separate_output_access.empty()))) {
        result.diagnostics.emplace_back(
            "failed to encode GlobalInvocationId access");
        result.words.clear();
        result.success = false;
        return result;
    }

    std::vector<std::uint32_t> rebuilt;
    rebuilt.reserve(result.words.size() + annotations.size() + types.size() +
                    global_id_variable.size() + global_x_access.size() +
                    global_x_load.size() +
                    separate_output_buffer_variable.size() +
                    separate_output_access.size() + 12U);
    rebuilt.insert(rebuilt.end(), result.words.begin(),
                   result.words.begin() + 5);

    bool annotations_added = false;
    bool types_added = false;
    bool input_variable_added = false;
    bool entry_point_extended = false;
    bool input_index_added = false;
    bool output_store_rewritten = false;
    for (std::size_t offset = 5U; offset < result.words.size();) {
        const std::uint32_t count = result.words[offset] >> 16U;
        const auto opcode =
            static_cast<SpvOp>(result.words[offset] & 0xffffU);
        const std::size_t word_count = static_cast<std::size_t>(count);

        if (!annotations_added && offset == first_type_offset) {
            rebuilt.insert(rebuilt.end(), annotations.begin(), annotations.end());
            annotations_added = true;
        }
        if (!types_added && offset == block_type_offset) {
            rebuilt.insert(rebuilt.end(), types.begin(), types.end());
            types_added = true;
        }
        if (opcode == SpvOpEntryPoint &&
            result.words[offset + 2U] == entry_point_id) {
            std::vector<std::uint32_t> entry(
                result.words.begin() + static_cast<std::ptrdiff_t>(offset),
                result.words.begin() +
                    static_cast<std::ptrdiff_t>(offset + word_count));
            bool string_ended = false;
            for (std::size_t index = 3U; index < entry.size(); ++index) {
                const std::uint32_t word = entry[index];
                if ((word & 0xff000000U) == 0U ||
                    (word & 0x00ff0000U) == 0U ||
                    (word & 0x0000ff00U) == 0U ||
                    (word & 0x000000ffU) == 0U) {
                    // A zero byte terminates the packed entry-point name.
                    entry.insert(entry.begin() +
                                     static_cast<std::ptrdiff_t>(index + 1U),
                                 global_id_variable_id);
                    string_ended = true;
                    break;
                }
            }
            if (!string_ended) {
                result.diagnostics.emplace_back(
                    "could not locate entry-point string terminator");
                result.words.clear();
                result.success = false;
                return result;
            }
            entry[0] =
                (static_cast<std::uint32_t>(entry.size()) << 16U) |
                static_cast<std::uint32_t>(SpvOpEntryPoint);
            rebuilt.insert(rebuilt.end(), entry.begin(), entry.end());
            entry_point_extended = true;
            offset += word_count;
            continue;
        }
        if (opcode == SpvOpExecutionMode &&
            result.words[offset + 1U] == entry_point_id &&
            result.words[offset + 2U] ==
                static_cast<std::uint32_t>(SpvExecutionModeLocalSize) &&
            word_count >= 6U) {
            rebuilt.insert(
                rebuilt.end(),
                result.words.begin() + static_cast<std::ptrdiff_t>(offset),
                result.words.begin() + static_cast<std::ptrdiff_t>(offset + word_count));
            rebuilt[rebuilt.size() - word_count + 3U] = local_size_x;
            offset += word_count;
            continue;
        }
        if (opcode == SpvOpTypeStruct &&
            result.words[offset + 1U] == block_type_id) {
            rebuilt.push_back(result.words[offset]);
            rebuilt.push_back(block_type_id);
            rebuilt.push_back(runtime_array_type_id);
            offset += word_count;
            continue;
        }
        if (opcode == SpvOpFunction && !input_variable_added) {
            rebuilt.insert(
                rebuilt.end(), global_id_variable.begin(), global_id_variable.end());
            if (separate_input_output_bindings) {
                rebuilt.insert(
                    rebuilt.end(), separate_output_buffer_variable.begin(),
                    separate_output_buffer_variable.end());
            }
            input_variable_added = true;
        }
        if (opcode == SpvOpAccessChain &&
            result.words[offset + 2U] == output_pointer_id &&
            !input_index_added) {
            rebuilt.insert(rebuilt.end(), global_x_access.begin(), global_x_access.end());
            rebuilt.insert(rebuilt.end(), global_x_load.begin(), global_x_load.end());
            input_index_added = true;
            // Expand the StorageBuffer access chain from struct-member indexing
            // to struct-member plus runtime-array indexing.
            rebuilt.push_back(
                (6U << 16U) | static_cast<std::uint32_t>(SpvOpAccessChain));
            rebuilt.push_back(output_pointer_type_id);
            rebuilt.push_back(output_pointer_id);
            rebuilt.push_back(buffer_variable_id);
            rebuilt.push_back(member_index_id);
            rebuilt.push_back(global_x_value_id);
            offset += word_count;
            continue;
        }
        if (separate_input_output_bindings &&
            opcode == SpvOpStore && offset == output_store_offset &&
            !output_store_rewritten) {
            rebuilt.insert(
                rebuilt.end(), separate_output_access.begin(),
                separate_output_access.end());
            const std::size_t store_begin = rebuilt.size();
            rebuilt.insert(
                rebuilt.end(),
                result.words.begin() + static_cast<std::ptrdiff_t>(offset),
                result.words.begin() +
                    static_cast<std::ptrdiff_t>(offset + word_count));
            rebuilt[store_begin + 1U] = separate_output_pointer_id;
            output_store_rewritten = true;
            offset += word_count;
            continue;
        }

        rebuilt.insert(
            rebuilt.end(),
            result.words.begin() + static_cast<std::ptrdiff_t>(offset),
            result.words.begin() +
                static_cast<std::ptrdiff_t>(offset + word_count));
        offset += word_count;
    }

    if (!annotations_added || !types_added || !input_variable_added ||
        !entry_point_extended || !input_index_added ||
        (separate_input_output_bindings && !output_store_rewritten)) {
        result.diagnostics.emplace_back(
            "could not finish invocation-indexed compute wrapper");
        result.words.clear();
        result.success = false;
        return result;
    }

    rebuilt[3U] = next_id;
    spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_1);
    tools.SetMessageConsumer(
        [&result](const spv_message_level_t, const char*,
                  const spv_position_t& position, const char* message) {
            result.diagnostics.push_back(
                "Vulkan 1.1 invocation-indexed SPIR-V validation at word " +
                std::to_string(position.index) + ": " +
                (message == nullptr ? "unknown diagnostic" : message));
        });
    if (!tools.Validate(rebuilt)) {
        if (result.diagnostics.empty()) {
            result.diagnostics.emplace_back(
                "SPIRV-Tools rejected invocation-indexed compute module");
        }
        result.words.clear();
        result.success = false;
        return result;
    }
    result.words = std::move(rebuilt);
    result.success = true;
    return result;
}


} // namespace rift::spirv
