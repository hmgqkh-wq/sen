#pragma once

#include "rift/spirv/lower_cfg.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rift::spirv {

enum class MemoryAccessKind : std::uint8_t {
    load,
    store,
    barrier
};

enum class MemoryDependencyReason : std::uint8_t {
    read_after_write,
    write_after_read,
    write_after_write,
    barrier_order
};

struct MemoryAccessNode final {
    MemoryAccessKind kind{MemoryAccessKind::load};
    ir::BlockId source_block{ir::kInvalidBlock};
    std::size_t source_instruction_index{0U};
    // Index in the corresponding buffer_loads, buffer_stores, or memory_barriers array.
    std::size_t source_access_index{0U};

    std::uint32_t descriptor_set{0U};
    std::uint32_t binding{0U};
    BufferResourceClass resource_class{BufferResourceClass::storage_buffer};
    std::uint64_t base_offset_bytes{0U};
    ir::ValueId dynamic_index{ir::kInvalidValue};
    std::uint32_t array_stride_bytes{0U};
    std::uint32_t access_size_bytes{0U};

    MemoryBarrierKind barrier_kind{MemoryBarrierKind::memory};
    std::uint32_t execution_scope{UINT32_MAX};
    std::uint32_t memory_scope{0U};
    std::uint32_t memory_semantics{0U};

    MemoryEffectTokenId effect_in{kInvalidMemoryEffectToken};
    MemoryEffectTokenId effect_out{kInvalidMemoryEffectToken};
};

struct MemoryDependencyEdge final {
    // Indices into MemoryDependencyResult::accesses.
    std::size_t before{0U};
    std::size_t after{0U};
    MemoryDependencyReason reason{MemoryDependencyReason::barrier_order};
};

struct MemoryDependencyLimits final {
    std::size_t max_accesses{65536U};
    std::size_t max_hazard_comparisons{2000000U};
    std::size_t max_dependencies{262144U};
};

struct MemoryDependencyResult final {
    bool valid{false};
    // This first implementation only licenses reordering within one basic block.
    // It never authorizes motion across CFG edges or loop boundaries.
    bool block_local_only{true};
    std::vector<MemoryAccessNode> accesses;
    std::vector<MemoryDependencyEdge> dependencies;
    std::vector<MemoryEffectDiagnostic> diagnostics;
};

// Builds a conservative block-local memory dependence graph. Plain read/read
// pairs do not depend on one another. A write pair is ordered unless disjoint
// byte ranges are proven for the same descriptor. Different descriptors are
// assumed to alias because Vulkan may bind the same buffer to multiple slots.
// Any memory/control barrier is treated as a full fence in its basic block.
//
// This is analysis only: it does not rewrite SPIR-V or authorize cross-block
// scheduling. The input's memory-effect SSA must verify before a plan is valid.
[[nodiscard]] MemoryDependencyResult analyze_memory_dependencies(
    const CfgLoweringResult& lowering,
    const MemoryDependencyLimits& limits = {});

} // namespace rift::spirv
