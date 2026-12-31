#pragma once

#include "rift/ir/cfg.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace rift::spirv {

struct CfgEmissionResult final {
    bool success{false};
    std::vector<std::uint32_t> words;
    std::vector<std::string> diagnostics;
};

// Emits a Vulkan 1.4-valid SPIR-V module containing a small compute entry
// point and the supplied GraphFunction as a scalar helper function. The
// GraphFunction is verified before emission; generated SPIR-V is validated
// again before success is reported. This is an IR-to-SPIR-V writer, not an
// A840 machine-code backend.
[[nodiscard]] CfgEmissionResult emit_cfg_module(
    const ir::GraphFunction& function);

} // namespace rift::spirv
