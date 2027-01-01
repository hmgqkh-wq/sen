#include "rift/ir/cfg.hpp"

#include <algorithm>
#include <deque>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rift::ir {
namespace {

struct Definition final {
    ValueType type{ValueType::u32};
    std::size_t block_index{0U};
    std::size_t instruction_index{0U};
    bool is_phi{false};
};

bool valid_value_type(const ValueType type) noexcept {
    switch (type) {
    case ValueType::u32:
    case ValueType::boolean:
    case ValueType::f32:
        return true;
    }
    return false;
}

bool instruction_type(const Opcode opcode, ValueType& type) noexcept {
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

} // namespace

std::vector<CfgDiagnostic> verify_cfg(const GraphFunction& function) {
    std::vector<CfgDiagnostic> diagnostics;
    const auto report = [&diagnostics](const BlockId block,
                                       const std::size_t instruction,
                                       std::string message) {
        diagnostics.push_back({block, instruction, std::move(message)});
    };

    if (function.name.empty()) {
        report(kInvalidBlock, 0U, "function name is empty");
    }
    for (std::size_t index = 0U; index < function.parameters.size(); ++index) {
        if (!valid_value_type(function.parameters[index])) {
            report(kInvalidBlock, index, "function signature contains an invalid parameter type");
        }
    }
    if (!function.returns_void && !valid_value_type(function.return_type)) {
        report(kInvalidBlock, 0U, "function signature contains an invalid return type");
    }
    if (function.blocks.empty()) {
        report(kInvalidBlock, 0U, "CFG has no entry block");
        return diagnostics;
    }

    const std::size_t block_count = function.blocks.size();
    std::unordered_map<BlockId, std::size_t> block_indices;
    block_indices.reserve(block_count);
    for (std::size_t index = 0U; index < block_count; ++index) {
        const BlockId id = function.blocks[index].id;
        if (id == kInvalidBlock) {
            report(id, 0U, "invalid basic block ID");
            continue;
        }
        if (!block_indices.emplace(id, index).second) {
            report(id, 0U, "basic block ID is defined more than once");
        }
    }

    if (block_indices.size() != block_count) {
        return diagnostics;
    }

    const BlockId entry_id = function.blocks.front().id;
    const auto entry_found = block_indices.find(entry_id);
    if (entry_found == block_indices.end() || entry_found->second != 0U) {
        report(entry_id, 0U, "first basic block is not a valid entry block");
        return diagnostics;
    }

    std::vector<std::vector<std::size_t>> predecessors(block_count);
    std::vector<std::vector<std::size_t>> successors(block_count);

    const auto add_edge = [&](const std::size_t from,
                              const BlockId target,
                              const std::size_t instruction) {
        const auto found = block_indices.find(target);
        if (found == block_indices.end()) {
            report(function.blocks[from].id, instruction,
                   "branch target does not name a basic block");
            return;
        }
        const std::size_t to = found->second;
        if (to == 0U) {
            report(function.blocks[from].id, instruction,
                   "entry block cannot have a predecessor in this CFG form");
        }
        if (std::find(successors[from].begin(), successors[from].end(), to) ==
            successors[from].end()) {
            successors[from].push_back(to);
            predecessors[to].push_back(from);
        }
    };

    for (std::size_t index = 0U; index < block_count; ++index) {
        const BasicBlock& block = function.blocks[index];
        if (block.merge_block != kInvalidBlock &&
            !block_indices.contains(block.merge_block)) {
            report(block.id, block.instructions.size(),
                   "merge target does not name a basic block");
        }
        if (block.continue_block != kInvalidBlock) {
            if (block.merge_block == kInvalidBlock) {
                report(block.id, block.instructions.size(),
                       "continue target requires a merge target");
            }
            if (!block_indices.contains(block.continue_block)) {
                report(block.id, block.instructions.size(),
                       "continue target does not name a basic block");
            }
        }

        const Terminator& terminator = block.terminator;
        switch (terminator.kind) {
        case TerminatorKind::branch:
            if (terminator.target == kInvalidBlock) {
                report(block.id, block.instructions.size(),
                       "branch terminator has no target");
            } else {
                add_edge(index, terminator.target, block.instructions.size());
            }
            if (terminator.true_target != kInvalidBlock ||
                terminator.false_target != kInvalidBlock ||
                terminator.condition != kInvalidValue ||
                terminator.return_value != kInvalidValue ||
                terminator.selector != kInvalidValue ||
                !terminator.switch_cases.empty()) {
                report(block.id, block.instructions.size(),
                       "branch terminator has unexpected operands");
            }
            break;
        case TerminatorKind::conditional_branch:
            if (terminator.true_target == kInvalidBlock ||
                terminator.false_target == kInvalidBlock) {
                report(block.id, block.instructions.size(),
                       "conditional branch is missing a target");
            } else {
                add_edge(index, terminator.true_target,
                         block.instructions.size());
                add_edge(index, terminator.false_target,
                         block.instructions.size());
            }
            if (terminator.target != kInvalidBlock ||
                terminator.return_value != kInvalidValue) {
                report(block.id, block.instructions.size(),
                       "conditional branch has unexpected operands");
            }
            if (terminator.condition == kInvalidValue) {
                report(block.id, block.instructions.size(),
                       "conditional branch has no condition value");
            }
            if (terminator.selector != kInvalidValue ||
                !terminator.switch_cases.empty()) {
                report(block.id, block.instructions.size(),
                       "conditional branch has unexpected switch operands");
            }
            break;
        case TerminatorKind::switch_branch: {
            if (terminator.target == kInvalidBlock) {
                report(block.id, block.instructions.size(),
                       "switch terminator has no default target");
            } else {
                add_edge(index, terminator.target, block.instructions.size());
            }
            if (terminator.selector == kInvalidValue) {
                report(block.id, block.instructions.size(),
                       "switch terminator has no selector");
            }
            if (terminator.true_target != kInvalidBlock ||
                terminator.false_target != kInvalidBlock ||
                terminator.condition != kInvalidValue ||
                terminator.return_value != kInvalidValue) {
                report(block.id, block.instructions.size(),
                       "switch terminator has unexpected operands");
            }
            std::unordered_set<std::uint32_t> case_literals;
            case_literals.reserve(terminator.switch_cases.size());
            for (const SwitchCase& switch_case : terminator.switch_cases) {
                if (!case_literals.insert(switch_case.literal).second) {
                    report(block.id, block.instructions.size(),
                           "switch terminator contains a duplicate case literal");
                }
                if (switch_case.target == kInvalidBlock) {
                    report(block.id, block.instructions.size(),
                           "switch case has no target");
                } else {
                    add_edge(index, switch_case.target,
                             block.instructions.size());
                }
            }
            break;
        }
        case TerminatorKind::return_value:
            if (terminator.return_value == kInvalidValue) {
                report(block.id, block.instructions.size(),
                       "return-value terminator has no value");
            }
            if (terminator.target != kInvalidBlock ||
                terminator.true_target != kInvalidBlock ||
                terminator.false_target != kInvalidBlock ||
                terminator.condition != kInvalidValue ||
                terminator.selector != kInvalidValue ||
                !terminator.switch_cases.empty()) {
                report(block.id, block.instructions.size(),
                       "return-value terminator has unexpected operands");
            }
            break;
        case TerminatorKind::return_void:
        case TerminatorKind::unreachable:
            if (terminator.target != kInvalidBlock ||
                terminator.true_target != kInvalidBlock ||
                terminator.false_target != kInvalidBlock ||
                terminator.condition != kInvalidValue ||
                terminator.return_value != kInvalidValue ||
                terminator.selector != kInvalidValue ||
                !terminator.switch_cases.empty()) {
                report(block.id, block.instructions.size(),
                       "terminator has unexpected operands");
            }
            break;
        default:
            report(block.id, block.instructions.size(),
                   "unknown CFG terminator kind");
            break;
        }
    }

    if (!predecessors.front().empty()) {
        report(entry_id, 0U,
               "entry block must not have incoming control-flow edges");
    }

    std::vector<bool> reachable(block_count, false);
    std::deque<std::size_t> pending;
    reachable[0U] = true;
    pending.push_back(0U);
    while (!pending.empty()) {
        const std::size_t current = pending.front();
        pending.pop_front();
        for (const std::size_t next : successors[current]) {
            if (!reachable[next]) {
                reachable[next] = true;
                pending.push_back(next);
            }
        }
    }
    for (std::size_t index = 0U; index < block_count; ++index) {
        if (!reachable[index]) {
            report(function.blocks[index].id, 0U,
                   "basic block is unreachable from the entry block");
        }
    }

    std::vector<std::unordered_set<std::size_t>> dominators(block_count);
    std::unordered_set<std::size_t> all_blocks;
    all_blocks.reserve(block_count);
    for (std::size_t index = 0U; index < block_count; ++index) {
        all_blocks.insert(index);
    }
    dominators[0U].insert(0U);
    for (std::size_t index = 1U; index < block_count; ++index) {
        dominators[index] = all_blocks;
    }

    bool changed = true;
    while (changed) {
        changed = false;
        for (std::size_t index = 1U; index < block_count; ++index) {
            if (predecessors[index].empty()) {
                continue;
            }

            std::unordered_set<std::size_t> next_dominators =
                dominators[predecessors[index].front()];
            for (std::size_t pred_index = 1U;
                 pred_index < predecessors[index].size(); ++pred_index) {
                const auto& pred_dominators =
                    dominators[predecessors[index][pred_index]];
                for (auto it = next_dominators.begin();
                     it != next_dominators.end();) {
                    if (!pred_dominators.contains(*it)) {
                        it = next_dominators.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
            next_dominators.insert(index);
            if (next_dominators != dominators[index]) {
                dominators[index] = std::move(next_dominators);
                changed = true;
            }
        }
    }

    std::unordered_map<ValueId, Definition> definitions;
    definitions.reserve(block_count * 4U);
    std::vector<bool> parameter_seen(function.parameters.size(), false);

    const auto define_value = [&](const ValueId value,
                                  const ValueType type,
                                  const std::size_t block_index,
                                  const std::size_t instruction_index,
                                  const bool is_phi) {
        const BlockId block_id = function.blocks[block_index].id;
        if (value == kInvalidValue) {
            report(block_id, instruction_index, "invalid SSA result ID");
            return;
        }
        if (!definitions.emplace(
                value, Definition{type, block_index, instruction_index, is_phi})
                 .second) {
            report(block_id, instruction_index, "SSA result ID is defined more than once");
        }
    };

    for (std::size_t block_index = 0U;
         block_index < block_count; ++block_index) {
        const BasicBlock& block = function.blocks[block_index];
        if (block_index == 0U && !block.phis.empty()) {
            report(block.id, 0U, "entry block cannot contain phi nodes");
        }

        for (std::size_t phi_index = 0U;
             phi_index < block.phis.size(); ++phi_index) {
            const PhiNode& phi = block.phis[phi_index];
            if (!valid_value_type(phi.type)) {
                report(block.id, phi_index, "phi node has an invalid value type");
            }
            define_value(phi.result, phi.type, block_index, phi_index, true);
        }

        bool saw_non_parameter = false;
        for (std::size_t instruction_index = 0U;
             instruction_index < block.instructions.size();
             ++instruction_index) {
            const Instruction& instruction = block.instructions[instruction_index];
            ValueType result_type{};
            if (!instruction_type(instruction.opcode, result_type)) {
                report(block.id, instruction_index, "unknown IR opcode");
                continue;
            }
            define_value(instruction.result, result_type,
                         block_index, instruction_index, false);

            if (is_parameter(instruction.opcode)) {
                if (block_index != 0U) {
                    report(block.id, instruction_index,
                           "function parameters must be defined in the entry block");
                }
                if (saw_non_parameter) {
                    report(block.id, instruction_index,
                           "function parameters must precede other entry instructions");
                }
                const std::size_t parameter_index =
                    static_cast<std::size_t>(instruction.immediate);
                if (parameter_index >= function.parameters.size()) {
                    report(block.id, instruction_index,
                           "parameter index is outside the function signature");
                } else {
                    if (parameter_seen[parameter_index]) {
                        report(block.id, instruction_index,
                               "function parameter index is defined more than once");
                    }
                    parameter_seen[parameter_index] = true;
                    if (function.parameters[parameter_index] != result_type) {
                        report(block.id, instruction_index,
                               "parameter type does not match the function signature");
                    }
                }
            } else {
                saw_non_parameter = true;
            }
        }
    }

    for (std::size_t index = 0U; index < parameter_seen.size(); ++index) {
        if (!parameter_seen[index]) {
            report(entry_id, 0U,
                   "function signature parameter " + std::to_string(index) +
                       " has no entry-block definition");
        }
    }

    const auto is_available = [&](const Definition& definition,
                                  const std::size_t use_block,
                                  const std::size_t use_position) {
        if (definition.block_index == use_block) {
            return definition.is_phi ||
                   definition.instruction_index < use_position;
        }
        return dominators[use_block].contains(definition.block_index);
    };

    const auto check_use = [&](const ValueId value,
                               const ValueType expected_type,
                               const std::size_t use_block,
                               const std::size_t use_position,
                               const std::string& operand_name) {
        const BlockId block_id = function.blocks[use_block].id;
        if (value == kInvalidValue) {
            report(block_id, use_position, operand_name + " is invalid");
            return;
        }
        const auto found = definitions.find(value);
        if (found == definitions.end()) {
            report(block_id, use_position,
                   operand_name + " is undefined or used before definition");
            return;
        }
        if (found->second.type != expected_type) {
            report(block_id, use_position, operand_name + " has the wrong type");
        }
        if (!is_available(found->second, use_block, use_position)) {
            report(block_id, use_position,
                   operand_name + " is not dominated by its definition");
        }
    };

    const auto check_unused = [&](const BasicBlock& block,
                                  const std::size_t index,
                                  const ValueId value,
                                  const char* name) {
        if (value != kInvalidValue) {
            report(block.id, index,
                   std::string{name} + " must be unused for this opcode");
        }
    };

    for (std::size_t block_index = 0U;
         block_index < block_count; ++block_index) {
        const BasicBlock& block = function.blocks[block_index];

        for (std::size_t phi_index = 0U;
             phi_index < block.phis.size(); ++phi_index) {
            const PhiNode& phi = block.phis[phi_index];
            std::unordered_set<std::size_t> incoming_predecessors;
            incoming_predecessors.reserve(phi.incoming.size());

            for (const PhiIncoming& incoming : phi.incoming) {
                const auto pred = block_indices.find(incoming.predecessor);
                if (pred == block_indices.end()) {
                    report(block.id, phi_index,
                           "phi input names an unknown predecessor block");
                    continue;
                }
                const std::size_t pred_index = pred->second;
                if (std::find(predecessors[block_index].begin(),
                              predecessors[block_index].end(), pred_index) ==
                    predecessors[block_index].end()) {
                    report(block.id, phi_index,
                           "phi input block is not a CFG predecessor");
                    continue;
                }
                if (!incoming_predecessors.insert(pred_index).second) {
                    report(block.id, phi_index,
                           "phi has more than one input for the same predecessor");
                    continue;
                }
                check_use(incoming.value, phi.type, pred_index,
                          function.blocks[pred_index].instructions.size(),
                          "phi incoming value");
            }

            if (incoming_predecessors.size() != predecessors[block_index].size()) {
                report(block.id, phi_index,
                       "phi must provide exactly one input for every predecessor");
            }
        }

        for (std::size_t instruction_index = 0U;
             instruction_index < block.instructions.size();
             ++instruction_index) {
            const Instruction& instruction = block.instructions[instruction_index];
            ValueType ignored_result{};
            if (!instruction_type(instruction.opcode, ignored_result)) {
                continue;
            }

            if (!is_parameter(instruction.opcode) &&
                !is_constant(instruction.opcode) &&
                instruction.immediate != 0U) {
                report(block.id, instruction_index,
                       "unexpected immediate value for this opcode");
            }

            const auto use = [&](const ValueId value,
                                 const ValueType type,
                                 const char* name) {
                check_use(value, type, block_index, instruction_index,
                          std::string{name});
            };
            const auto unused = [&](const ValueId value, const char* name) {
                check_unused(block, instruction_index, value, name);
            };

            switch (instruction.opcode) {
            case Opcode::parameter_u32:
            case Opcode::parameter_bool:
            case Opcode::parameter_f32:
            case Opcode::constant_u32:
            case Opcode::constant_f32:
                unused(instruction.src0, "src0");
                unused(instruction.src1, "src1");
                unused(instruction.src2, "src2");
                break;
            case Opcode::constant_bool:
                unused(instruction.src0, "src0");
                unused(instruction.src1, "src1");
                unused(instruction.src2, "src2");
                if (instruction.immediate > 1U) {
                    report(block.id, instruction_index,
                           "boolean constant must be canonical 0 or 1");
                }
                break;
            case Opcode::add_u32:
            case Opcode::subtract_u32:
            case Opcode::multiply_u32:
            case Opcode::xor_u32:
            case Opcode::and_u32:
            case Opcode::or_u32:
            case Opcode::dot_u8x4_unsigned:
            case Opcode::dot_u8x4_unsigned_scalar:
                use(instruction.src0, ValueType::u32, "src0");
                use(instruction.src1, ValueType::u32, "src1");
                unused(instruction.src2, "src2");
                break;
            case Opcode::equal_u32:
            case Opcode::unsigned_less_than_u32:
                use(instruction.src0, ValueType::u32, "src0");
                use(instruction.src1, ValueType::u32, "src1");
                unused(instruction.src2, "src2");
                break;
            case Opcode::logical_not:
                use(instruction.src0, ValueType::boolean, "src0");
                unused(instruction.src1, "src1");
                unused(instruction.src2, "src2");
                break;
            case Opcode::logical_and:
            case Opcode::logical_or:
                use(instruction.src0, ValueType::boolean, "src0");
                use(instruction.src1, ValueType::boolean, "src1");
                unused(instruction.src2, "src2");
                break;
            case Opcode::select_u32:
                use(instruction.src0, ValueType::boolean, "condition");
                use(instruction.src1, ValueType::u32, "true value");
                use(instruction.src2, ValueType::u32, "false value");
                break;
            case Opcode::add_f32:
            case Opcode::subtract_f32:
            case Opcode::multiply_f32:
                use(instruction.src0, ValueType::f32, "src0");
                use(instruction.src1, ValueType::f32, "src1");
                unused(instruction.src2, "src2");
                break;
            case Opcode::negate_f32:
                use(instruction.src0, ValueType::f32, "src0");
                unused(instruction.src1, "src1");
                unused(instruction.src2, "src2");
                break;
            }
            if (!is_parameter(instruction.opcode) &&
                !is_constant(instruction.opcode) &&
                instruction.immediate != 0U) {
                report(block.id, instruction_index,
                       "unexpected immediate value for this opcode");
            }
        }

        const Terminator& terminator = block.terminator;
        const std::size_t terminator_position = block.instructions.size();
        switch (terminator.kind) {
        case TerminatorKind::conditional_branch:
            check_use(terminator.condition, ValueType::boolean,
                      block_index, terminator_position, "branch condition");
            break;
        case TerminatorKind::switch_branch:
            check_use(terminator.selector, ValueType::u32,
                      block_index, terminator_position, "switch selector");
            break;
        case TerminatorKind::return_value:
            if (function.returns_void) {
                report(block.id, terminator_position,
                       "non-void return used in a void function");
            } else {
                check_use(terminator.return_value, function.return_type,
                          block_index, terminator_position, "return value");
            }
            break;
        case TerminatorKind::return_void:
            if (!function.returns_void) {
                report(block.id, terminator_position,
                       "void return used in a non-void function");
            }
            break;
        case TerminatorKind::branch:
        case TerminatorKind::unreachable:
            break;
        default:
            break;
        }
    }

    return diagnostics;
}

} // namespace rift::ir
