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
    // The NDK target is arm64-v8a. These definitions mirror the stable KGSL
    // UAPI layout for KGSL_PROP_DEVICE_INFO and GETPROPERTY.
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

    static_assert(sizeof(void*) == 8U);
    static_assert(sizeof(std::size_t) == 8U);
    static_assert(sizeof(KgslDeviceGetProperty) == 24U);
    static_assert(offsetof(KgslDeviceGetProperty, value) == 8U);
    static_assert(sizeof(KgslDeviceInfoAbi) == 40U);
    static_assert(offsetof(KgslDeviceInfoAbi, gmem_gpubaseaddr) == 16U);
    static_assert(offsetof(KgslDeviceInfoAbi, gpu_id) == 24U);
    static_assert(offsetof(KgslDeviceInfoAbi, gmem_sizebytes) == 32U);

    constexpr std::uint32_t kKgslPropertyDeviceInfo = 0x1U;
    constexpr unsigned long kKgslIoctlDeviceGetProperty =
        static_cast<unsigned long>(
            _IOWR(0x09, 0x02, KgslDeviceGetProperty));

    const std::string owned_path(path);
    const int descriptor = ::open(owned_path.c_str(), O_RDWR | O_CLOEXEC);
    if (descriptor < 0) {
        const int error = errno;
        return {classify_kgsl_errno(error), error, false, false, {}};
    }

    KgslDeviceInfoAbi device_info{};
    KgslDeviceGetProperty property{
        kKgslPropertyDeviceInfo, &device_info, sizeof(device_info)};
    const int ioctl_result =
        ::ioctl(descriptor, kKgslIoctlDeviceGetProperty, &property);
    const int ioctl_error = ioctl_result < 0 ? errno : 0;
    (void)::close(descriptor);

    if (ioctl_result < 0) {
        const KgslProbeStatus status =
            classify_kgsl_ioctl_errno(ioctl_error);
        return {status, ioctl_error, true, false, {}};
    }

    const KgslDeviceInfo result_info{
        device_info.device_id,
        device_info.chip_id,
        device_info.mmu_enabled,
        device_info.gpu_id,
        static_cast<std::uint64_t>(device_info.gmem_gpubaseaddr),
        static_cast<std::uint64_t>(device_info.gmem_sizebytes)};

    return {
        KgslProbeStatus::device_info_available,
        0,
        true,
        true,
        result_info};
#else
    (void)path;
    return {KgslProbeStatus::unsupported_platform, 0, false, false, {}};
#endif
}

}  // namespace rift::platform
