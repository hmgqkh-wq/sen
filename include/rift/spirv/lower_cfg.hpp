#pragma once

#include "rift/ir/cfg.hpp"
#include "rift/ir/uniformity.hpp"
#include "rift/spirv/lower.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace rift::spirv {

enum class BufferResourceClass : std::uint8_t {
    uniform_buffer,
    storage_buffer
};

struct BufferLoadInfo final {
    // The SPIR-V result ID is represented as an opaque scalar SSA parameter
    // until RIFT has an executable descriptor-backed memory instruction.
    ir::ValueId result{ir::kInvalidValue};
    std::uint32_t parameter_index{0U};
    std::uint32_t descriptor_set{0U};
    std::uint32_t binding{0U};
    BufferResourceClass resource_class{BufferResourceClass::storage_buffer};
    // Byte offset is base_offset_bytes + dynamic_index * array_stride_bytes.
    // dynamic_index == ir::kInvalidValue denotes a fully static offset.
    std::uint64_t base_offset_bytes{0U};
    ir::ValueId dynamic_index{ir::kInvalidValue};
    std::uint32_t array_stride_bytes{0U};
    // Zero denotes a runtime-sized array or a scalar/member access.
    std::uint32_t array_length{0U};
    std::uint32_t access_size_bytes{4U};
    // Unknown alignment is zero. No alignment is inferred from an index.
    std::uint32_t alignment_bytes{0U};
    // Address uniformity is independent of loaded-value uniformity.
    ir::Uniformity address_uniformity{ir::Uniformity::unknown};
    bool descriptor_non_writable{false};
};

struct CfgLoweringResult final {
    bool success{false};
    ir::GraphFunction function;
    // One conservative subgroup-uniformity seed per lowered function parameter.
    std::vector<ir::Uniformity> parameter_uniformity;
    // Memory provenance is explicit; loads are not misrepresented as pure ops.
    std::vector<BufferLoadInfo> buffer_loads;
    std::vector<LoweringDiagnostic> diagnostics;
};

// Lowers a named scalar SPIR-V function into explicit basic blocks, phi nodes
// and terminators. Unsupported control flow or instructions fail closed.
[[nodiscard]] CfgLoweringResult lower_scalar_cfg_function(
    std::span<const std::uint32_t> words, std::string_view function_name);

} // namespace rift::spirv
