#include "rift/ir/uniformity.hpp"

#include <algorithm>
#include <deque>
#include <unordered_map>
#include <vector>

namespace rift::ir {
namespace {

struct Literal final {
    ValueType type{ValueType::u32};
    std::uint32_t bits{0U};
};

bool valid_uniformity(const Uniformity value) noexcept {
    switch (value) {
    case Uniformity::uniform:
    case Uniformity::divergent:
    case Uniformity::unknown:
        return true;
    }
    return false;
}

Uniformity join_uniformity(
    const Uniformity lhs,
    const Uniformity rhs) noexcept {
    if (lhs == Uniformity::divergent || rhs == Uniformity::divergent)
        return Uniformity::divergent;
    if (lhs == Uniformity::unknown || rhs == Uniformity::unknown)
        return Uniformity::unknown;
    return Uniformity::uniform;
}

bool refine_uniformity(
    Uniformity& current,
    const Uniformity candidate) noexcept {
    if (candidate == Uniformity::unknown || current == Uniformity::divergent)
        return false;
    if (current == Uniformity::unknown) {
        current = candidate;
        return true;
    }
    if (candidate == Uniformity::divergent && current == Uniformity::uniform) {
        current = Uniformity::divergent;
        return true;
    }
    return false;
}

bool equivalent_values(
    const ValueId lhs,
    const ValueId rhs,
    const std::unordered_map<ValueId, Literal>& literals) noexcept {
    if (lhs == rhs) return true;
    const auto left = literals.find(lhs);
    const auto right = literals.find(rhs);
    return left != literals.end() && right != literals.end() &&
           left->second.type == right->second.type &&
           left->second.bits == right->second.bits;
}

Uniformity lookup(
    const ValueId value,
    const std::unordered_map<ValueId, Uniformity>& states) noexcept {
    const auto found = states.find(value);
    return found == states.end() ? Uniformity::unknown : found->second;
}

void append_successors(
    const Terminator& terminator,
    std::vector<BlockId>& targets) {
    const auto append_unique = [&targets](const BlockId target) {
        if (target != kInvalidBlock &&
            std::find(targets.begin(), targets.end(), target) == targets.end()) {
            targets.push_back(target);
        }
    };

    switch (terminator.kind) {
    case TerminatorKind::branch:
        append_unique(terminator.target);
        break;
    case TerminatorKind::conditional_branch:
        append_unique(terminator.true_target);
        append_unique(terminator.false_target);
        break;
    case TerminatorKind::switch_branch:
        append_unique(terminator.target);
        for (const SwitchCase& switch_case : terminator.switch_cases)
            append_unique(switch_case.target);
        break;
    case TerminatorKind::return_value:
    case TerminatorKind::return_void:
    case TerminatorKind::unreachable:
        break;
    }
}

struct ControlState final {
    std::vector<Uniformity> blocks;
    std::vector<Uniformity> reconvergence;
};

// A structured merge is usable only if every path from every branch successor
// reaches it. An exit or a cycle that avoids the merge disproves reconvergence.
// This is deliberately stricter than ordinary finite-path post-dominance.
bool has_path_avoiding_merge(
    const std::size_t start,
    const std::size_t merge,
    const std::vector<std::vector<std::size_t>>& successors) {
    if (start == merge) return false;

    struct Frame final {
        std::size_t block{0U};
        std::size_t next_successor{0U};
    };
    const std::size_t count = successors.size();
    std::vector<std::uint8_t> color(count, 0U);
    std::vector<bool> avoids_merge(count, false);
    std::vector<Frame> stack;
    stack.push_back({start, 0U});
    color[start] = 1U;

    while (!stack.empty()) {
        Frame& frame = stack.back();
        const auto& edges = successors[frame.block];

        if (frame.next_successor >= edges.size()) {
            if (edges.empty()) avoids_merge[frame.block] = true;
            color[frame.block] = 2U;
            stack.pop_back();
            if (stack.empty()) return avoids_merge[start];
            continue;
        }

        const std::size_t next = edges[frame.next_successor++];
        if (next == merge) continue;
        if (color[next] == 1U) return true;
        if (color[next] == 2U) {
            if (avoids_merge[next]) avoids_merge[frame.block] = true;
            continue;
        }
        color[next] = 1U;
        stack.push_back({next, 0U});
    }
    return avoids_merge[start];
}

bool is_verified_merge(
    const std::size_t source,
    const std::size_t merge,
    const std::vector<std::vector<std::size_t>>& successors) {
    for (const std::size_t successor : successors[source]) {
        if (has_path_avoiding_merge(successor, merge, successors))
            return false;
    }
    return true;
}

ControlState analyze_control_flow(
    const GraphFunction& function,
    const std::unordered_map<BlockId, std::size_t>& block_indices,
    const std::vector<std::vector<std::size_t>>& successors,
    const std::unordered_map<ValueId, Uniformity>& values) {
    const std::size_t count = function.blocks.size();
    ControlState control{
        std::vector<Uniformity>(count, Uniformity::uniform),
        std::vector<Uniformity>(count, Uniformity::uniform)};

    for (std::size_t source = 0U; source < count; ++source) {
        const BasicBlock& block = function.blocks[source];
        const Terminator& terminator = block.terminator;
        ValueId condition = kInvalidValue;
        if (terminator.kind == TerminatorKind::conditional_branch)
            condition = terminator.condition;
        else if (terminator.kind == TerminatorKind::switch_branch)
            condition = terminator.selector;
        else
            continue;

        const Uniformity branch_uniformity = lookup(condition, values);
        if (branch_uniformity == Uniformity::uniform) continue;

        const auto merge = block_indices.find(block.merge_block);
        const bool merge_exists = block.merge_block != kInvalidBlock &&
                                  merge != block_indices.end();
        const std::size_t candidate_merge = merge_exists ? merge->second : count;
        const bool has_merge = merge_exists &&
            is_verified_merge(source, candidate_merge, successors);
        const std::size_t merge_index = has_merge ? candidate_merge : count;
        if (has_merge) {
            control.reconvergence[merge_index] = join_uniformity(
                control.reconvergence[merge_index], branch_uniformity);
        } else if (merge_exists) {
            control.reconvergence[candidate_merge] = join_uniformity(
                control.reconvergence[candidate_merge], Uniformity::unknown);
        }

        std::deque<std::size_t> pending;
        std::vector<bool> visited(count, false);
        for (const std::size_t successor : successors[source]) {
            if (successor != merge_index && !visited[successor]) {
                visited[successor] = true;
                pending.push_back(successor);
            }
        }

        while (!pending.empty()) {
            const std::size_t current = pending.front();
            pending.pop_front();
            control.blocks[current] = join_uniformity(
                control.blocks[current], branch_uniformity);
            for (const std::size_t next : successors[current]) {
                if (next != merge_index && !visited[next]) {
                    visited[next] = true;
                    pending.push_back(next);
                }
            }
        }
    }
    return control;
}

Uniformity instruction_uniformity(
    const Instruction& instruction,
    const std::vector<Uniformity>& parameter_uniformity,
    const std::unordered_map<ValueId, Uniformity>& values,
    const std::unordered_map<ValueId, Literal>& literals) noexcept {
    const auto one = [&values](const ValueId value) {
        return lookup(value, values);
    };
    const auto two = [&one](const ValueId lhs, const ValueId rhs) {
        return join_uniformity(one(lhs), one(rhs));
    };

    switch (instruction.opcode) {
    case Opcode::parameter_u32:
    case Opcode::parameter_bool:
    case Opcode::parameter_f32: {
        const std::size_t index =
            static_cast<std::size_t>(instruction.immediate);
        return index < parameter_uniformity.size()
            ? parameter_uniformity[index] : Uniformity::unknown;
    }
    case Opcode::constant_u32:
    case Opcode::constant_bool:
    case Opcode::constant_f32:
        return Uniformity::uniform;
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
        return two(instruction.src0, instruction.src1);
    case Opcode::logical_not:
    case Opcode::negate_f32:
        return one(instruction.src0);
    case Opcode::select_u32:
        if (equivalent_values(instruction.src1, instruction.src2, literals))
            return one(instruction.src1);
        return join_uniformity(
            one(instruction.src0),
            join_uniformity(one(instruction.src1), one(instruction.src2)));
    }
    return Uniformity::unknown;
}

Uniformity phi_uniformity(
    const PhiNode& phi,
    const std::unordered_map<ValueId, Uniformity>& values,
    const std::unordered_map<ValueId, Literal>& literals,
    const Uniformity block_control,
    const Uniformity reconvergence) noexcept {
    if (phi.incoming.empty()) return Uniformity::unknown;

    const ValueId first = phi.incoming.front().value;
    bool equivalent = true;
    Uniformity incoming_uniformity = lookup(first, values);
    for (std::size_t index = 1U; index < phi.incoming.size(); ++index) {
        const ValueId incoming = phi.incoming[index].value;
        if (!equivalent_values(first, incoming, literals)) equivalent = false;
        incoming_uniformity = join_uniformity(
            incoming_uniformity, lookup(incoming, values));
    }
    if (equivalent) return lookup(first, values);

    return join_uniformity(
        incoming_uniformity,
        join_uniformity(block_control, reconvergence));
}

} // namespace

Uniformity UniformityResult::value_of(const ValueId value) const noexcept {
    for (const ValueUniformity& entry : values) {
        if (entry.value == value) return entry.uniformity;
    }
    return Uniformity::unknown;
}

Uniformity UniformityResult::control_of(const BlockId block) const noexcept {
    for (const BlockUniformity& entry : blocks) {
        if (entry.block == block) return entry.control;
    }
    return Uniformity::unknown;
}

Uniformity UniformityResult::reconvergence_of(
    const BlockId block) const noexcept {
    for (const BlockUniformity& entry : blocks) {
        if (entry.block == block) return entry.reconvergence;
    }
    return Uniformity::unknown;
}

UniformityResult analyze_uniformity(
    const GraphFunction& function,
    const std::vector<Uniformity>& parameter_uniformity) {
    UniformityResult result;
    result.diagnostics = verify_cfg(function);
    if (!result.diagnostics.empty()) return result;

    if (parameter_uniformity.size() != function.parameters.size()) {
        result.diagnostics.push_back({
            kInvalidBlock, 0U,
            "uniformity seed count does not match the function parameter count"});
        return result;
    }
    for (std::size_t index = 0U; index < parameter_uniformity.size(); ++index) {
        if (!valid_uniformity(parameter_uniformity[index])) {
            result.diagnostics.push_back({
                kInvalidBlock, index,
                "uniformity seed contains an invalid enum value"});
        }
    }
    if (!result.diagnostics.empty()) return result;

    const std::size_t block_count = function.blocks.size();
    std::unordered_map<BlockId, std::size_t> block_indices;
    std::unordered_map<ValueId, Uniformity> values;
    std::unordered_map<ValueId, Literal> literals;
    std::vector<std::vector<std::size_t>> successors(block_count);
    block_indices.reserve(block_count);
    values.reserve(block_count * 4U);
    literals.reserve(block_count * 2U);

    for (std::size_t block_index = 0U; block_index < block_count; ++block_index) {
        const BasicBlock& block = function.blocks[block_index];
        block_indices.emplace(block.id, block_index);
        for (const PhiNode& phi : block.phis)
            values.emplace(phi.result, Uniformity::unknown);
        for (const Instruction& instruction : block.instructions) {
            values.emplace(instruction.result, Uniformity::unknown);
            if (instruction.opcode == Opcode::constant_u32 ||
                instruction.opcode == Opcode::constant_bool ||
                instruction.opcode == Opcode::constant_f32) {
                ValueType type = ValueType::u32;
                if (instruction.opcode == Opcode::constant_bool)
                    type = ValueType::boolean;
                else if (instruction.opcode == Opcode::constant_f32)
                    type = ValueType::f32;
                literals.emplace(
                    instruction.result, Literal{type, instruction.immediate});
            }
        }
    }

    for (std::size_t block_index = 0U; block_index < block_count; ++block_index) {
        std::vector<BlockId> successor_ids;
        append_successors(function.blocks[block_index].terminator, successor_ids);
        successors[block_index].reserve(successor_ids.size());
        for (const BlockId successor : successor_ids) {
            const auto found = block_indices.find(successor);
            if (found != block_indices.end())
                successors[block_index].push_back(found->second);
        }
    }

    bool changed = true;
    while (changed) {
        changed = false;
        const ControlState control = analyze_control_flow(
            function, block_indices, successors, values);
        for (std::size_t block_index = 0U; block_index < block_count; ++block_index) {
            const BasicBlock& block = function.blocks[block_index];
            for (const PhiNode& phi : block.phis) {
                const Uniformity candidate = phi_uniformity(
                    phi, values, literals, control.blocks[block_index],
                    control.reconvergence[block_index]);
                auto found = values.find(phi.result);
                if (found != values.end())
                    changed = refine_uniformity(found->second, candidate) || changed;
            }
            for (const Instruction& instruction : block.instructions) {
                const Uniformity candidate = instruction_uniformity(
                    instruction, parameter_uniformity, values, literals);
                auto found = values.find(instruction.result);
                if (found != values.end())
                    changed = refine_uniformity(found->second, candidate) || changed;
            }
        }
    }

    const ControlState final_control = analyze_control_flow(
        function, block_indices, successors, values);
    result.values.reserve(values.size());
    result.blocks.reserve(block_count);
    for (const BasicBlock& block : function.blocks) {
        for (const PhiNode& phi : block.phis)
            result.values.push_back({phi.result, lookup(phi.result, values)});
        for (const Instruction& instruction : block.instructions)
            result.values.push_back({instruction.result, lookup(instruction.result, values)});
    }
    for (std::size_t index = 0U; index < block_count; ++index) {
        result.blocks.push_back({
            function.blocks[index].id,
            final_control.blocks[index],
            final_control.reconvergence[index]});
    }
    result.valid = true;
    return result;
}

} // namespace rift::ir
