#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "rift/ir/cfg_passes.hpp"

namespace rift::spirv {

struct CfgCompileStats final {
    std::size_t input_blocks{0U};
    std::size_t optimized_blocks{0U};
    std::size_t input_instructions{0U};
    std::size_t optimized_instructions{0U};
    std::size_t input_phis{0U};
    std::size_t optimized_phis{0U};
    std::size_t emitted_words{0U};
    ir::CfgOptimizationStats optimization;
};

struct CfgCompileResult final {
    bool success{false};
    std::vector<std::uint32_t> words;
    std::vector<std::string> diagnostics;
    CfgCompileStats stats;
};

// Runs the complete current scalar CFG pipeline:
// SPIR-V validation/lowering -> conservative CFG optimization -> SPIR-V
// emission -> SPIR-V revalidation and CFG re-import. On any failure, no
// partially emitted module is returned. The emitted helper is not itself an
// A840 machine-code executable; the emitter provides a no-op compute entry.
[[nodiscard]] CfgCompileResult compile_scalar_cfg_module(
    std::span<const std::uint32_t> words,
    std::string_view function_name);

} // namespace rift::spirv
