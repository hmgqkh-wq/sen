#include "test_support.hpp"
#include "rift/runtime/compute_fabric.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace {
using namespace rift::runtime;
class FakeBackend final : public ComputeBackend {
public:
    FakeBackend(BackendInfo info, CostEstimate cost,
                BackendStatus submit_status = BackendStatus::success,
                std::uint64_t ticket = 1U) noexcept
        : info_(info), cost_(cost), submit_status_(submit_status), ticket_(ticket) {}
    BackendInfo info() const noexcept override { return info_; }
    CostEstimate estimate(const ExecutionRequest&) const noexcept override { return cost_; }
    BackendStatus submit(const ExecutionRequest&, std::uint64_t& ticket) noexcept override {
        ++submissions_; ticket = ticket_; return submit_status_;
    }
    BackendStatus wait(std::uint64_t ticket, std::uint64_t) noexcept override {
        return ticket == ticket_ ? BackendStatus::success : BackendStatus::invalid_request;
    }
    std::uint32_t submissions() const noexcept { return submissions_; }
private:
    BackendInfo info_;
    CostEstimate cost_;
    BackendStatus submit_status_;
    std::uint64_t ticket_;
    std::uint32_t submissions_{0U};
};
BackendInfo info(std::string_view id, AcceleratorKind kind, std::uint32_t workloads,
                 std::uint32_t features = feature_none) noexcept {
    BackendCapabilities c;
    c.available = true; c.workload_mask = workloads; c.feature_mask = features;
    c.max_input_bytes = 1U << 20U; c.max_output_bytes = 1U << 20U;
    return {id, kind, c};
}
ExecutionRequest request() noexcept {
    static constexpr std::array<std::byte, 4U> graph{
        std::byte{0x52}, std::byte{0x49}, std::byte{0x46}, std::byte{0x54}};
    static constexpr std::array<ResourceView, 1U> in{{
        {1U, 0U, 64U, MemoryDomain::host}}};
    static constexpr std::array<ResourceView, 1U> out{{
        {2U, 0U, 16U, MemoryDomain::host}}};
    ExecutionRequest r;
    r.workload = {WorkloadKind::tensor_inference, feature_int8, 64U, 16U, 0U};
    r.program = {ProgramKind::qnn_serialized_graph, graph};
    r.inputs = in; r.outputs = out;
    return r;
}
}

RIFT_TEST(test_compute_fabric_routes_tensor_work_to_npu) {
    const auto mask = workload_bit(WorkloadKind::tensor_inference);
    FakeBackend gpu(info("adreno-vulkan", AcceleratorKind::vulkan_gpu, mask, feature_int8),
                    {true, 100U, 500U, 400U, 100U, 900'000U});
    FakeBackend npu(info("qnn-hexagon-htp", AcceleratorKind::qualcomm_hexagon_htp,
                         mask, feature_int8),
                    {true, 200U, 50U, 100U, 50U, 950'000U});
    std::array<ComputeBackend*, 2U> list{&gpu, &npu};
    const auto picked = select_backend(list, request());
    RIFT_CHECK(picked.has_value());
    RIFT_CHECK(picked->backend == &npu);
    RIFT_CHECK(picked->estimated_total_ns == 400U);
}
RIFT_TEST(test_compute_fabric_counts_transfer_and_deadline) {
    const auto mask = workload_bit(WorkloadKind::tensor_inference);
    FakeBackend npu(info("qnn", AcceleratorKind::qualcomm_hexagon_htp, mask, feature_int8),
                    {true, 80U, 900U, 100U, 50U, 1'000'000U});
    std::array<ComputeBackend*, 1U> list{&npu};
    auto r = request(); r.workload.deadline_ns = 500U;
    RIFT_CHECK(!select_backend(list, r).has_value());
}
RIFT_TEST(test_compute_fabric_never_routes_rasterization_to_npu) {
    const auto mask = workload_bit(WorkloadKind::tensor_inference);
    FakeBackend npu(info("qnn", AcceleratorKind::qualcomm_hexagon_htp, mask, feature_int8),
                    {true, 1U, 1U, 1U, 1U, 1'000'000U});
    std::array<ComputeBackend*, 1U> list{&npu};
    auto r = request(); r.workload.kind = WorkloadKind::graphics_rasterization;
    RIFT_CHECK(!select_backend(list, r).has_value());
}
RIFT_TEST(test_compute_fabric_rejects_bad_resource_and_does_not_submit) {
    const auto mask = workload_bit(WorkloadKind::tensor_inference);
    FakeBackend npu(info("qnn", AcceleratorKind::qualcomm_hexagon_htp, mask, feature_int8),
                    {true, 1U, 1U, 1U, 1U, 1'000'000U});
    std::array<ComputeBackend*, 1U> list{&npu};
    auto r = request();
    std::array<ResourceView, 1U> bad{{{0U, 0U, 64U, MemoryDomain::host}}};
    r.inputs = bad;
    RIFT_CHECK(!is_well_formed(r));
    RIFT_CHECK(!select_backend(list, r).has_value());
    RIFT_CHECK(npu.submissions() == 0U);
}
RIFT_TEST(test_compute_fabric_does_not_retry_ambiguous_submit_failure) {
    const auto mask = workload_bit(WorkloadKind::tensor_inference);
    FakeBackend npu(info("qnn", AcceleratorKind::qualcomm_hexagon_htp, mask, feature_int8),
                    {true, 1U, 1U, 1U, 1U, 1'000'000U},
                    BackendStatus::execution_failed);
    FakeBackend gpu(info("vulkan", AcceleratorKind::vulkan_gpu, mask, feature_int8),
                    {true, 5U, 5U, 5U, 5U, 1'000'000U});
    std::array<ComputeBackend*, 2U> list{&npu, &gpu};
    const auto result = submit_best(list, request());
    RIFT_CHECK(result.status == DispatchStatus::backend_submit_failed);
    RIFT_CHECK(npu.submissions() == 1U);
    RIFT_CHECK(gpu.submissions() == 0U);
}
RIFT_TEST(test_compute_fabric_rejects_ticketless_success) {
    const auto mask = workload_bit(WorkloadKind::tensor_inference);
    FakeBackend npu(info("qnn", AcceleratorKind::qualcomm_hexagon_htp, mask, feature_int8),
                    {true, 1U, 1U, 1U, 1U, 1'000'000U},
                    BackendStatus::success, 0U);
    std::array<ComputeBackend*, 1U> list{&npu};
    const auto result = submit_best(list, request());
    RIFT_CHECK(result.status == DispatchStatus::backend_contract_violation);
}
