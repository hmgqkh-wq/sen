#include <iostream>

#include "rift/platform/kgsl_probe.hpp"

int main() {
    const rift::platform::KgslProbeResult result =
        rift::platform::probe_kgsl_device();
    std::cout << "{\"schema\":\"rift-host-inspect-v1\","
              << "\"kgsl_status\":\""
              << rift::platform::kgsl_status_name(result.status) << "\","
              << "\"errno\":" << result.system_error << "}\n";
    return 0;
}
