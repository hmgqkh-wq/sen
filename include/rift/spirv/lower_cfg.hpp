#pragma once

#include "rift/ir/cfg.hpp"
#include "rift/ir/uniformity.hpp"
#include "rift/spirv/lower.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <span>
#include <string_view>
#include <vector>

namespace rift::spirv {

enum class BufferResourceClass : std::uint8_t {
    uniform_buffer,
    storage_buffer
};

enum class MemoryBarrierKind : std::uint8_t {
    memory,
    control
};

using MemoryEffectTokenId = std::uint32_t;
inline constexpr MemoryEffectTokenId kInitialMemoryEffectToken = 0U;
inline constexpr MemoryEffectTokenId kInvalidMemoryEffectToken = UINT32_MAX;

struct MemoryEffectIncoming final {
    ir::BlockId predecessor{ir::kInvalidBlock};
    MemoryEffectTokenId token{kInvalidMemoryEffectToken};
};

struct MemoryEffectPhi final {
    ir::BlockId block{ir::kInvalidBlock};
    MemoryEffectTokenId result{kInvalidMemoryEffectToken};
    std::vector<MemoryEffectIncoming> incoming;
};

struct BlockMemoryEffect final {
    ir::BlockId block{ir::kInvalidBlock};
    MemoryEffectTokenId entry{kInvalidMemoryEffectToken};
    MemoryEffectTokenId exit{kInvalidMemoryEffectToken};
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
    ir::BlockId source_block{ir::kInvalidBlock};
    std::size_t source_instruction_index{0U};
    MemoryEffectTokenId effect_in{kInvalidMemoryEffectToken};
    MemoryEffectTokenId effect_out{kInvalidMemoryEffectToken};
};

struct BufferStoreInfo final {
    ir::ValueId stored_value{ir::kInvalidValue};
    std::uint32_t descriptor_set{0U};
    std::uint32_t binding{0U};
    BufferResourceClass resource_class{BufferResourceClass::storage_buffer};
    std::uint64_t base_offset_bytes{0U};
    ir::ValueId dynamic_index{ir::kInvalidValue};
    std::uint32_t array_stride_bytes{0U};
    std::uint32_t array_length{0U};
    std::uint32_t access_size_bytes{4U};
    std::uint32_t alignment_bytes{0U};
    ir::Uniformity address_uniformity{ir::Uniformity::unknown};
    ir::BlockId source_block{ir::kInvalidBlock};
    std::size_t source_instruction_index{0U};
    MemoryEffectTokenId effect_in{kInvalidMemoryEffectToken};
    MemoryEffectTokenId effect_out{kInvalidMemoryEffectToken};
};

struct MemoryBarrierInfo final {
    MemoryBarrierKind kind{MemoryBarrierKind::memory};
    // OpMemoryBarrier has no execution scope; it remains UINT32_MAX.
    std::uint32_t execution_scope{UINT32_MAX};
    std::uint32_t memory_scope{0U};
    // Preserve the raw SPIR-V Memory Semantics bit mask without weakening it.
    std::uint32_t memory_semantics{0U};
    ir::BlockId source_block{ir::kInvalidBlock};
    std::size_t source_instruction_index{0U};
    MemoryEffectTokenId effect_in{kInvalidMemoryEffectToken};
    MemoryEffectTokenId effect_out{kInvalidMemoryEffectToken};
};

struct MemoryEffectDiagnostic final {
    ir::BlockId block{ir::kInvalidBlock};
    std::string message;
};

struct CfgLoweringResult final {
    bool success{false};
    ir::GraphFunction function;
    // One conservative subgroup-uniformity seed per lowered function parameter.
    std::vector<ir::Uniformity> parameter_uniformity;
    // Memory provenance is explicit; loads are not misrepresented as pure ops.
    std::vector<BufferLoadInfo> buffer_loads;
    std::vector<BufferStoreInfo> buffer_stores;
    std::vector<MemoryBarrierInfo> memory_barriers;
    std::vector<MemoryEffectPhi> memory_effect_phis;
    std::vector<BlockMemoryEffect> block_memory_effects;
    std::vector<LoweringDiagnostic> diagnostics;
};

// Lowers a named scalar SPIR-V function into explicit basic blocks, phi nodes
// and terminators. Unsupported control flow or instructions fail closed.
[[nodiscard]] CfgLoweringResult lower_scalar_cfg_function(
    std::span<const std::uint32_t> words, std::string_view function_name);

// Reconstructs and checks the effect-token SSA from source instruction order
// and CFG edges. A successful result has no malformed token chains or phis.
[[nodiscard]] std::vector<MemoryEffectDiagnostic> verify_memory_effect_ssa(
    const CfgLoweringResult& result);

} // namespace rift::spirv
