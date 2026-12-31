#pragma once

#include "rift/ir/cfg.hpp"

#include <cstddef>
#include <vector>

namespace rift::ir {

struct CfgOptimizationStats final {
    std::size_t instructions_removed{0U};
    std::size_t phis_removed{0U};
};

// Removes only dead definitions from a verified pure-scalar CFG. Function
// parameter nodes are retained to preserve the external signature. Phi uses
// are traced through their predecessor edges. The input is unchanged if
// verification fails before or after the transformation.
[[nodiscard]] bool eliminate_dead_values(
    GraphFunction& function,
    CfgOptimizationStats& stats,
    std::vector<CfgDiagnostic>& diagnostics);

} // namespace rift::ir
