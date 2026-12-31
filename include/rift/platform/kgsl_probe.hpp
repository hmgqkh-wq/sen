#pragma once

#include <cstdint>
#include <string_view>

namespace rift::platform {

enum class KgslProbeStatus {
    accessible,
    device_info_available,
    permission_denied,
    not_found,
    ioctl_unsupported,
    query_failed,
    io_error,
    unsupported_platform,
};

struct KgslDeviceInfo final {
    std::uint32_t device_id{0U};
    std::uint32_t chip_id{0U};
    std::uint32_t mmu_enabled{0U};
    std::uint32_t gpu_id{0U};
    std::uint64_t gmem_gpu_baseaddr{0U};
    std::uint64_t gmem_size_bytes{0U};
};

struct KgslProbeResult final {
    KgslProbeStatus status{KgslProbeStatus::unsupported_platform};
    int system_error{0};
    bool node_opened{false};
    bool device_info_valid{false};
    KgslDeviceInfo device_info{};
};

[[nodiscard]] KgslProbeStatus classify_kgsl_errno(int error) noexcept;
[[nodiscard]] KgslProbeStatus classify_kgsl_ioctl_errno(int error) noexcept;
[[nodiscard]] const char* kgsl_status_name(KgslProbeStatus status) noexcept;
// Android implementation performs only a read-only KGSL device-info query.
// It does not create a GPU context, allocate GPU memory, or submit commands.
[[nodiscard]] KgslProbeResult probe_kgsl_device(
    std::string_view path = "/dev/kgsl-3d0");

}  // namespace rift::platform
