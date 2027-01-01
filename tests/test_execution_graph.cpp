#include "test_support.hpp"

#include "rift/runtime/execution_graph.hpp"

#include <cstdint>
#include <limits>
#include <random>
#include <algorithm>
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

RIFT_TEST(test_execution_graph_matches_randomized_hazard_oracle) {
    std::mt19937_64 random(0xA8405EEDULL);
    std::uniform_int_distribution<unsigned int> node_count_dist(1U, 12U);
    std::uniform_int_distribution<unsigned int> access_count_dist(0U, 4U);
    std::uniform_int_distribution<unsigned int> resource_dist(1U, 5U);
    std::uniform_int_distribution<unsigned int> offset_dist(0U, 63U);
    std::uniform_int_distribution<unsigned int> size_dist(1U, 16U);
    std::uniform_int_distribution<unsigned int> mode_dist(1U, 3U);
    std::uniform_int_distribution<unsigned int> domain_dist(1U, 4U);

    const auto mode_reads = [](const ResourceAccessMode mode) {
        return mode == ResourceAccessMode::read ||
               mode == ResourceAccessMode::read_write;
    };
    const auto mode_writes = [](const ResourceAccessMode mode) {
        return mode == ResourceAccessMode::write ||
               mode == ResourceAccessMode::read_write;
    };

    for (unsigned int trial = 0U; trial < 300U; ++trial) {
        ExecutionGraph graph;
        const unsigned int node_count = node_count_dist(random);
        graph.nodes.reserve(node_count);
        for (unsigned int i = 0U; i < node_count; ++i) {
            std::vector<ResourceAccess> resources;
            const unsigned int count = access_count_dist(random);
            resources.reserve(count);
            for (unsigned int j = 0U; j < count; ++j) {
                const auto mode = static_cast<ResourceAccessMode>(mode_dist(random));
                const auto domain = static_cast<MemoryDomain>(domain_dist(random));
                resources.push_back({
                    resource_dist(random),
                    offset_dist(random),
                    size_dist(random),
                    mode,
                    domain
                });
            }
            graph.nodes.push_back(node(100U + i, std::move(resources)));
        }

        const GraphCompileResult result = compile_execution_graph(graph);
        RIFT_CHECK(result.success);

        for (unsigned int i = 0U; i < node_count; ++i) {
            for (unsigned int j = i + 1U; j < node_count; ++j) {
                std::uint32_t expected_reasons = dependency_none;
                bool expected_transfer = false;
                for (const ResourceAccess& earlier : graph.nodes[i].resources) {
                    for (const ResourceAccess& later : graph.nodes[j].resources) {
                        if (earlier.resource_id != later.resource_id) continue;
                        const std::uint64_t earlier_end =
                            earlier.offset_bytes + earlier.size_bytes;
                        const std::uint64_t later_end =
                            later.offset_bytes + later.size_bytes;
                        if (earlier.offset_bytes >= later_end ||
                            later.offset_bytes >= earlier_end) continue;

                        if (mode_writes(earlier.mode) && mode_reads(later.mode))
                            expected_reasons |= dependency_read_after_write;
                        if (mode_reads(earlier.mode) && mode_writes(later.mode))
                            expected_reasons |= dependency_write_after_read;
                        if (mode_writes(earlier.mode) && mode_writes(later.mode))
                            expected_reasons |= dependency_write_after_write;

                        if (mode_writes(earlier.mode) || mode_writes(later.mode)) {
                            if (earlier.domain != later.domain) {
                                expected_reasons |= dependency_cross_domain_visibility;
                                if (earlier.domain != MemoryDomain::shared &&
                                    later.domain != MemoryDomain::shared) {
                                    expected_transfer = true;
                                }
                            }
                        }
                    }
                }

                const ExecutionEdge* actual =
                    find_edge(result, 100U + i, 100U + j);
                if (expected_reasons == dependency_none) {
                    RIFT_CHECK(actual == nullptr);
                } else {
                    RIFT_CHECK(actual != nullptr);
                    RIFT_CHECK(actual->reasons == expected_reasons);
                    RIFT_CHECK(actual->requires_transfer == expected_transfer);
                }
            }
        }

        std::vector<std::size_t> positions(node_count, node_count);
        RIFT_CHECK(result.topological_order.size() == node_count);
        for (std::size_t position = 0U;
             position < result.topological_order.size(); ++position) {
            const ExecutionNodeId id = result.topological_order[position];
            RIFT_CHECK(id >= 100U && id < 100U + node_count);
            const std::size_t index = static_cast<std::size_t>(id - 100U);
            RIFT_CHECK(positions[index] == node_count);
            positions[index] = position;
        }
        for (const ExecutionEdge& edge : result.edges) {
            const std::size_t from =
                static_cast<std::size_t>(edge.from - 100U);
            const std::size_t to =
                static_cast<std::size_t>(edge.to - 100U);
            RIFT_CHECK(from < node_count && to < node_count);
            RIFT_CHECK(positions[from] < positions[to]);
        }
    }
}
