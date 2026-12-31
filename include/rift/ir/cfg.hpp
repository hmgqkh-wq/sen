#pragma once

#include "rift/ir/ir.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace rift::ir {

using BlockId = std::uint32_t;
inline constexpr BlockId kInvalidBlock = UINT32_MAX;

struct PhiIncoming final {
    BlockId predecessor{kInvalidBlock};
    ValueId value{kInvalidValue};
};

struct PhiNode final {
    ValueId result{kInvalidValue};
    ValueType type{ValueType::u32};
    std::vector<PhiIncoming> incoming;
};

struct SwitchCase final {
    std::uint32_t literal{0U};
    BlockId target{kInvalidBlock};
};

enum class TerminatorKind : std::uint8_t {
    branch,
    conditional_branch,
    switch_branch,
    return_value,
    return_void,
    unreachable
};

struct Terminator final {
    TerminatorKind kind{TerminatorKind::unreachable};
    BlockId target{kInvalidBlock};
    BlockId true_target{kInvalidBlock};
    BlockId false_target{kInvalidBlock};
    ValueId condition{kInvalidValue};
    ValueId return_value{kInvalidValue};
    std::vector<SwitchCase> switch_cases;
    ValueId selector{kInvalidValue};

    Terminator() = default;

    Terminator(
        const TerminatorKind initial_kind,
        const BlockId initial_target = kInvalidBlock,
        const BlockId initial_true_target = kInvalidBlock,
        const BlockId initial_false_target = kInvalidBlock,
        const ValueId initial_condition = kInvalidValue,
        const ValueId initial_return_value = kInvalidValue,
        std::vector<SwitchCase> initial_switch_cases = {},
        const ValueId initial_selector = kInvalidValue)
        : kind(initial_kind),
          target(initial_target),
          true_target(initial_true_target),
          false_target(initial_false_target),
          condition(initial_condition),
          return_value(initial_return_value),
          switch_cases(std::move(initial_switch_cases)),
          selector(initial_selector) {}
};

struct BasicBlock final {
    BlockId id{kInvalidBlock};
    std::vector<PhiNode> phis;
    std::vector<Instruction> instructions;
    Terminator terminator;
    BlockId merge_block{kInvalidBlock};
    BlockId continue_block{kInvalidBlock};
};

struct GraphFunction final {
    std::string name;
    std::vector<ValueType> parameters;
    bool returns_void{false};
    ValueType return_type{ValueType::u32};
    std::vector<BasicBlock> blocks;
};

struct CfgDiagnostic final {
    BlockId block_id{kInvalidBlock};
    std::size_t instruction_index{0U};
    std::string message;
};

// Verifies CFG shape, predecessor/phi consistency, SSA uniqueness, operand
// types, parameter placement, reachability and dominance. The first block is
// the entry block. This verifier does not authorize running the legacy linear
// optimizer on a GraphFunction.
[[nodiscard]] std::vector<CfgDiagnostic> verify_cfg(const GraphFunction& function);

} // namespace rift::ir
