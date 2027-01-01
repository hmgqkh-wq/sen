#include "rift/ir/cfg_passes.hpp"

#include <algorithm>

#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rift::ir {
namespace {

enum class DefinitionKind {
    instruction,
    phi
};

struct DefinitionRef final {
    DefinitionKind kind{DefinitionKind::instruction};
    std::size_t block_index{0U};
    std::size_t value_index{0U};
};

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

struct ConstantValue final {
    ValueType type{ValueType::u32};
    std::uint32_t bits{0U};
};

struct InstructionRef final {
    std::size_t block_index{0U};
    std::size_t instruction_index{0U};
};

bool fold_instruction(
    Instruction& instruction,
    const std::unordered_map<ValueId, ConstantValue>& constants,
    ConstantValue& result) {
    const auto get = [&constants](const ValueId id,
                                  const ValueType expected,
                                  std::uint32_t& bits) {
        const auto found = constants.find(id);
        if (found == constants.end() || found->second.type != expected) {
            return false;
        }
        bits = found->second.bits;
        return true;
    };

    std::uint32_t lhs = 0U;
    std::uint32_t rhs = 0U;
    std::uint32_t condition = 0U;
    std::uint32_t true_value = 0U;
    std::uint32_t false_value = 0U;

    switch (instruction.opcode) {
    case Opcode::add_u32:
        if (!get(instruction.src0, ValueType::u32, lhs) ||
            !get(instruction.src1, ValueType::u32, rhs)) return false;
        result = {ValueType::u32, lhs + rhs};
        break;
    case Opcode::subtract_u32:
        if (!get(instruction.src0, ValueType::u32, lhs) ||
            !get(instruction.src1, ValueType::u32, rhs)) return false;
        result = {ValueType::u32, lhs - rhs};
        break;
    case Opcode::multiply_u32:
        if (!get(instruction.src0, ValueType::u32, lhs) ||
            !get(instruction.src1, ValueType::u32, rhs)) return false;
        result = {ValueType::u32, lhs * rhs};
        break;
    case Opcode::xor_u32:
        if (!get(instruction.src0, ValueType::u32, lhs) ||
            !get(instruction.src1, ValueType::u32, rhs)) return false;
        result = {ValueType::u32, lhs ^ rhs};
        break;
    case Opcode::and_u32:
        if (!get(instruction.src0, ValueType::u32, lhs) ||
            !get(instruction.src1, ValueType::u32, rhs)) return false;
        result = {ValueType::u32, lhs & rhs};
        break;
    case Opcode::or_u32:
        if (!get(instruction.src0, ValueType::u32, lhs) ||
            !get(instruction.src1, ValueType::u32, rhs)) return false;
        result = {ValueType::u32, lhs | rhs};
        break;
    case Opcode::dot_u8x4_unsigned:
    case Opcode::dot_u8x4_unsigned_scalar: {
        if (!get(instruction.src0, ValueType::u32, lhs) ||
            !get(instruction.src1, ValueType::u32, rhs)) return false;
        const std::uint32_t lane0 = (lhs & 0xffU) * (rhs & 0xffU);
        const std::uint32_t lane1 = ((lhs >> 8U) & 0xffU) *
                                    ((rhs >> 8U) & 0xffU);
        const std::uint32_t lane2 = ((lhs >> 16U) & 0xffU) *
                                    ((rhs >> 16U) & 0xffU);
        const std::uint32_t lane3 = ((lhs >> 24U) & 0xffU) *
                                    ((rhs >> 24U) & 0xffU);
        result = {ValueType::u32, lane0 + lane1 + lane2 + lane3};
        break;
    }
    case Opcode::equal_u32:
        if (!get(instruction.src0, ValueType::u32, lhs) ||
            !get(instruction.src1, ValueType::u32, rhs)) return false;
        result = {ValueType::boolean, lhs == rhs ? 1U : 0U};
        break;
    case Opcode::unsigned_less_than_u32:
        if (!get(instruction.src0, ValueType::u32, lhs) ||
            !get(instruction.src1, ValueType::u32, rhs)) return false;
        result = {ValueType::boolean, lhs < rhs ? 1U : 0U};
        break;
    case Opcode::logical_not:
        if (!get(instruction.src0, ValueType::boolean, lhs)) return false;
        result = {ValueType::boolean, lhs == 0U ? 1U : 0U};
        break;
    case Opcode::logical_and:
        if (!get(instruction.src0, ValueType::boolean, lhs) ||
            !get(instruction.src1, ValueType::boolean, rhs)) return false;
        result = {ValueType::boolean,
                  lhs != 0U && rhs != 0U ? 1U : 0U};
        break;
    case Opcode::logical_or:
        if (!get(instruction.src0, ValueType::boolean, lhs) ||
            !get(instruction.src1, ValueType::boolean, rhs)) return false;
        result = {ValueType::boolean,
                  lhs != 0U || rhs != 0U ? 1U : 0U};
        break;
    case Opcode::select_u32:
        if (!get(instruction.src0, ValueType::boolean, condition) ||
            !get(instruction.src1, ValueType::u32, true_value) ||
            !get(instruction.src2, ValueType::u32, false_value)) return false;
        result = {ValueType::u32,
                  condition != 0U ? true_value : false_value};
        break;
    case Opcode::parameter_u32:
    case Opcode::parameter_bool:
    case Opcode::constant_u32:
    case Opcode::constant_bool:
    case Opcode::parameter_f32:
    case Opcode::constant_f32:
    case Opcode::add_f32:
    case Opcode::subtract_f32:
    case Opcode::multiply_f32:
    case Opcode::negate_f32:
        return false;
    }

    instruction.opcode = result.type == ValueType::u32
        ? Opcode::constant_u32 : Opcode::constant_bool;
    instruction.src0 = kInvalidValue;
    instruction.src1 = kInvalidValue;
    instruction.src2 = kInvalidValue;
    instruction.immediate = result.bits;
    return true;
}



ValueId resolve_alias(
    ValueId value,
    const std::unordered_map<ValueId, ValueId>& aliases) noexcept {
    for (std::size_t step = 0U; step < aliases.size(); ++step) {
        const auto found = aliases.find(value);
        if (found == aliases.end() || found->second == value) break;
        value = found->second;
    }
    return value;
}

bool simplify_algebraic_identity(
    const Instruction& instruction,
    const std::unordered_map<ValueId, ConstantValue>& constants,
    ValueId& replacement,
    ConstantValue& folded,
    bool& produces_constant) noexcept {
    replacement = kInvalidValue;
    produces_constant = false;

    const auto get_constant = [&constants](
        const ValueId value, const ValueType type, std::uint32_t& bits) {
        const auto found = constants.find(value);
        if (found == constants.end() || found->second.type != type) return false;
        bits = found->second.bits;
        return true;
    };
    const auto alias = [&replacement](const ValueId value) {
        replacement = value;
        return true;
    };
    const auto constant = [&folded, &produces_constant](
        const ValueType type, const std::uint32_t bits) {
        folded = ConstantValue{type, bits};
        produces_constant = true;
        return true;
    };

    std::uint32_t lhs = 0U;
    std::uint32_t rhs = 0U;
    const bool lhs_u32 = get_constant(
        instruction.src0, ValueType::u32, lhs);
    const bool rhs_u32 = get_constant(
        instruction.src1, ValueType::u32, rhs);

    switch (instruction.opcode) {
    case Opcode::add_u32:
        if (lhs_u32 && lhs == 0U) return alias(instruction.src1);
        if (rhs_u32 && rhs == 0U) return alias(instruction.src0);
        break;
    case Opcode::subtract_u32:
        if (instruction.src0 == instruction.src1) {
            return constant(ValueType::u32, 0U);
        }
        if (rhs_u32 && rhs == 0U) return alias(instruction.src0);
        break;
    case Opcode::multiply_u32:
        if ((lhs_u32 && lhs == 0U) || (rhs_u32 && rhs == 0U)) {
            return constant(ValueType::u32, 0U);
        }
        if (lhs_u32 && lhs == 1U) return alias(instruction.src1);
        if (rhs_u32 && rhs == 1U) return alias(instruction.src0);
        break;
    case Opcode::xor_u32:
        if (instruction.src0 == instruction.src1) {
            return constant(ValueType::u32, 0U);
        }
        if (lhs_u32 && lhs == 0U) return alias(instruction.src1);
        if (rhs_u32 && rhs == 0U) return alias(instruction.src0);
        break;
    case Opcode::and_u32:
        if ((lhs_u32 && lhs == 0U) || (rhs_u32 && rhs == 0U)) {
            return constant(ValueType::u32, 0U);
        }
        if (instruction.src0 == instruction.src1) return alias(instruction.src0);
        if (lhs_u32 && lhs == UINT32_MAX) return alias(instruction.src1);
        if (rhs_u32 && rhs == UINT32_MAX) return alias(instruction.src0);
        break;
    case Opcode::or_u32:
        if ((lhs_u32 && lhs == UINT32_MAX) ||
            (rhs_u32 && rhs == UINT32_MAX)) {
            return constant(ValueType::u32, UINT32_MAX);
        }
        if (instruction.src0 == instruction.src1) return alias(instruction.src0);
        if (lhs_u32 && lhs == 0U) return alias(instruction.src1);
        if (rhs_u32 && rhs == 0U) return alias(instruction.src0);
        break;
    case Opcode::dot_u8x4_unsigned:
    case Opcode::dot_u8x4_unsigned_scalar:
        break;
    case Opcode::equal_u32:
        if (instruction.src0 == instruction.src1) {
            return constant(ValueType::boolean, 1U);
        }
        break;
    case Opcode::unsigned_less_than_u32:
        if (instruction.src0 == instruction.src1) {
            return constant(ValueType::boolean, 0U);
        }
        break;
    case Opcode::logical_and:
    case Opcode::logical_or: {
        std::uint32_t lhs_bool = 0U;
        std::uint32_t rhs_bool = 0U;
        const bool lhs_known = get_constant(
            instruction.src0, ValueType::boolean, lhs_bool);
        const bool rhs_known = get_constant(
            instruction.src1, ValueType::boolean, rhs_bool);
        if (instruction.opcode == Opcode::logical_and) {
            if ((lhs_known && lhs_bool == 0U) ||
                (rhs_known && rhs_bool == 0U)) {
                return constant(ValueType::boolean, 0U);
            }
            if (lhs_known && lhs_bool != 0U) return alias(instruction.src1);
            if (rhs_known && rhs_bool != 0U) return alias(instruction.src0);
        } else {
            if ((lhs_known && lhs_bool != 0U) ||
                (rhs_known && rhs_bool != 0U)) {
                return constant(ValueType::boolean, 1U);
            }
            if (lhs_known && lhs_bool == 0U) return alias(instruction.src1);
            if (rhs_known && rhs_bool == 0U) return alias(instruction.src0);
        }
        if (instruction.src0 == instruction.src1) return alias(instruction.src0);
        break;
    }
    case Opcode::select_u32: {
        if (instruction.src1 == instruction.src2) {
            return alias(instruction.src1);
        }
        std::uint32_t condition = 0U;
        if (get_constant(instruction.src0, ValueType::boolean, condition)) {
            return alias(condition != 0U
                ? instruction.src1 : instruction.src2);
        }
        break;
    }
    case Opcode::logical_not:
    case Opcode::parameter_u32:
    case Opcode::parameter_bool:
    case Opcode::constant_u32:
    case Opcode::constant_bool:
    case Opcode::parameter_f32:
    case Opcode::constant_f32:
    case Opcode::add_f32:
    case Opcode::subtract_f32:
    case Opcode::multiply_f32:
    case Opcode::negate_f32:
        break;
    }
    return false;
}

} // namespace

bool eliminate_dead_values(
    GraphFunction& function,
    CfgOptimizationStats& stats,
    std::vector<CfgDiagnostic>& diagnostics) {
    diagnostics.clear();
    stats = CfgOptimizationStats{};
    const std::vector<CfgDiagnostic> initial_diagnostics = verify_cfg(function);
    if (!initial_diagnostics.empty()) {
        diagnostics = initial_diagnostics;
        return false;
    }

    GraphFunction candidate = function;
    std::unordered_map<ValueId, DefinitionRef> definitions;
    std::size_t total_definitions = 0U;
    for (const BasicBlock& block : candidate.blocks) {
        total_definitions += block.phis.size() + block.instructions.size();
    }
    definitions.reserve(total_definitions);

    for (std::size_t block_index = 0U;
         block_index < candidate.blocks.size(); ++block_index) {
        const BasicBlock& block = candidate.blocks[block_index];
        for (std::size_t phi_index = 0U;
             phi_index < block.phis.size(); ++phi_index) {
            definitions.emplace(
                block.phis[phi_index].result,
                DefinitionRef{DefinitionKind::phi, block_index, phi_index});
        }
        for (std::size_t instruction_index = 0U;
             instruction_index < block.instructions.size();
             ++instruction_index) {
            definitions.emplace(
                block.instructions[instruction_index].result,
                DefinitionRef{DefinitionKind::instruction, block_index,
                              instruction_index});
        }
    }

    std::unordered_set<ValueId> live_values;
    live_values.reserve(total_definitions);
    std::vector<ValueId> worklist;
    worklist.reserve(total_definitions);

    const auto mark_live = [&live_values, &worklist](const ValueId value) {
        if (value != kInvalidValue && live_values.insert(value).second) {
            worklist.push_back(value);
        }
    };

    for (const BasicBlock& block : candidate.blocks) {
        if (block.terminator.kind == TerminatorKind::conditional_branch) {
            mark_live(block.terminator.condition);
        } else if (block.terminator.kind == TerminatorKind::switch_branch) {
            mark_live(block.terminator.selector);
        } else if (block.terminator.kind == TerminatorKind::return_value) {
            mark_live(block.terminator.return_value);
        }

        // Parameters are part of the function's public signature. Preserve
        // their definitions even when the current body does not consume them.
        for (const Instruction& instruction : block.instructions) {
            if (is_parameter(instruction.opcode)) {
                mark_live(instruction.result);
            }
        }
    }

    while (!worklist.empty()) {
        const ValueId value = worklist.back();
        worklist.pop_back();
        const auto found = definitions.find(value);
        if (found == definitions.end()) {
            // verify_cfg has already checked every definition and use.
            diagnostics.push_back(
                {0U, 0U, "CFG DCE could not find a verified value definition"});
            return false;
        }

        const DefinitionRef definition = found->second;
        const BasicBlock& block = candidate.blocks[definition.block_index];
        if (definition.kind == DefinitionKind::phi) {
            const PhiNode& phi = block.phis[definition.value_index];
            for (const PhiIncoming& incoming : phi.incoming) {
                mark_live(incoming.value);
            }
            continue;
        }

        const Instruction& instruction =
            block.instructions[definition.value_index];
        switch (instruction.opcode) {
        case Opcode::parameter_u32:
        case Opcode::parameter_bool:
        case Opcode::parameter_f32:
        case Opcode::constant_u32:
        case Opcode::constant_bool:
        case Opcode::constant_f32:
            break;
        case Opcode::add_u32:
        case Opcode::subtract_u32:
        case Opcode::multiply_u32:
        case Opcode::xor_u32:
        case Opcode::and_u32:
        case Opcode::or_u32:
        case Opcode::dot_u8x4_unsigned:
        case Opcode::dot_u8x4_unsigned_scalar:
        case Opcode::equal_u32:
        case Opcode::unsigned_less_than_u32:
        case Opcode::logical_and:
        case Opcode::logical_or:
        case Opcode::add_f32:
        case Opcode::subtract_f32:
        case Opcode::multiply_f32:
            mark_live(instruction.src0);
            mark_live(instruction.src1);
            break;
        case Opcode::logical_not:
        case Opcode::negate_f32:
            mark_live(instruction.src0);
            break;
        case Opcode::select_u32:
            mark_live(instruction.src0);
            mark_live(instruction.src1);
            mark_live(instruction.src2);
            break;
        }
    }

    CfgOptimizationStats updated_stats{};
    for (BasicBlock& block : candidate.blocks) {
        const std::size_t old_phi_count = block.phis.size();
        block.phis.erase(
            std::remove_if(
                block.phis.begin(), block.phis.end(),
                [&live_values](const PhiNode& phi) {
                    return !live_values.contains(phi.result);
                }),
            block.phis.end());
        updated_stats.phis_removed += old_phi_count - block.phis.size();

        const std::size_t old_instruction_count = block.instructions.size();
        block.instructions.erase(
            std::remove_if(
                block.instructions.begin(), block.instructions.end(),
                [&live_values](const Instruction& instruction) {
                    return !is_parameter(instruction.opcode) &&
                           !live_values.contains(instruction.result);
                }),
            block.instructions.end());
        updated_stats.instructions_removed +=
            old_instruction_count - block.instructions.size();
    }

    const std::vector<CfgDiagnostic> final_diagnostics = verify_cfg(candidate);
    if (!final_diagnostics.empty()) {
        diagnostics = final_diagnostics;
        return false;
    }

    function = std::move(candidate);
    stats = updated_stats;
    return true;
}

bool optimize_cfg(
    GraphFunction& function,
    CfgOptimizationStats& stats,
    std::vector<CfgDiagnostic>& diagnostics) {
    stats = CfgOptimizationStats{};
    diagnostics.clear();

    const std::vector<CfgDiagnostic> initial_diagnostics = verify_cfg(function);
    if (!initial_diagnostics.empty()) {
        diagnostics = initial_diagnostics;
        return false;
    }

    GraphFunction candidate = function;
    std::unordered_map<ValueId, ConstantValue> constants;
    std::unordered_map<ValueId, std::vector<InstructionRef>> users;
    std::vector<ValueId> worklist;
    std::unordered_map<ValueId, ValueId> aliases;
    std::size_t instruction_count = 0U;
    for (const BasicBlock& block : candidate.blocks) {
        instruction_count += block.instructions.size();
    }
    constants.reserve(instruction_count);
    users.reserve(instruction_count);
    worklist.reserve(instruction_count);
    aliases.reserve(instruction_count);

    std::size_t folded_count = 0U;
    // Iterate constant propagation and exact u32 identities to a fixed point.
    // Aliases always point to an already-dominating operand, so replacing a
    // use preserves SSA semantics and allows DCE to remove the old operation.
    for (std::size_t iteration = 0U;
         iteration <= instruction_count; ++iteration) {
        constants.clear();
        users.clear();
        worklist.clear();

        for (std::size_t block_index = 0U;
             block_index < candidate.blocks.size(); ++block_index) {
            const BasicBlock& block = candidate.blocks[block_index];
            for (std::size_t instruction_index = 0U;
                 instruction_index < block.instructions.size();
                 ++instruction_index) {
                const Instruction& instruction = block.instructions[instruction_index];
                if (aliases.contains(instruction.result)) continue;

                if (instruction.opcode == Opcode::constant_u32 ||
                    instruction.opcode == Opcode::constant_bool) {
                    const ValueType type = instruction.opcode == Opcode::constant_u32
                        ? ValueType::u32 : ValueType::boolean;
                    constants.insert_or_assign(
                        instruction.result,
                        ConstantValue{type, instruction.immediate});
                    worklist.push_back(instruction.result);
                    continue;
                }

                const InstructionRef reference{block_index, instruction_index};
                switch (instruction.opcode) {
                case Opcode::add_u32:
                case Opcode::subtract_u32:
                case Opcode::multiply_u32:
                case Opcode::xor_u32:
                case Opcode::and_u32:
                case Opcode::or_u32:
                case Opcode::dot_u8x4_unsigned:
                case Opcode::dot_u8x4_unsigned_scalar:
                case Opcode::equal_u32:
                case Opcode::unsigned_less_than_u32:
                case Opcode::logical_and:
                case Opcode::logical_or:
                case Opcode::add_f32:
                case Opcode::subtract_f32:
                case Opcode::multiply_f32:
                    users[instruction.src0].push_back(reference);
                    users[instruction.src1].push_back(reference);
                    break;
                case Opcode::logical_not:
                case Opcode::negate_f32:
                    users[instruction.src0].push_back(reference);
                    break;
                case Opcode::select_u32:
                    users[instruction.src0].push_back(reference);
                    users[instruction.src1].push_back(reference);
                    users[instruction.src2].push_back(reference);
                    break;
                case Opcode::parameter_u32:
                case Opcode::parameter_bool:
                case Opcode::constant_u32:
                case Opcode::constant_bool:
                case Opcode::parameter_f32:
                case Opcode::constant_f32:
                    break;
                }
            }
        }

        while (!worklist.empty()) {
            const ValueId newly_constant = worklist.back();
            worklist.pop_back();
            const auto found_users = users.find(newly_constant);
            if (found_users == users.end()) continue;

            for (const InstructionRef reference : found_users->second) {
                Instruction& instruction =
                    candidate.blocks[reference.block_index]
                        .instructions[reference.instruction_index];
                if (aliases.contains(instruction.result) ||
                    is_constant(instruction.opcode) ||
                    is_parameter(instruction.opcode)) {
                    continue;
                }

                ConstantValue folded{};
                if (!fold_instruction(instruction, constants, folded)) continue;
                constants.insert_or_assign(instruction.result, folded);
                worklist.push_back(instruction.result);
                ++folded_count;
            }
        }

        bool simplified_any = false;
        for (BasicBlock& block : candidate.blocks) {
            for (Instruction& instruction : block.instructions) {
                if (aliases.contains(instruction.result) ||
                    is_constant(instruction.opcode) ||
                    is_parameter(instruction.opcode)) {
                    continue;
                }
                instruction.src0 = resolve_alias(instruction.src0, aliases);
                instruction.src1 = resolve_alias(instruction.src1, aliases);
                instruction.src2 = resolve_alias(instruction.src2, aliases);

                ValueId replacement = kInvalidValue;
                ConstantValue folded{};
                bool produces_constant = false;
                if (!simplify_algebraic_identity(
                        instruction, constants, replacement, folded,
                        produces_constant)) {
                    continue;
                }

                if (produces_constant) {
                    instruction.opcode = folded.type == ValueType::u32
                        ? Opcode::constant_u32 : Opcode::constant_bool;
                    instruction.src0 = kInvalidValue;
                    instruction.src1 = kInvalidValue;
                    instruction.src2 = kInvalidValue;
                    instruction.immediate = folded.bits;
                    ++folded_count;
                } else if (replacement != kInvalidValue) {
                    aliases.emplace(instruction.result, replacement);
                } else {
                    continue;
                }
                simplified_any = true;
            }
        }

        if (!simplified_any) break;

        for (BasicBlock& block : candidate.blocks) {
            for (PhiNode& phi : block.phis) {
                for (PhiIncoming& incoming : phi.incoming) {
                    incoming.value = resolve_alias(incoming.value, aliases);
                }
            }
            for (Instruction& instruction : block.instructions) {
                instruction.src0 = resolve_alias(instruction.src0, aliases);
                instruction.src1 = resolve_alias(instruction.src1, aliases);
                instruction.src2 = resolve_alias(instruction.src2, aliases);
            }
            block.terminator.condition =
                resolve_alias(block.terminator.condition, aliases);
            block.terminator.selector =
                resolve_alias(block.terminator.selector, aliases);
            block.terminator.return_value =
                resolve_alias(block.terminator.return_value, aliases);
        }
    }

    CfgOptimizationStats dce_stats{};
    if (!eliminate_dead_values(candidate, dce_stats, diagnostics)) {
        stats = CfgOptimizationStats{};
        return false;
    }

    const std::vector<CfgDiagnostic> final_diagnostics = verify_cfg(candidate);
    if (!final_diagnostics.empty()) {
        diagnostics = final_diagnostics;
        stats = CfgOptimizationStats{};
        return false;
    }

    function = std::move(candidate);
    stats.instructions_folded = folded_count;
    stats.instructions_removed = dce_stats.instructions_removed;
    stats.phis_removed = dce_stats.phis_removed;
    return true;
}

} // namespace rift::ir
