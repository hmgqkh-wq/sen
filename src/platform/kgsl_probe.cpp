#include "rift/platform/kgsl_probe.hpp"

#include <cerrno>
#include <string>

#if defined(__ANDROID__)
#include <fcntl.h>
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

const char* kgsl_status_name(const KgslProbeStatus status) noexcept {
    switch (status) {
        case KgslProbeStatus::accessible:
            return "accessible";
        case KgslProbeStatus::permission_denied:
            return "permission_denied";
        case KgslProbeStatus::not_found:
            return "not_found";
        case KgslProbeStatus::io_error:
            return "io_error";
        case KgslProbeStatus::unsupported_platform:
            return "unsupported_platform";
    }
    return "unknown";
}

KgslProbeResult probe_kgsl_device(const std::string_view path) {
#if defined(__ANDROID__)
    const std::string owned_path(path);
    const int descriptor = ::open(owned_path.c_str(), O_RDWR | O_CLOEXEC);
    if (descriptor < 0) {
        const int error = errno;
        return {classify_kgsl_errno(error), error};
    }
    (void)::close(descriptor);
    return {KgslProbeStatus::accessible, 0};
#else
    (void)path;
    return {KgslProbeStatus::unsupported_platform, 0};
#endif
}

}  // namespace rift::platform
