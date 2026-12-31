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

struct KgslDriverVersion final {
    std::uint32_t driver_major{0U};
    std::uint32_t driver_minor{0U};
    std::uint32_t device_major{0U};
    std::uint32_t device_minor{0U};
};

struct KgslProbeResult final {
    KgslProbeStatus status{KgslProbeStatus::unsupported_platform};
    int system_error{0};
    bool node_opened{false};
    bool device_info_valid{false};
    KgslDeviceInfo device_info{};

    bool version_query_attempted{false};
    bool version_valid{false};
    KgslDriverVersion version{};

    bool context_create_attempted{false};
    bool context_created{false};
    bool context_destroyed{false};
    int context_create_error{0};
    int context_destroy_error{0};
    std::uint32_t context_id{0U};
    std::uint32_t context_flags{0U};

    bool gpu_memory_allocation_attempted{false};
    bool gpu_memory_allocated{false};
    bool gpu_memory_freed{false};
    int gpu_memory_alloc_error{0};
    int gpu_memory_free_error{0};
    std::uint32_t gpu_memory_id{0U};
    std::uint32_t gpu_memory_flags{0U};
    std::uint64_t gpu_memory_size_bytes{0U};
    std::uint64_t gpu_memory_mmap_size_bytes{0U};
    std::uint64_t gpu_memory_address{0U};
};

[[nodiscard]] KgslProbeStatus classify_kgsl_errno(int error) noexcept;
[[nodiscard]] KgslProbeStatus classify_kgsl_ioctl_errno(int error) noexcept;
[[nodiscard]] const char* kgsl_status_name(KgslProbeStatus status) noexcept;

// Android implementation reads device properties, then performs a bounded
// resource-lifecycle probe: create/destroy one empty Vulkan-typed KGSL context
// and allocate/free a 4 KiB GPU-memory object. It never submits GPU commands,
// maps or writes the allocation, or creates a Vulkan instance/device.
[[nodiscard]] KgslProbeResult probe_kgsl_device(
    std::string_view path = "/dev/kgsl-3d0");

}  // namespace rift::platform
