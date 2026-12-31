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

} // namespace

bool eliminate_dead_values(
    GraphFunction& function,
    CfgOptimizationStats& stats,
    std::vector<CfgDiagnostic>& diagnostics) {
    diagnostics.clear();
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
    stats.instructions_removed += updated_stats.instructions_removed;
    stats.phis_removed += updated_stats.phis_removed;
    return true;
}

} // namespace rift::ir
