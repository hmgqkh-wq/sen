#include "rift/spirv/lower_cfg.hpp"

#include "rift/ir/passes.hpp"
#include "limits.hpp"

#include <spirv-tools/libspirv.hpp>
#include <spirv/unified1/spirv.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rift::spirv {
namespace {

using rift::ir::BasicBlock;
using rift::ir::BlockId;
using rift::ir::GraphFunction;
using rift::ir::Instruction;
using rift::ir::Opcode;
using rift::ir::PhiIncoming;
using rift::ir::PhiNode;
using rift::ir::TerminatorKind;
using rift::ir::ValueId;
using rift::ir::ValueType;
using rift::ir::kInvalidValue;

struct ConstantValue final {
    ValueType type{ValueType::u32};
    std::uint32_t bits{0U};
};

struct VectorTypeInfo final {
    ValueId component_type{kInvalidValue};
    std::uint32_t component_count{0U};
};

struct PointerTypeInfo final {
    std::uint32_t storage_class{0U};
    ValueId pointee_type{kInvalidValue};
};

struct BuiltinPointerOrigin final {
    std::uint32_t builtin_raw{0U};
    ValueId pointee_type{kInvalidValue};
    std::optional<std::uint32_t> component_index;
};

struct ArrayTypeInfo final {
    ValueId element_type{kInvalidValue};
    ValueId length_id{kInvalidValue};
    bool runtime_sized{false};
};

struct DescriptorDecorations final {
    std::uint32_t descriptor_set{UINT32_MAX};
    std::uint32_t binding{UINT32_MAX};
    std::uint32_t array_stride{0U};
    bool non_readable{false};
    bool non_writable{false};
};

struct BufferPointerOrigin final {
    std::uint32_t descriptor_set{0U};
    std::uint32_t binding{0U};
    std::uint32_t storage_class{0U};
    ValueId current_type{kInvalidValue};
    std::uint64_t base_offset_bytes{0U};
    ValueId dynamic_index{kInvalidValue};
    std::uint32_t array_stride_bytes{0U};
    std::uint32_t array_length{0U};
    bool access_non_writable{false};
    bool access_non_readable{false};
};

std::uint64_t member_offset_key(
    const ValueId type_id,
    const std::uint32_t member_index) noexcept {
    return (static_cast<std::uint64_t>(type_id) << 32U) |
           static_cast<std::uint64_t>(member_index);
}

rift::ir::Uniformity builtin_uniformity(
    const std::uint32_t builtin) noexcept {
    switch (builtin) {
    case SpvBuiltInWorkgroupSize:
    case SpvBuiltInWorkgroupId:
    case SpvBuiltInNumWorkgroups:
    case SpvBuiltInSubgroupSize:
    case SpvBuiltInNumSubgroups:
    case SpvBuiltInSubgroupId:
    case SpvBuiltInDeviceIndex:
        return rift::ir::Uniformity::uniform;
    case SpvBuiltInGlobalInvocationId:
    case SpvBuiltInLocalInvocationId:
    case SpvBuiltInLocalInvocationIndex:
    case SpvBuiltInSubgroupLocalInvocationId:
        return rift::ir::Uniformity::divergent;
    default:
        return rift::ir::Uniformity::unknown;
    }
}

bool read_operand_word(const spv_parsed_instruction_t& instruction,
                       const std::size_t operand_index,
                       std::uint32_t& value) {
    if (operand_index >= instruction.num_operands) {
        return false;
    }
    const spv_parsed_operand_t& operand = instruction.operands[operand_index];
    const std::size_t offset = static_cast<std::size_t>(operand.offset);
    const std::size_t count = static_cast<std::size_t>(operand.num_words);
    if (count != 1U ||
        offset >= static_cast<std::size_t>(instruction.num_words)) {
        return false;
    }
    value = instruction.words[offset];
    return true;
}

bool decode_literal_string(const spv_parsed_instruction_t& instruction,
                           const std::size_t operand_index,
                           std::string& value) {
    if (operand_index >= instruction.num_operands) {
        return false;
    }
    const spv_parsed_operand_t& operand = instruction.operands[operand_index];
    const std::size_t offset = static_cast<std::size_t>(operand.offset);
    const std::size_t count = static_cast<std::size_t>(operand.num_words);
    if (count == 0U ||
        offset + count > static_cast<std::size_t>(instruction.num_words)) {
        return false;
    }

    value.clear();
    for (std::size_t word_index = 0U; word_index < count; ++word_index) {
        const std::uint32_t word = instruction.words[offset + word_index];
        for (unsigned int byte_index = 0U; byte_index < 4U; ++byte_index) {
            const unsigned int shift = byte_index * 8U;
            const auto byte = static_cast<unsigned char>((word >> shift) & 0xffU);
            if (byte == 0U) {
                return true;
            }
            value.push_back(static_cast<char>(byte));
        }
    }
    return false;
}

void add_diagnostic(CfgLoweringResult& result,
                    const std::size_t instruction_index,
                    std::string message) {
    result.diagnostics.push_back({instruction_index, std::move(message)});
}

void clear_partial_result(CfgLoweringResult& result) {
    result.function = GraphFunction{};
    result.parameter_uniformity.clear();
    result.buffer_loads.clear();
    result.buffer_stores.clear();
    result.memory_barriers.clear();
    for (std::size_t index = 0U; index < result.memory_barriers.size(); ++index) {
        const MemoryBarrierInfo& barrier = result.memory_barriers[index];
        if (!append_ref(barrier.source_block, barrier.source_instruction_index,
                        MemoryEffectOperation::barrier, index)) return false;
    }

    result.memory_effect_phis.clear();
    result.block_memory_effects.clear();
}

enum class MemoryEffectOperation : std::uint8_t {
    load,
    store,
    barrier
};

struct MemoryEffectRef final {
    std::size_t source_instruction_index{0U};
    MemoryEffectOperation operation{MemoryEffectOperation::load};
    std::size_t access_index{0U};
};

bool build_memory_effect_ssa(
    CfgLoweringResult& result,
    std::string& diagnostic) {
    const std::vector<BasicBlock>& blocks = result.function.blocks;
    if (blocks.empty()) {
        diagnostic = "memory effects cannot be attached to an empty CFG";
        return false;
    }

    std::unordered_map<BlockId, std::size_t> block_indices;
    block_indices.reserve(blocks.size());
    for (std::size_t index = 0U; index < blocks.size(); ++index) {
        if (!block_indices.emplace(blocks[index].id, index).second) {
            diagnostic = "memory-effect CFG contains duplicate block IDs";
            return false;
        }
    }

    std::vector<std::vector<std::size_t>> predecessors(blocks.size());
    const auto add_predecessor = [&](const std::size_t source,
                                     const BlockId target) {
        const auto found = block_indices.find(target);
        if (found == block_indices.end()) {
            diagnostic = "memory-effect CFG contains an unknown branch target";
            return false;
        }
        auto& incoming = predecessors[found->second];
        if (std::find(incoming.begin(), incoming.end(), source) == incoming.end())
            incoming.push_back(source);
        return true;
    };

    for (std::size_t source = 0U; source < blocks.size(); ++source) {
        const rift::ir::Terminator& terminator = blocks[source].terminator;
        switch (terminator.kind) {
        case TerminatorKind::branch:
            if (!add_predecessor(source, terminator.target)) return false;
            break;
        case TerminatorKind::conditional_branch:
            if (!add_predecessor(source, terminator.true_target) ||
                !add_predecessor(source, terminator.false_target)) return false;
            break;
        case TerminatorKind::switch_branch:
            if (!add_predecessor(source, terminator.target)) return false;
            for (const rift::ir::SwitchCase& item : terminator.switch_cases)
                if (!add_predecessor(source, item.target)) return false;
            break;
        case TerminatorKind::return_value:
        case TerminatorKind::return_void:
        case TerminatorKind::unreachable:
            break;
        }
    }

    if (!predecessors.front().empty()) {
        diagnostic = "memory-effect entry block unexpectedly has predecessors";
        return false;
    }

    std::vector<std::vector<MemoryEffectRef>> effects_by_block(blocks.size());
    const auto append_ref = [&](const BlockId block,
                                const std::size_t source_index,
                                const MemoryEffectOperation operation,
                                const std::size_t access_index) {
        const auto found = block_indices.find(block);
        if (found == block_indices.end()) {
            diagnostic = "memory operation references an unknown source block";
            return false;
        }
        effects_by_block[found->second].push_back(
            {source_index, operation, access_index});
        return true;
    };

    for (std::size_t index = 0U; index < result.buffer_loads.size(); ++index) {
        const BufferLoadInfo& load = result.buffer_loads[index];
        if (!append_ref(load.source_block, load.source_instruction_index,
                        MemoryEffectOperation::load, index)) return false;
    }
    for (std::size_t index = 0U; index < result.buffer_stores.size(); ++index) {
        const BufferStoreInfo& store = result.buffer_stores[index];
        if (!append_ref(store.source_block, store.source_instruction_index,
                        MemoryEffectOperation::store, index)) return false;
    }

    result.memory_effect_phis.clear();
    result.block_memory_effects.clear();
    result.block_memory_effects.resize(blocks.size());
    MemoryEffectTokenId next_token = 1U;
    const auto allocate_token = [&next_token](MemoryEffectTokenId& token) {
        if (next_token == kInvalidMemoryEffectToken) return false;
        token = next_token++;
        return true;
    };

    // Explicit phis make loop back-edges independent of textual block order.
    for (std::size_t index = 0U; index < blocks.size(); ++index) {
        BlockMemoryEffect& block_effect = result.block_memory_effects[index];
        block_effect.block = blocks[index].id;
        if (index == 0U) {
            block_effect.entry = kInitialMemoryEffectToken;
        } else {
            if (predecessors[index].empty()) {
                diagnostic = "non-entry block has no predecessor for its memory-effect phi";
                return false;
            }
            MemoryEffectPhi phi;
            phi.block = blocks[index].id;
            if (!allocate_token(phi.result)) {
                diagnostic = "memory-effect token ID space is exhausted";
                return false;
            }
            block_effect.entry = phi.result;
            result.memory_effect_phis.push_back(std::move(phi));
        }
    }

    for (std::size_t block_index = 0U;
         block_index < blocks.size(); ++block_index) {
        auto& refs = effects_by_block[block_index];
        std::sort(refs.begin(), refs.end(),
                  [](const MemoryEffectRef& lhs, const MemoryEffectRef& rhs) {
                      return lhs.source_instruction_index <
                             rhs.source_instruction_index;
                  });
        for (std::size_t index = 1U; index < refs.size(); ++index) {
            if (refs[index - 1U].source_instruction_index ==
                refs[index].source_instruction_index) {
                diagnostic = "two memory effects share one source instruction index";
                return false;
            }
        }

        MemoryEffectTokenId current = result.block_memory_effects[block_index].entry;
        for (const MemoryEffectRef& ref : refs) {
            MemoryEffectTokenId output = kInvalidMemoryEffectToken;
            if (!allocate_token(output)) {
                diagnostic = "memory-effect token ID space is exhausted";
                return false;
            }
            switch (ref.operation) {
            case MemoryEffectOperation::load: {
                BufferLoadInfo& load = result.buffer_loads[ref.access_index];
                load.effect_in = current;
                load.effect_out = output;
                break;
            }
            case MemoryEffectOperation::store: {
                BufferStoreInfo& store = result.buffer_stores[ref.access_index];
                store.effect_in = current;
                store.effect_out = output;
                break;
            }
            case MemoryEffectOperation::barrier: {
                MemoryBarrierInfo& barrier =
                    result.memory_barriers[ref.access_index];
                barrier.effect_in = current;
                barrier.effect_out = output;
                break;
            }
            }
            current = output;
        }
        result.block_memory_effects[block_index].exit = current;
    }

    // Fill predecessor tokens after all block exits are known. This supports
    // loop-carried effects and multi-predecessor control-flow joins.
    for (MemoryEffectPhi& phi : result.memory_effect_phis) {
        const auto block = block_indices.find(phi.block);
        if (block == block_indices.end()) {
            diagnostic = "memory-effect phi references an unknown block";
            return false;
        }
        for (const std::size_t predecessor : predecessors[block->second]) {
            phi.incoming.push_back({
                blocks[predecessor].id,
                result.block_memory_effects[predecessor].exit});
        }
        if (phi.incoming.size() != predecessors[block->second].size()) {
            diagnostic = "memory-effect phi is missing a predecessor token";
            return false;
        }
    }
    return true;
}

} // namespace

CfgLoweringResult lower_scalar_cfg_function(
    const std::span<const std::uint32_t> words,
    const std::string_view function_name) {
    CfgLoweringResult result;
    if (function_name.empty()) {
        add_diagnostic(result, 0U, "function name is empty");
        return result;
    }
    if (words.empty()) {
        add_diagnostic(result, 0U, "SPIR-V module is empty");
        return result;
    }

    const detail::HeaderInfo header = detail::inspect_header(words);
    if (header.recognized &&
        header.id_bound > detail::kMaxSpirvIdBound) {
        add_diagnostic(result, 0U, detail::kSpirvIdBoundSafetyMessage);
        return result;
    }

    const std::vector<std::uint32_t> binary(words.begin(), words.end());
    spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_4);
    std::size_t instruction_index = 0U;
    tools.SetMessageConsumer(
        [&result](const spv_message_level_t,
                  const char*,
                  const spv_position_t& position,
                  const char* message) {
            add_diagnostic(
                result, static_cast<std::size_t>(position.index),
                message == nullptr ? "SPIR-V validation diagnostic"
                                   : std::string{message});
        });

    if (!tools.Validate(binary)) {
        if (result.diagnostics.empty()) {
            add_diagnostic(result, 0U, "SPIR-V validation failed");
        }
        return result;
    }

    std::unordered_map<ValueId, ValueType> scalar_types;
    std::unordered_set<ValueId> void_types;
    std::unordered_map<ValueId, VectorTypeInfo> vector_types;
    std::unordered_map<ValueId, PointerTypeInfo> pointer_types;
    std::unordered_map<ValueId, std::vector<ValueId>> struct_members;
    std::unordered_map<ValueId, ArrayTypeInfo> array_types;
    std::unordered_map<ValueId, DescriptorDecorations> id_decorations;
    std::unordered_map<ValueId, std::uint32_t> builtin_decorations;
    std::unordered_map<std::uint64_t, std::uint32_t> member_offsets;
    std::unordered_set<std::uint64_t> member_non_writable;
    std::unordered_set<std::uint64_t> member_non_readable;
    std::unordered_map<ValueId, BuiltinPointerOrigin> builtin_pointer_origins;
    std::unordered_map<ValueId, BufferPointerOrigin> buffer_pointer_origins;
    std::unordered_map<ValueId, ConstantValue> constants;
    std::unordered_map<ValueId, std::string> debug_names;
    std::unordered_map<ValueId, std::string> entry_point_names;
    std::unordered_map<ValueId, ValueType> lowered_types;
    std::unordered_set<ValueId> materialized_constants;
    std::vector<Instruction> parameter_instructions;
    std::vector<Instruction> pending_constants;

    bool target_started = false;
    bool target_completed = false;
    bool in_target_function = false;
    bool target_failed = false;
    bool target_returns_void = false;
    bool saw_label = false;
    bool current_terminated = false;
    bool current_saw_non_phi = false;
    ValueType target_return_type = ValueType::u32;
    std::size_t current_block_index = 0U;
    std::size_t entry_parameter_count = 0U;

    const auto fail = [&](const std::string& message) {
        target_failed = true;
        add_diagnostic(result, instruction_index, message);
    };

    const auto supported_type = [&scalar_types](const ValueId type_id,
                                                ValueType& type) {
        const auto found = scalar_types.find(type_id);
        if (found == scalar_types.end()) {
            return false;
        }
        type = found->second;
        return true;
    };

    const auto result_type_is = [&](const spv_parsed_instruction_t& instruction,
                                    const ValueType expected) {
        ValueType actual{};
        if (!supported_type(instruction.type_id, actual) || actual != expected) {
            fail("instruction result type is outside the supported scalar subset");
            return false;
        }
        return true;
    };

    const auto read_id_operand = [&](const spv_parsed_instruction_t& instruction,
                                     const std::size_t operand_index,
                                     ValueId& id) {
        if (!read_operand_word(instruction, operand_index, id) || id == 0U) {
            fail("malformed or zero SPIR-V ID operand");
            return false;
        }
        return true;
    };

    const auto current_block = [&]() -> BasicBlock& {
        return result.function.blocks[current_block_index];
    };

    const auto materialize = [&](const ValueId id) {
        if (lowered_types.contains(id)) {
            return true;
        }
        const auto found = constants.find(id);
        if (found == constants.end()) {
            fail("operand is not a function value or supported scalar constant");
            return false;
        }
        if (materialized_constants.insert(id).second) {
            const ConstantValue value = found->second;
            const Opcode opcode = value.type == ValueType::u32
                ? Opcode::constant_u32
                : value.type == ValueType::boolean
                    ? Opcode::constant_bool : Opcode::constant_f32;
            pending_constants.emplace_back(
                id, opcode, rift::ir::kInvalidValue, rift::ir::kInvalidValue,
                value.bits);
            lowered_types.emplace(id, value.type);
        }
        return true;
    };

    const auto lowered_type_is = [&](const ValueId id,
                                     const ValueType expected) {
        const auto found = lowered_types.find(id);
        if (found == lowered_types.end() || found->second != expected) {
            fail("operand type is outside the supported scalar instruction contract");
            return false;
        }
        return true;
    };

    const auto emit_binary = [&](const spv_parsed_instruction_t& instruction,
                                 const Opcode opcode,
                                 const ValueType result_type,
                                 const ValueType operand_type) {
        ValueId lhs = 0U;
        ValueId rhs = 0U;
        if (!result_type_is(instruction, result_type) ||
            !read_id_operand(instruction, 2U, lhs) ||
            !read_id_operand(instruction, 3U, rhs) ||
            !materialize(lhs) || !materialize(rhs) ||
            !lowered_type_is(lhs, operand_type) ||
            !lowered_type_is(rhs, operand_type)) {
            return false;
        }
        current_block().instructions.emplace_back(
            instruction.result_id, opcode, lhs, rhs, 0U);
        lowered_types.insert_or_assign(instruction.result_id, result_type);
        current_saw_non_phi = true;
        return true;
    };

    const auto set_terminator = [&](const rift::ir::Terminator& terminator) {
        if (!saw_label || current_terminated) {
            fail("multiple or misplaced terminators in target function");
            return false;
        }
        current_block().terminator = terminator;
        current_terminated = true;
        current_saw_non_phi = true;
        return true;
    };

    const auto instruction_parser =
        [&](const spv_parsed_instruction_t& instruction) -> spv_result_t {
            ++instruction_index;

            if (instruction.opcode == SpvOpName) {
                ValueId target = 0U;
                std::string name;
                if (!read_operand_word(instruction, 0U, target) ||
                    !decode_literal_string(instruction, 1U, name)) {
                    fail("malformed OpName");
                    return SPV_ERROR_INVALID_DATA;
                }
                debug_names.insert_or_assign(target, std::move(name));
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpEntryPoint) {
                ValueId target = 0U;
                std::string name;
                if (!read_operand_word(instruction, 1U, target) ||
                    !decode_literal_string(instruction, 2U, name)) {
                    fail("malformed OpEntryPoint");
                    return SPV_ERROR_INVALID_DATA;
                }
                entry_point_names.insert_or_assign(target, std::move(name));
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpDecorate) {
                std::uint32_t target = 0U;
                std::uint32_t decoration = 0U;
                if (!read_operand_word(instruction, 0U, target) ||
                    !read_operand_word(instruction, 1U, decoration)) {
                    fail("malformed OpDecorate");
                    return SPV_ERROR_INVALID_DATA;
                }
                DescriptorDecorations& target_decorations = id_decorations[target];
                std::uint32_t value = 0U;
                switch (decoration) {
                case SpvDecorationBuiltIn:
                    if (!read_operand_word(instruction, 2U, value)) {
                        fail("BuiltIn decoration is missing its enumerant");
                        return SPV_ERROR_INVALID_DATA;
                    }
                    builtin_decorations.insert_or_assign(target, value);
                    break;
                case SpvDecorationDescriptorSet:
                    if (!read_operand_word(instruction, 2U, value)) {
                        fail("DescriptorSet decoration is missing its value");
                        return SPV_ERROR_INVALID_DATA;
                    }
                    target_decorations.descriptor_set = value;
                    break;
                case SpvDecorationBinding:
                    if (!read_operand_word(instruction, 2U, value)) {
                        fail("Binding decoration is missing its value");
                        return SPV_ERROR_INVALID_DATA;
                    }
                    target_decorations.binding = value;
                    break;
                case SpvDecorationArrayStride:
                    if (!read_operand_word(instruction, 2U, value) || value == 0U) {
                        fail("ArrayStride decoration is missing a nonzero value");
                        return SPV_ERROR_INVALID_DATA;
                    }
                    target_decorations.array_stride = value;
                    break;
                case SpvDecorationNonReadable:
                    target_decorations.non_readable = true;
                    break;
                case SpvDecorationNonWritable:
                    target_decorations.non_writable = true;
                    break;
                default:
                    break;
                }
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpMemberDecorate) {
                std::uint32_t structure_type = 0U;
                std::uint32_t member_index = 0U;
                std::uint32_t decoration = 0U;
                if (!read_operand_word(instruction, 0U, structure_type) ||
                    !read_operand_word(instruction, 1U, member_index) ||
                    !read_operand_word(instruction, 2U, decoration)) {
                    fail("malformed OpMemberDecorate");
                    return SPV_ERROR_INVALID_DATA;
                }
                const std::uint64_t key =
                    member_offset_key(structure_type, member_index);
                if (decoration == SpvDecorationOffset) {
                    std::uint32_t offset = 0U;
                    if (!read_operand_word(instruction, 3U, offset)) {
                        fail("Offset member decoration is missing its value");
                        return SPV_ERROR_INVALID_DATA;
                    }
                    member_offsets.insert_or_assign(key, offset);
                } else if (decoration == SpvDecorationNonWritable) {
                    member_non_writable.insert(key);
                } else if (decoration == SpvDecorationNonReadable) {
                    member_non_readable.insert(key);
                }
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpTypeVoid) {
                void_types.insert(instruction.result_id);
                return SPV_SUCCESS;
            }
            if (instruction.opcode == SpvOpTypeBool) {
                scalar_types.insert_or_assign(instruction.result_id,
                                               ValueType::boolean);
                return SPV_SUCCESS;
            }
            if (instruction.opcode == SpvOpTypeInt) {
                std::uint32_t width = 0U;
                std::uint32_t signedness = 0U;
                if (!read_operand_word(instruction, 1U, width) ||
                    !read_operand_word(instruction, 2U, signedness)) {
                    fail("malformed OpTypeInt");
                    return SPV_ERROR_INVALID_DATA;
                }
                if (width == 32U && signedness == 0U) {
                    scalar_types.insert_or_assign(instruction.result_id,
                                                   ValueType::u32);
                }
                return SPV_SUCCESS;
            }
            if (instruction.opcode == SpvOpTypeFloat) {
                std::uint32_t width = 0U;
                if (!read_operand_word(instruction, 1U, width)) {
                    fail("malformed OpTypeFloat");
                    return SPV_ERROR_INVALID_DATA;
                }
                if (width == 32U) {
                    scalar_types.insert_or_assign(instruction.result_id,
                                                   ValueType::f32);
                }
                return SPV_SUCCESS;
            }
            if (instruction.opcode == SpvOpTypeVector) {
                std::uint32_t component_type = 0U;
                std::uint32_t component_count = 0U;
                if (!read_operand_word(instruction, 1U, component_type) ||
                    !read_operand_word(instruction, 2U, component_count) ||
                    component_count == 0U) {
                    fail("malformed OpTypeVector");
                    return SPV_ERROR_INVALID_DATA;
                }
                vector_types.insert_or_assign(
                    instruction.result_id,
                    VectorTypeInfo{component_type, component_count});
                return SPV_SUCCESS;
            }
            if (instruction.opcode == SpvOpTypePointer) {
                std::uint32_t storage_class = 0U;
                std::uint32_t pointee_type = 0U;
                if (!read_operand_word(instruction, 1U, storage_class) ||
                    !read_operand_word(instruction, 2U, pointee_type)) {
                    fail("malformed OpTypePointer");
                    return SPV_ERROR_INVALID_DATA;
                }
                pointer_types.insert_or_assign(
                    instruction.result_id,
                    PointerTypeInfo{storage_class, pointee_type});
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpTypeStruct) {
                std::vector<ValueId> members;
                members.reserve(instruction.num_operands > 0U
                    ? static_cast<std::size_t>(instruction.num_operands - 1U) : 0U);
                for (std::size_t operand = 1U;
                     operand < static_cast<std::size_t>(instruction.num_operands);
                     ++operand) {
                    ValueId member_type = 0U;
                    if (!read_operand_word(instruction, operand, member_type)) {
                        fail("malformed OpTypeStruct member list");
                        return SPV_ERROR_INVALID_DATA;
                    }
                    members.push_back(member_type);
                }
                struct_members.insert_or_assign(instruction.result_id, std::move(members));
                return SPV_SUCCESS;
            }
            if (instruction.opcode == SpvOpTypeArray ||
                instruction.opcode == SpvOpTypeRuntimeArray) {
                ValueId element_type = 0U;
                if (!read_operand_word(instruction, 1U, element_type)) {
                    fail("malformed OpTypeArray element type");
                    return SPV_ERROR_INVALID_DATA;
                }
                ArrayTypeInfo array;
                array.element_type = element_type;
                array.runtime_sized =
                    instruction.opcode == SpvOpTypeRuntimeArray;
                if (!array.runtime_sized &&
                    !read_operand_word(instruction, 2U, array.length_id)) {
                    fail("malformed OpTypeArray length");
                    return SPV_ERROR_INVALID_DATA;
                }
                array_types.insert_or_assign(instruction.result_id, array);
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpConstant) {
                ValueType type{};
                std::uint32_t bits = 0U;
                if (supported_type(instruction.type_id, type) &&
                    read_operand_word(instruction, 2U, bits)) {
                    constants.insert_or_assign(instruction.result_id,
                                                ConstantValue{type, bits});
                }
                return SPV_SUCCESS;
            }
            if (instruction.opcode == SpvOpConstantTrue ||
                instruction.opcode == SpvOpConstantFalse) {
                ValueType type{};
                if (supported_type(instruction.type_id, type) &&
                    type == ValueType::boolean) {
                    const std::uint32_t bits =
                        instruction.opcode == SpvOpConstantTrue ? 1U : 0U;
                    constants.insert_or_assign(instruction.result_id,
                                                ConstantValue{type, bits});
                }
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpVariable && !in_target_function) {
                std::uint32_t pointer_type_id = 0U;
                std::uint32_t storage_class = 0U;
                if (!read_operand_word(instruction, 0U, pointer_type_id) ||
                    !read_operand_word(instruction, 2U, storage_class)) {
                    fail("malformed global OpVariable");
                    return SPV_ERROR_INVALID_DATA;
                }
                const auto pointer_type = pointer_types.find(pointer_type_id);
                if (pointer_type == pointer_types.end() ||
                    pointer_type->second.storage_class != storage_class) {
                    return SPV_SUCCESS;
                }

                const auto builtin = builtin_decorations.find(instruction.result_id);
                if (builtin != builtin_decorations.end() &&
                    storage_class == SpvStorageClassInput) {
                    builtin_pointer_origins.insert_or_assign(
                        instruction.result_id,
                        BuiltinPointerOrigin{
                            builtin->second,
                            pointer_type->second.pointee_type,
                            std::nullopt});
                }

                const auto decorations = id_decorations.find(instruction.result_id);
                if (decorations != id_decorations.end() &&
                    decorations->second.descriptor_set != UINT32_MAX &&
                    decorations->second.binding != UINT32_MAX &&
                    (storage_class == SpvStorageClassStorageBuffer ||
                     storage_class == SpvStorageClassUniform)) {
                    const ValueId pointee_type = pointer_type->second.pointee_type;
                    // Current first memory milestone deliberately supports one
                    // directly bound block, not arrays of descriptors.
                    if (struct_members.contains(pointee_type)) {
                        BufferPointerOrigin origin;
                        origin.descriptor_set = decorations->second.descriptor_set;
                        origin.binding = decorations->second.binding;
                        origin.storage_class = storage_class;
                        origin.current_type = pointee_type;
                        origin.access_non_writable = decorations->second.non_writable;
                        origin.access_non_readable = decorations->second.non_readable;
                        const auto block_decorations = id_decorations.find(pointee_type);
                        if (block_decorations != id_decorations.end()) {
                            origin.access_non_writable =
                                origin.access_non_writable ||
                                block_decorations->second.non_writable;
                            origin.access_non_readable =
                                origin.access_non_readable ||
                                block_decorations->second.non_readable;
                        }
                        buffer_pointer_origins.insert_or_assign(
                            instruction.result_id, origin);
                    }
                }
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpFunction) {
                if (in_target_function) {
                    fail("nested OpFunction inside target function");
                    return SPV_ERROR_INVALID_DATA;
                }
                const auto debug_name = debug_names.find(instruction.result_id);
                const auto entry_name = entry_point_names.find(instruction.result_id);
                const bool matches_debug =
                    debug_name != debug_names.end() &&
                    debug_name->second == function_name;
                const bool matches_entry =
                    entry_name != entry_point_names.end() &&
                    entry_name->second == function_name;
                if (!matches_debug && !matches_entry) {
                    return SPV_SUCCESS;
                }
                if (target_started) {
                    fail("function name resolves to more than one function");
                    return SPV_ERROR_INVALID_DATA;
                }

                target_started = true;
                in_target_function = true;
                target_returns_void = void_types.contains(instruction.type_id);
                if (!target_returns_void &&
                    !supported_type(instruction.type_id, target_return_type)) {
                    fail("target function return type is outside the supported scalar subset");
                    return SPV_ERROR_INVALID_DATA;
                }
                result.function.name = std::string{function_name};
                result.function.returns_void = target_returns_void;
                result.function.return_type = target_return_type;
                return SPV_SUCCESS;
            }

            if (!in_target_function) {
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpFunctionEnd) {
                if (!saw_label || !current_terminated) {
                    fail("target function ends without a complete final basic block");
                    return SPV_ERROR_INVALID_DATA;
                }
                if (result.function.blocks.empty()) {
                    fail("target function has no basic blocks");
                    return SPV_ERROR_INVALID_DATA;
                }

                in_target_function = false;
                target_completed = !target_failed;
                return target_failed ? SPV_ERROR_INVALID_DATA : SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpLine ||
                instruction.opcode == SpvOpNoLine ||
                instruction.opcode == SpvOpNop) {
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpFunctionParameter) {
                if (saw_label) {
                    fail("function parameter appears after the first label");
                    return SPV_ERROR_INVALID_DATA;
                }
                ValueType type{};
                if (!supported_type(instruction.type_id, type)) {
                    fail("function parameter type is outside the supported scalar subset");
                    return SPV_ERROR_INVALID_DATA;
                }
                if (result.function.parameters.size() >=
                    static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
                    fail("target function has too many parameters");
                    return SPV_ERROR_INVALID_DATA;
                }
                const auto parameter_index =
                    static_cast<std::uint32_t>(result.function.parameters.size());
                result.function.parameters.push_back(type);
                result.parameter_uniformity.push_back(
                    rift::ir::Uniformity::unknown);
                const Opcode opcode = type == ValueType::u32
                    ? Opcode::parameter_u32
                    : type == ValueType::boolean
                        ? Opcode::parameter_bool : Opcode::parameter_f32;
                parameter_instructions.emplace_back(
                    instruction.result_id, opcode,
                    rift::ir::kInvalidValue, rift::ir::kInvalidValue,
                    parameter_index);
                lowered_types.emplace(instruction.result_id, type);
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpLabel) {
                if (saw_label && !current_terminated) {
                    fail("basic block is missing a terminator before the next label");
                    return SPV_ERROR_INVALID_DATA;
                }
                BasicBlock block;
                block.id = instruction.result_id;
                result.function.blocks.push_back(std::move(block));
                current_block_index = result.function.blocks.size() - 1U;
                if (!saw_label) {
                    result.function.blocks.back().instructions =
                        parameter_instructions;
                    entry_parameter_count = parameter_instructions.size();
                }
                saw_label = true;
                current_terminated = false;
                current_saw_non_phi = false;
                return SPV_SUCCESS;
            }

            if (current_terminated) {
                fail("instruction appears after the basic block terminator");
                return SPV_ERROR_INVALID_DATA;
            }

            if (!saw_label) {
                fail("target function instruction appears before its first label");
                return SPV_ERROR_INVALID_DATA;
            }

            if (instruction.opcode == SpvOpPhi) {
                if (current_saw_non_phi) {
                    fail("OpPhi appears after a non-phi instruction in its block");
                    return SPV_ERROR_INVALID_DATA;
                }
                ValueType type{};
                if (!supported_type(instruction.type_id, type) ||
                    instruction.num_operands < 4U ||
                    ((instruction.num_operands - 2U) % 2U) != 0U) {
                    fail("malformed or unsupported OpPhi instruction");
                    return SPV_ERROR_INVALID_DATA;
                }
                PhiNode phi;
                phi.result = instruction.result_id;
                phi.type = type;
                phi.incoming.reserve(
                    static_cast<std::size_t>((instruction.num_operands - 2U) / 2U));
                for (std::size_t operand = 2U;
                     operand + 1U < static_cast<std::size_t>(instruction.num_operands);
                     operand += 2U) {
                    ValueId value = 0U;
                    ValueId predecessor = 0U;
                    if (!read_id_operand(instruction, operand, value) ||
                        !read_id_operand(instruction, operand + 1U, predecessor)) {
                        return SPV_ERROR_INVALID_DATA;
                    }
                    // Phi operands are edge uses. A back-edge value can be
                    // defined textually after this header block, so resolve
                    // its type only after the entire function has been parsed.
                    phi.incoming.push_back(
                        PhiIncoming{static_cast<BlockId>(predecessor), value});
                }
                current_block().phis.push_back(std::move(phi));
                lowered_types.emplace(instruction.result_id, type);
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpAccessChain ||
                instruction.opcode == SpvOpInBoundsAccessChain) {
                ValueId base_pointer = 0U;
                std::uint32_t result_pointer_type_id = 0U;
                if (instruction.num_operands < 4U ||
                    !read_operand_word(instruction, 0U, result_pointer_type_id) ||
                    !read_id_operand(instruction, 2U, base_pointer)) {
                    fail("malformed or unsupported OpAccessChain");
                    return SPV_ERROR_INVALID_DATA;
                }

                const auto builtin_base = builtin_pointer_origins.find(base_pointer);
                if (builtin_base != builtin_pointer_origins.end()) {
                    ValueId index_id = 0U;
                    if (instruction.num_operands != 4U ||
                        !read_id_operand(instruction, 3U, index_id)) {
                        fail("BuiltIn vector access requires one constant component index");
                        return SPV_ERROR_INVALID_DATA;
                    }
                    const auto index = constants.find(index_id);
                    const auto result_pointer_type = pointer_types.find(result_pointer_type_id);
                    if (builtin_base->second.component_index.has_value() ||
                        index == constants.end() ||
                        index->second.type != ValueType::u32 ||
                        result_pointer_type == pointer_types.end() ||
                        result_pointer_type->second.storage_class != SpvStorageClassInput) {
                        fail("unsupported BuiltIn OpAccessChain form");
                        return SPV_ERROR_INVALID_DATA;
                    }
                    const auto vector_type = vector_types.find(builtin_base->second.pointee_type);
                    if (vector_type == vector_types.end() ||
                        vector_type->second.component_count != 3U ||
                        index->second.bits >= vector_type->second.component_count ||
                        result_pointer_type->second.pointee_type !=
                            vector_type->second.component_type) {
                        fail("BuiltIn vector access must select one in-range u32 component");
                        return SPV_ERROR_INVALID_DATA;
                    }
                    const auto component_type =
                        scalar_types.find(vector_type->second.component_type);
                    if (component_type == scalar_types.end() ||
                        component_type->second != ValueType::u32) {
                        fail("only u32 BuiltIn vector components are supported");
                        return SPV_ERROR_INVALID_DATA;
                    }
                    builtin_pointer_origins.insert_or_assign(
                        instruction.result_id,
                        BuiltinPointerOrigin{
                            builtin_base->second.builtin_raw,
                            vector_type->second.component_type,
                            index->second.bits});
                    current_saw_non_phi = true;
                    return SPV_SUCCESS;
                }

                const auto buffer_base = buffer_pointer_origins.find(base_pointer);
                if (buffer_base == buffer_pointer_origins.end()) {
                    fail("OpAccessChain base is neither a supported BuiltIn nor a bound buffer");
                    return SPV_ERROR_INVALID_DATA;
                }
                BufferPointerOrigin origin = buffer_base->second;
                for (std::size_t operand = 3U;
                     operand < static_cast<std::size_t>(instruction.num_operands);
                     ++operand) {
                    ValueId index_id = 0U;
                    if (!read_id_operand(instruction, operand, index_id)) {
                        return SPV_ERROR_INVALID_DATA;
                    }

                    const auto structure = struct_members.find(origin.current_type);
                    if (structure != struct_members.end()) {
                        const auto constant = constants.find(index_id);
                        if (constant == constants.end() ||
                            constant->second.type != ValueType::u32 ||
                            constant->second.bits >= structure->second.size()) {
                            fail("buffer structure member index must be an in-range constant");
                            return SPV_ERROR_INVALID_DATA;
                        }
                        const auto member_index =
                            static_cast<std::uint32_t>(constant->second.bits);
                        const std::uint64_t member_key =
                            member_offset_key(origin.current_type, member_index);
                        const auto offset = member_offsets.find(member_key);
                        if (offset == member_offsets.end()) {
                            fail("buffer structure member is missing an explicit Offset decoration");
                            return SPV_ERROR_INVALID_DATA;
                        }
                        if (origin.base_offset_bytes >
                            UINT64_MAX - static_cast<std::uint64_t>(offset->second)) {
                            fail("buffer member byte offset overflows");
                            return SPV_ERROR_INVALID_DATA;
                        }
                        origin.base_offset_bytes +=
                            static_cast<std::uint64_t>(offset->second);
                        origin.access_non_writable =
                            origin.access_non_writable ||
                            member_non_writable.contains(member_key);
                        origin.access_non_readable =
                            origin.access_non_readable ||
                            member_non_readable.contains(member_key);
                        origin.current_type = structure->second[member_index];
                        continue;
                    }

                    const auto array = array_types.find(origin.current_type);
                    if (array != array_types.end()) {
                        const auto decoration = id_decorations.find(origin.current_type);
                        if (decoration == id_decorations.end() ||
                            decoration->second.array_stride == 0U) {
                            fail("buffer array type is missing an explicit ArrayStride decoration");
                            return SPV_ERROR_INVALID_DATA;
                        }
                        const std::uint32_t stride = decoration->second.array_stride;
                        if (origin.dynamic_index != kInvalidValue) {
                            fail("only one dynamic array index per buffer access is currently supported");
                            return SPV_ERROR_INVALID_DATA;
                        }
                        const auto constant = constants.find(index_id);
                        if (constant != constants.end()) {
                            if (constant->second.type != ValueType::u32) {
                                fail("buffer array index constant is not u32");
                                return SPV_ERROR_INVALID_DATA;
                            }
                            if (!array->second.runtime_sized) {
                                const auto length = constants.find(array->second.length_id);
                                if (length == constants.end() ||
                                    length->second.type != ValueType::u32 ||
                                    constant->second.bits >= length->second.bits) {
                                    fail("constant buffer array index exceeds its declared length");
                                    return SPV_ERROR_INVALID_DATA;
                                }
                            }
                            const std::uint64_t element_offset =
                                static_cast<std::uint64_t>(constant->second.bits) *
                                static_cast<std::uint64_t>(stride);
                            if (origin.base_offset_bytes >
                                UINT64_MAX - element_offset) {
                                fail("buffer array byte offset overflows");
                                return SPV_ERROR_INVALID_DATA;
                            }
                            origin.base_offset_bytes += element_offset;
                        } else {
                            if (!materialize(index_id) ||
                                !lowered_type_is(index_id, ValueType::u32)) {
                                fail("dynamic buffer array index must be a scalar u32 SSA value");
                                return SPV_ERROR_INVALID_DATA;
                            }
                            origin.dynamic_index = index_id;
                            origin.array_stride_bytes = stride;
                            if (!array->second.runtime_sized) {
                                const auto length = constants.find(array->second.length_id);
                                if (length == constants.end() ||
                                    length->second.type != ValueType::u32) {
                                    fail("fixed buffer array length is not a supported u32 constant");
                                    return SPV_ERROR_INVALID_DATA;
                                }
                                origin.array_length = length->second.bits;
                            }
                        }
                        origin.current_type = array->second.element_type;
                        continue;
                    }

                    fail("buffer access chain indexes a non-aggregate type");
                    return SPV_ERROR_INVALID_DATA;
                }

                const auto result_pointer_type = pointer_types.find(result_pointer_type_id);
                if (result_pointer_type == pointer_types.end() ||
                    result_pointer_type->second.storage_class != origin.storage_class ||
                    result_pointer_type->second.pointee_type != origin.current_type) {
                    fail("buffer access-chain result pointer type does not match its resolved pointee");
                    return SPV_ERROR_INVALID_DATA;
                }
                buffer_pointer_origins.insert_or_assign(
                    instruction.result_id, origin);
                current_saw_non_phi = true;
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpMemoryBarrier ||
                instruction.opcode == SpvOpControlBarrier) {
                const bool control =
                    instruction.opcode == SpvOpControlBarrier;
                const std::size_t expected_operands = control ? 3U : 2U;
                if (instruction.num_operands != expected_operands) {
                    fail("malformed OpMemoryBarrier/OpControlBarrier operands");
                    return SPV_ERROR_INVALID_DATA;
                }

                const std::size_t execution_scope_operand = 0U;
                const std::size_t memory_scope_operand = control ? 1U : 0U;
                const std::size_t semantics_operand = control ? 2U : 1U;
                ValueId execution_scope_id = 0U;
                ValueId memory_scope_id = 0U;
                ValueId semantics_id = 0U;
                if ((control &&
                     !read_id_operand(instruction, execution_scope_operand,
                                      execution_scope_id)) ||
                    !read_id_operand(instruction, memory_scope_operand,
                                     memory_scope_id) ||
                    !read_id_operand(instruction, semantics_operand,
                                     semantics_id)) {
                    fail("barrier scope and semantics operands must be valid IDs");
                    return SPV_ERROR_INVALID_DATA;
                }

                const auto memory_scope = constants.find(memory_scope_id);
                const auto semantics = constants.find(semantics_id);
                if (memory_scope == constants.end() ||
                    memory_scope->second.type != ValueType::u32 ||
                    semantics == constants.end() ||
                    semantics->second.type != ValueType::u32) {
                    fail("barrier memory scope and semantics must resolve to u32 OpConstant values");
                    return SPV_ERROR_INVALID_DATA;
                }

                MemoryBarrierInfo barrier;
                barrier.kind = control
                    ? MemoryBarrierKind::control : MemoryBarrierKind::memory;
                if (control) {
                    const auto execution_scope =
                        constants.find(execution_scope_id);
                    if (execution_scope == constants.end() ||
                        execution_scope->second.type != ValueType::u32) {
                        fail("ControlBarrier execution scope must resolve to a u32 OpConstant");
                        return SPV_ERROR_INVALID_DATA;
                    }
                    barrier.execution_scope = execution_scope->second.bits;
                }
                barrier.memory_scope = memory_scope->second.bits;
                barrier.memory_semantics = semantics->second.bits;
                barrier.source_block = current_block().id;
                barrier.source_instruction_index = instruction_index;
                result.memory_barriers.push_back(barrier);
                current_saw_non_phi = true;
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpStore) {
                ValueId pointer = 0U;
                ValueId stored_value = 0U;
                if (instruction.num_operands != 2U ||
                    !read_id_operand(instruction, 0U, pointer) ||
                    !read_id_operand(instruction, 1U, stored_value) ||
                    !materialize(stored_value) ||
                    !lowered_type_is(stored_value, ValueType::u32)) {
                    fail("only plain scalar u32 OpStore without extra memory operands is supported");
                    return SPV_ERROR_INVALID_DATA;
                }

                const auto origin = buffer_pointer_origins.find(pointer);
                if (origin == buffer_pointer_origins.end()) {
                    fail("OpStore pointer is not a supported bound buffer pointer");
                    return SPV_ERROR_INVALID_DATA;
                }
                const auto pointee = scalar_types.find(origin->second.current_type);
                if (pointee == scalar_types.end() ||
                    pointee->second != ValueType::u32) {
                    fail("buffer OpStore currently supports scalar u32 elements only");
                    return SPV_ERROR_INVALID_DATA;
                }
                if (origin->second.storage_class !=
                        SpvStorageClassStorageBuffer ||
                    origin->second.access_non_writable) {
                    fail("OpStore requires a writable StorageBuffer location");
                    return SPV_ERROR_INVALID_DATA;
                }

                BufferStoreInfo store;
                store.stored_value = stored_value;
                store.descriptor_set = origin->second.descriptor_set;
                store.binding = origin->second.binding;
                store.resource_class =
                    origin->second.storage_class == SpvStorageClassUniform
                        ? BufferResourceClass::uniform_buffer
                        : BufferResourceClass::storage_buffer;
                store.base_offset_bytes = origin->second.base_offset_bytes;
                store.dynamic_index = origin->second.dynamic_index;
                store.array_stride_bytes = origin->second.array_stride_bytes;
                store.array_length = origin->second.array_length;
                store.source_block = current_block().id;
                store.source_instruction_index = instruction_index;
                result.buffer_stores.push_back(store);
                current_saw_non_phi = true;
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpLoad) {
                ValueId pointer = 0U;
                if (instruction.num_operands != 3U ||
                    !result_type_is(instruction, ValueType::u32) ||
                    !read_id_operand(instruction, 2U, pointer)) {
                    fail("only plain scalar u32 BuiltIn/buffer OpLoad without extra memory operands is supported");
                    return SPV_ERROR_INVALID_DATA;
                }

                const auto builtin_origin = builtin_pointer_origins.find(pointer);
                if (builtin_origin != builtin_pointer_origins.end()) {
                    const auto pointee = scalar_types.find(builtin_origin->second.pointee_type);
                    if (pointee == scalar_types.end() ||
                        pointee->second != ValueType::u32) {
                        fail("BuiltIn OpLoad must address a scalar u32 value or vector component");
                        return SPV_ERROR_INVALID_DATA;
                    }
                    if (result.function.parameters.size() >=
                        static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
                        fail("target function has too many BuiltIn parameters");
                        return SPV_ERROR_INVALID_DATA;
                    }
                    const auto parameter_index =
                        static_cast<std::uint32_t>(result.function.parameters.size());
                    result.function.parameters.push_back(ValueType::u32);
                    result.parameter_uniformity.push_back(
                        builtin_uniformity(builtin_origin->second.builtin_raw));
                    parameter_instructions.emplace_back(
                        instruction.result_id, Opcode::parameter_u32,
                        rift::ir::kInvalidValue, rift::ir::kInvalidValue,
                        parameter_index);
                    lowered_types.emplace(instruction.result_id, ValueType::u32);
                    current_saw_non_phi = true;
                    return SPV_SUCCESS;
                }

                const auto buffer_origin = buffer_pointer_origins.find(pointer);
                if (buffer_origin != buffer_pointer_origins.end()) {
                    const auto pointee = scalar_types.find(buffer_origin->second.current_type);
                    if (pointee == scalar_types.end() ||
                        pointee->second != ValueType::u32) {
                        fail("buffer OpLoad currently supports scalar u32 elements only");
                        return SPV_ERROR_INVALID_DATA;
                    }
                    if (buffer_origin->second.access_non_readable) {
                        fail("cannot lower an OpLoad from a NonReadable buffer descriptor");
                        return SPV_ERROR_INVALID_DATA;
                    }
                    if (result.function.parameters.size() >=
                        static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
                        fail("target function has too many buffer-load parameters");
                        return SPV_ERROR_INVALID_DATA;
                    }
                    const auto parameter_index =
                        static_cast<std::uint32_t>(result.function.parameters.size());
                    result.function.parameters.push_back(ValueType::u32);
                    // Loaded memory is always unknown here. An identical address
                    // is not enough to prove a uniform value in the presence of
                    // aliases, shader writes, or external synchronization.
                    result.parameter_uniformity.push_back(
                        rift::ir::Uniformity::unknown);
                    parameter_instructions.emplace_back(
                        instruction.result_id, Opcode::parameter_u32,
                        rift::ir::kInvalidValue, rift::ir::kInvalidValue,
                        parameter_index);
                    BufferLoadInfo load;
                    load.result = instruction.result_id;
                    load.parameter_index = parameter_index;
                    load.descriptor_set = buffer_origin->second.descriptor_set;
                    load.binding = buffer_origin->second.binding;
                    load.resource_class =
                        buffer_origin->second.storage_class == SpvStorageClassUniform
                            ? BufferResourceClass::uniform_buffer
                            : BufferResourceClass::storage_buffer;
                    load.base_offset_bytes = buffer_origin->second.base_offset_bytes;
                    load.dynamic_index = buffer_origin->second.dynamic_index;
                    load.array_stride_bytes = buffer_origin->second.array_stride_bytes;
                    load.array_length = buffer_origin->second.array_length;
                    load.descriptor_non_writable =
                        buffer_origin->second.access_non_writable;
                    load.source_block = current_block().id;
                    load.source_instruction_index = instruction_index;
                    result.buffer_loads.push_back(load);
                    lowered_types.emplace(instruction.result_id, ValueType::u32);
                    current_saw_non_phi = true;
                    return SPV_SUCCESS;
                }

                fail("OpLoad pointer is not a supported BuiltIn or bound buffer input");
                return SPV_ERROR_INVALID_DATA;
            }

            if (instruction.opcode == SpvOpSelectionMerge) {
                ValueId merge = 0U;
                if (!read_id_operand(instruction, 0U, merge) ||
                    current_block().merge_block != rift::ir::kInvalidBlock) {
                    fail("malformed or duplicate OpSelectionMerge");
                    return SPV_ERROR_INVALID_DATA;
                }
                current_block().merge_block = static_cast<BlockId>(merge);
                current_saw_non_phi = true;
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpLoopMerge) {
                ValueId merge = 0U;
                ValueId continue_target = 0U;
                if (!read_id_operand(instruction, 0U, merge) ||
                    !read_id_operand(instruction, 1U, continue_target) ||
                    current_block().merge_block != rift::ir::kInvalidBlock ||
                    current_block().continue_block != rift::ir::kInvalidBlock) {
                    fail("malformed or duplicate OpLoopMerge");
                    return SPV_ERROR_INVALID_DATA;
                }
                current_block().merge_block = static_cast<BlockId>(merge);
                current_block().continue_block =
                    static_cast<BlockId>(continue_target);
                current_saw_non_phi = true;
                return SPV_SUCCESS;
            }

            if (instruction.opcode == SpvOpBranch) {
                ValueId target = 0U;
                if (!read_id_operand(instruction, 0U, target)) {
                    return SPV_ERROR_INVALID_DATA;
                }
                return set_terminator(rift::ir::Terminator{
                    TerminatorKind::branch,
                    static_cast<BlockId>(target),
                    rift::ir::kInvalidBlock,
                    rift::ir::kInvalidBlock,
                    rift::ir::kInvalidValue,
                    rift::ir::kInvalidValue,
                    {},
                    rift::ir::kInvalidValue})
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }

            if (instruction.opcode == SpvOpBranchConditional) {
                ValueId condition = 0U;
                ValueId true_target = 0U;
                ValueId false_target = 0U;
                if (instruction.num_operands < 3U ||
                    !read_id_operand(instruction, 0U, condition) ||
                    !read_id_operand(instruction, 1U, true_target) ||
                    !read_id_operand(instruction, 2U, false_target) ||
                    !materialize(condition) ||
                    !lowered_type_is(condition, ValueType::boolean)) {
                    return SPV_ERROR_INVALID_DATA;
                }
                return set_terminator(rift::ir::Terminator{
                    TerminatorKind::conditional_branch,
                    rift::ir::kInvalidBlock,
                    static_cast<BlockId>(true_target),
                    static_cast<BlockId>(false_target),
                    condition,
                    rift::ir::kInvalidValue,
                    {},
                    rift::ir::kInvalidValue})
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }

            if (instruction.opcode == SpvOpSwitch) {
                ValueId selector = 0U;
                ValueId default_target = 0U;
                if (instruction.num_operands < 2U ||
                    ((instruction.num_operands - 2U) % 2U) != 0U ||
                    !read_id_operand(instruction, 0U, selector) ||
                    !read_id_operand(instruction, 1U, default_target) ||
                    !materialize(selector) ||
                    !lowered_type_is(selector, ValueType::u32)) {
                    fail("malformed OpSwitch or unsupported selector type");
                    return SPV_ERROR_INVALID_DATA;
                }

                rift::ir::Terminator terminator;
                terminator.kind = TerminatorKind::switch_branch;
                terminator.target = static_cast<BlockId>(default_target);
                terminator.selector = selector;
                terminator.switch_cases.reserve(
                    static_cast<std::size_t>((instruction.num_operands - 2U) / 2U));
                for (std::size_t operand = 2U;
                     operand + 1U < static_cast<std::size_t>(instruction.num_operands);
                     operand += 2U) {
                    std::uint32_t literal = 0U;
                    ValueId target = 0U;
                    if (!read_operand_word(instruction, operand, literal) ||
                        !read_id_operand(instruction, operand + 1U, target)) {
                        return SPV_ERROR_INVALID_DATA;
                    }
                    terminator.switch_cases.push_back(
                        rift::ir::SwitchCase{literal, static_cast<BlockId>(target)});
                }
                return set_terminator(terminator)
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }

            if (instruction.opcode == SpvOpReturn) {
                if (!target_returns_void) {
                    fail("OpReturn used by a function with a non-void return type");
                    return SPV_ERROR_INVALID_DATA;
                }
                return set_terminator(rift::ir::Terminator{
                    TerminatorKind::return_void,
                    rift::ir::kInvalidBlock,
                    rift::ir::kInvalidBlock,
                    rift::ir::kInvalidBlock,
                    rift::ir::kInvalidValue,
                    rift::ir::kInvalidValue,
                    {},
                    rift::ir::kInvalidValue})
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }

            if (instruction.opcode == SpvOpReturnValue) {
                ValueId value = 0U;
                if (target_returns_void) {
                    fail("OpReturnValue used by a void function");
                    return SPV_ERROR_INVALID_DATA;
                }
                if (!read_id_operand(instruction, 0U, value) ||
                    !materialize(value) ||
                    !lowered_type_is(value, target_return_type)) {
                    return SPV_ERROR_INVALID_DATA;
                }
                return set_terminator(rift::ir::Terminator{
                    TerminatorKind::return_value,
                    rift::ir::kInvalidBlock,
                    rift::ir::kInvalidBlock,
                    rift::ir::kInvalidBlock,
                    rift::ir::kInvalidValue,
                    value,
                    {},
                    rift::ir::kInvalidValue})
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }

            if (instruction.opcode == SpvOpUnreachable) {
                return set_terminator(rift::ir::Terminator{
                    TerminatorKind::unreachable,
                    rift::ir::kInvalidBlock,
                    rift::ir::kInvalidBlock,
                    rift::ir::kInvalidBlock,
                    rift::ir::kInvalidValue,
                    rift::ir::kInvalidValue,
                    {},
                    rift::ir::kInvalidValue})
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }

            if (instruction.opcode == SpvOpIAdd) {
                return emit_binary(instruction, Opcode::add_u32,
                                   ValueType::u32, ValueType::u32)
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }
            if (instruction.opcode == SpvOpISub) {
                return emit_binary(instruction, Opcode::subtract_u32,
                                   ValueType::u32, ValueType::u32)
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }
            if (instruction.opcode == SpvOpIMul) {
                return emit_binary(instruction, Opcode::multiply_u32,
                                   ValueType::u32, ValueType::u32)
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }
            if (instruction.opcode == SpvOpBitwiseXor) {
                return emit_binary(instruction, Opcode::xor_u32,
                                   ValueType::u32, ValueType::u32)
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }
            if (instruction.opcode == SpvOpBitwiseAnd) {
                return emit_binary(instruction, Opcode::and_u32,
                                   ValueType::u32, ValueType::u32)
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }
            if (instruction.opcode == SpvOpBitwiseOr) {
                return emit_binary(instruction, Opcode::or_u32,
                                   ValueType::u32, ValueType::u32)
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }
            if (instruction.opcode == SpvOpIEqual) {
                return emit_binary(instruction, Opcode::equal_u32,
                                   ValueType::boolean, ValueType::u32)
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }
            if (instruction.opcode == SpvOpULessThan) {
                return emit_binary(instruction, Opcode::unsigned_less_than_u32,
                                   ValueType::boolean, ValueType::u32)
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }
            if (instruction.opcode == SpvOpFAdd) {
                return emit_binary(instruction, Opcode::add_f32,
                                   ValueType::f32, ValueType::f32)
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }
            if (instruction.opcode == SpvOpFSub) {
                return emit_binary(instruction, Opcode::subtract_f32,
                                   ValueType::f32, ValueType::f32)
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }
            if (instruction.opcode == SpvOpFMul) {
                return emit_binary(instruction, Opcode::multiply_f32,
                                   ValueType::f32, ValueType::f32)
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }

            if (instruction.opcode == SpvOpLogicalNot) {
                ValueId source = 0U;
                if (!result_type_is(instruction, ValueType::boolean) ||
                    !read_id_operand(instruction, 2U, source) ||
                    !materialize(source) ||
                    !lowered_type_is(source, ValueType::boolean)) {
                    return SPV_ERROR_INVALID_DATA;
                }
                current_block().instructions.emplace_back(
                    instruction.result_id, Opcode::logical_not, source,
                    rift::ir::kInvalidValue, 0U);
                lowered_types.emplace(instruction.result_id, ValueType::boolean);
                current_saw_non_phi = true;
                return SPV_SUCCESS;
            }
            if (instruction.opcode == SpvOpLogicalAnd ||
                instruction.opcode == SpvOpLogicalOr) {
                const Opcode opcode = instruction.opcode == SpvOpLogicalAnd
                    ? Opcode::logical_and : Opcode::logical_or;
                return emit_binary(instruction, opcode, ValueType::boolean,
                                   ValueType::boolean)
                    ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }
            if (instruction.opcode == SpvOpSelect) {
                ValueId condition = 0U;
                ValueId true_value = 0U;
                ValueId false_value = 0U;
                if (!result_type_is(instruction, ValueType::u32) ||
                    !read_id_operand(instruction, 2U, condition) ||
                    !read_id_operand(instruction, 3U, true_value) ||
                    !read_id_operand(instruction, 4U, false_value) ||
                    !materialize(condition) ||
                    !materialize(true_value) ||
                    !materialize(false_value) ||
                    !lowered_type_is(condition, ValueType::boolean) ||
                    !lowered_type_is(true_value, ValueType::u32) ||
                    !lowered_type_is(false_value, ValueType::u32)) {
                    return SPV_ERROR_INVALID_DATA;
                }
                current_block().instructions.emplace_back(
                    instruction.result_id, Opcode::select_u32, condition,
                    true_value, 0U, false_value);
                lowered_types.emplace(instruction.result_id, ValueType::u32);
                current_saw_non_phi = true;
                return SPV_SUCCESS;
            }
            if (instruction.opcode == SpvOpFNegate) {
                ValueId source = 0U;
                if (!result_type_is(instruction, ValueType::f32) ||
                    !read_id_operand(instruction, 2U, source) ||
                    !materialize(source) ||
                    !lowered_type_is(source, ValueType::f32)) {
                    return SPV_ERROR_INVALID_DATA;
                }
                current_block().instructions.emplace_back(
                    instruction.result_id, Opcode::negate_f32, source,
                    rift::ir::kInvalidValue, 0U);
                lowered_types.emplace(instruction.result_id, ValueType::f32);
                current_saw_non_phi = true;
                return SPV_SUCCESS;
            }

            fail("unsupported SPIR-V opcode in target CFG function: " +
                 std::to_string(instruction.opcode));
            return SPV_ERROR_INVALID_DATA;
        };

    const spvtools::HeaderParser header_parser =
        [](const spv_endianness_t, const spv_parsed_header_t&) {
            return SPV_SUCCESS;
        };
    const bool parsed = tools.Parse(binary, header_parser, instruction_parser);
    if (!parsed || target_failed) {
        if (result.diagnostics.empty()) {
            add_diagnostic(result, instruction_index,
                           "SPIR-V CFG lowering failed");
        }
        clear_partial_result(result);
        result.parameter_uniformity.clear();
        result.buffer_loads.clear();
        return result;
    }

    if (!target_started || !target_completed || result.function.blocks.empty()) {
        add_diagnostic(result, instruction_index,
                       "named CFG function was not found or was not completely lowered");
        clear_partial_result(result);

        result.parameter_uniformity.clear();
        return result;
    }

    // Resolve phi edge operands only after every block has been parsed.
    // This is required for loop-carried values whose definitions occur in
    // later blocks in the module's textual order.
    for (const BasicBlock& block : result.function.blocks) {
        for (const PhiNode& phi : block.phis) {
            for (const PhiIncoming& incoming : phi.incoming) {
                if (!lowered_types.contains(incoming.value) &&
                    constants.contains(incoming.value)) {
                    static_cast<void>(materialize(incoming.value));
                }
                if (!lowered_type_is(incoming.value, phi.type)) {
                    target_failed = true;
                }
            }
        }
    }
    if (target_failed) {
        clear_partial_result(result);

        result.parameter_uniformity.clear();
        return result;
    }

    BasicBlock& entry = result.function.blocks.front();
    if (entry_parameter_count > entry.instructions.size()) {
        add_diagnostic(result, instruction_index,
                       "entry parameter placement is inconsistent");
        clear_partial_result(result);

        result.parameter_uniformity.clear();
        return result;
    }
    entry.instructions.erase(
        entry.instructions.begin(),
        entry.instructions.begin() +
            static_cast<std::ptrdiff_t>(entry_parameter_count));
    entry.instructions.insert(
        entry.instructions.begin(),
        parameter_instructions.begin(), parameter_instructions.end());
    entry_parameter_count = parameter_instructions.size();
    entry.instructions.insert(
        entry.instructions.begin() +
            static_cast<std::ptrdiff_t>(entry_parameter_count),
        pending_constants.begin(), pending_constants.end());

    for (const BufferLoadInfo& load : result.buffer_loads) {
        const auto value_type = lowered_types.find(load.result);
        const auto dynamic_type = load.dynamic_index == kInvalidValue
            ? lowered_types.end() : lowered_types.find(load.dynamic_index);
        const bool invalid_dynamic =
            load.dynamic_index == kInvalidValue
                ? load.array_stride_bytes != 0U
                : (load.array_stride_bytes == 0U ||
                   dynamic_type == lowered_types.end() ||
                   dynamic_type->second != ValueType::u32);
        if (load.parameter_index >= result.parameter_uniformity.size() ||
            load.parameter_index >= result.function.parameters.size() ||
            result.function.parameters[load.parameter_index] != ValueType::u32 ||
            load.result == kInvalidValue ||
            value_type == lowered_types.end() ||
            value_type->second != ValueType::u32 ||
            load.access_size_bytes != 4U || invalid_dynamic) {
            add_diagnostic(result, instruction_index,
                           "buffer-load provenance is inconsistent with lowered SSA parameters or address values");
            clear_partial_result(result);
            result.parameter_uniformity.clear();
            result.buffer_loads.clear();
            return result;
        }
    }

    if (result.parameter_uniformity.size() != result.function.parameters.size()) {
        add_diagnostic(result, instruction_index,
                       "parameter uniformity seed count does not match lowered function signature");
        clear_partial_result(result);
        result.parameter_uniformity.clear();
        return result;
    }

    const std::vector<rift::ir::CfgDiagnostic> verification =
        rift::ir::verify_cfg(result.function);
    if (!verification.empty()) {
        for (const rift::ir::CfgDiagnostic& diagnostic : verification) {
            add_diagnostic(
                result, diagnostic.instruction_index,
                "lowered CFG verification failed in block " +
                    std::to_string(diagnostic.block_id) + ": " +
                    diagnostic.message);
        }
        clear_partial_result(result);

        result.parameter_uniformity.clear();
        return result;
    }

    for (const BufferStoreInfo& store : result.buffer_stores) {
        const auto value_type = lowered_types.find(store.stored_value);
        const auto dynamic_type = store.dynamic_index == kInvalidValue
            ? lowered_types.end() : lowered_types.find(store.dynamic_index);
        const bool invalid_dynamic =
            store.dynamic_index == kInvalidValue
                ? store.array_stride_bytes != 0U
                : (store.array_stride_bytes == 0U ||
                   dynamic_type == lowered_types.end() ||
                   dynamic_type->second != ValueType::u32);
        if (value_type == lowered_types.end() ||
            value_type->second != ValueType::u32 ||
            store.access_size_bytes != 4U || invalid_dynamic) {
            add_diagnostic(result, instruction_index,
                           "buffer-store provenance is inconsistent with lowered SSA values or address");
            clear_partial_result(result);
            return result;
        }
    }

    if (!result.buffer_loads.empty() || !result.buffer_stores.empty()) {
        const rift::ir::UniformityResult uniformity =
            rift::ir::analyze_uniformity(
                result.function, result.parameter_uniformity);
        if (!uniformity.valid) {
            add_diagnostic(result, instruction_index,
                           "could not classify descriptor-backed memory addresses");
            clear_partial_result(result);
            return result;
        }
        for (BufferLoadInfo& load : result.buffer_loads) {
            load.address_uniformity =
                load.dynamic_index == kInvalidValue
                    ? rift::ir::Uniformity::uniform
                    : uniformity.value_of(load.dynamic_index);
        }
        for (BufferStoreInfo& store : result.buffer_stores) {
            store.address_uniformity =
                store.dynamic_index == kInvalidValue
                    ? rift::ir::Uniformity::uniform
                    : uniformity.value_of(store.dynamic_index);
        }

        std::string effect_diagnostic;
        if (!build_memory_effect_ssa(result, effect_diagnostic)) {
            add_diagnostic(result, instruction_index,
                           "memory-effect SSA construction failed: " +
                               effect_diagnostic);
            clear_partial_result(result);
            return result;
        }
    }

    if (result.buffer_loads.empty() && result.buffer_stores.empty() &&
        !result.memory_barriers.empty()) {
        std::string effect_diagnostic;
        if (!build_memory_effect_ssa(result, effect_diagnostic)) {
            add_diagnostic(result, instruction_index,
                           "barrier effect-SSA construction failed: " +
                               effect_diagnostic);
            clear_partial_result(result);
            return result;
        }
    }

    result.success = true;
    return result;
}

std::vector<MemoryEffectDiagnostic> verify_memory_effect_ssa(
    const CfgLoweringResult& result) {
    std::vector<MemoryEffectDiagnostic> diagnostics;
    const auto report = [&diagnostics](const ir::BlockId block,
                                       std::string message) {
        diagnostics.push_back({block, std::move(message)});
    };

    if (!result.success) {
        report(ir::kInvalidBlock,
               "cannot verify memory effects on an unsuccessful CFG lowering result");
        return diagnostics;
    }
    const auto cfg_diagnostics = ir::verify_cfg(result.function);
    if (!cfg_diagnostics.empty()) {
        report(cfg_diagnostics.front().block_id,
               "memory-effect verification requires a valid scalar CFG");
        return diagnostics;
    }

    if (result.buffer_loads.empty() && result.buffer_stores.empty() &&
        result.memory_barriers.empty()) {
        if (!result.memory_effect_phis.empty() ||
            !result.block_memory_effects.empty()) {
            report(ir::kInvalidBlock,
                   "memory-effect graph exists without any memory operations");
        }
        return diagnostics;
    }

    CfgLoweringResult expected = result;
    expected.memory_effect_phis.clear();
    expected.block_memory_effects.clear();
    for (BufferLoadInfo& load : expected.buffer_loads) {
        load.effect_in = kInvalidMemoryEffectToken;
        load.effect_out = kInvalidMemoryEffectToken;
    }
    for (BufferStoreInfo& store : expected.buffer_stores) {
        store.effect_in = kInvalidMemoryEffectToken;
        store.effect_out = kInvalidMemoryEffectToken;
    }
    for (MemoryBarrierInfo& barrier : expected.memory_barriers) {
        barrier.effect_in = kInvalidMemoryEffectToken;
        barrier.effect_out = kInvalidMemoryEffectToken;
    }

    std::string construction_error;
    if (!build_memory_effect_ssa(expected, construction_error)) {
        report(ir::kInvalidBlock,
               "could not reconstruct expected memory-effect SSA: " +
                   construction_error);
        return diagnostics;
    }

    if (result.block_memory_effects.size() != expected.block_memory_effects.size()) {
        report(ir::kInvalidBlock,
               "memory-effect block summary count does not match CFG block count");
        return diagnostics;
    }
    for (std::size_t index = 0U;
         index < expected.block_memory_effects.size(); ++index) {
        const BlockMemoryEffect& actual = result.block_memory_effects[index];
        const BlockMemoryEffect& canonical = expected.block_memory_effects[index];
        if (actual.block != canonical.block ||
            actual.entry != canonical.entry ||
            actual.exit != canonical.exit) {
            report(canonical.block,
                   "memory-effect block entry/exit token chain is inconsistent");
            return diagnostics;
        }
    }

    if (result.memory_effect_phis.size() != expected.memory_effect_phis.size()) {
        report(ir::kInvalidBlock,
               "memory-effect phi count does not match CFG predecessor structure");
        return diagnostics;
    }
    for (std::size_t index = 0U;
         index < expected.memory_effect_phis.size(); ++index) {
        const MemoryEffectPhi& actual = result.memory_effect_phis[index];
        const MemoryEffectPhi& canonical = expected.memory_effect_phis[index];
        if (actual.block != canonical.block ||
            actual.result != canonical.result ||
            actual.incoming.size() != canonical.incoming.size()) {
            report(canonical.block,
                   "memory-effect phi header or predecessor count is inconsistent");
            return diagnostics;
        }
        for (std::size_t incoming = 0U;
             incoming < canonical.incoming.size(); ++incoming) {
            if (actual.incoming[incoming].predecessor !=
                    canonical.incoming[incoming].predecessor ||
                actual.incoming[incoming].token !=
                    canonical.incoming[incoming].token) {
                report(canonical.block,
                       "memory-effect phi incoming token does not match its predecessor exit");
                return diagnostics;
            }
        }
    }

    for (std::size_t index = 0U; index < result.buffer_loads.size(); ++index) {
        const BufferLoadInfo& actual = result.buffer_loads[index];
        const BufferLoadInfo& canonical = expected.buffer_loads[index];
        if (actual.effect_in != canonical.effect_in ||
            actual.effect_out != canonical.effect_out) {
            report(actual.source_block,
                   "buffer load effect tokens do not preserve source order");
            return diagnostics;
        }
    }
    for (std::size_t index = 0U; index < result.buffer_stores.size(); ++index) {
        const BufferStoreInfo& actual = result.buffer_stores[index];
        const BufferStoreInfo& canonical = expected.buffer_stores[index];
        if (actual.effect_in != canonical.effect_in ||
            actual.effect_out != canonical.effect_out) {
            report(actual.source_block,
                   "buffer store effect tokens do not preserve source order");
            return diagnostics;
        }
    }
    for (std::size_t index = 0U; index < result.memory_barriers.size(); ++index) {
        const MemoryBarrierInfo& actual = result.memory_barriers[index];
        const MemoryBarrierInfo& canonical = expected.memory_barriers[index];
        if (actual.kind != canonical.kind ||
            actual.execution_scope != canonical.execution_scope ||
            actual.memory_scope != canonical.memory_scope ||
            actual.memory_semantics != canonical.memory_semantics ||
            actual.source_block != canonical.source_block ||
            actual.source_instruction_index != canonical.source_instruction_index ||
            actual.effect_in != canonical.effect_in ||
            actual.effect_out != canonical.effect_out) {
            report(canonical.source_block,
                   "memory barrier metadata or effect tokens are inconsistent");
            return diagnostics;
        }
    }
    return diagnostics;
}

} // namespace rift::spirv
