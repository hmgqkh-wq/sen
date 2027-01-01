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

// Emits a Vulkan 1.4-valid SPIR-V module with a no-op compute entry and the
// supplied GraphFunction as a scalar helper. The entry does not invoke it.
[[nodiscard]] CfgEmissionResult emit_cfg_module(
    const ir::GraphFunction& function);

// Emits a Vulkan 1.1 / SPIR-V 1.3 compute module that invokes a one-parameter
// u32 GraphFunction with input_value and stores its u32 result in descriptor
// set 0, binding 0 (a one-element storage buffer). Validation is all-or-nothing.
// This is an SPIR-V backend, not an A840 machine-code backend.
[[nodiscard]] CfgEmissionResult emit_cfg_compute_module(
    const ir::GraphFunction& function,
    std::uint32_t input_value,
    bool input_from_storage_buffer = false);


 // Emits a RIFT-generated compute shader that processes one u32 per global
// invocation from a runtime StorageBuffer array. Each invocation reads and
// writes only its own element. When separate_input_output_bindings is true,
// input is set 0/binding 0 and output is set 0/binding 1.
// local_size_x controls the SPIR-V workgroup size.
[[nodiscard]] CfgEmissionResult emit_cfg_compute_array_module(
    const ir::GraphFunction& function,
    std::uint32_t local_size_x = 64U,
    bool separate_input_output_bindings = false);

} // namespace rift::spirv
