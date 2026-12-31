#pragma once

#include <string_view>

namespace rift::platform {

enum class KgslProbeStatus {
    accessible,
    permission_denied,
    not_found,
    io_error,
    unsupported_platform,
};

struct KgslProbeResult final {
    KgslProbeStatus status{KgslProbeStatus::unsupported_platform};
    int system_error{0};
};

[[nodiscard]] KgslProbeStatus classify_kgsl_errno(int error) noexcept;
[[nodiscard]] const char* kgsl_status_name(KgslProbeStatus status) noexcept;
[[nodiscard]] KgslProbeResult probe_kgsl_device(
    std::string_view path = "/dev/kgsl-3d0");

}  // namespace rift::platform
