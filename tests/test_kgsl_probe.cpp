#include "test_support.hpp"

#include "rift/platform/kgsl_probe.hpp"

#include <cerrno>

RIFT_TEST(test_kgsl_errno_classification) {
    using rift::platform::KgslProbeStatus;
    RIFT_CHECK(rift::platform::classify_kgsl_errno(EACCES) ==
               KgslProbeStatus::permission_denied);
    RIFT_CHECK(rift::platform::classify_kgsl_errno(EPERM) ==
               KgslProbeStatus::permission_denied);
    RIFT_CHECK(rift::platform::classify_kgsl_errno(ENOENT) ==
               KgslProbeStatus::not_found);
    RIFT_CHECK(rift::platform::classify_kgsl_errno(ENODEV) ==
               KgslProbeStatus::not_found);
    RIFT_CHECK(rift::platform::classify_kgsl_errno(EIO) ==
               KgslProbeStatus::io_error);
}

RIFT_TEST(test_kgsl_ioctl_errno_classification) {
    using rift::platform::KgslProbeStatus;
    RIFT_CHECK(rift::platform::classify_kgsl_ioctl_errno(ENOTTY) ==
               KgslProbeStatus::ioctl_unsupported);
    RIFT_CHECK(rift::platform::classify_kgsl_ioctl_errno(EINVAL) ==
               KgslProbeStatus::ioctl_unsupported);
    RIFT_CHECK(rift::platform::classify_kgsl_ioctl_errno(EOPNOTSUPP) ==
               KgslProbeStatus::ioctl_unsupported);
    RIFT_CHECK(rift::platform::classify_kgsl_ioctl_errno(EACCES) ==
               KgslProbeStatus::permission_denied);
    RIFT_CHECK(rift::platform::classify_kgsl_ioctl_errno(EIO) ==
               KgslProbeStatus::query_failed);
}

RIFT_TEST(test_host_probe_does_not_claim_android_access) {
#if !defined(__ANDROID__)
    const auto result = rift::platform::probe_kgsl_device();
    RIFT_CHECK(result.status ==
               rift::platform::KgslProbeStatus::unsupported_platform);
    RIFT_CHECK(!result.node_opened);
    RIFT_CHECK(!result.device_info_valid);
    RIFT_CHECK(!result.ucode_version_valid);
    RIFT_CHECK(!result.gpmu_version_valid);
    RIFT_CHECK(!result.uche_gmem_vaddr_valid);
    RIFT_CHECK(!result.highest_bank_bit_valid);
    RIFT_CHECK(!result.device_bitness_valid);
    RIFT_CHECK(!result.context_create_attempted);
    RIFT_CHECK(!result.context_created);
    RIFT_CHECK(!result.gpu_memory_allocation_attempted);
    RIFT_CHECK(!result.gpu_memory_allocated);
    RIFT_CHECK(result.context_flags == 0U);
#endif
}
