#pragma once

#include <cstddef>
#include <vector>

#include "rift/ir/ir.hpp"

namespace rift::ir {

[[nodiscard]] std::vector<Diagnostic> verify(const Function& function);

struct OptimizationStats final {
    std::size_t folded_instructions{0};
    std::size_t removed_instructions{0};
};

// Runs only transformations with exact uint32_t semantics in the current IR.
[[nodiscard]] bool optimize(Function& function, OptimizationStats& stats,
                            std::vector<Diagnostic>& diagnostics);

}  // namespace rift::ir
