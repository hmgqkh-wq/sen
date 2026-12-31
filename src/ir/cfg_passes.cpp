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
    std::size_t instruction_count = 0U;
    for (const BasicBlock& block : candidate.blocks) {
        instruction_count += block.instructions.size();
    }
    constants.reserve(instruction_count);
    users.reserve(instruction_count);
    worklist.reserve(instruction_count);

    const auto add_user = [&users](const ValueId value,
                                   const InstructionRef reference) {
        if (value != kInvalidValue) {
            users[value].push_back(reference);
        }
    };

    for (std::size_t block_index = 0U;
         block_index < candidate.blocks.size(); ++block_index) {
        const BasicBlock& block = candidate.blocks[block_index];
        for (std::size_t instruction_index = 0U;
             instruction_index < block.instructions.size();
             ++instruction_index) {
            const Instruction& instruction = block.instructions[instruction_index];
            if (instruction.opcode == Opcode::constant_u32 ||
                instruction.opcode == Opcode::constant_bool) {
                ValueType type = instruction.opcode == Opcode::constant_u32
                    ? ValueType::u32 : ValueType::boolean;
                constants.emplace(instruction.result,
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
            case Opcode::equal_u32:
            case Opcode::unsigned_less_than_u32:
            case Opcode::logical_and:
            case Opcode::logical_or:
            case Opcode::add_f32:
            case Opcode::subtract_f32:
            case Opcode::multiply_f32:
                add_user(instruction.src0, reference);
                add_user(instruction.src1, reference);
                break;
            case Opcode::logical_not:
            case Opcode::negate_f32:
                add_user(instruction.src0, reference);
                break;
            case Opcode::select_u32:
                add_user(instruction.src0, reference);
                add_user(instruction.src1, reference);
                add_user(instruction.src2, reference);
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

    std::size_t folded_count = 0U;
    while (!worklist.empty()) {
        const ValueId newly_constant = worklist.back();
        worklist.pop_back();
        const auto found_users = users.find(newly_constant);
        if (found_users == users.end()) {
            continue;
        }

        for (const InstructionRef reference : found_users->second) {
            Instruction& instruction =
                candidate.blocks[reference.block_index]
                    .instructions[reference.instruction_index];
            if (is_constant(instruction.opcode) ||
                is_parameter(instruction.opcode)) {
                continue;
            }

            ConstantValue folded{};
            if (!fold_instruction(instruction, constants, folded)) {
                continue;
            }

            constants.insert_or_assign(instruction.result, folded);
            worklist.push_back(instruction.result);
            ++folded_count;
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

namespace {

struct FoldConstant final {
    ValueType type{ValueType::u32};
    std::uint32_t bits{0U};
};

bool try_fold_constant_instruction(
    const Instruction& instruction,
    const std::unordered_map<ValueId, FoldConstant>& constants,
    FoldConstant& folded) {
    const auto get = [&constants](const ValueId id) -> const FoldConstant* {
        const auto found = constants.find(id);
        return found == constants.end() ? nullptr : &found->second;
    };

    const FoldConstant* a = nullptr;
    const FoldConstant* b = nullptr;
    const FoldConstant* c = nullptr;

    switch (instruction.opcode) {
    case Opcode::add_u32:
    case Opcode::subtract_u32:
    case Opcode::multiply_u32:
    case Opcode::xor_u32:
    case Opcode::and_u32:
    case Opcode::or_u32:
    case Opcode::equal_u32:
    case Opcode::unsigned_less_than_u32:
        a = get(instruction.src0);
        b = get(instruction.src1);
        if (a == nullptr || b == nullptr ||
            a->type != ValueType::u32 || b->type != ValueType::u32) {
            return false;
        }
        break;
    case Opcode::logical_not:
        a = get(instruction.src0);
        if (a == nullptr || a->type != ValueType::boolean) {
            return false;
        }
        break;
    case Opcode::logical_and:
    case Opcode::logical_or:
        a = get(instruction.src0);
        b = get(instruction.src1);
        if (a == nullptr || b == nullptr ||
            a->type != ValueType::boolean || b->type != ValueType::boolean) {
            return false;
        }
        break;
    case Opcode::select_u32:
        a = get(instruction.src0);
        b = get(instruction.src1);
        c = get(instruction.src2);
        if (a == nullptr || b == nullptr || c == nullptr ||
            a->type != ValueType::boolean ||
            b->type != ValueType::u32 || c->type != ValueType::u32) {
            return false;
        }
        break;
    default:
        return false;
    }

    switch (instruction.opcode) {
    case Opcode::add_u32:
        folded = {ValueType::u32, a->bits + b->bits};
        return true;
    case Opcode::subtract_u32:
        folded = {ValueType::u32, a->bits - b->bits};
        return true;
    case Opcode::multiply_u32:
        folded = {ValueType::u32, a->bits * b->bits};
        return true;
    case Opcode::xor_u32:
        folded = {ValueType::u32, a->bits ^ b->bits};
        return true;
    case Opcode::and_u32:
        folded = {ValueType::u32, a->bits & b->bits};
        return true;
    case Opcode::or_u32:
        folded = {ValueType::u32, a->bits | b->bits};
        return true;
    case Opcode::equal_u32:
        folded = {ValueType::boolean, a->bits == b->bits ? 1U : 0U};
        return true;
    case Opcode::unsigned_less_than_u32:
        folded = {ValueType::boolean, a->bits < b->bits ? 1U : 0U};
        return true;
    case Opcode::logical_not:
        folded = {ValueType::boolean, a->bits == 0U ? 1U : 0U};
        return true;
    case Opcode::logical_and:
        folded = {ValueType::boolean,
                  (a->bits != 0U && b->bits != 0U) ? 1U : 0U};
        return true;
    case Opcode::logical_or:
        folded = {ValueType::boolean,
                  (a->bits != 0U || b->bits != 0U) ? 1U : 0U};
        return true;
    case Opcode::select_u32:
        folded = {ValueType::u32, a->bits != 0U ? b->bits : c->bits};
        return true;
    default:
        return false;
    }
}

void add_fold_user(
    std::unordered_map<ValueId, std::vector<Instruction*>>& users,
    const ValueId source,
    Instruction& instruction) {
    if (source != kInvalidValue) {
        users[source].push_back(&instruction);
    }
}

std::size_t fold_cfg_constants(GraphFunction& function) {
    std::size_t instruction_count = 0U;
    for (const BasicBlock& block : function.blocks) {
        instruction_count += block.instructions.size();
    }

    std::unordered_map<ValueId, FoldConstant> constants;
    std::unordered_map<ValueId, std::vector<Instruction*>> users;
    std::vector<ValueId> worklist;
    constants.reserve(instruction_count);
    users.reserve(instruction_count);
    worklist.reserve(instruction_count);

    for (BasicBlock& block : function.blocks) {
        for (Instruction& instruction : block.instructions) {
            if (instruction.opcode == Opcode::constant_u32) {
                constants.emplace(
                    instruction.result,
                    FoldConstant{ValueType::u32, instruction.immediate});
                worklist.push_back(instruction.result);
                continue;
            }
            if (instruction.opcode == Opcode::constant_bool) {
                constants.emplace(
                    instruction.result,
                    FoldConstant{ValueType::boolean, instruction.immediate});
                worklist.push_back(instruction.result);
                continue;
            }

            switch (instruction.opcode) {
            case Opcode::add_u32:
            case Opcode::subtract_u32:
            case Opcode::multiply_u32:
            case Opcode::xor_u32:
            case Opcode::and_u32:
            case Opcode::or_u32:
            case Opcode::equal_u32:
            case Opcode::unsigned_less_than_u32:
            case Opcode::logical_and:
            case Opcode::logical_or:
                add_fold_user(users, instruction.src0, instruction);
                add_fold_user(users, instruction.src1, instruction);
                break;
            case Opcode::logical_not:
                add_fold_user(users, instruction.src0, instruction);
                break;
            case Opcode::select_u32:
                add_fold_user(users, instruction.src0, instruction);
                add_fold_user(users, instruction.src1, instruction);
                add_fold_user(users, instruction.src2, instruction);
                break;
            case Opcode::parameter_u32:
            case Opcode::parameter_bool:
            case Opcode::parameter_f32:
            case Opcode::constant_f32:
            case Opcode::add_f32:
            case Opcode::subtract_f32:
            case Opcode::multiply_f32:
            case Opcode::negate_f32:
            case Opcode::constant_u32:
            case Opcode::constant_bool:
                break;
            }
        }
    }

    std::size_t folded_count = 0U;
    for (std::size_t cursor = 0U; cursor < worklist.size(); ++cursor) {
        const auto found = users.find(worklist[cursor]);
        if (found == users.end()) {
            continue;
        }

        for (Instruction* user : found->second) {
            FoldConstant value;
            if (!try_fold_constant_instruction(*user, constants, value)) {
                continue;
            }

            user->opcode = value.type == ValueType::u32
                ? Opcode::constant_u32 : Opcode::constant_bool;
            user->src0 = kInvalidValue;
            user->src1 = kInvalidValue;
            user->src2 = kInvalidValue;
            user->immediate = value.bits;

            constants.emplace(user->result, value);
            worklist.push_back(user->result);
            ++folded_count;
        }
    }

    return folded_count;
}

} // namespace

bool optimize_cfg(
    GraphFunction& function,
    CfgOptimizationStats& stats,
    std::vector<CfgDiagnostic>& diagnostics) {
    diagnostics.clear();
    stats = {};

    const std::vector<CfgDiagnostic> initial_diagnostics = verify_cfg(function);
    if (!initial_diagnostics.empty()) {
        diagnostics = initial_diagnostics;
        return false;
    }

    GraphFunction candidate = function;
    const std::size_t folded_count = fold_cfg_constants(candidate);

    CfgOptimizationStats dce_stats{};
    if (!eliminate_dead_values(candidate, dce_stats, diagnostics)) {
        return false;
    }

    dce_stats.instructions_folded = folded_count;
    function = std::move(candidate);
    stats = dce_stats;
    return true;
}

} // namespace rift::ir
