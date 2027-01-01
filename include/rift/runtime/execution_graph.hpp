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
};

// Describes the backing contract of one logical resource, not the agent
// currently accessing it. Mirrored resources have distinct host/device
// backing and require an explicit transfer when ownership crosses domains.
enum class ResourceMemoryModel : std::uint8_t {
    host_only = 1U,
    device_only = 2U,
    imported_shared = 3U,
    mirrored = 4U,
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

// Scheduling is opt-in: the frontend must prove that all observable effects
// of a node are represented by resource accesses or explicit dependencies.
enum class SchedulingSafety : std::uint8_t {
    conservative_order = 1U,
    complete_effects = 2U,
};

struct ExecutionResource final {
    std::uint64_t id{0U};
    std::uint64_t size_bytes{0U};
    ResourceMemoryModel memory_model{ResourceMemoryModel::device_only};
};

struct ResourceAccess final {
    std::uint64_t resource_id{0U};
    std::uint64_t offset_bytes{0U};
    std::uint64_t size_bytes{0U};
    ResourceAccessMode mode{ResourceAccessMode::read};
    // The execution agent performing this access. Sharing is described by
    // ExecutionResource::memory_model, never by this field.
    MemoryDomain domain{MemoryDomain::vulkan_device};
};

struct ExecutionNode final {
    ExecutionNodeId id{kInvalidExecutionNode};
    ExecutionNodeKind kind{ExecutionNodeKind::dispatch};
    std::vector<ResourceAccess> resources;
    // Each listed node must complete before this node may start.
    std::vector<ExecutionNodeId> dependencies;
    SchedulingSafety scheduling_safety{SchedulingSafety::conservative_order};
};

struct ExecutionGraph final {
    std::vector<ExecutionResource> resources;
    std::vector<ExecutionNode> nodes;
};

enum ExecutionDependencyReason : std::uint32_t {
    dependency_none = 0U,
    dependency_explicit = 1U << 0U,
    dependency_read_after_write = 1U << 1U,
    dependency_write_after_read = 1U << 2U,
    dependency_write_after_write = 1U << 3U,
    dependency_cross_domain_visibility = 1U << 4U,
    dependency_implicit_order = 1U << 5U,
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
    std::size_t max_resources{65536U};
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

// Compiles a deterministic dependency DAG. Every accessed resource must be
// declared with a nonzero allocation size, and each byte range must be in
// bounds. Conflicting accesses are serialized in graph insertion order;
// non-overlapping ranges and read/read pairs remain independent only when
// both adjacent nodes opt in with complete_effects. Otherwise adjacent nodes
// are conservatively ordered to protect unmodeled observable side effects.
// Cross-domain
// accesses to imported shared memory need visibility synchronization, while
// mirrored host/device backing additionally requires an explicit transfer.
[[nodiscard]] GraphCompileResult compile_execution_graph(
    const ExecutionGraph& graph,
    const GraphCompileLimits& limits = {});

}  // namespace rift::runtime
