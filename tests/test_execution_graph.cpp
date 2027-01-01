#include "test_support.hpp"

#include "rift/runtime/execution_graph.hpp"

#include <cstdint>
#include <limits>
#include <vector>
#include <utility>

using namespace rift::runtime;

namespace {
ExecutionNode node(ExecutionNodeId id,
                   std::vector<ResourceAccess> resources = {},
                   std::vector<ExecutionNodeId> dependencies = {}) {
    return {id, WorkloadKind::graphics_compute,
            std::move(resources), std::move(dependencies)};
}
const ExecutionEdge* find_edge(const GraphCompileResult& result,
                               ExecutionNodeId from, ExecutionNodeId to) {
    for (const ExecutionEdge& edge : result.edges) {
        if (edge.from == from && edge.to == to) return &edge;
    }
    return nullptr;
}
}

RIFT_TEST(test_execution_graph_builds_read_after_write_dependency) {
    ExecutionGraph graph;
    graph.nodes.push_back(node(10U, {{7U, 0U, 64U, ResourceAccessMode::write,
                                      MemoryDomain::vulkan_device}}));
    graph.nodes.push_back(node(20U, {{7U, 0U, 64U, ResourceAccessMode::read,
                                      MemoryDomain::vulkan_device}}));
    const GraphCompileResult result = compile_execution_graph(graph);
    RIFT_CHECK(result.success);
    RIFT_CHECK(result.edges.size() == 1U);
    const ExecutionEdge* edge = find_edge(result, 10U, 20U);
    RIFT_CHECK(edge != nullptr);
    RIFT_CHECK((edge->reasons & dependency_read_after_write) != 0U);
    RIFT_CHECK(result.parallel_waves.size() == 2U);
}

RIFT_TEST(test_execution_graph_keeps_disjoint_ranges_and_read_pairs_parallel) {
    ExecutionGraph graph;
    graph.nodes.push_back(node(1U, {{9U, 0U, 32U, ResourceAccessMode::read,
                                     MemoryDomain::vulkan_device}}));
    graph.nodes.push_back(node(2U, {{9U, 32U, 32U, ResourceAccessMode::write,
                                     MemoryDomain::vulkan_device}}));
    graph.nodes.push_back(node(3U, {{10U, 0U, 32U, ResourceAccessMode::read,
                                     MemoryDomain::host}}));
    const GraphCompileResult result = compile_execution_graph(graph);
    RIFT_CHECK(result.success);
    RIFT_CHECK(result.edges.empty());
    RIFT_CHECK(result.parallel_waves.size() == 1U);
    RIFT_CHECK(result.parallel_waves[0U].size() == 3U);
}

RIFT_TEST(test_execution_graph_detects_partial_overlap_and_write_after_read) {
    ExecutionGraph graph;
    graph.nodes.push_back(node(1U, {{3U, 0U, 64U, ResourceAccessMode::read,
                                     MemoryDomain::host}}));
    graph.nodes.push_back(node(2U, {{3U, 48U, 32U, ResourceAccessMode::write,
                                     MemoryDomain::host}}));
    const GraphCompileResult result = compile_execution_graph(graph);
    RIFT_CHECK(result.success);
    const ExecutionEdge* edge = find_edge(result, 1U, 2U);
    RIFT_CHECK(edge != nullptr);
    RIFT_CHECK((edge->reasons & dependency_write_after_read) != 0U);
}

RIFT_TEST(test_execution_graph_marks_cross_domain_visibility_and_transfer) {
    ExecutionGraph graph;
    graph.nodes.push_back(node(1U, {{11U, 0U, 128U, ResourceAccessMode::write,
                                     MemoryDomain::vulkan_device}}));
    graph.nodes.push_back(node(2U, {{11U, 64U, 64U, ResourceAccessMode::read,
                                     MemoryDomain::qnn_device}}));
    const GraphCompileResult result = compile_execution_graph(graph);
    RIFT_CHECK(result.success);
    const ExecutionEdge* edge = find_edge(result, 1U, 2U);
    RIFT_CHECK(edge != nullptr);
    RIFT_CHECK((edge->reasons & dependency_cross_domain_visibility) != 0U);
    RIFT_CHECK(edge->requires_transfer);
}

RIFT_TEST(test_execution_graph_shared_memory_needs_visibility_not_copy) {
    ExecutionGraph graph;
    graph.nodes.push_back(node(1U, {{12U, 0U, 64U, ResourceAccessMode::write,
                                     MemoryDomain::shared}}));
    graph.nodes.push_back(node(2U, {{12U, 0U, 64U, ResourceAccessMode::read,
                                     MemoryDomain::qnn_device}}));
    const GraphCompileResult result = compile_execution_graph(graph);
    RIFT_CHECK(result.success);
    const ExecutionEdge* edge = find_edge(result, 1U, 2U);
    RIFT_CHECK(edge != nullptr);
    RIFT_CHECK(!edge->requires_transfer);
    RIFT_CHECK((edge->reasons & dependency_cross_domain_visibility) != 0U);
}

RIFT_TEST(test_execution_graph_respects_explicit_dependencies) {
    ExecutionGraph graph;
    graph.nodes.push_back(node(1U));
    graph.nodes.push_back(node(2U, {}, {1U}));
    const GraphCompileResult result = compile_execution_graph(graph);
    RIFT_CHECK(result.success);
    const ExecutionEdge* edge = find_edge(result, 1U, 2U);
    RIFT_CHECK(edge != nullptr);
    RIFT_CHECK((edge->reasons & dependency_explicit) != 0U);
    RIFT_CHECK(result.topological_order.size() == 2U);
    RIFT_CHECK(result.topological_order[0U] == 1U);
}

RIFT_TEST(test_execution_graph_rejects_dependency_hazard_cycle) {
    ExecutionGraph graph;
    graph.nodes.push_back(node(1U, {{4U, 0U, 8U, ResourceAccessMode::write,
                                     MemoryDomain::host}}, {2U}));
    graph.nodes.push_back(node(2U, {{4U, 0U, 8U, ResourceAccessMode::read,
                                     MemoryDomain::host}}));
    const GraphCompileResult result = compile_execution_graph(graph);
    RIFT_CHECK(!result.success);
    RIFT_CHECK(result.status == GraphCompileStatus::cycle_detected);
    RIFT_CHECK(result.topological_order.empty());
    RIFT_CHECK(result.parallel_waves.empty());
}

RIFT_TEST(test_execution_graph_rejects_invalid_ranges_and_limits) {
    ExecutionGraph invalid;
    invalid.nodes.push_back(node(1U, {{5U, std::numeric_limits<std::uint64_t>::max(),
                                       2U, ResourceAccessMode::read,
                                       MemoryDomain::host}}));
    const GraphCompileResult bad_range = compile_execution_graph(invalid);
    RIFT_CHECK(!bad_range.success);
    RIFT_CHECK(bad_range.status == GraphCompileStatus::invalid_resource_access);

    ExecutionGraph too_many;
    too_many.nodes.push_back(node(1U));
    GraphCompileLimits limits;
    limits.max_nodes = 0U;
    const GraphCompileResult limited = compile_execution_graph(too_many, limits);
    RIFT_CHECK(!limited.success);
    RIFT_CHECK(limited.status == GraphCompileStatus::resource_limit_exceeded);
}

RIFT_TEST(test_execution_graph_bounds_alias_comparison_work) {
    ExecutionGraph graph;
    graph.nodes.push_back(node(1U, {
        {13U, 0U, 32U, ResourceAccessMode::read_write, MemoryDomain::host},
        {13U, 0U, 32U, ResourceAccessMode::read_write, MemoryDomain::host},
        {13U, 0U, 32U, ResourceAccessMode::read_write, MemoryDomain::host}
    }));
    GraphCompileLimits limits;
    limits.max_hazard_comparisons = 1U;
    const GraphCompileResult result = compile_execution_graph(graph, limits);
    RIFT_CHECK(!result.success);
    RIFT_CHECK(result.status == GraphCompileStatus::resource_limit_exceeded);
}
