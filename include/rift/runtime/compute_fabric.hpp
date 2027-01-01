#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace rift::runtime {

enum class AcceleratorKind : std::uint8_t {
    cpu = 1U, vulkan_gpu = 2U, qualcomm_hexagon_htp = 3U, other = 255U,
};
enum class WorkloadKind : std::uint8_t {
    graphics_rasterization = 1U, graphics_compute = 2U,
    tensor_inference = 3U, vision_inference = 4U, shader_compilation = 5U,
};
enum class MemoryDomain : std::uint8_t {
    host = 1U, vulkan_device = 2U, qnn_device = 3U, shared = 4U,
};
enum class ProgramKind : std::uint8_t {
    none = 0U, spirv_module = 1U, qnn_serialized_graph = 2U,
    rift_ir_package = 3U, backend_native_package = 255U,
};
enum Feature : std::uint32_t {
    feature_none = 0U, feature_exact_integer = 1U << 0U,
    feature_ieee_f32 = 1U << 1U, feature_fp16 = 1U << 2U,
    feature_int8 = 1U << 3U, feature_shared_buffer_import = 1U << 4U,
};
[[nodiscard]] constexpr std::uint32_t workload_bit(
    const WorkloadKind kind) noexcept {
    return std::uint32_t{1U} << (static_cast<std::uint32_t>(kind) - 1U);
}

struct WorkloadDescriptor final {
    WorkloadKind kind{WorkloadKind::graphics_compute};
    std::uint32_t required_features{feature_none};
    std::uint64_t input_bytes{0U};
    std::uint64_t output_bytes{0U};
    std::uint64_t deadline_ns{0U};
};
struct ResourceView final {
    std::uint64_t handle{0U}; // Opaque provider handle, never a GPU address.
    std::uint64_t offset_bytes{0U};
    std::uint64_t size_bytes{0U};
    MemoryDomain domain{MemoryDomain::host};
};
struct ProgramView final {
    ProgramKind kind{ProgramKind::none};
    std::span<const std::byte> bytes{};
};
struct ExecutionRequest final {
    WorkloadDescriptor workload{};
    ProgramView program{};
    std::span<const ResourceView> inputs{};
    std::span<const ResourceView> outputs{};
};
struct BackendCapabilities final {
    bool available{false};
    std::uint32_t workload_mask{0U};
    std::uint32_t feature_mask{feature_none};
    std::uint64_t max_input_bytes{0U};
    std::uint64_t max_output_bytes{0U};
};
struct BackendInfo final {
    std::string_view backend_id{};
    AcceleratorKind kind{AcceleratorKind::cpu};
    BackendCapabilities capabilities{};
};
struct CostEstimate final {
    bool valid{false};
    std::uint64_t launch_ns{0U};
    std::uint64_t transfer_ns{0U};
    std::uint64_t execution_ns{0U};
    std::uint64_t synchronization_ns{0U};
    std::uint32_t confidence_ppm{0U}; // 0..1,000,000.
};
enum class BackendStatus : std::uint8_t {
    success = 0U, unsupported = 1U, unavailable = 2U,
    invalid_request = 3U, out_of_memory = 4U,
    execution_failed = 5U, timeout = 6U,
};

class ComputeBackend {
public:
    virtual ~ComputeBackend() = default;
    [[nodiscard]] virtual BackendInfo info() const noexcept = 0;
    // Must include import/copy and synchronization costs for actual memory domains.
    [[nodiscard]] virtual CostEstimate estimate(
        const ExecutionRequest& request) const noexcept = 0;
    [[nodiscard]] virtual BackendStatus submit(
        const ExecutionRequest& request, std::uint64_t& ticket) noexcept = 0;
    [[nodiscard]] virtual BackendStatus wait(
        std::uint64_t ticket, std::uint64_t timeout_ns) noexcept = 0;
};

enum class DispatchStatus : std::uint8_t {
    submitted = 0U, invalid_request = 1U, no_compatible_backend = 2U,
    backend_submit_failed = 3U, backend_contract_violation = 4U,
};
struct BackendSelection final {
    ComputeBackend* backend{nullptr};
    CostEstimate cost{};
    std::uint64_t estimated_total_ns{0U};
    std::size_t backend_index{0U};
};
struct DispatchResult final {
    DispatchStatus status{DispatchStatus::no_compatible_backend};
    BackendStatus backend_status{BackendStatus::unsupported};
    BackendSelection selection{};
    std::uint64_t ticket{0U};
};

[[nodiscard]] bool is_well_formed(const ExecutionRequest& request) noexcept;
[[nodiscard]] std::optional<BackendSelection> select_backend(
    std::span<ComputeBackend* const> backends,
    const ExecutionRequest& request) noexcept;
// Single-shot: never retries after an ambiguous provider error because work
// may already have been accepted and a retry could duplicate side effects.
[[nodiscard]] DispatchResult submit_best(
    std::span<ComputeBackend* const> backends,
    const ExecutionRequest& request) noexcept;

}  // namespace rift::runtime
