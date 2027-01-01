#include "rift/runtime/compute_fabric.hpp"

#include <limits>

namespace rift::runtime {
namespace {
[[nodiscard]] bool valid_workload(WorkloadKind kind) noexcept {
    switch (kind) {
        case WorkloadKind::graphics_rasterization:
        case WorkloadKind::graphics_compute:
        case WorkloadKind::tensor_inference:
        case WorkloadKind::vision_inference:
        case WorkloadKind::shader_compilation: return true;
    }
    return false;
}
[[nodiscard]] bool valid_memory_domain(MemoryDomain domain) noexcept {
    switch (domain) {
        case MemoryDomain::host:
        case MemoryDomain::vulkan_device:
        case MemoryDomain::qnn_device:
        case MemoryDomain::shared: return true;
    }
    return false;
}
[[nodiscard]] bool valid_program_kind(ProgramKind kind) noexcept {
    switch (kind) {
        case ProgramKind::none:
        case ProgramKind::spirv_module:
        case ProgramKind::qnn_serialized_graph:
        case ProgramKind::rift_ir_package:
        case ProgramKind::backend_native_package: return true;
    }
    return false;
}
[[nodiscard]] bool sum_bytes(std::span<const ResourceView> resources,
                             std::uint64_t& total) noexcept {
    total = 0U;
    for (const ResourceView& r : resources) {
        if (r.handle == 0U || r.size_bytes == 0U ||
            !valid_memory_domain(r.domain) ||
            r.offset_bytes > std::numeric_limits<std::uint64_t>::max() - r.size_bytes ||
            total > std::numeric_limits<std::uint64_t>::max() - r.size_bytes) return false;
        total += r.size_bytes;
    }
    return true;
}
[[nodiscard]] std::uint64_t add_sat(std::uint64_t a, std::uint64_t b) noexcept {
    return a > std::numeric_limits<std::uint64_t>::max() - b
        ? std::numeric_limits<std::uint64_t>::max() : a + b;
}
[[nodiscard]] std::uint64_t total_cost(const CostEstimate& c) noexcept {
    return add_sat(add_sat(add_sat(c.launch_ns, c.transfer_ns),
                           c.execution_ns), c.synchronization_ns);
}
[[nodiscard]] bool supports(const BackendInfo& b,
                            const WorkloadDescriptor& w) noexcept {
    const auto& c = b.capabilities;
    return c.available && !b.backend_id.empty() &&
        (c.workload_mask & workload_bit(w.kind)) != 0U &&
        (w.required_features & ~c.feature_mask) == 0U &&
        w.input_bytes <= c.max_input_bytes &&
        w.output_bytes <= c.max_output_bytes;
}
} // namespace

bool is_well_formed(const ExecutionRequest& r) noexcept {
    if (!valid_workload(r.workload.kind) || !valid_program_kind(r.program.kind))
        return false;
    if ((r.program.kind == ProgramKind::none) != r.program.bytes.empty())
        return false;
    if (r.program.kind == ProgramKind::qnn_serialized_graph &&
        r.workload.kind != WorkloadKind::tensor_inference &&
        r.workload.kind != WorkloadKind::vision_inference) return false;
    std::uint64_t in = 0U, out = 0U;
    return sum_bytes(r.inputs, in) && sum_bytes(r.outputs, out) &&
           in == r.workload.input_bytes && out == r.workload.output_bytes;
}

std::optional<BackendSelection> select_backend(
    std::span<ComputeBackend* const> backends,
    const ExecutionRequest& request) noexcept {
    if (!is_well_formed(request)) return std::nullopt;
    std::optional<BackendSelection> best;
    for (std::size_t i = 0U; i < backends.size(); ++i) {
        ComputeBackend* backend = backends[i];
        if (backend == nullptr) continue;
        const BackendInfo info = backend->info();
        if (!supports(info, request.workload)) continue;
        const CostEstimate cost = backend->estimate(request);
        if (!cost.valid || cost.confidence_ppm > 1'000'000U) continue;
        const std::uint64_t total = total_cost(cost);
        if (request.workload.deadline_ns != 0U &&
            total > request.workload.deadline_ns) continue;
        if (!best.has_value() || total < best->estimated_total_ns)
            best = BackendSelection{backend, cost, total, i};
    }
    return best;
}

DispatchResult submit_best(std::span<ComputeBackend* const> backends,
                           const ExecutionRequest& request) noexcept {
    if (!is_well_formed(request))
        return {DispatchStatus::invalid_request, BackendStatus::invalid_request, {}, 0U};
    const auto selected = select_backend(backends, request);
    if (!selected.has_value() || selected->backend == nullptr)
        return {DispatchStatus::no_compatible_backend, BackendStatus::unsupported, {}, 0U};
    std::uint64_t ticket = 0U;
    const BackendStatus status = selected->backend->submit(request, ticket);
    if (status != BackendStatus::success)
        return {DispatchStatus::backend_submit_failed, status, *selected, 0U};
    if (ticket == 0U)
        return {DispatchStatus::backend_contract_violation, BackendStatus::success,
                *selected, 0U};
    return {DispatchStatus::submitted, BackendStatus::success, *selected, ticket};
}
} // namespace rift::runtime
