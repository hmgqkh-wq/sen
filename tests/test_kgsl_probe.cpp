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

RIFT_TEST(test_host_probe_does_not_claim_android_access) {
#if !defined(__ANDROID__)
    const auto result = rift::platform::probe_kgsl_device();
    RIFT_CHECK(result.status ==
               rift::platform::KgslProbeStatus::unsupported_platform);
#endif
}
