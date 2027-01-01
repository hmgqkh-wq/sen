#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace rift::spirv {

struct ModuleOptimizationStats final {
    std::size_t input_instruction_count{0U};
    std::size_t output_instruction_count{0U};
    std::size_t folded_integer_operations{0U};
    std::size_t inserted_integer_constants{0U};
};

struct ModuleOptimizationResult final {
    bool success{false};
    std::vector<std::uint32_t> words;
    ModuleOptimizationStats stats;
    std::vector<std::string> diagnostics;
};

// Folds constant scalar 32-bit integer operations in a complete SPIR-V module.
// Unsupported instructions and original IDs are preserved. A folded operation
// becomes OpCopyObject of a module-scope constant; new constants are inserted
// before the first function. Float, vector, memory, control-flow, and
// specialization-constant operations are left untouched. Input and output
// are validated for Vulkan 1.4.
[[nodiscard]] ModuleOptimizationResult fold_integer_constants(
    std::span<const std::uint32_t> words);

} // namespace rift::spirv
