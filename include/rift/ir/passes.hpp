#pragma once
#include <cstddef>
#include <vector>
#include "rift/ir/ir.hpp"
namespace rift::ir {
[[nodiscard]] std::vector<Diagnostic> verify(const Function& function);
struct OptimizationStats final {
 std::size_t folded_instructions{0U};
 std::size_t simplified_instructions{0U};
 std::size_t common_subexpressions{0U};
 std::size_t removed_instructions{0U};
};
// Exact transforms only. All current instructions are pure; side-effecting
// instructions must not be added before memory/effect ordering is modeled.
[[nodiscard]] bool optimize(Function& function,OptimizationStats& stats,
                            std::vector<Diagnostic>& diagnostics);
} // namespace rift::ir
