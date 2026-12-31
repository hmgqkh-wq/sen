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
    const rift::platform::KgslDriverVersion& version = result.version;

    char report[2048]{};
    const int written = std::snprintf(
        report, sizeof(report),
        "{\"schema\":\"rift-kgsl-feasibility-v3\","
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
            "\"gmem_size_bytes\":%llu,"
            "\"version_query_attempted\":%s,"
            "\"version_valid\":%s,"
            "\"driver_version\":\"%u.%u\","
            "\"device_version\":\"%u.%u\""
        "},"
        "\"kgsl_context\":{"
            "\"type\":\"Vulkan\","
            "\"create_attempted\":%s,"
            "\"created\":%s,"
            "\"destroyed\":%s,"
            "\"context_id\":%u,"
            "\"create_errno\":%d,"
            "\"destroy_errno\":%d,"
            "\"context_flags\":%u,"
            "\"lifecycle_complete\":%s"
        "},"
        "\"gpu_memory\":{"
            "\"allocation_attempted\":%s,"
            "\"allocated\":%s,"
            "\"freed\":%s,"
            "\"requested_bytes\":4096,"
            "\"actual_bytes\":%llu,"
            "\"mmap_size_bytes\":%llu,"
            "\"gpu_address\":\"0x%llx\","
            "\"allocation_id\":%u,"
            "\"flags\":%u,"
            "\"alloc_errno\":%d,"
            "\"free_errno\":%d,"
            "\"lifecycle_complete\":%s"
        "},"
        "\"gpu_commands_submitted\":false,"
        "\"gpu_memory_mapped_or_written\":false,"
        "\"vulkan_instance_created\":false,"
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
        static_cast<unsigned long long>(info.gmem_size_bytes),
        json_bool(result.version_query_attempted),
        json_bool(result.version_valid),
        static_cast<unsigned int>(version.driver_major),
        static_cast<unsigned int>(version.driver_minor),
        static_cast<unsigned int>(version.device_major),
        static_cast<unsigned int>(version.device_minor),
        json_bool(result.context_create_attempted),
        json_bool(result.context_created),
        json_bool(result.context_destroyed),
        static_cast<unsigned int>(result.context_id),
        result.context_create_error,
        result.context_destroy_error,
        static_cast<unsigned int>(result.context_flags),
        json_bool(result.context_created && result.context_destroyed),
        json_bool(result.gpu_memory_allocation_attempted),
        json_bool(result.gpu_memory_allocated),
        json_bool(result.gpu_memory_freed),
        static_cast<unsigned long long>(result.gpu_memory_size_bytes),
        static_cast<unsigned long long>(result.gpu_memory_mmap_size_bytes),
        static_cast<unsigned long long>(result.gpu_memory_address),
        static_cast<unsigned int>(result.gpu_memory_id),
        static_cast<unsigned int>(result.gpu_memory_flags),
        result.gpu_memory_alloc_error,
        result.gpu_memory_free_error,
        json_bool(result.gpu_memory_allocated && result.gpu_memory_freed));

    if (written < 0 || static_cast<std::size_t>(written) >= sizeof(report)) {
        return env->NewStringUTF(
            "{\"schema\":\"rift-kgsl-feasibility-v3\","
            "\"error\":\"report_format_failed\"}");
    }
    return env->NewStringUTF(report);
}
