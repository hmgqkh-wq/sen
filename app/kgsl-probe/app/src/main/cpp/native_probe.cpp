#include <jni.h>

#include <cstddef>
#include <cstdio>

#include "rift/platform/kgsl_probe.hpp"

extern "C" JNIEXPORT jstring JNICALL
Java_org_a840forge_riftprobe_MainActivity_nativeProbeJson(JNIEnv* env, jobject /* thiz */) {
    const rift::platform::KgslProbeResult result =
        rift::platform::probe_kgsl_device("/dev/kgsl-3d0");
    char report[512]{};
    const int written = std::snprintf(
        report, sizeof(report),
        "{\"schema\":\"rift-kgsl-feasibility-v1\","
        "\"device_hint\":\"Adreno 840 / OnePlus 15\","
        "\"kgsl\":{\"node\":\"/dev/kgsl-3d0\",\"status\":\"%s\",\"errno\":%d},"
        "\"probe\":\"open(O_RDWR|O_CLOEXEC)+close only\","
        "\"gpu_commands_submitted\":false,\"vulkan_device_created\":false}",
        rift::platform::kgsl_status_name(result.status), result.system_error);
    if (written < 0 || static_cast<std::size_t>(written) >= sizeof(report)) {
        return env->NewStringUTF("{\"schema\":\"rift-kgsl-feasibility-v1\",\"error\":\"report_format_failed\"}");
    }
    return env->NewStringUTF(report);
}
