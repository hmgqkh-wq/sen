#pragma once

#include "rift/ir/ir.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rift::spirv {

struct LoweringDiagnostic final {
    std::size_t instruction_index{0U};
    std::string message;
};

struct LoweringResult final {
    bool success{false};
    ir::Function function;
    std::vector<LoweringDiagnostic> diagnostics;
};

// Lowers one named, single-basic-block, pure scalar SPIR-V function into RIFT
// SSA. The current supported value types are unsigned 32-bit integers and
// booleans. Control flow, memory operations, vectors and floating point are
// rejected explicitly; a failed lowering never returns a partial function.
[[nodiscard]] LoweringResult lower_scalar_function(
    std::span<const std::uint32_t> words, std::string_view function_name);

} // namespace rift::spirv
