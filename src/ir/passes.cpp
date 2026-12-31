#include "rift/ir/passes.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace rift::ir {
namespace {

bool is_binary(const Opcode opcode) noexcept {
    return opcode == Opcode::add_u32 || opcode == Opcode::multiply_u32 ||
           opcode == Opcode::xor_u32;
}

std::uint32_t evaluate(const Opcode opcode, const std::uint32_t lhs,
                       const std::uint32_t rhs) noexcept {
    switch (opcode) {
        case Opcode::add_u32:
            return lhs + rhs;  // Unsigned wraparound is defined modulo 2^32.
        case Opcode::multiply_u32:
            return lhs * rhs; // Unsigned wraparound is defined modulo 2^32.
        case Opcode::xor_u32:
            return lhs ^ rhs;
        case Opcode::constant_u32:
            return 0U;
    }
    return 0U;
}

void constant_fold(Function& function, OptimizationStats& stats) {
    std::unordered_map<ValueId, std::uint32_t> constants;
    constants.reserve(function.instructions.size());

    for (Instruction& instruction : function.instructions) {
        if (instruction.opcode == Opcode::constant_u32) {
            constants.insert_or_assign(instruction.result, instruction.immediate);
            continue;
        }
        if (!is_binary(instruction.opcode)) {
            continue;
        }
        const auto lhs = constants.find(instruction.src0);
        const auto rhs = constants.find(instruction.src1);
        if (lhs == constants.end() || rhs == constants.end()) {
            continue;
        }

        instruction.immediate = evaluate(instruction.opcode, lhs->second, rhs->second);
        instruction.opcode = Opcode::constant_u32;
        instruction.src0 = kInvalidValue;
        instruction.src1 = kInvalidValue;
        constants.insert_or_assign(instruction.result, instruction.immediate);
        ++stats.folded_instructions;
    }
}

void eliminate_dead_code(Function& function, OptimizationStats& stats) {
    std::unordered_set<ValueId> live;
    live.reserve(function.instructions.size() + function.return_values.size());
    for (const ValueId value : function.return_values) {
        live.insert(value);
    }

    std::vector<Instruction> retained;
    retained.reserve(function.instructions.size());
    for (auto iterator = function.instructions.rbegin();
         iterator != function.instructions.rend(); ++iterator) {
        const Instruction& instruction = *iterator;
        if (live.find(instruction.result) == live.end()) {
            ++stats.removed_instructions;
            continue;
        }
        retained.push_back(instruction);
        if (is_binary(instruction.opcode)) {
            live.insert(instruction.src0);
            live.insert(instruction.src1);
        }
    }
    std::reverse(retained.begin(), retained.end());
    function.instructions = std::move(retained);
}

}  // namespace

std::vector<Diagnostic> verify(const Function& function) {
    std::vector<Diagnostic> diagnostics;
    std::unordered_set<ValueId> defined;
    defined.reserve(function.instructions.size());

    for (std::size_t index = 0; index < function.instructions.size(); ++index) {
        const Instruction& instruction = function.instructions[index];
        if (instruction.result == kInvalidValue) {
            diagnostics.push_back({index, "instruction has invalid result id"});
            continue;
        }
        if (defined.find(instruction.result) != defined.end()) {
            diagnostics.push_back({index, "SSA value is defined more than once"});
            continue;
        }

        if (instruction.opcode == Opcode::constant_u32) {
            if (instruction.src0 != kInvalidValue || instruction.src1 != kInvalidValue) {
                diagnostics.push_back({index, "constant instruction has source operands"});
            }
        } else if (is_binary(instruction.opcode)) {
            if (defined.find(instruction.src0) == defined.end()) {
                diagnostics.push_back({index, "source 0 is undefined or used before definition"});
            }
            if (defined.find(instruction.src1) == defined.end()) {
                diagnostics.push_back({index, "source 1 is undefined or used before definition"});
            }
        } else {
            diagnostics.push_back({index, "unknown opcode"});
        }
        defined.insert(instruction.result);
    }

    for (const ValueId value : function.return_values) {
        if (defined.find(value) == defined.end()) {
            diagnostics.push_back({function.instructions.size(),
                                   "return value is undefined"});
        }
    }
    return diagnostics;
}

bool optimize(Function& function, OptimizationStats& stats,
              std::vector<Diagnostic>& diagnostics) {
    stats = {};
    diagnostics = verify(function);
    if (!diagnostics.empty()) {
        return false;
    }
    constant_fold(function, stats);
    eliminate_dead_code(function, stats);
    diagnostics = verify(function);
    return diagnostics.empty();
}

}  // namespace rift::ir
