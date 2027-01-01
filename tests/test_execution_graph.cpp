#include "test_support.hpp"

#include "rift/runtime/execution_graph.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <random>
#include <utility>
#include <vector>

using namespace rift::runtime;

namespace {
ExecutionNode node(ExecutionNodeId id,
                   std::vector<ResourceAccess> resources = {},
                   std::vector<ExecutionNodeId> dependencies = {}) {
    return {id, ExecutionNodeKind::dispatch,
            std::move(resources), std::move(dependencies),
            SchedulingSafety::complete_effects};
}

void declare_resource(ExecutionGraph& graph, std::uint64_t id,
                      std::uint64_t size,
                      ResourceMemoryModel model =
                          ResourceMemoryModel::device_only) {
    graph.resources.push_back({id, size, model});
}

const ExecutionEdge* find_edge(const GraphCompileResult& result,
                               ExecutionNodeId from, ExecutionNodeId to) {
    for (const ExecutionEdge& edge : result.edges) {
        if (edge.from == from && edge.to == to) return &edge;
    }
    return nullptr;
}
}

RIFT_TEST(test_execution_graph_defaults_to_conservative_ordering) {
    ExecutionGraph conservative;
    conservative.nodes.push_back(
        {10U, ExecutionNodeKind::dispatch, {}, {}});
    conservative.nodes.push_back(
        {20U, ExecutionNodeKind::dispatch, {}, {}});
    conservative.nodes.push_back(
        {30U, ExecutionNodeKind::dispatch, {}, {}});

    const GraphCompileResult ordered =
        compile_execution_graph(conservative);
    RIFT_CHECK(ordered.success);
    RIFT_CHECK(ordered.edges.size() == 2U);
    RIFT_CHECK(ordered.parallel_waves.size() == 3U);
    const ExecutionEdge* first = find_edge(ordered, 10U, 20U);
    const ExecutionEdge* second = find_edge(ordered, 20U, 30U);
    RIFT_CHECK(first != nullptr && second != nullptr);
    RIFT_CHECK((first->reasons & dependency_implicit_order) != 0U);
    RIFT_CHECK((second->reasons & dependency_implicit_order) != 0U);

    ExecutionGraph proven;
    proven.nodes.push_back(node(10U));
    proven.nodes.push_back(node(20U));
    proven.nodes.push_back(node(30U));
    const GraphCompileResult parallel =
        compile_execution_graph(proven);
    RIFT_CHECK(parallel.success);
    RIFT_CHECK(parallel.edges.empty());
    RIFT_CHECK(parallel.parallel_waves.size() == 1U);
    RIFT_CHECK(parallel.parallel_waves.front().size() == 3U);
}

RIFT_TEST(test_execution_graph_builds_read_after_write_dependency) {
    ExecutionGraph graph;
    declare_resource(graph, 7U, 64U);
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
    declare_resource(graph, 9U, 64U);
    declare_resource(graph, 10U, 32U, ResourceMemoryModel::host_only);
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
    declare_resource(graph, 3U, 80U, ResourceMemoryModel::host_only);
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

RIFT_TEST(test_execution_graph_mirrored_memory_requires_cross_domain_transfer) {
    ExecutionGraph graph;
    declare_resource(graph, 11U, 128U, ResourceMemoryModel::mirrored);
    graph.nodes.push_back(node(1U, {{11U, 0U, 128U, ResourceAccessMode::write,
                                     MemoryDomain::vulkan_device}}));
    graph.nodes.push_back(node(2U, {{11U, 64U, 64U, ResourceAccessMode::read,
                                     MemoryDomain::host}}));
    const GraphCompileResult result = compile_execution_graph(graph);
    RIFT_CHECK(result.success);
    const ExecutionEdge* edge = find_edge(result, 1U, 2U);
    RIFT_CHECK(edge != nullptr);
    RIFT_CHECK((edge->reasons & dependency_cross_domain_visibility) != 0U);
    RIFT_CHECK(edge->requires_transfer);
}

RIFT_TEST(test_execution_graph_imported_shared_memory_needs_visibility_not_copy) {
    ExecutionGraph graph;
    declare_resource(graph, 12U, 64U, ResourceMemoryModel::imported_shared);
    graph.nodes.push_back(node(1U, {{12U, 0U, 64U, ResourceAccessMode::write,
                                     MemoryDomain::vulkan_device}}));
    graph.nodes.push_back(node(2U, {{12U, 0U, 64U, ResourceAccessMode::read,
                                     MemoryDomain::host}}));
    const GraphCompileResult result = compile_execution_graph(graph);
    RIFT_CHECK(result.success);
    const ExecutionEdge* edge = find_edge(result, 1U, 2U);
    RIFT_CHECK(edge != nullptr);
    RIFT_CHECK(!edge->requires_transfer);
    RIFT_CHECK((edge->reasons & dependency_cross_domain_visibility) != 0U);
}

RIFT_TEST(test_execution_graph_rejects_domain_mismatch_and_unknown_resource) {
    ExecutionGraph wrong_domain;
    declare_resource(wrong_domain, 30U, 64U, ResourceMemoryModel::host_only);
    wrong_domain.nodes.push_back(node(1U, {{30U, 0U, 8U, ResourceAccessMode::read,
                                            MemoryDomain::vulkan_device}}));
    const GraphCompileResult domain_result =
        compile_execution_graph(wrong_domain);
    RIFT_CHECK(!domain_result.success);
    RIFT_CHECK(domain_result.status ==
               GraphCompileStatus::invalid_resource_access);

    ExecutionGraph unknown_resource;
    unknown_resource.nodes.push_back(node(
        1U, {{31U, 0U, 8U, ResourceAccessMode::read,
              MemoryDomain::vulkan_device}}));
    const GraphCompileResult unknown_result =
        compile_execution_graph(unknown_resource);
    RIFT_CHECK(!unknown_result.success);
    RIFT_CHECK(unknown_result.status ==
               GraphCompileStatus::invalid_resource_access);
}

RIFT_TEST(test_execution_graph_rejects_dependency_hazard_cycle) {
    ExecutionGraph graph;
    declare_resource(graph, 4U, 8U, ResourceMemoryModel::host_only);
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

RIFT_TEST(test_execution_graph_rejects_out_of_bounds_ranges_and_limits) {
    ExecutionGraph invalid;
    declare_resource(invalid, 5U, 64U);
    invalid.nodes.push_back(node(1U, {{5U, std::numeric_limits<std::uint64_t>::max(),
                                       2U, ResourceAccessMode::read,
                                       MemoryDomain::vulkan_device}}));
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

    GraphCompileLimits resource_limit;
    resource_limit.max_resources = 0U;
    const GraphCompileResult resource_limited =
        compile_execution_graph(invalid, resource_limit);
    RIFT_CHECK(!resource_limited.success);
    RIFT_CHECK(resource_limited.status ==
               GraphCompileStatus::resource_limit_exceeded);
}

RIFT_TEST(test_execution_graph_rejects_duplicate_resource_declarations) {
    ExecutionGraph graph;
    declare_resource(graph, 8U, 64U);
    declare_resource(graph, 8U, 128U);
    const GraphCompileResult result = compile_execution_graph(graph);
    RIFT_CHECK(!result.success);
    RIFT_CHECK(result.status == GraphCompileStatus::invalid_resource_access);
}

RIFT_TEST(test_execution_graph_bounds_alias_comparison_work) {
    ExecutionGraph graph;
    declare_resource(graph, 13U, 32U, ResourceMemoryModel::mirrored);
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
    std::uniform_int_distribution<unsigned int> domain_dist(1U, 2U);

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
        for (std::uint64_t id = 1U; id <= 5U; ++id) {
            declare_resource(graph, id, 128U, ResourceMemoryModel::mirrored);
        }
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

                        const bool has_write =
                            mode_writes(earlier.mode) || mode_writes(later.mode);
                        if (has_write && earlier.domain != later.domain) {
                            expected_reasons |= dependency_cross_domain_visibility;
                            // Every test resource uses mirrored backing.
                            expected_transfer = true;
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
