#include "rift/runtime/execution_graph.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rift::runtime {
namespace {

struct AccessRef final {
    std::size_t node_index{0U};
    std::uint64_t begin{0U};
    std::uint64_t end{0U};
    ResourceAccessMode mode{ResourceAccessMode::read};
    MemoryDomain domain{MemoryDomain::vulkan_device};
    ResourceMemoryModel memory_model{ResourceMemoryModel::device_only};
};

[[nodiscard]] bool valid_node_kind(const ExecutionNodeKind kind) noexcept {
    switch (kind) {
        case ExecutionNodeKind::draw:
        case ExecutionNodeKind::dispatch:
        case ExecutionNodeKind::transfer:
        case ExecutionNodeKind::barrier:
        case ExecutionNodeKind::present:
            return true;
    }
    return false;
}

[[nodiscard]] bool valid_domain(const MemoryDomain domain) noexcept {
    return domain == MemoryDomain::host ||
           domain == MemoryDomain::vulkan_device;
}

[[nodiscard]] bool valid_memory_model(
    const ResourceMemoryModel model) noexcept {
    switch (model) {
        case ResourceMemoryModel::host_only:
        case ResourceMemoryModel::device_only:
        case ResourceMemoryModel::imported_shared:
        case ResourceMemoryModel::mirrored:
            return true;
    }
    return false;
}

[[nodiscard]] bool domain_is_allowed(
    const ResourceMemoryModel model,
    const MemoryDomain domain) noexcept {
    switch (model) {
        case ResourceMemoryModel::host_only:
            return domain == MemoryDomain::host;
        case ResourceMemoryModel::device_only:
            return domain == MemoryDomain::vulkan_device;
        case ResourceMemoryModel::imported_shared:
        case ResourceMemoryModel::mirrored:
            return valid_domain(domain);
    }
    return false;
}

[[nodiscard]] bool valid_access_mode(const ResourceAccessMode mode) noexcept {
    return mode == ResourceAccessMode::read ||
           mode == ResourceAccessMode::write ||
           mode == ResourceAccessMode::read_write;
}

[[nodiscard]] bool valid_scheduling_safety(
    const SchedulingSafety safety) noexcept {
    return safety == SchedulingSafety::conservative_order ||
           safety == SchedulingSafety::complete_effects;
}

[[nodiscard]] bool reads(const ResourceAccessMode mode) noexcept {
    return mode == ResourceAccessMode::read ||
           mode == ResourceAccessMode::read_write;
}

[[nodiscard]] bool writes(const ResourceAccessMode mode) noexcept {
    return mode == ResourceAccessMode::write ||
           mode == ResourceAccessMode::read_write;
}

[[nodiscard]] bool overlaps(const AccessRef& lhs,
                            const AccessRef& rhs) noexcept {
    return lhs.begin < rhs.end && rhs.begin < lhs.end;
}

[[nodiscard]] std::uint32_t hazard_reason(
    const ResourceAccessMode earlier,
    const ResourceAccessMode later) noexcept {
    std::uint32_t reasons = dependency_none;
    if (writes(earlier) && reads(later))
        reasons |= dependency_read_after_write;
    if (reads(earlier) && writes(later))
        reasons |= dependency_write_after_read;
    if (writes(earlier) && writes(later))
        reasons |= dependency_write_after_write;
    return reasons;
}

[[nodiscard]] bool needs_transfer(
    const ResourceMemoryModel model,
    const MemoryDomain earlier,
    const MemoryDomain later) noexcept {
    return earlier != later && model == ResourceMemoryModel::mirrored;
}

}  // namespace

GraphCompileResult compile_execution_graph(
    const ExecutionGraph& graph,
    const GraphCompileLimits& limits) {
    GraphCompileResult result;
    result.status = GraphCompileStatus::invalid_node;

    const std::size_t node_count = graph.nodes.size();
    if (node_count > limits.max_nodes ||
        graph.resources.size() > limits.max_resources) {
        result.status = GraphCompileStatus::resource_limit_exceeded;
        result.diagnostic = "execution graph exceeds the configured node or resource limit";
        return result;
    }

    std::unordered_map<std::uint64_t, ExecutionResource> resources_by_id;
    resources_by_id.reserve(graph.resources.size());
    for (const ExecutionResource& resource : graph.resources) {
        if (resource.id == 0U || resource.size_bytes == 0U ||
            !valid_memory_model(resource.memory_model) ||
            !resources_by_id.emplace(resource.id, resource).second) {
            result.status = GraphCompileStatus::invalid_resource_access;
            result.diagnostic =
                "resource declaration has an invalid ID, size, memory model, or duplicate ID";
            return result;
        }
    }

    std::unordered_map<ExecutionNodeId, std::size_t> node_indices;
    node_indices.reserve(node_count);
    std::unordered_map<std::uint64_t, std::vector<AccessRef>> accesses_by_resource;
    accesses_by_resource.reserve(node_count);

    std::size_t access_count = 0U;
    for (std::size_t index = 0U; index < node_count; ++index) {
        const ExecutionNode& node = graph.nodes[index];
        if (node.id == kInvalidExecutionNode || !valid_node_kind(node.kind) ||
            !valid_scheduling_safety(node.scheduling_safety) ||
            !node_indices.emplace(node.id, index).second) {
            result.status = GraphCompileStatus::invalid_node;
            result.diagnostic =
                "execution node has an invalid ID, command kind, or duplicate ID";
            return result;
        }
        if (access_count > limits.max_resource_accesses ||
            node.resources.size() > limits.max_resource_accesses - access_count) {
            result.status = GraphCompileStatus::resource_limit_exceeded;
            result.diagnostic = "execution graph exceeds the resource-access limit";
            return result;
        }
        access_count += node.resources.size();

        for (const ResourceAccess& access : node.resources) {
            const auto resource_it = resources_by_id.find(access.resource_id);
            if (resource_it == resources_by_id.end() || access.size_bytes == 0U ||
                !valid_access_mode(access.mode) || !valid_domain(access.domain)) {
                result.status = GraphCompileStatus::invalid_resource_access;
                result.diagnostic =
                    "resource access references an undeclared resource or has invalid identity, range, mode, or domain";
                return result;
            }

            const ExecutionResource& resource = resource_it->second;
            if (access.offset_bytes > resource.size_bytes ||
                access.size_bytes > resource.size_bytes - access.offset_bytes ||
                !domain_is_allowed(resource.memory_model, access.domain)) {
                result.status = GraphCompileStatus::invalid_resource_access;
                result.diagnostic =
                    "resource access exceeds its allocation or violates its memory-domain contract";
                return result;
            }

            accesses_by_resource[access.resource_id].push_back(
                {index, access.offset_bytes,
                 access.offset_bytes + access.size_bytes,
                 access.mode, access.domain, resource.memory_model});
        }
    }

    std::map<std::pair<std::size_t, std::size_t>, ExecutionEdge> edges_by_index;
    const auto add_edge = [&](const std::size_t from_index,
                              const std::size_t to_index,
                              const std::uint32_t reason,
                              const bool transfer) {
        if (from_index == to_index) return true;
        const auto key = std::make_pair(from_index, to_index);
        const auto found = edges_by_index.find(key);
        if (found != edges_by_index.end()) {
            found->second.reasons |= reason;
            found->second.requires_transfer =
                found->second.requires_transfer || transfer;
            return true;
        }
        if (edges_by_index.size() >= limits.max_edges) return false;
        edges_by_index.emplace(
            key, ExecutionEdge{graph.nodes[from_index].id,
                               graph.nodes[to_index].id,
                               reason, transfer});
        return true;
    };

    // Explicit dependencies may point to any node in the graph. They are
    // validated independently and cycles are rejected by the topological pass.
    for (std::size_t index = 0U; index < node_count; ++index) {
        const ExecutionNode& node = graph.nodes[index];
        std::unordered_set<ExecutionNodeId> seen;
        seen.reserve(node.dependencies.size());
        for (const ExecutionNodeId dependency : node.dependencies) {
            const auto found = node_indices.find(dependency);
            if (found == node_indices.end() || dependency == node.id ||
                !seen.insert(dependency).second) {
                result.status = GraphCompileStatus::unknown_dependency;
                result.diagnostic =
                    "node dependency is missing, self-referential, or duplicated";
                return result;
            }
            if (!add_edge(found->second, index, dependency_explicit, false)) {
                result.status = GraphCompileStatus::resource_limit_exceeded;
                result.diagnostic =
                    "execution graph exceeds the configured edge limit";
                return result;
            }
        }
    }

    // A node with unmodeled effects is an ordering boundary. Chaining it
    // to its immediate predecessor and successor prevents the scheduler from
    // moving work across that boundary while still allowing safe regions
    // before and after it to execute independently.
    for (std::size_t index = 1U; index < node_count; ++index) {
        const ExecutionNode& previous = graph.nodes[index - 1U];
        const ExecutionNode& current = graph.nodes[index];
        if (previous.scheduling_safety != SchedulingSafety::complete_effects ||
            current.scheduling_safety != SchedulingSafety::complete_effects) {
            if (!add_edge(index - 1U, index, dependency_implicit_order, false)) {
                result.status = GraphCompileStatus::resource_limit_exceeded;
                result.diagnostic =
                    "execution graph exceeds the configured edge limit";
                return result;
            }
        }
    }

    std::size_t hazard_comparisons = 0U;
    // Sweep each resource's byte ranges. Read/read pairs remain independent;
    // a write is compared with every overlapping active access. Edges follow
    // insertion order even though the sweep is ordered by byte offset.
    for (auto& [resource_id, accesses] : accesses_by_resource) {
        (void)resource_id;
        std::sort(accesses.begin(), accesses.end(),
                  [](const AccessRef& lhs, const AccessRef& rhs) {
                      if (lhs.begin != rhs.begin) return lhs.begin < rhs.begin;
                      if (lhs.end != rhs.end) return lhs.end < rhs.end;
                      return lhs.node_index < rhs.node_index;
                  });

        std::vector<AccessRef> active_all;
        std::vector<AccessRef> active_writes;
        for (const AccessRef& current : accesses) {
            const auto expired = [&current](const AccessRef& active) {
                return active.end <= current.begin;
            };
            std::erase_if(active_all, expired);
            std::erase_if(active_writes, expired);

            const std::vector<AccessRef>& candidates =
                writes(current.mode) ? active_all : active_writes;
            for (const AccessRef& previous : candidates) {
                if (hazard_comparisons >= limits.max_hazard_comparisons) {
                    result.status = GraphCompileStatus::resource_limit_exceeded;
                    result.diagnostic =
                        "execution graph exceeds the hazard-comparison limit";
                    return result;
                }
                ++hazard_comparisons;
                if (previous.node_index == current.node_index ||
                    !overlaps(previous, current)) {
                    continue;
                }
                const bool previous_is_earlier =
                    previous.node_index < current.node_index;
                const AccessRef& earlier =
                    previous_is_earlier ? previous : current;
                const AccessRef& later =
                    previous_is_earlier ? current : previous;
                const std::uint32_t reason =
                    hazard_reason(earlier.mode, later.mode);
                if (reason == dependency_none) continue;
                const std::uint32_t combined_reason =
                    reason |
                    (earlier.domain != later.domain
                         ? dependency_cross_domain_visibility
                         : dependency_none);
                if (!add_edge(earlier.node_index, later.node_index,
                              combined_reason,
                              needs_transfer(earlier.memory_model,
                                             earlier.domain, later.domain))) {
                    result.status = GraphCompileStatus::resource_limit_exceeded;
                    result.diagnostic =
                        "execution graph exceeds the configured edge limit";
                    return result;
                }
            }
            active_all.push_back(current);
            if (writes(current.mode)) active_writes.push_back(current);
        }
    }

    std::vector<std::vector<std::size_t>> successors(node_count);
    std::vector<std::size_t> indegree(node_count, 0U);
    result.edges.reserve(edges_by_index.size());
    for (const auto& [key, edge] : edges_by_index) {
        successors[key.first].push_back(key.second);
        ++indegree[key.second];
        result.edges.push_back(edge);
    }

    // Stable wave-based Kahn traversal. Every node in a wave is independent
    // under the compiled dependency graph; insertion order breaks ties.
    std::vector<std::size_t> ready;
    ready.reserve(node_count);
    for (std::size_t index = 0U; index < node_count; ++index) {
        if (indegree[index] == 0U) ready.push_back(index);
    }

    std::size_t visited = 0U;
    while (!ready.empty()) {
        std::vector<std::size_t> current_wave = std::move(ready);
        std::vector<std::size_t> next_wave;
        std::vector<ExecutionNodeId> wave_ids;
        wave_ids.reserve(current_wave.size());

        for (const std::size_t index : current_wave) {
            ++visited;
            wave_ids.push_back(graph.nodes[index].id);
            result.topological_order.push_back(graph.nodes[index].id);
        }
        result.parallel_waves.push_back(std::move(wave_ids));

        for (const std::size_t index : current_wave) {
            for (const std::size_t next : successors[index]) {
                if (indegree[next] == 0U) {
                    result.status = GraphCompileStatus::cycle_detected;
                    result.diagnostic =
                        "internal dependency accounting underflow";
                    result.topological_order.clear();
                    result.parallel_waves.clear();
                    return result;
                }
                --indegree[next];
                if (indegree[next] == 0U) next_wave.push_back(next);
            }
        }
        std::sort(next_wave.begin(), next_wave.end());
        ready = std::move(next_wave);
    }

    if (visited != node_count) {
        result.status = GraphCompileStatus::cycle_detected;
        result.diagnostic =
            "explicit and resource dependencies form a cycle";
        result.topological_order.clear();
        result.parallel_waves.clear();
        return result;
    }

    result.success = true;
    result.status = GraphCompileStatus::success;
    result.diagnostic.clear();
    return result;
}

}  // namespace rift::runtime
