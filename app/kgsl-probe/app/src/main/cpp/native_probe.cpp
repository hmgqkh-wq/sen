#include <jni.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <array>
#include <string>
#include <string_view>
#include <sys/utsname.h>

#include "rift/platform/kgsl_probe.hpp"
#include "rift/platform/kgsl_memory.hpp"
#include "rift/platform/kgsl_context.hpp"
#include "rift/platform/adreno_pm4.hpp"

namespace {

constexpr std::uint32_t kAdreno840ChipId = 0x44050A31U;

const char* json_bool(const bool value) noexcept {
    return value ? "true" : "false";
}

std::string json_escape(const std::string_view value) {
    std::string escaped;
    escaped.reserve(value.size());
    for (const unsigned char ch : value) {
        switch (ch) {
            case '"': escaped += "\\\""; break;
            case '\\': escaped += "\\\\"; break;
            case '\n': escaped += "\\n"; break;
            case '\r': escaped += "\\r"; break;
            case '\t': escaped += "\\t"; break;
            default:
                if (ch < 0x20U) {
                    char encoded[7]{};
                    (void)std::snprintf(
                        encoded, sizeof(encoded), "\\u%04x",
                        static_cast<unsigned int>(ch));
                    escaped += encoded;
                } else {
                    escaped.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    return escaped;
}

}  // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_org_a840forge_riftprobe_MainActivity_nativeProbeJson(
    JNIEnv* env, jobject /* thiz */) {
    const rift::platform::KgslProbeResult result =
        rift::platform::probe_kgsl_device("/dev/kgsl-3d0");
    const rift::platform::KgslDeviceInfo& info = result.device_info;
    const rift::platform::KgslDriverVersion& version = result.version;

    struct utsname kernel_uname {};
    const bool kernel_uname_available = ::uname(&kernel_uname) == 0;
    const std::string kernel_sysname = json_escape(
        kernel_uname_available ? kernel_uname.sysname : "unavailable");
    const std::string kernel_release = json_escape(
        kernel_uname_available ? kernel_uname.release : "unavailable");
    const std::string kernel_version = json_escape(
        kernel_uname_available ? kernel_uname.version : "unavailable");
    const std::string kernel_machine = json_escape(
        kernel_uname_available ? kernel_uname.machine : "unavailable");

    // Exercise the new direct KGSL runtime with application-owned resources:
    // open the device, allocate/map a small buffer, clean/invalidate its cache,
    // verify the CPU-visible pattern, and create/destroy a probe-only context.
    rift::platform::KgslDevice runtime_device;
    const rift::platform::KgslMemoryResult runtime_open =
        runtime_device.open("/dev/kgsl-3d0");
    rift::platform::KgslBuffer runtime_buffer;
    rift::platform::KgslMemoryResult runtime_alloc{};
    rift::platform::KgslMemoryResult runtime_clean{};
    rift::platform::KgslMemoryResult runtime_invalidate{};
    bool runtime_mapped = false;
    bool runtime_pattern_match = false;
    std::size_t runtime_mapping_size = 0U;
    if (runtime_open) {
        runtime_alloc = runtime_device.allocate_buffer(
            4096U, runtime_buffer, true, rift::platform::KgslMemoryUsage::generic);
        if (runtime_alloc) {
            runtime_mapped = runtime_buffer.is_cpu_mapped();
            runtime_mapping_size = runtime_buffer.mapping_size();
            if (runtime_mapped && runtime_buffer.mapped_bytes().size() >= 64U) {
                auto bytes = runtime_buffer.mapped_bytes();
                for (std::size_t index = 0U; index < 64U; ++index) {
                    bytes[index] = static_cast<std::byte>(
                        static_cast<std::uint8_t>((index * 37U) ^ 0xA5U));
                }
            }
            runtime_clean = runtime_buffer.sync_to_gpu(0U, 64U);
            if (runtime_clean && runtime_mapped &&
                runtime_buffer.mapped_bytes().size() >= 64U) {
                runtime_invalidate = runtime_buffer.sync_from_gpu(0U, 64U);
                if (runtime_invalidate) {
                    runtime_pattern_match = true;
                    const auto bytes = runtime_buffer.mapped_bytes();
                    for (std::size_t index = 0U; index < 64U; ++index) {
                        const auto actual = std::to_integer<std::uint8_t>(bytes[index]);
                        const auto expected = static_cast<std::uint8_t>(
                            (index * 37U) ^ 0xA5U);
                        if (actual != expected) {
                            runtime_pattern_match = false;
                            break;
                        }
                    }
                }
            }
        }
    }

    rift::platform::KgslContext runtime_context;
    const rift::platform::KgslContextOptions runtime_context_options{
        true, true, true};
    const rift::platform::KgslContextResult runtime_context_create =
        runtime_open
            ? runtime_context.create(runtime_device, runtime_context_options)
            : rift::platform::KgslContextResult{
                  rift::platform::KgslContextStatus::device_not_open, 0};

    // Submit a RIFT-built Gen8 Type-7 stream that first executes CP_NOP,
    // then writes one sentinel value to a RIFT-owned output allocation using
    // the same CP_MEM_WRITE packet form used by the OnePlus Gen8 kernel.
    // This verifies command-processor memory write/readback, not shader work.
    constexpr std::uint32_t kExpectedGpuWrite = 0xA840C0DEU;
    constexpr std::uint32_t kInitialGpuWrite = 0x5A5AA5A5U;
    std::array<std::uint32_t, 7U> command_stream{};
    std::size_t nop_packet_dwords = 0U;
    std::size_t mem_write_packet_dwords = 0U;
    std::size_t wait_mem_writes_packet_dwords = 0U;
    std::size_t command_stream_dwords = 0U;
    const bool nop_packet_built =
        rift::platform::emit_adreno_type7_cp_nop(
            std::span<std::uint32_t>{command_stream.data(), 2U},
            nop_packet_dwords);
    const bool nop_target_gate_passed =
        result.device_info_valid && info.chip_id == kAdreno840ChipId;

    rift::platform::KgslBuffer runtime_output_buffer;
    rift::platform::KgslMemoryResult runtime_output_alloc{};
    rift::platform::KgslMemoryResult runtime_output_sync{};
    rift::platform::KgslMemoryResult runtime_output_invalidate{};
    bool runtime_output_mapped = false;
    bool runtime_output_sync_attempted = false;
    bool runtime_output_invalidate_attempted = false;
    bool runtime_output_value_match = false;
    std::uint32_t runtime_output_observed = 0U;

    if (runtime_context_create && nop_target_gate_passed) {
        runtime_output_alloc = runtime_device.allocate_buffer(
            4096U, runtime_output_buffer, true,
            rift::platform::KgslMemoryUsage::generic);
        if (runtime_output_alloc) {
            runtime_output_mapped = runtime_output_buffer.is_cpu_mapped() &&
                runtime_output_buffer.mapped_bytes().size() >=
                    sizeof(kInitialGpuWrite);
            if (runtime_output_mapped) {
                std::memcpy(
                    runtime_output_buffer.mapped_bytes().data(),
                    &kInitialGpuWrite,
                    sizeof(kInitialGpuWrite));
                runtime_output_sync_attempted = true;
                runtime_output_sync = runtime_output_buffer.sync_to_gpu(
                    0U, sizeof(kInitialGpuWrite));
            }
        }
    }

    const bool mem_write_packet_built =
        nop_packet_built && runtime_output_sync &&
        rift::platform::emit_adreno_type7_cp_mem_write(
            std::span<std::uint32_t>{
                command_stream.data() + nop_packet_dwords,
                command_stream.size() - nop_packet_dwords},
            mem_write_packet_dwords,
            runtime_output_buffer.gpu_address(),
            kExpectedGpuWrite);
    const bool wait_mem_writes_packet_built = mem_write_packet_built &&
        rift::platform::emit_adreno_type7_cp_wait_mem_writes(
            std::span<std::uint32_t>{
                command_stream.data() + nop_packet_dwords +
                    mem_write_packet_dwords,
                command_stream.size() - nop_packet_dwords -
                    mem_write_packet_dwords},
            wait_mem_writes_packet_dwords);
    if (wait_mem_writes_packet_built) {
        command_stream_dwords = nop_packet_dwords +
            mem_write_packet_dwords + wait_mem_writes_packet_dwords;
    }

    const bool command_stream_validated = wait_mem_writes_packet_built &&
        rift::platform::validate_adreno_type7_cp_nop_mem_write_smoke_stream(
            std::span<const std::uint32_t>{
                command_stream.data(), command_stream_dwords},
            runtime_output_buffer.gpu_address(),
            runtime_output_buffer.size());

    rift::platform::KgslBuffer runtime_command_buffer;
    rift::platform::KgslMemoryResult runtime_command_alloc{};
    rift::platform::KgslMemoryResult runtime_command_sync{};
    bool runtime_command_mapped = false;
    bool runtime_command_sync_attempted = false;
    bool runtime_command_submit_attempted = false;
    bool runtime_command_timestamp_retired = false;
    rift::platform::KgslSubmissionResult runtime_command_submit{};
    rift::platform::KgslContextResult runtime_command_wait{};

    if (runtime_context_create && command_stream_validated &&
        nop_target_gate_passed && runtime_output_mapped) {
        runtime_command_alloc = runtime_device.allocate_buffer(
            4096U, runtime_command_buffer, true,
            rift::platform::KgslMemoryUsage::command);
        if (runtime_command_alloc) {
            runtime_command_mapped = runtime_command_buffer.is_cpu_mapped() &&
                runtime_command_buffer.mapped_bytes().size() >=
                    command_stream_dwords * sizeof(std::uint32_t);
            if (runtime_command_mapped) {
                std::memcpy(
                    runtime_command_buffer.mapped_bytes().data(),
                    command_stream.data(),
                    command_stream_dwords * sizeof(std::uint32_t));

                runtime_command_sync_attempted = true;
                runtime_command_sync = runtime_command_buffer.sync_to_gpu(
                    0U, command_stream_dwords * sizeof(std::uint32_t));
                if (runtime_command_sync) {
                    const rift::platform::KgslIndirectBuffer indirect{
                        &runtime_command_buffer, 0U,
                        command_stream_dwords * sizeof(std::uint32_t)};
                    const std::array<const rift::platform::KgslBuffer*, 1U>
                        memory_objects{&runtime_output_buffer};
                    runtime_command_submit_attempted = true;
                    runtime_command_submit = runtime_context.submit(
                        std::span<const rift::platform::KgslIndirectBuffer>{
                            &indirect, 1U},
                        std::span<const rift::platform::KgslBuffer* const>{
                            memory_objects.data(), memory_objects.size()});
                }
                if (runtime_command_submit) {
                    runtime_command_wait = runtime_context.wait_timestamp(
                        runtime_command_submit.timestamp, 5000U);
                    runtime_command_timestamp_retired =
                        static_cast<bool>(runtime_command_wait);
                    if (runtime_command_timestamp_retired) {
                        runtime_output_invalidate_attempted = true;
                        runtime_output_invalidate =
                            runtime_output_buffer.sync_from_gpu(
                                0U, sizeof(kExpectedGpuWrite));
                        if (runtime_output_invalidate) {
                            std::memcpy(
                                &runtime_output_observed,
                                runtime_output_buffer.mapped_bytes().data(),
                                sizeof(runtime_output_observed));
                            runtime_output_value_match =
                                runtime_output_observed == kExpectedGpuWrite;
                        }
                    }
                }
            }
        }
    }

    const rift::platform::KgslContextResult runtime_context_destroy =
        runtime_context_create
            ? ((runtime_command_submit && !runtime_command_timestamp_retired)
                ? runtime_command_wait : runtime_context.destroy())
            : rift::platform::KgslContextResult{
                  rift::platform::KgslContextStatus::not_created, 0};

    char report[8192]{};
    const int written = std::snprintf(
        report, sizeof(report),
        "{\"schema\":\"rift-kgsl-feasibility-v12\","
        "\"device_hint\":\"Adreno 840 / OnePlus 15\","
        "\"kernel\":{"
            "\"available\":%s,"
            "\"sysname\":\"%s\","
            "\"release\":\"%s\","
            "\"version\":\"%s\","
            "\"machine\":\"%s\""
        "},"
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
            "\"device_version\":\"%u.%u\","
            "\"uche_gmem_vaddr_query_attempted\":%s,"
            "\"uche_gmem_vaddr_valid\":%s,"
            "\"uche_gmem_vaddr\":\"0x%llx\","
            "\"uche_gmem_vaddr_errno\":%d,"
            "\"ucode_version_query_attempted\":%s,"
            "\"ucode_version_valid\":%s,"
            "\"pfp_firmware\":%u,"
            "\"pm4_firmware\":%u,"
            "\"ucode_version_errno\":%d,"
            "\"gpmu_version_query_attempted\":%s,"
            "\"gpmu_version_valid\":%s,"
            "\"gpmu_major\":%u,"
            "\"gpmu_minor\":%u,"
            "\"gpmu_features\":%u,"
            "\"gpmu_version_errno\":%d,"
            "\"highest_bank_bit_query_attempted\":%s,"
            "\"highest_bank_bit_valid\":%s,"
            "\"highest_bank_bit\":%u,"
            "\"highest_bank_bit_errno\":%d,"
            "\"device_bitness_query_attempted\":%s,"
            "\"device_bitness_valid\":%s,"
            "\"device_bitness\":%u,"
            "\"device_bitness_errno\":%d"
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
        "\"shader_draw_compute_workload_submitted\":false,"
        "\"legacy_probe_memory_mapped_or_written\":false,"
        "\"direct_kgsl_runtime\":{"
            "\"device_opened\":%s,"
            "\"device_open_errno\":%d,"
            "\"buffer_allocated\":%s,"
            "\"buffer_alloc_errno\":%d,"
            "\"cpu_mapped\":%s,"
            "\"mapping_size_bytes\":%llu,"
            "\"cache_clean_succeeded\":%s,"
            "\"cache_clean_errno\":%d,"
            "\"cache_invalidate_succeeded\":%s,"
            "\"cache_invalidate_errno\":%d,"
            "\"cpu_pattern_roundtrip_match\":%s,"
            "\"context_created\":%s,"
            "\"context_create_errno\":%d,"
            "\"context_destroyed\":%s,"
            "\"context_destroy_errno\":%d,"
            "\"adreno840_target_gate_passed\":%s,"
            "\"cp_nop_packet_built\":%s,"
            "\"cp_mem_write_packet_built\":%s,"
            "\"cp_wait_mem_writes_packet_built\":%s,"
            "\"command_stream_validated\":%s,"
            "\"command_stream_first_header\":\"0x%08x\","
            "\"command_stream_dwords\":%llu,"
            "\"gpu_output_buffer_allocated\":%s,"
            "\"gpu_output_buffer_alloc_errno\":%d,"
            "\"gpu_output_buffer_mapped\":%s,"
            "\"gpu_output_sync_before_attempted\":%s,"
            "\"gpu_output_sync_before_succeeded\":%s,"
            "\"gpu_output_sync_before_errno\":%d,"
            "\"command_buffer_allocated\":%s,"
            "\"command_buffer_alloc_errno\":%d,"
            "\"command_buffer_mapped\":%s,"
            "\"command_buffer_sync_attempted\":%s,"
            "\"command_buffer_sync_succeeded\":%s,"
            "\"command_buffer_sync_errno\":%d,"
            "\"kgsl_submit_ioctl_attempted\":%s,"
            "\"kgsl_drawobj_accepted\":%s,"
            "\"kgsl_submit_status\":%u,"
            "\"kgsl_context_faulted\":%s,"
            "\"kgsl_submit_errno\":%d,"
            "\"kgsl_context_timestamp\":%u,"
            "\"kgsl_submit_mechanism\":%u,"
            "\"kgsl_timestamp_wait_succeeded\":%s,"
            "\"kgsl_timestamp_wait_errno\":%d,"
            "\"gpu_output_sync_after_attempted\":%s,"
            "\"gpu_output_sync_after_succeeded\":%s,"
            "\"gpu_output_sync_after_errno\":%d,"
            "\"gpu_output_expected_value\":\"0x%08x\","
            "\"gpu_output_observed_value\":\"0x%08x\","
            "\"gpu_output_value_matches\":%s,"
            "\"shader_draw_compute_submitted\":false"
        "},"
        "\"vulkan_instance_created\":false,"
        "\"vulkan_device_created\":false}",
        json_bool(kernel_uname_available),
        kernel_sysname.c_str(),
        kernel_release.c_str(),
        kernel_version.c_str(),
        kernel_machine.c_str(),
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
        json_bool(result.uche_gmem_vaddr_query_attempted),
        json_bool(result.uche_gmem_vaddr_valid),
        static_cast<unsigned long long>(result.uche_gmem_vaddr),
        result.uche_gmem_vaddr_error,
        json_bool(result.ucode_version_query_attempted),
        json_bool(result.ucode_version_valid),
        static_cast<unsigned int>(result.ucode_version.pfp),
        static_cast<unsigned int>(result.ucode_version.pm4),
        result.ucode_version_error,
        json_bool(result.gpmu_version_query_attempted),
        json_bool(result.gpmu_version_valid),
        static_cast<unsigned int>(result.gpmu_version.major),
        static_cast<unsigned int>(result.gpmu_version.minor),
        static_cast<unsigned int>(result.gpmu_version.features),
        result.gpmu_version_error,
        json_bool(result.highest_bank_bit_query_attempted),
        json_bool(result.highest_bank_bit_valid),
        static_cast<unsigned int>(result.highest_bank_bit),
        result.highest_bank_bit_error,
        json_bool(result.device_bitness_query_attempted),
        json_bool(result.device_bitness_valid),
        static_cast<unsigned int>(result.device_bitness),
        result.device_bitness_error,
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
        json_bool(result.gpu_memory_allocated && result.gpu_memory_freed),
        json_bool(static_cast<bool>(runtime_open)),
        runtime_open.system_error,
        json_bool(static_cast<bool>(runtime_alloc)),
        runtime_alloc.system_error,
        json_bool(runtime_mapped),
        static_cast<unsigned long long>(runtime_mapping_size),
        json_bool(static_cast<bool>(runtime_clean)),
        runtime_clean.system_error,
        json_bool(static_cast<bool>(runtime_invalidate)),
        runtime_invalidate.system_error,
        json_bool(runtime_pattern_match),
        json_bool(static_cast<bool>(runtime_context_create)),
        runtime_context_create.system_error,
        json_bool(static_cast<bool>(runtime_context_destroy)),
        runtime_context_destroy.system_error,
        json_bool(nop_target_gate_passed),
        json_bool(nop_packet_built),
        json_bool(mem_write_packet_built),
        json_bool(wait_mem_writes_packet_built),
        json_bool(command_stream_validated),
        static_cast<unsigned int>(command_stream[0]),
        static_cast<unsigned long long>(command_stream_dwords),
        json_bool(static_cast<bool>(runtime_output_alloc)),
        runtime_output_alloc.system_error,
        json_bool(runtime_output_mapped),
        json_bool(runtime_output_sync_attempted),
        json_bool(static_cast<bool>(runtime_output_sync)),
        runtime_output_sync.system_error,
        json_bool(static_cast<bool>(runtime_command_alloc)),
        runtime_command_alloc.system_error,
        json_bool(runtime_command_mapped),
        json_bool(runtime_command_sync_attempted),
        json_bool(static_cast<bool>(runtime_command_sync)),
        runtime_command_sync.system_error,
        json_bool(runtime_command_submit_attempted),
        json_bool(static_cast<bool>(runtime_command_submit)),
        static_cast<unsigned int>(runtime_command_submit.status),
        json_bool(runtime_command_submit.status ==
                  rift::platform::KgslSubmissionStatus::context_faulted),
        runtime_command_submit.system_error,
        static_cast<unsigned int>(runtime_command_submit.timestamp),
        static_cast<unsigned int>(runtime_command_submit.mechanism),
        json_bool(runtime_command_timestamp_retired),
        runtime_command_wait.system_error,
        json_bool(runtime_output_invalidate_attempted),
        json_bool(static_cast<bool>(runtime_output_invalidate)),
        runtime_output_invalidate.system_error,
        static_cast<unsigned int>(kExpectedGpuWrite),
        static_cast<unsigned int>(runtime_output_observed),
        json_bool(runtime_output_value_match));

    if (written < 0 || static_cast<std::size_t>(written) >= sizeof(report)) {
        return env->NewStringUTF(
            "{\"schema\":\"rift-kgsl-feasibility-v12\","
            "\"error\":\"report_format_failed\"}");
    }
    return env->NewStringUTF(report);
}
