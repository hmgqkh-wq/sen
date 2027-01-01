#include "rift/spirv/memory_dependencies.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <unordered_map>
#include <vector>

namespace rift::spirv {
namespace {

bool is_barrier(const MemoryAccessNode& access) noexcept {
    return access.kind == MemoryAccessKind::barrier;
}

bool is_load(const MemoryAccessNode& access) noexcept {
    return access.kind == MemoryAccessKind::load;
}

bool is_store(const MemoryAccessNode& access) noexcept {
    return access.kind == MemoryAccessKind::store;
}

bool byte_ranges_overlap(const MemoryAccessNode& lhs,
                         const MemoryAccessNode& rhs) noexcept {
    if (lhs.base_offset_bytes <= rhs.base_offset_bytes) {
        return rhs.base_offset_bytes - lhs.base_offset_bytes <
               lhs.access_size_bytes;
    }
    return lhs.base_offset_bytes - rhs.base_offset_bytes <
           rhs.access_size_bytes;
}

bool may_alias(const MemoryAccessNode& lhs,
               const MemoryAccessNode& rhs) noexcept {
    // Descriptor bindings are not allocation identities. Two different
    // bindings may still refer to overlapping VkBuffer memory.
    if (lhs.descriptor_set != rhs.descriptor_set ||
        lhs.binding != rhs.binding ||
        lhs.resource_class != rhs.resource_class) {
        return true;
    }

    const bool lhs_static = lhs.dynamic_index == ir::kInvalidValue;
    const bool rhs_static = rhs.dynamic_index == ir::kInvalidValue;
    const bool same_dynamic_expression =
        !lhs_static && !rhs_static &&
        lhs.dynamic_index == rhs.dynamic_index &&
        lhs.array_stride_bytes == rhs.array_stride_bytes;

    if ((lhs_static && rhs_static) || same_dynamic_expression) {
        // Either both offsets are fully static, or both share the exact same
        // dynamic index expression. In both cases the dynamic term cancels.
        return byte_ranges_overlap(lhs, rhs);
    }

    // Distinct or unknown index expressions may evaluate to the same address.
    return true;
}

MemoryDependencyReason dependency_reason(
    const MemoryAccessNode& before,
    const MemoryAccessNode& after) noexcept {
    if (is_store(before) && is_load(after))
        return MemoryDependencyReason::read_after_write;
    if (is_load(before) && is_store(after))
        return MemoryDependencyReason::write_after_read;
    return MemoryDependencyReason::write_after_write;
}

void append_load(MemoryDependencyResult& result,
                 const BufferLoadInfo& load,
                 const std::size_t source_index) {
    MemoryAccessNode node;
    node.kind = MemoryAccessKind::load;
    node.source_block = load.source_block;
    node.source_instruction_index = load.source_instruction_index;
    node.source_access_index = source_index;
    node.descriptor_set = load.descriptor_set;
    node.binding = load.binding;
    node.resource_class = load.resource_class;
    node.base_offset_bytes = load.base_offset_bytes;
    node.dynamic_index = load.dynamic_index;
    node.array_stride_bytes = load.array_stride_bytes;
    node.access_size_bytes = load.access_size_bytes;
    node.effect_in = load.effect_in;
    node.effect_out = load.effect_out;
    result.accesses.push_back(node);
}

void append_store(MemoryDependencyResult& result,
                  const BufferStoreInfo& store,
                  const std::size_t source_index) {
    MemoryAccessNode node;
    node.kind = MemoryAccessKind::store;
    node.source_block = store.source_block;
    node.source_instruction_index = store.source_instruction_index;
    node.source_access_index = source_index;
    node.descriptor_set = store.descriptor_set;
    node.binding = store.binding;
    node.resource_class = store.resource_class;
    node.base_offset_bytes = store.base_offset_bytes;
    node.dynamic_index = store.dynamic_index;
    node.array_stride_bytes = store.array_stride_bytes;
    node.access_size_bytes = store.access_size_bytes;
    node.effect_in = store.effect_in;
    node.effect_out = store.effect_out;
    result.accesses.push_back(node);
}

void append_barrier(MemoryDependencyResult& result,
                    const MemoryBarrierInfo& barrier,
                    const std::size_t source_index) {
    MemoryAccessNode node;
    node.kind = MemoryAccessKind::barrier;
    node.source_block = barrier.source_block;
    node.source_instruction_index = barrier.source_instruction_index;
    node.source_access_index = source_index;
    node.barrier_kind = barrier.kind;
    node.execution_scope = barrier.execution_scope;
    node.memory_scope = barrier.memory_scope;
    node.memory_semantics = barrier.memory_semantics;
    node.effect_in = barrier.effect_in;
    node.effect_out = barrier.effect_out;
    result.accesses.push_back(node);
}

} // namespace

MemoryDependencyResult analyze_memory_dependencies(
    const CfgLoweringResult& lowering,
    const MemoryDependencyLimits& limits) {
    MemoryDependencyResult result;
    if (!lowering.success) {
        result.diagnostics.push_back({
            ir::kInvalidBlock,
            "memory dependence analysis requires a successful CFG lowering result"});
        return result;
    }

    result.diagnostics = verify_memory_effect_ssa(lowering);
    if (!result.diagnostics.empty()) return result;

    std::size_t access_count = 0U;
    const auto add_count = [&access_count, &limits](const std::size_t count) {
        if (count > limits.max_accesses - access_count) return false;
        access_count += count;
        return true;
    };
    if (!add_count(lowering.buffer_loads.size()) ||
        !add_count(lowering.buffer_stores.size()) ||
        !add_count(lowering.memory_barriers.size())) {
        result.diagnostics.push_back({
            ir::kInvalidBlock,
            "memory dependence analysis exceeds the configured access-count limit"});
        return result;
    }
    result.accesses.reserve(access_count);
    for (std::size_t index = 0U; index < lowering.buffer_loads.size(); ++index)
        append_load(result, lowering.buffer_loads[index], index);
    for (std::size_t index = 0U; index < lowering.buffer_stores.size(); ++index)
        append_store(result, lowering.buffer_stores[index], index);
    for (std::size_t index = 0U; index < lowering.memory_barriers.size(); ++index)
        append_barrier(result, lowering.memory_barriers[index], index);

    for (const MemoryAccessNode& access : result.accesses) {
        if (!is_barrier(access) && access.access_size_bytes == 0U) {
            result.diagnostics.push_back({
                access.source_block,
                "memory access has a zero-byte width"});
        }
    }
    if (!result.diagnostics.empty()) return result;

    std::unordered_map<ir::BlockId, std::size_t> block_order;
    block_order.reserve(lowering.function.blocks.size());
    for (std::size_t index = 0U;
         index < lowering.function.blocks.size(); ++index) {
        block_order.emplace(lowering.function.blocks[index].id, index);
    }

    std::vector<std::vector<std::size_t>> accesses_by_block(
        lowering.function.blocks.size());
    for (std::size_t index = 0U; index < result.accesses.size(); ++index) {
        const auto block = block_order.find(result.accesses[index].source_block);
        if (block == block_order.end()) {
            result.diagnostics.push_back({
                result.accesses[index].source_block,
                "memory access references a block outside the verified CFG"});
            continue;
        }
        accesses_by_block[block->second].push_back(index);
    }
    if (!result.diagnostics.empty()) return result;

    std::size_t comparisons = 0U;
    const auto append_dependency = [&](const std::size_t before,
                                       const std::size_t after,
                                       const MemoryDependencyReason reason) {
        if (result.dependencies.size() >= limits.max_dependencies) {
            result.diagnostics.push_back({
                result.accesses[after].source_block,
                "memory dependence analysis exceeds the configured dependency-edge limit"});
            result.dependencies.clear();
            return false;
        }
        result.dependencies.push_back({before, after, reason});
        return true;
    };

    for (std::vector<std::size_t>& block_accesses : accesses_by_block) {
        std::stable_sort(
            block_accesses.begin(), block_accesses.end(),
            [&result](const std::size_t lhs, const std::size_t rhs) {
                return result.accesses[lhs].source_instruction_index <
                       result.accesses[rhs].source_instruction_index;
            });

        for (std::size_t left = 0U; left < block_accesses.size(); ++left) {
            const std::size_t before_index = block_accesses[left];
            const MemoryAccessNode& before = result.accesses[before_index];
            for (std::size_t right = left + 1U;
                 right < block_accesses.size(); ++right) {
                if (comparisons >= limits.max_hazard_comparisons) {
                    result.diagnostics.push_back({
                        before.source_block,
                        "memory dependence analysis exceeds the configured hazard-comparison limit"});
                    result.dependencies.clear();
                    return result;
                }
                ++comparisons;

                const std::size_t after_index = block_accesses[right];
                const MemoryAccessNode& after = result.accesses[after_index];

                if (is_barrier(before) || is_barrier(after)) {
                    if (!append_dependency(
                            before_index, after_index,
                            MemoryDependencyReason::barrier_order)) return result;
                    continue;
                }

                // Ordinary scalar loads have no volatile, atomic, or extra
                // memory operands in the supported lowering subset.
                if (is_load(before) && is_load(after)) continue;
                if (!is_store(before) && !is_store(after)) continue;
                if (!may_alias(before, after)) continue;

                if (!append_dependency(
                        before_index, after_index,
                        dependency_reason(before, after))) return result;
            }
        }
    }

    result.valid = true;
    return result;
}

} // namespace rift::spirv
