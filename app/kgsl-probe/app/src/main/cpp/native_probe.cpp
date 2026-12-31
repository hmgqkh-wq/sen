#include <jni.h>

#include <cstddef>
#include <cstdio>

#include "rift/platform/kgsl_probe.hpp"

namespace {

const char* json_bool(const bool value) noexcept {
    return value ? "true" : "false";
}

}  // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_org_a840forge_riftprobe_MainActivity_nativeProbeJson(
    JNIEnv* env, jobject /* thiz */) {
    const rift::platform::KgslProbeResult result =
        rift::platform::probe_kgsl_device("/dev/kgsl-3d0");
    const rift::platform::KgslDeviceInfo& info = result.device_info;

    char report[768]{};
    const int written = std::snprintf(
        report, sizeof(report),
        "{\"schema\":\"rift-kgsl-feasibility-v2\","
        "\"device_hint\":\"Adreno 840 / OnePlus 15\","
        "\"kgsl\":{"
            "\"node\":\"/dev/kgsl-3d0\","
            "\"status\":\"%s\","
            "\"errno\":%d,"
            "\"node_opened\":%s,"
            "\"device_info_available\":%s,"
            "\"device_id\":%u,"
            "\"chip_id\":\"0x%08x\","
            "\"gpu_id\":%u,"
            "\"mmu_enabled\":%u,"
            "\"gmem_gpu_baseaddr\":\"0x%llx\","
            "\"gmem_size_bytes\":%llu"
        "},"
        "\"probe\":\"open+IOCTL_KGSL_DEVICE_GETPROPERTY(KGSL_PROP_DEVICE_INFO)+close\","
        "\"gpu_commands_submitted\":false,"
        "\"gpu_memory_allocated\":false,"
        "\"vulkan_device_created\":false}",
        rift::platform::kgsl_status_name(result.status),
        result.system_error,
        json_bool(result.node_opened),
        json_bool(result.device_info_valid),
        static_cast<unsigned int>(info.device_id),
        static_cast<unsigned int>(info.chip_id),
        static_cast<unsigned int>(info.gpu_id),
        static_cast<unsigned int>(info.mmu_enabled),
        static_cast<unsigned long long>(info.gmem_gpu_baseaddr),
        static_cast<unsigned long long>(info.gmem_size_bytes));

    if (written < 0 || static_cast<std::size_t>(written) >= sizeof(report)) {
        return env->NewStringUTF(
            "{\"schema\":\"rift-kgsl-feasibility-v2\","
            "\"error\":\"report_format_failed\"}");
    }
    return env->NewStringUTF(report);
}
