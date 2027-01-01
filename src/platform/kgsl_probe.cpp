#include "rift/platform/kgsl_probe.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <string>

#if defined(__ANDROID__)
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace rift::platform {

KgslProbeStatus classify_kgsl_errno(const int error) noexcept {
    if (error == EACCES || error == EPERM) {
        return KgslProbeStatus::permission_denied;
    }
    if (error == ENOENT || error == ENODEV) {
        return KgslProbeStatus::not_found;
    }
    return KgslProbeStatus::io_error;
}

KgslProbeStatus classify_kgsl_ioctl_errno(const int error) noexcept {
    if (error == ENOTTY || error == EINVAL || error == EOPNOTSUPP ||
        error == ENOSYS) {
        return KgslProbeStatus::ioctl_unsupported;
    }
    if (error == EACCES || error == EPERM) {
        return KgslProbeStatus::permission_denied;
    }
    return KgslProbeStatus::query_failed;
}

const char* kgsl_status_name(const KgslProbeStatus status) noexcept {
    switch (status) {
        case KgslProbeStatus::accessible:
            return "accessible";
        case KgslProbeStatus::device_info_available:
            return "device_info_available";
        case KgslProbeStatus::permission_denied:
            return "permission_denied";
        case KgslProbeStatus::not_found:
            return "not_found";
        case KgslProbeStatus::ioctl_unsupported:
            return "ioctl_unsupported";
        case KgslProbeStatus::query_failed:
            return "query_failed";
        case KgslProbeStatus::io_error:
            return "io_error";
        case KgslProbeStatus::unsupported_platform:
            return "unsupported_platform";
    }
    return "unknown";
}

KgslProbeResult probe_kgsl_device(const std::string_view path) {
#if defined(__ANDROID__)
    // arm64-v8a ABI mirrors the matching Linux KGSL UAPI structures.
    struct KgslDeviceGetProperty final {
        std::uint32_t type;
        void* value;
        std::size_t sizebytes;
    };

    struct KgslDeviceInfoAbi final {
        std::uint32_t device_id;
        std::uint32_t chip_id;
        std::uint32_t mmu_enabled;
        unsigned long gmem_gpubaseaddr;
        std::uint32_t gpu_id;
        std::size_t gmem_sizebytes;
    };

    struct KgslVersionAbi final {
        std::uint32_t driver_major;
        std::uint32_t driver_minor;
        std::uint32_t device_major;
        std::uint32_t device_minor;
    };

    struct KgslUcodeVersionAbi final {
        std::uint32_t pfp;
        std::uint32_t pm4;
    };

    struct KgslGpmuVersionAbi final {
        std::uint32_t major;
        std::uint32_t minor;
        std::uint32_t features;
    };

    struct KgslDrawContextCreate final {
        std::uint32_t flags;
        std::uint32_t drawctxt_id;
    };

    struct KgslDrawContextDestroy final {
        std::uint32_t drawctxt_id;
    };

    struct KgslGpuMemAllocId final {
        std::uint32_t id;
        std::uint32_t flags;
        std::size_t size;
        std::size_t mmapsize;
        unsigned long gpuaddr;
        unsigned long reserved[2];
    };

    struct KgslGpuMemFreeId final {
        std::uint32_t id;
        std::uint32_t reserved;
    };

    static_assert(sizeof(void*) == 8U);
    static_assert(sizeof(std::size_t) == 8U);
    static_assert(sizeof(KgslDeviceGetProperty) == 24U);
    static_assert(offsetof(KgslDeviceGetProperty, value) == 8U);
    static_assert(sizeof(KgslDeviceInfoAbi) == 40U);
    static_assert(offsetof(KgslDeviceInfoAbi, gmem_gpubaseaddr) == 16U);
    static_assert(offsetof(KgslDeviceInfoAbi, gpu_id) == 24U);
    static_assert(offsetof(KgslDeviceInfoAbi, gmem_sizebytes) == 32U);
    static_assert(sizeof(KgslVersionAbi) == 16U);
    static_assert(sizeof(KgslUcodeVersionAbi) == 8U);
    static_assert(sizeof(KgslGpmuVersionAbi) == 12U);
    static_assert(sizeof(KgslDrawContextCreate) == 8U);
    static_assert(sizeof(KgslDrawContextDestroy) == 4U);
    static_assert(sizeof(KgslGpuMemAllocId) == 48U);
    static_assert(offsetof(KgslGpuMemAllocId, size) == 8U);
    static_assert(offsetof(KgslGpuMemAllocId, gpuaddr) == 24U);
    static_assert(sizeof(KgslGpuMemFreeId) == 8U);

    constexpr std::uint32_t kKgslPropertyDeviceInfo = 0x1U;
    constexpr std::uint32_t kKgslPropertyVersion = 0x8U;
    constexpr std::uint32_t kKgslPropertyUcheGmemVaddr = 0x13U;
    constexpr std::uint32_t kKgslPropertyUcodeVersion = 0x15U;
    constexpr std::uint32_t kKgslPropertyGpmuVersion = 0x16U;
    constexpr std::uint32_t kKgslPropertyHighestBankBit = 0x17U;
    constexpr std::uint32_t kKgslPropertyDeviceBitness = 0x18U;
    constexpr std::uint32_t kKgslContextTypeVk = 5U;
    constexpr std::uint32_t kKgslContextTypeShift = 20U;
    constexpr std::uint32_t kKgslContextNoGmemAlloc = 0x00000002U;
    constexpr std::uint32_t kKgslContextPreamble = 0x00000010U;
    constexpr std::size_t kProbeAllocationSize = 4096U;

    constexpr unsigned long kKgslIoctlDeviceGetProperty =
        static_cast<unsigned long>(_IOWR(0x09, 0x02, KgslDeviceGetProperty));
    constexpr unsigned long kKgslIoctlDrawContextCreate =
        static_cast<unsigned long>(_IOWR(0x09, 0x13, KgslDrawContextCreate));
    constexpr unsigned long kKgslIoctlDrawContextDestroy =
        static_cast<unsigned long>(_IOW(0x09, 0x14, KgslDrawContextDestroy));
    constexpr unsigned long kKgslIoctlGpuMemAllocId =
        static_cast<unsigned long>(_IOWR(0x09, 0x34, KgslGpuMemAllocId));
    constexpr unsigned long kKgslIoctlGpuMemFreeId =
        static_cast<unsigned long>(_IOWR(0x09, 0x35, KgslGpuMemFreeId));

    const std::string owned_path(path);
    const int descriptor = ::open(owned_path.c_str(), O_RDWR | O_CLOEXEC);
    if (descriptor < 0) {
        const int error = errno;
        return {classify_kgsl_errno(error), error, false, false, {}};
    }

    KgslProbeResult result;
    result.node_opened = true;

    KgslDeviceInfoAbi device_info{};
    KgslDeviceGetProperty device_property{
        kKgslPropertyDeviceInfo, &device_info, sizeof(device_info)};
    const int device_info_result =
        ::ioctl(descriptor, kKgslIoctlDeviceGetProperty, &device_property);
    if (device_info_result < 0) {
        const int error = errno;
        result.status = classify_kgsl_ioctl_errno(error);
        result.system_error = error;
        (void)::close(descriptor);
        return result;
    }

    result.status = KgslProbeStatus::device_info_available;
    result.device_info_valid = true;
    result.device_info = {
        device_info.device_id,
        device_info.chip_id,
        device_info.mmu_enabled,
        device_info.gpu_id,
        static_cast<std::uint64_t>(device_info.gmem_gpubaseaddr),
        static_cast<std::uint64_t>(device_info.gmem_sizebytes)};

    // Version query is read-only and optional; older kernel branches may
    // reject the property even when DEVICE_INFO is available.
    result.version_query_attempted = true;
    KgslVersionAbi version{};
    KgslDeviceGetProperty version_property{
        kKgslPropertyVersion, &version, sizeof(version)};
    if (::ioctl(descriptor, kKgslIoctlDeviceGetProperty, &version_property) == 0) {
        result.version_valid = true;
        result.version = {
            version.driver_major,
            version.driver_minor,
            version.device_major,
            version.device_minor};
    }

    const auto query_optional_property = [&descriptor,
                                          kKgslIoctlDeviceGetProperty](
        const std::uint32_t type, void* value,
        const std::size_t size_bytes) noexcept {
        KgslDeviceGetProperty property{type, value, size_bytes};
        if (::ioctl(descriptor, kKgslIoctlDeviceGetProperty, &property) == 0) {
            return 0;
        }
        return errno;
    };

    // These read-only properties expose the command-processor firmware and
    // memory-addressing configuration needed to select an Adreno backend.
    result.uche_gmem_vaddr_query_attempted = true;
    result.uche_gmem_vaddr_error = query_optional_property(
        kKgslPropertyUcheGmemVaddr,
        &result.uche_gmem_vaddr,
        sizeof(result.uche_gmem_vaddr));
    result.uche_gmem_vaddr_valid =
        result.uche_gmem_vaddr_error == 0;

    result.ucode_version_query_attempted = true;
    KgslUcodeVersionAbi ucode{};
    result.ucode_version_error = query_optional_property(
        kKgslPropertyUcodeVersion, &ucode, sizeof(ucode));
    result.ucode_version_valid = result.ucode_version_error == 0;
    if (result.ucode_version_valid) {
        result.ucode_version = {ucode.pfp, ucode.pm4};
    }

    result.gpmu_version_query_attempted = true;
    KgslGpmuVersionAbi gpmu{};
    result.gpmu_version_error = query_optional_property(
        kKgslPropertyGpmuVersion, &gpmu, sizeof(gpmu));
    result.gpmu_version_valid = result.gpmu_version_error == 0;
    if (result.gpmu_version_valid) {
        result.gpmu_version = {gpmu.major, gpmu.minor, gpmu.features};
    }

    result.highest_bank_bit_query_attempted = true;
    result.highest_bank_bit_error = query_optional_property(
        kKgslPropertyHighestBankBit,
        &result.highest_bank_bit,
        sizeof(result.highest_bank_bit));
    result.highest_bank_bit_valid =
        result.highest_bank_bit_error == 0;

    result.device_bitness_query_attempted = true;
    result.device_bitness_error = query_optional_property(
        kKgslPropertyDeviceBitness,
        &result.device_bitness,
        sizeof(result.device_bitness));
    result.device_bitness_valid = result.device_bitness_error == 0;

    // Create one empty KGSL context typed as Vulkan, then destroy it
    // immediately. No command buffer is submitted to this context.
    result.context_create_attempted = true;
    // Recent Adreno kernels require PREAMBLE and NO_GMEM_ALLOC for an empty
    // context; retain the explicit Vulkan context type for this feasibility test.
    result.context_flags =
        (kKgslContextTypeVk << kKgslContextTypeShift) |
        kKgslContextPreamble | kKgslContextNoGmemAlloc;
    KgslDrawContextCreate context{result.context_flags, 0U};
    if (::ioctl(descriptor, kKgslIoctlDrawContextCreate, &context) == 0) {
        result.context_created = true;
        result.context_id = context.drawctxt_id;

        KgslDrawContextDestroy destroy_context{context.drawctxt_id};
        if (::ioctl(descriptor, kKgslIoctlDrawContextDestroy,
                    &destroy_context) == 0) {
            result.context_destroyed = true;
        } else {
            result.context_destroy_error = errno;
        }
    } else {
        result.context_create_error = errno;
    }

    // Allocate a single 4 KiB GPU buffer, capture the returned metadata, and
    // free it by allocation ID. No mmap, CPU writes, or GPU submissions occur.
    result.gpu_memory_allocation_attempted = true;
    KgslGpuMemAllocId allocation{};
    allocation.size = kProbeAllocationSize;
    if (::ioctl(descriptor, kKgslIoctlGpuMemAllocId, &allocation) == 0) {
        result.gpu_memory_allocated = true;
        result.gpu_memory_id = allocation.id;
        result.gpu_memory_flags = allocation.flags;
        result.gpu_memory_size_bytes =
            static_cast<std::uint64_t>(allocation.size);
        result.gpu_memory_mmap_size_bytes =
            static_cast<std::uint64_t>(allocation.mmapsize);
        result.gpu_memory_address =
            static_cast<std::uint64_t>(allocation.gpuaddr);

        KgslGpuMemFreeId free_allocation{allocation.id, 0U};
        if (::ioctl(descriptor, kKgslIoctlGpuMemFreeId,
                    &free_allocation) == 0) {
            result.gpu_memory_freed = true;
        } else {
            result.gpu_memory_free_error = errno;
        }
    } else {
        result.gpu_memory_alloc_error = errno;
    }

    (void)::close(descriptor);
    return result;
#else
    (void)path;
    return {KgslProbeStatus::unsupported_platform, 0, false, false, {}};
#endif
}

}  // namespace rift::platform
