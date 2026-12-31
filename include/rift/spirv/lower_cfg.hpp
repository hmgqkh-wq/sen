#pragma once

#include "rift/ir/cfg.hpp"
#include "rift/spirv/lower.hpp"

#include <cstdint>
#include <span>
#include <string_view>

namespace rift::spirv {

struct CfgLoweringResult final {
    bool success{false};
    ir::GraphFunction function;
    std::vector<LoweringDiagnostic> diagnostics;
};

// Lowers a named scalar SPIR-V function into explicit basic blocks, phi nodes
// and terminators. Unsupported control flow or instructions fail closed.
[[nodiscard]] CfgLoweringResult lower_scalar_cfg_function(
    std::span<const std::uint32_t> words, std::string_view function_name);

} // namespace rift::spirv
