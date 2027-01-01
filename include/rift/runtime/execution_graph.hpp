#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rift::runtime {

using ExecutionNodeId = std::uint32_t;
inline constexpr ExecutionNodeId kInvalidExecutionNode = UINT32_MAX;

enum class MemoryDomain : std::uint8_t {
    host = 1U,
    vulkan_device = 2U,
    shared = 3U,
};

enum class ExecutionNodeKind : std::uint8_t {
    draw = 1U,
    dispatch = 2U,
    transfer = 3U,
    barrier = 4U,
    present = 5U,
};

enum class ResourceAccessMode : std::uint8_t {
    read = 1U,
    write = 2U,
    read_write = 3U,
};

struct ResourceAccess final {
    std::uint64_t resource_id{0U};
    std::uint64_t offset_bytes{0U};
    std::uint64_t size_bytes{0U};
    ResourceAccessMode mode{ResourceAccessMode::read};
    MemoryDomain domain{MemoryDomain::host};
};

struct ExecutionNode final {
    ExecutionNodeId id{kInvalidExecutionNode};
    ExecutionNodeKind kind{ExecutionNodeKind::dispatch};
    std::vector<ResourceAccess> resources;
    // Each listed node must complete before this node may start.
    std::vector<ExecutionNodeId> dependencies;
};

struct ExecutionGraph final {
    std::vector<ExecutionNode> nodes;
};

enum ExecutionDependencyReason : std::uint32_t {
    dependency_none = 0U,
    dependency_explicit = 1U << 0U,
    dependency_read_after_write = 1U << 1U,
    dependency_write_after_read = 1U << 2U,
    dependency_write_after_write = 1U << 3U,
    dependency_cross_domain_visibility = 1U << 4U,
};

struct ExecutionEdge final {
    ExecutionNodeId from{kInvalidExecutionNode};
    ExecutionNodeId to{kInvalidExecutionNode};
    std::uint32_t reasons{dependency_none};
    bool requires_transfer{false};
};

enum class GraphCompileStatus : std::uint8_t {
    success = 0U,
    invalid_node = 1U,
    invalid_resource_access = 2U,
    unknown_dependency = 3U,
    cycle_detected = 4U,
    resource_limit_exceeded = 5U,
};

struct GraphCompileLimits final {
    std::size_t max_nodes{16384U};
    std::size_t max_resource_accesses{65536U};
    std::size_t max_edges{262144U};
    std::size_t max_hazard_comparisons{2000000U};
};

struct GraphCompileResult final {
    bool success{false};
    GraphCompileStatus status{GraphCompileStatus::invalid_node};
    std::string diagnostic;
    std::vector<ExecutionEdge> edges;
    std::vector<ExecutionNodeId> topological_order;
    // Each wave contains nodes that can run concurrently under this graph's
    // explicit and resource-hazard dependencies.
    std::vector<std::vector<ExecutionNodeId>> parallel_waves;
};

// Compiles a deterministic dependency DAG. Conflicting accesses are
// serialized in graph insertion order; non-overlapping ranges and read/read
// pairs remain independent. Host/GPU writes are marked for visibility
// synchronization and, where memory is not shared, an explicit transfer.
[[nodiscard]] GraphCompileResult compile_execution_graph(
    const ExecutionGraph& graph,
    const GraphCompileLimits& limits = {});

}  // namespace rift::runtime
