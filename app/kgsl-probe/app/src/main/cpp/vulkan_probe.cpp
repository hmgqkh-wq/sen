#include <jni.h>
#include <vulkan/vulkan.h>
#include "pipeline_binary_compat.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "rift/ir/cfg.hpp"
#include "rift/ir/cfg_passes.hpp"
#include "rift/platform/vulkan_probe_shader.hpp"
#include "rift/platform/paired_benchmark.hpp"
#include "rift/spirv/emit_cfg.hpp"

namespace {

constexpr VkDeviceSize kBufferBytes = sizeof(std::uint32_t);
constexpr std::uint64_t kFenceTimeoutNs = 5'000'000'000ULL;
constexpr std::uint32_t kBenchmarkDispatchCount = 64U;
constexpr std::uint32_t kParallelWorkgroupSize = 64U;
constexpr std::uint32_t kParallelInvocationCount = 4096U;
constexpr std::uint32_t kParallelTimedDispatchCount = 8U;
constexpr std::uint32_t kParallelTimestampSamples = 5U;
constexpr std::uint32_t kMaxExecutableRecords = 32U;
constexpr std::uint32_t kMaxExecutableStatistics = 64U;
constexpr std::uint32_t kMaxExecutableRepresentations = 32U;
constexpr std::size_t kMaxRepresentationCaptureBytes = 512U * 1024U;
constexpr std::size_t kMaxRepresentationExportBytes = 256U * 1024U;
constexpr std::size_t kMaxRepresentationPreviewBytes = 8192U;
constexpr std::size_t kMaxPipelineBinaryCaptureBytes = 256U * 1024U;
constexpr std::size_t kMaxAmdShaderInfoCaptureBytes = 512U * 1024U;
constexpr std::size_t kMaxAmdShaderInfoTextPreviewBytes = 8192U;
constexpr std::size_t kMaxAmdShaderInfoBinaryPreviewBytes = 128U;

struct DeviceExtensionRecord final {
    std::string name{};
    std::uint32_t spec_version{0U};
};

struct ExecutableStatisticRecord final {
    std::string name{};
    std::string description{};
    std::string value{};
};
struct ExecutableRepresentationRecord final {
    std::string name{};
    std::string description{};
    std::string text_preview{};
    std::uint64_t data_size{0U};
    bool is_text{false};
    bool data_retrieved{false};
    bool capture_truncated{false};
    bool data_exported{false};
    bool data_export_truncated{false};
    std::uint64_t data_exported_bytes{0U};
    std::string data_base64{};
    bool preview_truncated{false};
};
struct ExecutableRecord final {
    std::string name{};
    std::string description{};
    std::uint32_t stages{0U};
    std::uint32_t subgroup_size{0U};
    std::vector<ExecutableStatisticRecord> statistics{};
    std::vector<ExecutableRepresentationRecord> representations{};
};

struct PipelineBinaryRecord final {
    std::string key_hex{};
    std::size_t reported_size{0U};
    VkResult size_result{VK_NOT_READY};
    VkResult data_result{VK_NOT_READY};
    bool truncated{false};
    std::vector<std::uint8_t> data{};
};

struct SubgroupSweepRecord final {
    std::uint32_t required_size{0U};
    VkResult pipeline_result{VK_NOT_READY};
    VkPipeline pipeline{VK_NULL_HANDLE};
    std::uint32_t query_pair_base{0U};
    std::vector<std::uint64_t> sample_elapsed_ns{};
    std::uint64_t min_elapsed_ns{0U};
    std::uint64_t median_elapsed_ns{0U};
    std::uint64_t max_elapsed_ns{0U};
    bool timestamps_valid{false};
};

const char* b(const bool value) noexcept { return value ? "true" : "false"; }

std::string json_escape(const std::string& value) {
    std::ostringstream escaped;
    for (const unsigned char ch : value) {
        switch (ch) {
            case '"': escaped << "\\\""; break;
            case '\\': escaped << "\\\\"; break;
            case '\n': escaped << "\\n"; break;
            case '\r': escaped << "\\r"; break;
            case '\t': escaped << "\\t"; break;
            default:
                if (ch < 0x20U) {
                    escaped << "\\u00" << std::hex << std::setw(2)
                            << std::setfill('0') << static_cast<unsigned>(ch)
                            << std::dec;
                } else {
                    escaped << static_cast<char>(ch);
                }
                break;
        }
    }
    return escaped.str();
}

std::string base64_encode(
    const std::uint8_t* data,
    const std::size_t size) {
    constexpr char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (data == nullptr || size == 0U) return {};

    const std::size_t full_groups = size / 3U;
    const std::size_t remaining = size % 3U;
    std::string encoded;
    encoded.reserve(full_groups * 4U + (remaining == 0U ? 0U : 4U));

    for (std::size_t offset = 0U; offset < size; offset += 3U) {
        const std::uint32_t first = static_cast<std::uint32_t>(data[offset]);
        const bool has_second = offset + 1U < size;
        const bool has_third = offset + 2U < size;
        const std::uint32_t second = has_second
            ? static_cast<std::uint32_t>(data[offset + 1U]) : 0U;
        const std::uint32_t third = has_third
            ? static_cast<std::uint32_t>(data[offset + 2U]) : 0U;
        const std::uint32_t word =
            (first << 16U) | (second << 8U) | third;

        encoded.push_back(alphabet[(word >> 18U) & 0x3FU]);
        encoded.push_back(alphabet[(word >> 12U) & 0x3FU]);
        encoded.push_back(
            has_second ? alphabet[(word >> 6U) & 0x3FU] : '=');
        encoded.push_back(has_third ? alphabet[word & 0x3FU] : '=');
    }
    return encoded;
}

std::string statistic_value_string(
    const VkPipelineExecutableStatisticKHR& statistic) {
    std::ostringstream value;
    switch (statistic.format) {
        case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR:
            return statistic.value.b32 == VK_TRUE ? "true" : "false";
        case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR:
            return std::to_string(statistic.value.i64);
        case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR:
            return std::to_string(statistic.value.u64);
        case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_FLOAT64_KHR:
            value << std::setprecision(17) << statistic.value.f64;
            return value.str();
        default:
            return "unsupported_format";
    }
}

struct State final {
    VkInstance instance{VK_NULL_HANDLE};
    VkPhysicalDevice physical{VK_NULL_HANDLE};
    VkDevice device{VK_NULL_HANDLE};
    VkQueue queue{VK_NULL_HANDLE};
    VkBuffer buffer{VK_NULL_HANDLE};
    VkDeviceMemory memory{VK_NULL_HANDLE};
    VkBuffer output_buffer{VK_NULL_HANDLE};
    VkDeviceMemory output_memory{VK_NULL_HANDLE};
    VkDescriptorSetLayout set_layout{VK_NULL_HANDLE};
    VkDescriptorPool descriptor_pool{VK_NULL_HANDLE};
    VkDescriptorSet descriptor_set{VK_NULL_HANDLE};
    VkDescriptorSet descriptor_set_reverse{VK_NULL_HANDLE};
    VkShaderModule shader{VK_NULL_HANDLE};
    VkPipelineLayout pipeline_layout{VK_NULL_HANDLE};
    VkPipeline pipeline{VK_NULL_HANDLE};
    VkPipeline executable_capture_pipeline{VK_NULL_HANDLE};
    VkPipeline pipeline_binary_capture_pipeline{VK_NULL_HANDLE};
    VkCommandPool command_pool{VK_NULL_HANDLE};
    VkCommandBuffer command_buffer{VK_NULL_HANDLE};
    VkFence fence{VK_NULL_HANDLE};
    VkQueryPool timestamp_query_pool{VK_NULL_HANDLE};
    VkPhysicalDeviceProperties properties{};
    VkPhysicalDeviceSubgroupProperties subgroup_properties{};
    VkPhysicalDeviceSubgroupSizeControlProperties subgroup_size_control_properties{};
    VkPhysicalDeviceShaderIntegerDotProductProperties integer_dot_product_properties{};
    std::vector<VkPipelineBinaryKHR> pipeline_binaries{};
    std::vector<PipelineBinaryRecord> pipeline_binary_records{};
    std::vector<std::uint32_t> shader_words{};
    std::string entry_point_name{"main"};
    std::uint32_t expected_value{rift::platform::kVulkanProbeExpectedValue};
    std::uint32_t compiler_input{0U};
    VkDeviceSize buffer_bytes{kBufferBytes};
    std::uint32_t compiler_timed_dispatch_count{kBenchmarkDispatchCount};
    std::uint32_t compiler_timestamp_sample_count{1U};
    std::uint32_t compiler_invocation_count{1U};
    std::uint32_t compiler_workgroup_size{1U};
    std::uint32_t compiler_group_count{1U};
    std::vector<std::uint32_t> compiler_input_values{};
    std::vector<std::uint32_t> compiler_expected_values{};

    const char* stage{"start"};
    VkResult instance_result{VK_NOT_READY};
    VkResult enumerate_result{VK_NOT_READY};
    VkResult device_result{VK_NOT_READY};
    VkResult buffer_result{VK_NOT_READY};
    VkResult memory_result{VK_NOT_READY};
    VkResult bind_result{VK_NOT_READY};
    VkResult output_buffer_result{VK_NOT_READY};
    VkResult output_memory_result{VK_NOT_READY};
    VkResult output_bind_result{VK_NOT_READY};
    VkResult output_map_result{VK_NOT_READY};
    VkResult output_invalidate_result{VK_NOT_READY};
    VkResult set_layout_result{VK_NOT_READY};
    VkResult descriptor_pool_result{VK_NOT_READY};
    VkResult descriptor_set_result{VK_NOT_READY};
    VkResult shader_result{VK_NOT_READY};
    VkResult pipeline_layout_result{VK_NOT_READY};
    VkResult pipeline_result{VK_NOT_READY};
    VkResult command_pool_result{VK_NOT_READY};
    VkResult command_buffer_result{VK_NOT_READY};
    VkResult command_begin_result{VK_NOT_READY};
    VkResult command_end_result{VK_NOT_READY};
    VkResult fence_result{VK_NOT_READY};
    VkResult submit_result{VK_NOT_READY};
    VkResult wait_result{VK_NOT_READY};
    VkResult map_result{VK_NOT_READY};
    VkResult flush_result{VK_NOT_READY};
    VkResult invalidate_result{VK_NOT_READY};
    VkResult timestamp_pool_result{VK_NOT_READY};
    VkResult timestamp_result{VK_NOT_READY};
    VkResult instance_version_result{VK_NOT_READY};
    VkResult executable_extension_enumeration_result{VK_NOT_READY};
    VkResult executable_capture_pipeline_result{VK_NOT_READY};
    VkResult executable_properties_result{VK_NOT_READY};
    VkResult executable_statistics_result{VK_NOT_READY};
    VkResult executable_representations_result{VK_NOT_READY};
    VkResult pipeline_binary_capture_pipeline_result{VK_NOT_READY};
    VkResult pipeline_binary_key_result{VK_NOT_READY};
    VkResult pipeline_binary_count_result{VK_NOT_READY};
    VkResult pipeline_binary_create_result{VK_NOT_READY};
    VkResult pipeline_binary_size_result{VK_NOT_READY};
    VkResult pipeline_binary_data_result{VK_NOT_READY};
    VkResult amd_shader_info_statistics_result{VK_NOT_READY};
    VkResult amd_shader_info_binary_size_result{VK_NOT_READY};
    VkResult amd_shader_info_binary_result{VK_NOT_READY};
    VkResult amd_shader_info_disassembly_size_result{VK_NOT_READY};
    VkResult amd_shader_info_disassembly_result{VK_NOT_READY};

    std::uint32_t physical_count{0U};
    std::uint32_t queue_family{UINT32_MAX};
    std::uint32_t instance_api_version{VK_API_VERSION_1_1};
    std::uint32_t timestamp_valid_bits{0U};
    std::uint32_t memory_type{UINT32_MAX};
    std::uint32_t output_memory_type{UINT32_MAX};
    std::vector<std::uint64_t> timestamp_values{};
    std::vector<std::uint64_t> gpu_elapsed_ticks_samples{};
    std::vector<std::uint64_t> gpu_elapsed_ns_samples{};
    std::vector<ExecutableRecord> executable_records{};
    std::vector<DeviceExtensionRecord> device_extensions{};
    std::vector<SubgroupSweepRecord> subgroup_sweep_records{};
    PFN_vkGetPipelineExecutablePropertiesKHR get_executable_properties{};
    PFN_vkGetPipelineExecutableStatisticsKHR get_executable_statistics{};
    PFN_vkGetPipelineExecutableInternalRepresentationsKHR
        get_executable_representations{};
    PFN_vkGetPipelineKeyKHR get_pipeline_key{};
    PFN_vkCreatePipelineBinariesKHR create_pipeline_binaries{};
    PFN_vkGetPipelineBinaryDataKHR get_pipeline_binary_data{};
    PFN_vkDestroyPipelineBinaryKHR destroy_pipeline_binary{};
#if defined(VK_AMD_shader_info)
    PFN_vkGetShaderInfoAMD get_shader_info_amd{};
#endif
    std::uint64_t gpu_elapsed_ticks{0U};
    std::uint64_t gpu_elapsed_ns{0U};
    std::uint64_t gpu_elapsed_ns_min{0U};
    std::uint64_t gpu_elapsed_ns_max{0U};
    std::uint64_t gpu_elapsed_ns_sum{0U};
    std::uint64_t host_submit_wait_ns{0U};
    float timestamp_period_ns{0.0F};
    VkMemoryPropertyFlags memory_flags{0U};
    VkMemoryPropertyFlags output_memory_flags{0U};
    bool memory_coherent{false};
    bool output_memory_coherent{false};
    void* mapped{nullptr};
    void* mapped_output{nullptr};
    std::uint32_t readback{0U};
    std::uint32_t compiler_operation_count{0U};
    std::uint32_t compiler_lowered_operation_count{0U};
    std::uint32_t compiler_dot_product_count{0U};
    std::uint32_t compiler_total_dispatch_count{0U};
    std::uint64_t compiler_measured_integer_ops{0U};
    std::size_t amd_shader_binary_size{0U};
    std::size_t amd_shader_disassembly_size{0U};
    std::uint32_t amd_vgpr_used{0U};
    std::uint32_t amd_sgpr_used{0U};
    std::uint32_t amd_lds_size_per_local_workgroup{0U};
    std::size_t amd_lds_usage_size_bytes{0U};
    std::size_t amd_scratch_memory_usage_size_bytes{0U};
    std::uint32_t amd_physical_vgprs{0U};
    std::uint32_t amd_physical_sgprs{0U};
    std::uint32_t amd_available_vgprs{0U};
    std::uint32_t amd_available_sgprs{0U};
    std::uint64_t executable_payload_exported_bytes{0U};
    std::uint32_t executable_payload_exported_count{0U};
    std::uint32_t amd_workgroup_size[3]{0U, 0U, 0U};
    std::string amd_shader_binary_preview_hex{};
    std::string amd_shader_disassembly_preview{};
    std::string pipeline_binary_key_hex{};
    std::string pipeline_binary_data_key_hex{};
    std::size_t pipeline_binary_reported_size{0U};
    std::size_t pipeline_binary_exported_bytes{0U};
    std::uint32_t pipeline_binary_reported_count{0U};

    bool compiler_requested{false};
    bool compiler_input_from_buffer{false};
    bool compiler_parallel_invocations{false};
    bool compiler_dot_product_workload{false};
    bool compiler_scalar_dot_product_workload{false};
    bool compiler_separate_input_output_buffers{false};
    bool final_output_is_output_buffer{false};
    bool compiler_input_uploaded{false};
    bool flush_attempted{false};
    bool compiler_optimized{false};
    bool compiler_emitted{false};
    bool instance_created{false};
    bool physical_selected{false};
    bool compute_queue_found{false};
    bool timestamp_compute_and_graphics{false};
    bool timestamps_supported{false};
    bool timestamp_query_pool_created{false};
    bool timestamp_result_available{false};
    bool subgroup_size_control_query_available{false};
    bool subgroup_size_control_extension_supported{false};
    bool subgroup_size_control_supported{false};
    bool subgroup_size_control_enabled{false};
    bool compute_full_subgroups_supported{false};
    bool integer_dot_product_query_available{false};
    bool integer_dot_product_extension_supported{false};
    bool integer_dot_product_supported{false};
    bool integer_dot_product_enabled{false};
    bool executable_extension_supported{false};
    bool executable_feature_supported{false};
    bool executable_extension_enabled{false};
    bool executable_functions_loaded{false};
    bool executable_capture_pipeline_created{false};
    bool executable_properties_available{false};
    bool pipeline_binary_extension_supported{false};
    bool extended_flags_extension_supported{false};
    bool extended_flags_feature_supported{false};
    bool extended_flags_extension_enabled{false};
    bool maintenance5_extension_supported{false};
    bool maintenance5_feature_supported{false};
    bool pipeline_binary_dependency_satisfied{false};
    bool pipeline_binary_feature_supported{false};
    bool pipeline_binary_extension_enabled{false};
    bool pipeline_binary_functions_loaded{false};
    bool pipeline_binary_capture_pipeline_created{false};
    bool pipeline_binary_capture_attempted{false};
    bool pipeline_binary_created{false};
    bool pipeline_binary_data_captured{false};
    bool pipeline_binary_payload_truncated{false};
    bool pipeline_binary_properties_internal_cache{false};
    bool pipeline_binary_properties_internal_cache_control{false};
    bool pipeline_binary_properties_prefers_internal_cache{false};
    bool pipeline_binary_properties_precompiled_internal_cache{false};
    bool pipeline_binary_properties_compressed_data{false};
    bool amd_shader_info_supported{false};
    bool amd_shader_info_enabled{false};
    bool amd_shader_info_function_loaded{false};
    bool amd_shader_info_statistics_available{false};
    bool amd_shader_info_binary_available{false};
    bool amd_shader_info_binary_truncated{false};
    bool amd_shader_info_disassembly_available{false};
    bool amd_shader_info_disassembly_truncated{false};
    bool device_created{false};
    bool queue_retrieved{false};
    bool buffer_created{false};
    bool memory_type_found{false};
    bool memory_allocated{false};
    bool buffer_bound{false};
    bool output_buffer_created{false};
    bool output_memory_type_found{false};
    bool output_memory_allocated{false};
    bool output_buffer_bound{false};
    bool output_mapped_ok{false};
    bool output_invalidate_attempted{false};
    bool output_host_visible{false};
    bool set_layout_created{false};
    bool descriptor_pool_created{false};
    bool descriptor_set_allocated{false};
    bool shader_created{false};
    bool pipeline_layout_created{false};
    bool pipeline_created{false};
    bool command_pool_created{false};
    bool command_buffer_allocated{false};
    bool command_recorded{false};
    bool fence_created{false};
    bool queue_submitted{false};
    bool fence_completed{false};
    bool mapped_ok{false};
    bool invalidate_attempted{false};
    bool host_visible{false};
    bool verified{false};
    bool cleanup_deferred{false};
    bool resources_cleaned{false};
    bool internal_error{false};
};

std::uint32_t select_host_memory(
    const VkPhysicalDeviceMemoryProperties& props,
    const std::uint32_t compatible,
    VkMemoryPropertyFlags& selected_flags,
    bool& coherent) noexcept {
    constexpr VkMemoryPropertyFlags host =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    constexpr VkMemoryPropertyFlags coh =
        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

    for (std::uint32_t i = 0U; i < props.memoryTypeCount; ++i) {
        if ((compatible & (1U << i)) == 0U) continue;
        const VkMemoryPropertyFlags flags = props.memoryTypes[i].propertyFlags;
        if ((flags & (host | coh)) == (host | coh)) {
            selected_flags = flags;
            coherent = true;
            return i;
        }
    }
    for (std::uint32_t i = 0U; i < props.memoryTypeCount; ++i) {
        if ((compatible & (1U << i)) == 0U) continue;
        const VkMemoryPropertyFlags flags = props.memoryTypes[i].propertyFlags;
        if ((flags & host) == host) {
            selected_flags = flags;
            coherent = (flags & coh) != 0U;
            return i;
        }
    }
    selected_flags = 0U;
    coherent = false;
    return UINT32_MAX;
}

bool choose_compute_device(State& s) {
    s.stage = "enumerate_physical_devices";
    std::uint32_t count = 0U;
    s.enumerate_result = vkEnumeratePhysicalDevices(s.instance, &count, nullptr);
    if (s.enumerate_result != VK_SUCCESS || count == 0U) {
        if (s.enumerate_result == VK_SUCCESS) {
            s.enumerate_result = VK_ERROR_INITIALIZATION_FAILED;
        }
        return false;
    }

    std::vector<VkPhysicalDevice> devices(count);
    s.enumerate_result =
        vkEnumeratePhysicalDevices(s.instance, &count, devices.data());
    if (s.enumerate_result != VK_SUCCESS) return false;
    s.physical_count = count;
    devices.resize(count);

    for (VkPhysicalDevice candidate : devices) {
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(candidate, &properties);
        const std::uint32_t major = VK_VERSION_MAJOR(properties.apiVersion);
        const std::uint32_t minor = VK_VERSION_MINOR(properties.apiVersion);
        if (major < 1U || (major == 1U && minor < 1U)) continue;

        std::uint32_t family_count = 0U;
        vkGetPhysicalDeviceQueueFamilyProperties(
            candidate, &family_count, nullptr);
        if (family_count == 0U) continue;
        std::vector<VkQueueFamilyProperties> families(family_count);
        vkGetPhysicalDeviceQueueFamilyProperties(
            candidate, &family_count, families.data());
        families.resize(family_count);

        VkPhysicalDeviceSubgroupProperties subgroup_properties{};
        subgroup_properties.sType =
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES;
        VkPhysicalDeviceProperties2 properties2{};
        properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        properties2.pNext = &subgroup_properties;
        vkGetPhysicalDeviceProperties2(candidate, &properties2);

        for (std::uint32_t i = 0U; i < family_count; ++i) {
            if (families[i].queueCount == 0U ||
                (families[i].queueFlags & VK_QUEUE_COMPUTE_BIT) == 0U) {
                continue;
            }
            s.physical = candidate;
            s.properties = properties2.properties;
            s.subgroup_properties = subgroup_properties;
            s.queue_family = i;
            s.timestamp_valid_bits = families[i].timestampValidBits;
            s.timestamp_period_ns = properties.limits.timestampPeriod;
            s.timestamp_compute_and_graphics =
                properties.limits.timestampComputeAndGraphics == VK_TRUE;
            s.timestamps_supported =
                s.timestamp_valid_bits > 0U &&
                std::isfinite(s.timestamp_period_ns) &&
                s.timestamp_period_ns > 0.0F;
            s.physical_selected = true;
            s.compute_queue_found = true;
            return true;
        }
    }
    s.enumerate_result = VK_ERROR_FEATURE_NOT_PRESENT;
    return false;
}


bool prepare_rift_compiler_shader(State& s) {
    constexpr std::uint32_t input_value = 17U;
    constexpr std::uint32_t chain_repetitions = 64U;
    constexpr std::uint32_t multiplier = 1664525U;
    constexpr std::uint32_t increment = 1013904223U;
    constexpr std::uint32_t xor_mask = 0x9e3779b9U;
    s.compiler_requested = true;
    s.compiler_input = input_value;
    s.compiler_input_from_buffer = true;
    s.compiler_total_dispatch_count = kBenchmarkDispatchCount + 1U;
    s.compiler_timed_dispatch_count = kBenchmarkDispatchCount;
    s.compiler_invocation_count = 1U;
    s.compiler_workgroup_size = 1U;
    s.compiler_group_count = 1U;
    s.buffer_bytes = kBufferBytes;
    s.compiler_operation_count = chain_repetitions * 3U;
    s.compiler_measured_integer_ops =
        static_cast<std::uint64_t>(s.compiler_operation_count) *
        static_cast<std::uint64_t>(kBenchmarkDispatchCount);

    // A long, strictly dependent integer chain keeps the input dynamic:
    // the GPU must load the value from the storage buffer before evaluating
    // each multiply/add/xor group. The CPU oracle covers warm-up + timed runs.
    rift::ir::GraphFunction function;
    function.name = "rift_serial_integer_dependency_chain";
    function.parameters = {rift::ir::ValueType::u32};
    function.return_type = rift::ir::ValueType::u32;

    rift::ir::BasicBlock block;
    block.id = 1U;
    block.instructions.emplace_back(
        1U, rift::ir::Opcode::parameter_u32,
        rift::ir::kInvalidValue, rift::ir::kInvalidValue, 0U);
    block.instructions.emplace_back(
        2U, rift::ir::Opcode::constant_u32,
        rift::ir::kInvalidValue, rift::ir::kInvalidValue, multiplier);
    block.instructions.emplace_back(
        3U, rift::ir::Opcode::constant_u32,
        rift::ir::kInvalidValue, rift::ir::kInvalidValue, increment);
    block.instructions.emplace_back(
        4U, rift::ir::Opcode::constant_u32,
        rift::ir::kInvalidValue, rift::ir::kInvalidValue, xor_mask);

    rift::ir::ValueId current = 1U;
    rift::ir::ValueId next_id = 5U;
    for (std::uint32_t i = 0U; i < chain_repetitions; ++i) {
        const rift::ir::ValueId multiplied = next_id++;
        block.instructions.emplace_back(
            multiplied, rift::ir::Opcode::multiply_u32, current, 2U, 0U);
        const rift::ir::ValueId added = next_id++;
        block.instructions.emplace_back(
            added, rift::ir::Opcode::add_u32, multiplied, 3U, 0U);
        const rift::ir::ValueId mixed = next_id++;
        block.instructions.emplace_back(
            mixed, rift::ir::Opcode::xor_u32, added, 4U, 0U);
        current = mixed;
    }
    block.terminator = rift::ir::Terminator{
        rift::ir::TerminatorKind::return_value,
        rift::ir::kInvalidBlock, rift::ir::kInvalidBlock,
        rift::ir::kInvalidBlock, rift::ir::kInvalidValue, current};
    function.blocks.push_back(std::move(block));

    if (!rift::ir::verify_cfg(function).empty()) {
        s.stage = "rift_ir_verification_failed";
        return false;
    }
    rift::ir::CfgOptimizationStats optimization_stats;
    std::vector<rift::ir::CfgDiagnostic> optimization_diagnostics;
    if (!rift::ir::optimize_cfg(
            function, optimization_stats, optimization_diagnostics) ||
        !optimization_diagnostics.empty()) {
        s.stage = "rift_ir_optimization_failed";
        return false;
    }
    s.compiler_optimized = true;

    rift::spirv::CfgEmissionResult emitted =
        rift::spirv::emit_cfg_compute_module(function, input_value, true);
    if (!emitted.success || emitted.words.empty()) {
        s.stage = "rift_spirv_emission_failed";
        return false;
    }

    s.shader_words = std::move(emitted.words);
    s.entry_point_name = "rift_probe_entry";
    s.compiler_emitted = true;

    std::uint32_t expected = input_value;
    for (std::uint32_t dispatch = 0U;
         dispatch < s.compiler_total_dispatch_count; ++dispatch) {
        for (std::uint32_t i = 0U; i < chain_repetitions; ++i) {
            expected = expected * multiplier;
            expected = expected + increment;
            expected = expected ^ xor_mask;
        }
    }

    s.expected_value = expected;
    return true;
}

std::uint32_t packed_u8x4_weight(const std::uint32_t index) noexcept {
    const std::uint32_t lane0 = (index * 3U + 5U) & 0xffU;
    const std::uint32_t lane1 = (index * 5U + 17U) & 0xffU;
    const std::uint32_t lane2 = (index * 7U + 29U) & 0xffU;
    const std::uint32_t lane3 = (index * 11U + 43U) & 0xffU;
    return lane0 | (lane1 << 8U) | (lane2 << 16U) | (lane3 << 24U);
}

std::uint32_t packed_u8x4_unsigned_dot(
    const std::uint32_t lhs, const std::uint32_t rhs) noexcept {
    return (lhs & 0xffU) * (rhs & 0xffU) +
           ((lhs >> 8U) & 0xffU) * ((rhs >> 8U) & 0xffU) +
           ((lhs >> 16U) & 0xffU) * ((rhs >> 16U) & 0xffU) +
           ((lhs >> 24U) & 0xffU) * ((rhs >> 24U) & 0xffU);
}

bool prepare_rift_parallel_shader(
    State& s, const bool packed_dot_product, const bool scalar_dot_product = false) {
    constexpr std::uint32_t chain_repetitions = 64U;
    constexpr std::uint32_t multiplier = 1664525U;
    constexpr std::uint32_t increment = 1013904223U;
    constexpr std::uint32_t xor_mask = 0x9e3779b9U;
    s.compiler_requested = true;
    s.compiler_parallel_invocations = true;
    s.compiler_dot_product_workload = packed_dot_product;
    s.compiler_scalar_dot_product_workload = scalar_dot_product;
    s.compiler_dot_product_count =
        (packed_dot_product || scalar_dot_product) ? chain_repetitions : 0U;
    s.compiler_separate_input_output_buffers = true;
    s.compiler_input_from_buffer = true;
    s.compiler_input = 17U;
    s.compiler_invocation_count = kParallelInvocationCount;
    s.compiler_workgroup_size = kParallelWorkgroupSize;
    s.compiler_group_count =
        s.compiler_invocation_count / s.compiler_workgroup_size;
    s.compiler_timed_dispatch_count = kParallelTimedDispatchCount;
    s.compiler_timestamp_sample_count = kParallelTimestampSamples;
    s.compiler_total_dispatch_count =
        s.compiler_timed_dispatch_count *
            s.compiler_timestamp_sample_count + 1U;
    s.compiler_operation_count = (packed_dot_product || scalar_dot_product)
        ? chain_repetitions * 2U - 1U
        : chain_repetitions * 3U;
    s.compiler_lowered_operation_count = packed_dot_product
        ? chain_repetitions * 2U - 1U
        : scalar_dot_product
            ? chain_repetitions * 21U + (chain_repetitions - 1U)
            : chain_repetitions * 3U;
    s.compiler_measured_integer_ops =
        static_cast<std::uint64_t>(s.compiler_operation_count) *
        static_cast<std::uint64_t>(s.compiler_invocation_count) *
        static_cast<std::uint64_t>(s.compiler_timed_dispatch_count) *
        static_cast<std::uint64_t>(s.compiler_timestamp_sample_count);
    s.buffer_bytes =
        static_cast<VkDeviceSize>(s.compiler_invocation_count) *
        sizeof(std::uint32_t);

    s.compiler_input_values.resize(s.compiler_invocation_count);
    for (std::uint32_t index = 0U;
         index < s.compiler_invocation_count; ++index) {
        s.compiler_input_values[index] =
            index * 747796405U + 2891336453U;
    }
    s.compiler_input = s.compiler_input_values.front();

    rift::ir::GraphFunction function;
    function.name = packed_dot_product
        ? "rift_parallel_packed_u8x4_dot_chain"
        : scalar_dot_product
            ? "rift_parallel_scalar_u8x4_dot_chain"
            : "rift_parallel_u32_invocation_chain";
    function.parameters = {rift::ir::ValueType::u32};
    function.return_type = rift::ir::ValueType::u32;

    rift::ir::BasicBlock block;
    block.id = 1U;
    block.instructions.emplace_back(
        1U, rift::ir::Opcode::parameter_u32,
        rift::ir::kInvalidValue, rift::ir::kInvalidValue, 0U);

    rift::ir::ValueId current = 1U;
    rift::ir::ValueId next_id = 2U;
    if (packed_dot_product || scalar_dot_product) {
        std::vector<rift::ir::ValueId> dot_results;
        dot_results.reserve(chain_repetitions);
        for (std::uint32_t iteration = 0U;
             iteration < chain_repetitions; ++iteration) {
            const rift::ir::ValueId weight_id = next_id++;
            block.instructions.emplace_back(
                weight_id, rift::ir::Opcode::constant_u32,
                rift::ir::kInvalidValue, rift::ir::kInvalidValue,
                packed_u8x4_weight(iteration));
            const rift::ir::ValueId dot_result = next_id++;
            block.instructions.emplace_back(
                dot_result,
                scalar_dot_product
                    ? rift::ir::Opcode::dot_u8x4_unsigned_scalar
                    : rift::ir::Opcode::dot_u8x4_unsigned,
                current, weight_id, 0U);
            dot_results.push_back(dot_result);
        }
        // Balanced reduction keeps all packed dot products independent and
        // exposes instruction-level parallelism to the GPU compiler.
        while (dot_results.size() > 1U) {
            std::vector<rift::ir::ValueId> reduced;
            reduced.reserve(dot_results.size() / 2U);
            for (std::size_t pair = 0U; pair + 1U < dot_results.size();
                 pair += 2U) {
                const rift::ir::ValueId sum_id = next_id++;
                block.instructions.emplace_back(
                    sum_id, rift::ir::Opcode::add_u32,
                    dot_results[pair], dot_results[pair + 1U], 0U);
                reduced.push_back(sum_id);
            }
            dot_results = std::move(reduced);
        }
        current = dot_results.front();
    } else {
        block.instructions.emplace_back(
            next_id++, rift::ir::Opcode::constant_u32,
            rift::ir::kInvalidValue, rift::ir::kInvalidValue, multiplier);
        block.instructions.emplace_back(
            next_id++, rift::ir::Opcode::constant_u32,
            rift::ir::kInvalidValue, rift::ir::kInvalidValue, increment);
        block.instructions.emplace_back(
            next_id++, rift::ir::Opcode::constant_u32,
            rift::ir::kInvalidValue, rift::ir::kInvalidValue, xor_mask);
        for (std::uint32_t iteration = 0U;
             iteration < chain_repetitions; ++iteration) {
            const rift::ir::ValueId multiplied = next_id++;
            block.instructions.emplace_back(
                multiplied, rift::ir::Opcode::multiply_u32, current, 2U, 0U);
            const rift::ir::ValueId added = next_id++;
            block.instructions.emplace_back(
                added, rift::ir::Opcode::add_u32, multiplied, 3U, 0U);
            const rift::ir::ValueId mixed = next_id++;
            block.instructions.emplace_back(
                mixed, rift::ir::Opcode::xor_u32, added, 4U, 0U);
            current = mixed;
        }
    }
    block.terminator = rift::ir::Terminator{
        rift::ir::TerminatorKind::return_value,
        rift::ir::kInvalidBlock, rift::ir::kInvalidBlock,
        rift::ir::kInvalidBlock, rift::ir::kInvalidValue, current};
    function.blocks.push_back(std::move(block));

    if (!rift::ir::verify_cfg(function).empty()) {
        s.stage = "rift_parallel_ir_verification_failed";
        return false;
    }
    rift::ir::CfgOptimizationStats optimization_stats;
    std::vector<rift::ir::CfgDiagnostic> optimization_diagnostics;
    if (!rift::ir::optimize_cfg(
            function, optimization_stats, optimization_diagnostics) ||
        !optimization_diagnostics.empty()) {
        s.stage = "rift_parallel_ir_optimization_failed";
        return false;
    }
    s.compiler_optimized = true;

    rift::spirv::CfgEmissionResult emitted =
        rift::spirv::emit_cfg_compute_array_module(
            function, s.compiler_workgroup_size,
            s.compiler_separate_input_output_buffers);
    if (!emitted.success || emitted.words.empty()) {
        s.stage = "rift_parallel_spirv_emission_failed";
        return false;
    }
    s.shader_words = std::move(emitted.words);
    s.entry_point_name = "rift_probe_entry";
    s.compiler_emitted = true;

    s.compiler_expected_values = s.compiler_input_values;
    for (std::uint32_t dispatch = 0U;
         dispatch < s.compiler_total_dispatch_count; ++dispatch) {
        for (std::uint32_t& expected : s.compiler_expected_values) {
            if (packed_dot_product || scalar_dot_product) {
                // One parallel fan-out of 64 equivalent packed-u8x4 dot operations
                // reduction is emitted per dispatch; it is not a 64-stage
                // serial chain.
                std::uint32_t sum = 0U;
                for (std::uint32_t dot = 0U;
                     dot < chain_repetitions; ++dot) {
                    sum += packed_u8x4_unsigned_dot(
                        expected, packed_u8x4_weight(dot));
                }
                expected = sum;
            } else {
                for (std::uint32_t iteration = 0U;
                     iteration < chain_repetitions; ++iteration) {
                    expected = expected * multiplier;
                    expected = expected + increment;
                    expected = expected ^ xor_mask;
                }
            }
        }
    }
    s.expected_value = s.compiler_expected_values.front();
    return true;
}

bool prepare_rift_parallel_alu_shader(State& s) {
    return prepare_rift_parallel_shader(s, false);
}

bool prepare_rift_packed_dot_product_shader(State& s) {
    return prepare_rift_parallel_shader(s, true, false);
}

bool prepare_rift_scalar_dot_product_shader(State& s) {
    return prepare_rift_parallel_shader(s, false, true);
}


void discover_pipeline_executable_support(State& s) {
    s.stage = "query_device_capabilities";
    std::uint32_t extension_count = 0U;
    s.executable_extension_enumeration_result =
        vkEnumerateDeviceExtensionProperties(
            s.physical, nullptr, &extension_count, nullptr);
    if (s.executable_extension_enumeration_result != VK_SUCCESS) return;

    std::vector<VkExtensionProperties> extensions(extension_count);
    if (extension_count > 0U) {
        s.executable_extension_enumeration_result =
            vkEnumerateDeviceExtensionProperties(
                s.physical, nullptr, &extension_count, extensions.data());
        if (s.executable_extension_enumeration_result != VK_SUCCESS) return;
    }

    s.device_extensions.clear();
    s.device_extensions.reserve(extensions.size());
    for (const VkExtensionProperties& extension : extensions) {
        DeviceExtensionRecord record;
        record.name = extension.extensionName;
        record.spec_version = extension.specVersion;
        s.device_extensions.push_back(std::move(record));

        if (std::strcmp(extension.extensionName,
                VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME) == 0) {
            s.executable_extension_supported = true;
        }
        if (std::strcmp(extension.extensionName,
                VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME) == 0) {
            s.subgroup_size_control_extension_supported = true;
        }
        if (std::strcmp(extension.extensionName,
                VK_KHR_SHADER_INTEGER_DOT_PRODUCT_EXTENSION_NAME) == 0) {
            s.integer_dot_product_extension_supported = true;
        }
        if (std::strcmp(extension.extensionName,
                VK_KHR_PIPELINE_BINARY_EXTENSION_NAME) == 0) {
            s.pipeline_binary_extension_supported = true;
        }
        if (std::strcmp(extension.extensionName,
                VK_KHR_EXTENDED_FLAGS_EXTENSION_NAME) == 0) {
            s.extended_flags_extension_supported = true;
        }
        if (std::strcmp(extension.extensionName,
                "VK_KHR_maintenance5") == 0) {
            s.maintenance5_extension_supported = true;
        }
#if defined(VK_AMD_shader_info)
        if (std::strcmp(extension.extensionName,
                VK_AMD_SHADER_INFO_EXTENSION_NAME) == 0) {
            s.amd_shader_info_supported = true;
        }
#endif
    }

    const std::uint32_t api_version = s.properties.apiVersion;
    const bool physical_core_14_or_newer =
        VK_VERSION_MAJOR(api_version) > 1U ||
        (VK_VERSION_MAJOR(api_version) == 1U &&
         VK_VERSION_MINOR(api_version) >= 4U);
    const bool physical_core_13_or_newer =
        VK_VERSION_MAJOR(api_version) > 1U ||
        (VK_VERSION_MAJOR(api_version) == 1U &&
         VK_VERSION_MINOR(api_version) >= 3U);
    const bool instance_core_13_or_newer =
        VK_VERSION_MAJOR(s.instance_api_version) > 1U ||
        (VK_VERSION_MAJOR(s.instance_api_version) == 1U &&
         VK_VERSION_MINOR(s.instance_api_version) >= 3U);
    const bool core_13_or_newer =
        physical_core_13_or_newer && instance_core_13_or_newer;
    s.subgroup_size_control_query_available =
        core_13_or_newer || s.subgroup_size_control_extension_supported;
    s.integer_dot_product_query_available =
        core_13_or_newer || s.integer_dot_product_extension_supported;

    // Query core/extension properties only when the structure is valid for
    // this physical device. The original subgroup properties are always core.
    s.subgroup_properties.sType =
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES;
    VkPhysicalDevicePipelineBinaryPropertiesKHR pipeline_binary_properties{};
    if (s.pipeline_binary_extension_supported) {
        pipeline_binary_properties.sType =
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_BINARY_PROPERTIES_KHR;
    }
    void* property_chain = &s.subgroup_properties;
    if (s.pipeline_binary_extension_supported) {
        pipeline_binary_properties.pNext = property_chain;
        property_chain = &pipeline_binary_properties;
    }
    if (s.integer_dot_product_query_available) {
        s.integer_dot_product_properties = {};
        s.integer_dot_product_properties.sType =
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_PROPERTIES;
        s.integer_dot_product_properties.pNext = property_chain;
        property_chain = &s.integer_dot_product_properties;
    }
    if (s.subgroup_size_control_query_available) {
        s.subgroup_size_control_properties = {};
        s.subgroup_size_control_properties.sType =
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES;
        s.subgroup_size_control_properties.pNext = property_chain;
        property_chain = &s.subgroup_size_control_properties;
    }
    VkPhysicalDeviceProperties2 properties{};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = property_chain;
    vkGetPhysicalDeviceProperties2(s.physical, &properties);
    s.properties = properties.properties;

    VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR executable_feature{};
    executable_feature.sType =
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR;
    VkPhysicalDeviceSubgroupSizeControlFeatures subgroup_size_feature{};
    subgroup_size_feature.sType =
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES;
    VkPhysicalDeviceShaderIntegerDotProductFeatures dot_product_feature{};
    dot_product_feature.sType =
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_FEATURES;
    VkPhysicalDevicePipelineBinaryFeaturesKHR pipeline_binary_feature{};
    if (s.pipeline_binary_extension_supported) {
        pipeline_binary_feature.sType =
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_BINARY_FEATURES_KHR;
    }
    VkPhysicalDeviceMaintenance5FeaturesKHR maintenance5_feature{};
    const bool maintenance5_query_available =
        physical_core_14_or_newer || s.maintenance5_extension_supported;
    if (maintenance5_query_available) {
        maintenance5_feature.sType =
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR;
    }
    VkPhysicalDeviceExtendedFlagsFeaturesKHR extended_flags_feature{};
    if (s.extended_flags_extension_supported) {
        extended_flags_feature.sType =
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_FLAGS_FEATURES_KHR;
    }

    void* feature_chain = nullptr;
    if (maintenance5_query_available) {
        maintenance5_feature.pNext = feature_chain;
        feature_chain = &maintenance5_feature;
    }
    if (s.extended_flags_extension_supported) {
        extended_flags_feature.pNext = feature_chain;
        feature_chain = &extended_flags_feature;
    }
    if (s.pipeline_binary_extension_supported) {
        pipeline_binary_feature.pNext = feature_chain;
        feature_chain = &pipeline_binary_feature;
    }
    if (s.executable_extension_supported) {
        executable_feature.pNext = feature_chain;
        feature_chain = &executable_feature;
    }
    if (s.integer_dot_product_query_available) {
        dot_product_feature.pNext = feature_chain;
        feature_chain = &dot_product_feature;
    }
    if (s.subgroup_size_control_query_available) {
        subgroup_size_feature.pNext = feature_chain;
        feature_chain = &subgroup_size_feature;
    }
    if (feature_chain != nullptr) {
        VkPhysicalDeviceFeatures2 features{};
        features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features.pNext = feature_chain;
        vkGetPhysicalDeviceFeatures2(s.physical, &features);
    }

    s.subgroup_size_control_supported =
        s.subgroup_size_control_query_available &&
        subgroup_size_feature.subgroupSizeControl == VK_TRUE;
    s.compute_full_subgroups_supported =
        s.subgroup_size_control_query_available &&
        subgroup_size_feature.computeFullSubgroups == VK_TRUE;
    s.integer_dot_product_supported =
        s.integer_dot_product_query_available &&
        dot_product_feature.shaderIntegerDotProduct == VK_TRUE;
    s.executable_feature_supported =
        s.executable_extension_supported &&
        executable_feature.pipelineExecutableInfo == VK_TRUE;
    s.maintenance5_feature_supported =
        maintenance5_query_available &&
        maintenance5_feature.maintenance5 == VK_TRUE;
    s.extended_flags_feature_supported =
        s.extended_flags_extension_supported &&
        extended_flags_feature.extendedFlags == VK_TRUE;
    s.pipeline_binary_feature_supported =
        s.pipeline_binary_extension_supported &&
        pipeline_binary_feature.pipelineBinaries == VK_TRUE;
    s.pipeline_binary_dependency_satisfied =
        physical_core_14_or_newer &&
        s.pipeline_binary_extension_supported &&
        s.pipeline_binary_feature_supported &&
        s.extended_flags_extension_supported &&
        s.extended_flags_feature_supported &&
        s.maintenance5_feature_supported;
    s.pipeline_binary_properties_internal_cache =
        pipeline_binary_properties.pipelineBinaryInternalCache == VK_TRUE;
    s.pipeline_binary_properties_internal_cache_control =
        pipeline_binary_properties.pipelineBinaryInternalCacheControl == VK_TRUE;
    s.pipeline_binary_properties_prefers_internal_cache =
        pipeline_binary_properties.pipelineBinaryPrefersInternalCache == VK_TRUE;
    s.pipeline_binary_properties_precompiled_internal_cache =
        pipeline_binary_properties.pipelineBinaryPrecompiledInternalCache == VK_TRUE;
    s.pipeline_binary_properties_compressed_data =
        pipeline_binary_properties.pipelineBinaryCompressedData == VK_TRUE;

    s.subgroup_sweep_records.clear();
    const bool required_compute_size_supported =
        s.compiler_parallel_invocations &&
        !s.compiler_dot_product_workload &&
        s.subgroup_size_control_supported &&
        (s.subgroup_size_control_properties.requiredSubgroupSizeStages &
         VK_SHADER_STAGE_COMPUTE_BIT) != 0U;
    if (required_compute_size_supported) {
        const std::uint32_t minimum =
            s.subgroup_size_control_properties.minSubgroupSize;
        const std::uint32_t maximum =
            s.subgroup_size_control_properties.maxSubgroupSize;
        for (std::uint32_t size = minimum;
             size > 0U && size <= maximum && size <= s.compiler_workgroup_size;
             size <<= 1U) {
            const std::uint32_t subgroup_count =
                s.compiler_workgroup_size % size == 0U
                    ? s.compiler_workgroup_size / size : UINT32_MAX;
            // The baseline pipeline already measures the driver's default
            // subgroup size. Only compile distinct required-size candidates.
            if (size != s.subgroup_properties.subgroupSize &&
                subgroup_count > 0U &&
                subgroup_count <= s.subgroup_size_control_properties
                                      .maxComputeWorkgroupSubgroups) {
                SubgroupSweepRecord record;
                record.required_size = size;
                s.subgroup_sweep_records.push_back(std::move(record));
            }
            if (size > maximum / 2U) break;
        }
    }
}

void load_pipeline_executable_functions(State& s) {
    if (s.device == VK_NULL_HANDLE) return;
    if (s.pipeline_binary_extension_enabled) {
        s.get_pipeline_key =
            reinterpret_cast<PFN_vkGetPipelineKeyKHR>(
                vkGetDeviceProcAddr(s.device, "vkGetPipelineKeyKHR"));
        s.create_pipeline_binaries =
            reinterpret_cast<PFN_vkCreatePipelineBinariesKHR>(
                vkGetDeviceProcAddr(s.device, "vkCreatePipelineBinariesKHR"));
        s.get_pipeline_binary_data =
            reinterpret_cast<PFN_vkGetPipelineBinaryDataKHR>(
                vkGetDeviceProcAddr(s.device, "vkGetPipelineBinaryDataKHR"));
        s.destroy_pipeline_binary =
            reinterpret_cast<PFN_vkDestroyPipelineBinaryKHR>(
                vkGetDeviceProcAddr(s.device, "vkDestroyPipelineBinaryKHR"));
        s.pipeline_binary_functions_loaded =
            s.get_pipeline_key != nullptr &&
            s.create_pipeline_binaries != nullptr &&
            s.get_pipeline_binary_data != nullptr &&
            s.destroy_pipeline_binary != nullptr;
    }
    if (s.executable_extension_enabled) {
        s.get_executable_properties =
            reinterpret_cast<PFN_vkGetPipelineExecutablePropertiesKHR>(
                vkGetDeviceProcAddr(s.device, "vkGetPipelineExecutablePropertiesKHR"));
        s.get_executable_statistics =
            reinterpret_cast<PFN_vkGetPipelineExecutableStatisticsKHR>(
                vkGetDeviceProcAddr(s.device, "vkGetPipelineExecutableStatisticsKHR"));
        s.get_executable_representations =
            reinterpret_cast<PFN_vkGetPipelineExecutableInternalRepresentationsKHR>(
                vkGetDeviceProcAddr(
                    s.device, "vkGetPipelineExecutableInternalRepresentationsKHR"));
        s.executable_functions_loaded =
            s.get_executable_properties != nullptr &&
            s.get_executable_statistics != nullptr &&
            s.get_executable_representations != nullptr;
    }
#if defined(VK_AMD_shader_info)
    if (s.amd_shader_info_enabled) {
        s.get_shader_info_amd =
            reinterpret_cast<PFN_vkGetShaderInfoAMD>(
                vkGetDeviceProcAddr(s.device, "vkGetShaderInfoAMD"));
        s.amd_shader_info_function_loaded =
            s.get_shader_info_amd != nullptr;
    }
#endif
}

void collect_pipeline_executable_diagnostics(
    State& s, const VkComputePipelineCreateInfo& base_pipeline_info) {
    if (!s.executable_functions_loaded || s.device == VK_NULL_HANDLE) return;

    VkComputePipelineCreateInfo capture_info = base_pipeline_info;
    capture_info.pNext = nullptr;
    capture_info.flags |=
        VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR |
        VK_PIPELINE_CREATE_CAPTURE_INTERNAL_REPRESENTATIONS_BIT_KHR;
    s.executable_capture_pipeline_result = vkCreateComputePipelines(
        s.device, VK_NULL_HANDLE, 1U, &capture_info, nullptr,
        &s.executable_capture_pipeline);
    s.executable_capture_pipeline_created =
        s.executable_capture_pipeline_result == VK_SUCCESS &&
        s.executable_capture_pipeline != VK_NULL_HANDLE;
    if (!s.executable_capture_pipeline_created) return;

    VkPipelineInfoKHR pipeline_info{};
    pipeline_info.sType = VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR;
    pipeline_info.pipeline = s.executable_capture_pipeline;

    std::uint32_t executable_count = 0U;
    s.executable_properties_result = s.get_executable_properties(
        s.device, &pipeline_info, &executable_count, nullptr);
    if (s.executable_properties_result != VK_SUCCESS ||
        executable_count == 0U) return;
    executable_count = std::min(executable_count, kMaxExecutableRecords);
    std::vector<VkPipelineExecutablePropertiesKHR> properties(executable_count);
    for (auto& property : properties) {
        property.sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR;
    }
    s.executable_properties_result = s.get_executable_properties(
        s.device, &pipeline_info, &executable_count, properties.data());
    if (s.executable_properties_result != VK_SUCCESS &&
        s.executable_properties_result != VK_INCOMPLETE) return;

    s.executable_records.clear();
    s.executable_records.reserve(executable_count);
    s.executable_payload_exported_bytes = 0U;
    s.executable_payload_exported_count = 0U;
    std::size_t representation_capture_bytes = 0U;
    std::size_t representation_export_bytes = 0U;
    s.executable_properties_available = true;
    for (std::uint32_t executable_index = 0U;
         executable_index < executable_count; ++executable_index) {
        const auto& property = properties[executable_index];
        ExecutableRecord record;
        record.name = property.name;
        record.description = property.description;
        record.stages = static_cast<std::uint32_t>(property.stages);
        record.subgroup_size = property.subgroupSize;

        VkPipelineExecutableInfoKHR executable_info{};
        executable_info.sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR;
        executable_info.pipeline = s.executable_capture_pipeline;
        executable_info.executableIndex = executable_index;

        std::uint32_t statistic_count = 0U;
        s.executable_statistics_result = s.get_executable_statistics(
            s.device, &executable_info, &statistic_count, nullptr);
        if (s.executable_statistics_result == VK_SUCCESS &&
            statistic_count > 0U) {
            statistic_count =
                std::min(statistic_count, kMaxExecutableStatistics);
            std::vector<VkPipelineExecutableStatisticKHR> statistics(
                statistic_count);
            for (auto& statistic : statistics) {
                statistic.sType =
                    VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR;
            }
            s.executable_statistics_result = s.get_executable_statistics(
                s.device, &executable_info, &statistic_count,
                statistics.data());
            if (s.executable_statistics_result == VK_SUCCESS ||
                s.executable_statistics_result == VK_INCOMPLETE) {
                for (std::uint32_t i = 0U; i < statistic_count; ++i) {
                    ExecutableStatisticRecord item;
                    item.name = statistics[i].name;
                    item.description = statistics[i].description;
                    item.value = statistic_value_string(statistics[i]);
                    record.statistics.push_back(std::move(item));
                }
            }
        }

        std::uint32_t representation_count = 0U;
        s.executable_representations_result =
            s.get_executable_representations(
                s.device, &executable_info, &representation_count, nullptr);
        if (s.executable_representations_result == VK_SUCCESS &&
            representation_count > 0U) {
            representation_count = std::min(
                representation_count, kMaxExecutableRepresentations);
            std::vector<VkPipelineExecutableInternalRepresentationKHR>
                representations(representation_count);
            for (auto& representation : representations) {
                representation.sType =
                    VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INTERNAL_REPRESENTATION_KHR;
            }
            s.executable_representations_result =
                s.get_executable_representations(
                    s.device, &executable_info, &representation_count,
                    representations.data());
            if (s.executable_representations_result == VK_SUCCESS ||
                s.executable_representations_result == VK_INCOMPLETE) {
                std::vector<std::vector<std::uint8_t>> representation_data(
                    representation_count);
                std::vector<std::uint8_t> capture_skipped(
                    representation_count, 0U);
                for (std::uint32_t i = 0U; i < representation_count; ++i) {
                    const std::uint64_t required_size =
                        representations[i].dataSize;
                    const std::size_t remaining_capture_bytes =
                        kMaxRepresentationCaptureBytes - representation_capture_bytes;
                    if (required_size > 0U &&
                        required_size <=
                            static_cast<std::uint64_t>(remaining_capture_bytes)) {
                        const std::size_t capture_size =
                            static_cast<std::size_t>(required_size);
                        representation_data[i].resize(capture_size);
                        representations[i].pData =
                            representation_data[i].data();
                        representations[i].dataSize = required_size;
                        representation_capture_bytes += capture_size;
                    } else {
                        capture_skipped[i] = required_size > 0U ? 1U : 0U;
                        representations[i].pData = nullptr;
                    }
                }
                const std::uint32_t requested_count = representation_count;
                s.executable_representations_result =
                    s.get_executable_representations(
                        s.device, &executable_info, &representation_count,
                        representations.data());
                const bool usable =
                    s.executable_representations_result == VK_SUCCESS ||
                    s.executable_representations_result == VK_INCOMPLETE;
                if (usable) {
                    for (std::uint32_t i = 0U;
                         i < std::min(representation_count, requested_count);
                         ++i) {
                        ExecutableRepresentationRecord item;
                        item.name = representations[i].name;
                        item.description = representations[i].description;
                        item.is_text = representations[i].isText == VK_TRUE;
                        item.data_size = representations[i].dataSize;
                        item.data_retrieved = !representation_data[i].empty();
                        item.capture_truncated = capture_skipped[i] != 0U;
                        const std::size_t available = std::min(
                            static_cast<std::size_t>(item.data_size),
                            representation_data[i].size());
                        if (item.data_retrieved && available > 0U) {
                            const std::size_t remaining_export_bytes =
                                kMaxRepresentationExportBytes - representation_export_bytes;
                            const std::size_t export_size =
                                std::min(available, remaining_export_bytes);
                            if (export_size > 0U) {
                                item.data_base64 = base64_encode(
                                    representation_data[i].data(), export_size);
                                item.data_exported = !item.data_base64.empty();
                                item.data_exported_bytes = export_size;
                                representation_export_bytes += export_size;
                                s.executable_payload_exported_bytes +=
                                    static_cast<std::uint64_t>(export_size);
                                if (item.data_exported) {
                                    ++s.executable_payload_exported_count;
                                }
                            }
                            item.data_export_truncated = export_size < available;
                        }
                        if (item.is_text && item.data_retrieved) {
                            const std::size_t preview_size = std::min(
                                available, kMaxRepresentationPreviewBytes);
                            item.text_preview.assign(
                                reinterpret_cast<const char*>(
                                    representation_data[i].data()),
                                preview_size);
                            while (!item.text_preview.empty() &&
                                   item.text_preview.back() == '\0') {
                                item.text_preview.pop_back();
                            }
                            item.preview_truncated =
                                available > kMaxRepresentationPreviewBytes;
                        }
                        record.representations.push_back(std::move(item));
                    }
                }
            }
        }
        s.executable_records.push_back(std::move(record));
    }
}


void collect_pipeline_binary_diagnostics(
    State& s, const VkComputePipelineCreateInfo& base_pipeline_info) {
    if (!s.pipeline_binary_extension_enabled ||
        !s.pipeline_binary_functions_loaded ||
        s.device == VK_NULL_HANDLE ||
        s.pipeline_binary_capture_pipeline == VK_NULL_HANDLE) return;

    s.pipeline_binary_capture_attempted = true;
    VkComputePipelineCreateInfo compute_info = base_pipeline_info;
    VkPipelineCreateInfoKHR generic_info{};
    generic_info.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATE_INFO_KHR;
    generic_info.pNext = &compute_info;

    const auto key_to_hex = [](const VkPipelineBinaryKeyKHR& key) {
        std::ostringstream hex;
        hex << std::hex << std::setfill('0');
        const std::uint32_t count =
            std::min(key.keySize, VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR);
        for (std::uint32_t i = 0U; i < count; ++i)
            hex << std::setw(2) << static_cast<unsigned>(key.key[i]);
        return hex.str();
    };

    VkPipelineBinaryKeyKHR pipeline_key{};
    pipeline_key.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR;
    s.pipeline_binary_key_result =
        s.get_pipeline_key(s.device, &generic_info, &pipeline_key);
    if (s.pipeline_binary_key_result != VK_SUCCESS ||
        pipeline_key.keySize == 0U ||
        pipeline_key.keySize > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR) return;
    s.pipeline_binary_key_hex = key_to_hex(pipeline_key);

    // Query the number first: a single pipeline may produce several binary
    // objects, so assuming one handle would silently discard valid payloads.
    VkPipelineBinaryCreateInfoKHR create_info{};
    create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_CREATE_INFO_KHR;
    create_info.pipeline = s.pipeline_binary_capture_pipeline;
    create_info.pPipelineCreateInfo = nullptr;

    VkPipelineBinaryHandlesInfoKHR count_info{};
    count_info.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_HANDLES_INFO_KHR;
    count_info.pipelineBinaryCount = 0U;
    count_info.pPipelineBinaries = nullptr;
    s.pipeline_binary_count_result = s.create_pipeline_binaries(
        s.device, &create_info, nullptr, &count_info);
    s.pipeline_binary_reported_count = count_info.pipelineBinaryCount;
    if (s.pipeline_binary_count_result != VK_SUCCESS ||
        count_info.pipelineBinaryCount == 0U) return;

    constexpr std::uint32_t kMaxPipelineBinaryHandles = 16U;
    const std::uint32_t requested_handles =
        std::min(count_info.pipelineBinaryCount, kMaxPipelineBinaryHandles);
    if (requested_handles < count_info.pipelineBinaryCount) {
        s.pipeline_binary_payload_truncated = true;
    }
    s.pipeline_binaries.resize(requested_handles, VK_NULL_HANDLE);

    VkPipelineBinaryHandlesInfoKHR handles{};
    handles.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_HANDLES_INFO_KHR;
    handles.pipelineBinaryCount = requested_handles;
    handles.pPipelineBinaries = s.pipeline_binaries.data();
    s.pipeline_binary_create_result = s.create_pipeline_binaries(
        s.device, &create_info, nullptr, &handles);
    if (s.pipeline_binary_create_result != VK_SUCCESS &&
        s.pipeline_binary_create_result != VK_INCOMPLETE) {
        s.pipeline_binaries.clear();
        return;
    }
    if (handles.pipelineBinaryCount > s.pipeline_binaries.size()) {
        handles.pipelineBinaryCount =
            static_cast<std::uint32_t>(s.pipeline_binaries.size());
        s.pipeline_binary_payload_truncated = true;
    }
    s.pipeline_binaries.resize(handles.pipelineBinaryCount);
    s.pipeline_binaries.erase(
        std::remove(
            s.pipeline_binaries.begin(), s.pipeline_binaries.end(),
            VK_NULL_HANDLE),
        s.pipeline_binaries.end());
    s.pipeline_binary_created = !s.pipeline_binaries.empty();
    if (s.pipeline_binary_create_result == VK_INCOMPLETE) {
        s.pipeline_binary_payload_truncated = true;
    }
    if (!s.pipeline_binary_created) return;

    std::size_t exported_total = 0U;
    s.pipeline_binary_records.clear();
    s.pipeline_binary_records.reserve(s.pipeline_binaries.size());
    for (const VkPipelineBinaryKHR binary : s.pipeline_binaries) {
        PipelineBinaryRecord record{};
        VkPipelineBinaryDataInfoKHR data_info{};
        data_info.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_DATA_INFO_KHR;
        data_info.pipelineBinary = binary;

        VkPipelineBinaryKeyKHR binary_key{};
        binary_key.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR;
        std::size_t required_size = 0U;
        record.size_result = s.get_pipeline_binary_data(
            s.device, &data_info, &binary_key, &required_size, nullptr);
        record.reported_size = required_size;
        record.key_hex = key_to_hex(binary_key);
        if (required_size <=
            std::numeric_limits<std::size_t>::max() - s.pipeline_binary_reported_size) {
            s.pipeline_binary_reported_size += required_size;
        } else {
            record.truncated = true;
            s.pipeline_binary_payload_truncated = true;
        }

        if (record.size_result == VK_SUCCESS && required_size > 0U) {
            const std::size_t remaining =
                kMaxPipelineBinaryCaptureBytes - exported_total;
            if (required_size > remaining) {
                record.truncated = true;
                s.pipeline_binary_payload_truncated = true;
            } else {
                record.data.resize(required_size);
                std::size_t actual_size = record.data.size();
                record.data_result = s.get_pipeline_binary_data(
                    s.device, &data_info, &binary_key,
                    &actual_size, record.data.data());
                if (record.data_result == VK_SUCCESS ||
                    record.data_result == VK_INCOMPLETE) {
                    if (actual_size > record.data.size()) {
                        actual_size = record.data.size();
                        record.truncated = true;
                    }
                    if (record.data_result == VK_INCOMPLETE) {
                        record.truncated = true;
                    }
                    record.data.resize(actual_size);
                    exported_total += actual_size;
                    s.pipeline_binary_exported_bytes += actual_size;
                    s.pipeline_binary_data_captured =
                        s.pipeline_binary_data_captured || !record.data.empty();
                    s.pipeline_binary_data_key_hex = key_to_hex(binary_key);
                } else {
                    record.data.clear();
                }
            }
        }
        if (record.truncated) {
            s.pipeline_binary_payload_truncated = true;
        }
        s.pipeline_binary_records.push_back(std::move(record));
    }
}

void collect_amd_shader_info(State& s) {
#if defined(VK_AMD_shader_info)
    if (!s.amd_shader_info_function_loaded ||
        s.device == VK_NULL_HANDLE || s.pipeline == VK_NULL_HANDLE) {
        return;
    }

    VkShaderStatisticsInfoAMD statistics{};
    std::size_t statistics_size = sizeof(statistics);
    s.amd_shader_info_statistics_result = s.get_shader_info_amd(
        s.device, s.pipeline, VK_SHADER_STAGE_COMPUTE_BIT,
        VK_SHADER_INFO_TYPE_STATISTICS_AMD, &statistics_size, &statistics);
    if (s.amd_shader_info_statistics_result == VK_SUCCESS &&
        statistics_size >= sizeof(statistics)) {
        s.amd_shader_info_statistics_available = true;
        s.amd_vgpr_used = statistics.resourceUsage.numUsedVgprs;
        s.amd_sgpr_used = statistics.resourceUsage.numUsedSgprs;
        s.amd_lds_size_per_local_workgroup =
            statistics.resourceUsage.ldsSizePerLocalWorkGroup;
        s.amd_lds_usage_size_bytes =
            statistics.resourceUsage.ldsUsageSizeInBytes;
        s.amd_scratch_memory_usage_size_bytes =
            statistics.resourceUsage.scratchMemUsageInBytes;
        s.amd_physical_vgprs = statistics.numPhysicalVgprs;
        s.amd_physical_sgprs = statistics.numPhysicalSgprs;
        s.amd_available_vgprs = statistics.numAvailableVgprs;
        s.amd_available_sgprs = statistics.numAvailableSgprs;
        for (std::size_t i = 0U; i < 3U; ++i) {
            s.amd_workgroup_size[i] = statistics.computeWorkGroupSize[i];
        }
    }

    std::size_t binary_required = 0U;
    s.amd_shader_info_binary_size_result = s.get_shader_info_amd(
        s.device, s.pipeline, VK_SHADER_STAGE_COMPUTE_BIT,
        VK_SHADER_INFO_TYPE_BINARY_AMD, &binary_required, nullptr);
    s.amd_shader_binary_size = binary_required;
    if ((s.amd_shader_info_binary_size_result == VK_SUCCESS ||
         s.amd_shader_info_binary_size_result == VK_INCOMPLETE) &&
        binary_required > 0U &&
        binary_required <= kMaxAmdShaderInfoCaptureBytes) {
        std::vector<std::uint8_t> binary(binary_required);
        std::size_t actual_size = binary.size();
        s.amd_shader_info_binary_result = s.get_shader_info_amd(
            s.device, s.pipeline, VK_SHADER_STAGE_COMPUTE_BIT,
            VK_SHADER_INFO_TYPE_BINARY_AMD, &actual_size, binary.data());
        if (s.amd_shader_info_binary_result == VK_SUCCESS ||
            s.amd_shader_info_binary_result == VK_INCOMPLETE) {
            actual_size = std::min(actual_size, binary.size());
            s.amd_shader_info_binary_available = actual_size > 0U;
            const std::size_t preview_size = std::min(
                actual_size, kMaxAmdShaderInfoBinaryPreviewBytes);
            std::ostringstream hex;
            hex << std::hex << std::setfill('0');
            for (std::size_t i = 0U; i < preview_size; ++i) {
                hex << std::setw(2) << static_cast<unsigned>(binary[i]);
            }
            s.amd_shader_binary_preview_hex = hex.str();
            s.amd_shader_info_binary_truncated = actual_size > preview_size;
        }
    } else if (binary_required > kMaxAmdShaderInfoCaptureBytes) {
        s.amd_shader_info_binary_truncated = true;
    }

    std::size_t disassembly_required = 0U;
    s.amd_shader_info_disassembly_size_result = s.get_shader_info_amd(
        s.device, s.pipeline, VK_SHADER_STAGE_COMPUTE_BIT,
        VK_SHADER_INFO_TYPE_DISASSEMBLY_AMD, &disassembly_required, nullptr);
    s.amd_shader_disassembly_size = disassembly_required;
    if ((s.amd_shader_info_disassembly_size_result == VK_SUCCESS ||
         s.amd_shader_info_disassembly_size_result == VK_INCOMPLETE) &&
        disassembly_required > 0U &&
        disassembly_required <= kMaxAmdShaderInfoCaptureBytes) {
        std::vector<char> disassembly(disassembly_required, char{0});
        std::size_t actual_size = disassembly.size();
        s.amd_shader_info_disassembly_result = s.get_shader_info_amd(
            s.device, s.pipeline, VK_SHADER_STAGE_COMPUTE_BIT,
            VK_SHADER_INFO_TYPE_DISASSEMBLY_AMD, &actual_size,
            disassembly.data());
        if (s.amd_shader_info_disassembly_result == VK_SUCCESS ||
            s.amd_shader_info_disassembly_result == VK_INCOMPLETE) {
            actual_size = std::min(actual_size, disassembly.size());
            const auto null_position = std::find(
                disassembly.begin(),
                disassembly.begin() + static_cast<std::ptrdiff_t>(actual_size),
                char{0});
            const std::size_t text_size = static_cast<std::size_t>(
                std::distance(disassembly.begin(), null_position));
            const std::size_t preview_size = std::min(
                text_size, kMaxAmdShaderInfoTextPreviewBytes);
            if (preview_size > 0U) {
                s.amd_shader_disassembly_preview.assign(
                    disassembly.data(), preview_size);
                s.amd_shader_info_disassembly_available = true;
            }
            s.amd_shader_info_disassembly_truncated = text_size > preview_size;
        }
    } else if (disassembly_required > kMaxAmdShaderInfoCaptureBytes) {
        s.amd_shader_info_disassembly_truncated = true;
    }
#endif
}

bool execute(State& s) {
    s.stage = "create_instance";
    std::uint32_t loader_api_version = VK_API_VERSION_1_1;
    s.instance_version_result =
        vkEnumerateInstanceVersion(&loader_api_version);
    if (s.instance_version_result != VK_SUCCESS) {
        loader_api_version = VK_API_VERSION_1_1;
    }
    const bool loader_supports_core_14 =
        VK_VERSION_MAJOR(loader_api_version) > 1U ||
        (VK_VERSION_MAJOR(loader_api_version) == 1U &&
         VK_VERSION_MINOR(loader_api_version) >= 4U);
    const bool loader_supports_core_13 =
        VK_VERSION_MAJOR(loader_api_version) > 1U ||
        (VK_VERSION_MAJOR(loader_api_version) == 1U &&
         VK_VERSION_MINOR(loader_api_version) >= 3U);
    s.instance_api_version = loader_supports_core_14
        ? VK_MAKE_VERSION(1U, 4U, 0U)
        : (loader_supports_core_13 ? VK_API_VERSION_1_3 : VK_API_VERSION_1_1);

    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "RIFT A840 bounded compute probe";
    app.applicationVersion = VK_MAKE_VERSION(0, 4, 0);
    app.pEngineName = "RIFT";
    app.engineVersion = VK_MAKE_VERSION(0, 4, 0);
    app.apiVersion = s.instance_api_version;

    VkInstanceCreateInfo instance_info{};
    instance_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instance_info.pApplicationInfo = &app;
    s.instance_result = vkCreateInstance(&instance_info, nullptr, &s.instance);
    s.instance_created =
        s.instance_result == VK_SUCCESS && s.instance != VK_NULL_HANDLE;
    if (!s.instance_created) return false;

    if (!choose_compute_device(s)) return false;
    if (s.compiler_requested) discover_pipeline_executable_support(s);
    if (s.compiler_dot_product_workload &&
        (!s.integer_dot_product_supported ||
         s.integer_dot_product_properties
             .integerDotProduct4x8BitPackedUnsignedAccelerated != VK_TRUE)) {
        s.stage = "packed_u8x4_unsigned_dot_product_not_accelerated";
        return false;
    }
    if (s.compiler_parallel_invocations &&
        (s.properties.limits.maxComputeWorkGroupSize[0] <
             s.compiler_workgroup_size ||
         s.properties.limits.maxComputeWorkGroupInvocations <
             s.compiler_workgroup_size ||
         s.properties.limits.maxComputeWorkGroupCount[0] <
             s.compiler_group_count ||
         s.properties.limits.maxStorageBufferRange < s.buffer_bytes)) {
        s.stage = "parallel_workload_exceeds_device_limits";
        return false;
    }

    s.stage = "create_logical_device";
    const float priority = 1.0F;
    VkDeviceQueueCreateInfo queue_info{};
    queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue_info.queueFamilyIndex = s.queue_family;
    queue_info.queueCount = 1U;
    queue_info.pQueuePriorities = &priority;

    VkPhysicalDeviceFeatures features{};
    VkDeviceCreateInfo device_info{};
    device_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    device_info.queueCreateInfoCount = 1U;
    device_info.pQueueCreateInfos = &queue_info;
    device_info.pEnabledFeatures = &features;
    VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR
        enabled_executable_feature{};
    VkPhysicalDevicePipelineBinaryFeaturesKHR enabled_pipeline_binary_feature{};
    VkPhysicalDeviceMaintenance5FeaturesKHR enabled_maintenance5_feature{};
    VkPhysicalDeviceExtendedFlagsFeaturesKHR enabled_extended_flags_feature{};
    VkPhysicalDeviceSubgroupSizeControlFeatures enabled_subgroup_size_feature{};
    VkPhysicalDeviceShaderIntegerDotProductFeatures enabled_dot_product_feature{};
    void* enabled_feature_chain = nullptr;
    std::vector<const char*> enabled_extensions;
    if (s.compiler_requested && s.executable_extension_supported &&
        s.executable_feature_supported) {
        enabled_executable_feature.sType =
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR;
        enabled_executable_feature.pipelineExecutableInfo = VK_TRUE;
        enabled_executable_feature.pNext = enabled_feature_chain;
        enabled_feature_chain = &enabled_executable_feature;
        enabled_extensions.push_back(
            VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME);
        s.executable_extension_enabled = true;
    }
    const bool instance_core_13 =
        VK_VERSION_MAJOR(s.instance_api_version) > 1U ||
        (VK_VERSION_MAJOR(s.instance_api_version) == 1U &&
         VK_VERSION_MINOR(s.instance_api_version) >= 3U);
    const bool instance_core_14 =
        VK_VERSION_MAJOR(s.instance_api_version) > 1U ||
        (VK_VERSION_MAJOR(s.instance_api_version) == 1U &&
         VK_VERSION_MINOR(s.instance_api_version) >= 4U);
    if (s.compiler_requested && s.pipeline_binary_dependency_satisfied &&
        instance_core_14) {
        enabled_maintenance5_feature.sType =
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR;
        enabled_maintenance5_feature.maintenance5 = VK_TRUE;
        enabled_maintenance5_feature.pNext = enabled_feature_chain;
        enabled_feature_chain = &enabled_maintenance5_feature;

        enabled_extended_flags_feature.sType =
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_FLAGS_FEATURES_KHR;
        enabled_extended_flags_feature.extendedFlags = VK_TRUE;
        enabled_extended_flags_feature.pNext = enabled_feature_chain;
        enabled_feature_chain = &enabled_extended_flags_feature;
        enabled_extensions.push_back(VK_KHR_EXTENDED_FLAGS_EXTENSION_NAME);
        s.extended_flags_extension_enabled = true;

        enabled_pipeline_binary_feature.sType =
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_BINARY_FEATURES_KHR;
        enabled_pipeline_binary_feature.pipelineBinaries = VK_TRUE;
        enabled_pipeline_binary_feature.pNext = enabled_feature_chain;
        enabled_feature_chain = &enabled_pipeline_binary_feature;
        enabled_extensions.push_back(VK_KHR_PIPELINE_BINARY_EXTENSION_NAME);
        s.pipeline_binary_extension_enabled = true;
    }
    if (s.compiler_parallel_invocations &&
        s.subgroup_size_control_supported) {
        enabled_subgroup_size_feature.sType =
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES;
        enabled_subgroup_size_feature.subgroupSizeControl = VK_TRUE;
        enabled_subgroup_size_feature.computeFullSubgroups =
            s.compute_full_subgroups_supported ? VK_TRUE : VK_FALSE;
        enabled_subgroup_size_feature.pNext = enabled_feature_chain;
        enabled_feature_chain = &enabled_subgroup_size_feature;
        s.subgroup_size_control_enabled = true;
        if (!instance_core_13 &&
            s.subgroup_size_control_extension_supported) {
            enabled_extensions.push_back(
                VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME);
        }
    }
    if (s.compiler_dot_product_workload &&
        s.integer_dot_product_supported) {
        enabled_dot_product_feature.sType =
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_FEATURES;
        enabled_dot_product_feature.shaderIntegerDotProduct = VK_TRUE;
        enabled_dot_product_feature.pNext = enabled_feature_chain;
        enabled_feature_chain = &enabled_dot_product_feature;
        s.integer_dot_product_enabled = true;
        if (!instance_core_13 &&
            s.integer_dot_product_extension_supported) {
            enabled_extensions.push_back(
                VK_KHR_SHADER_INTEGER_DOT_PRODUCT_EXTENSION_NAME);
        }
    }
    device_info.pNext = enabled_feature_chain;
#if defined(VK_AMD_shader_info)
    if (s.compiler_requested && s.amd_shader_info_supported) {
        enabled_extensions.push_back(VK_AMD_SHADER_INFO_EXTENSION_NAME);
        s.amd_shader_info_enabled = true;
    }
#endif
    device_info.enabledExtensionCount =
        static_cast<std::uint32_t>(enabled_extensions.size());
    device_info.ppEnabledExtensionNames =
        enabled_extensions.empty() ? nullptr : enabled_extensions.data();
    s.device_result = vkCreateDevice(s.physical, &device_info, nullptr, &s.device);
    s.device_created =
        s.device_result == VK_SUCCESS && s.device != VK_NULL_HANDLE;
    if (!s.device_created) return false;
    load_pipeline_executable_functions(s);
    vkGetDeviceQueue(s.device, s.queue_family, 0U, &s.queue);
    s.queue_retrieved = s.queue != VK_NULL_HANDLE;
    if (!s.queue_retrieved) return false;

    s.stage = "create_storage_buffer";
    VkBufferCreateInfo buffer_info{};
    buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buffer_info.size = s.buffer_bytes;
    buffer_info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    s.buffer_result = vkCreateBuffer(s.device, &buffer_info, nullptr, &s.buffer);
    s.buffer_created = s.buffer_result == VK_SUCCESS && s.buffer != VK_NULL_HANDLE;
    if (!s.buffer_created) return false;

    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(s.device, s.buffer, &requirements);
    VkPhysicalDeviceMemoryProperties memory_props{};
    vkGetPhysicalDeviceMemoryProperties(s.physical, &memory_props);
    s.memory_type = select_host_memory(
        memory_props, requirements.memoryTypeBits, s.memory_flags,
        s.memory_coherent);
    s.memory_type_found = s.memory_type != UINT32_MAX;
    if (!s.memory_type_found) return false;

    s.stage = "allocate_buffer_memory";
    VkMemoryAllocateInfo allocate_info{};
    allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate_info.allocationSize = requirements.size;
    allocate_info.memoryTypeIndex = s.memory_type;
    s.memory_result =
        vkAllocateMemory(s.device, &allocate_info, nullptr, &s.memory);
    s.memory_allocated = s.memory_result == VK_SUCCESS && s.memory != VK_NULL_HANDLE;
    if (!s.memory_allocated) return false;
    s.bind_result = vkBindBufferMemory(s.device, s.buffer, s.memory, 0U);
    s.buffer_bound = s.bind_result == VK_SUCCESS;
    if (!s.buffer_bound) return false;

    if (s.compiler_separate_input_output_buffers) {
        s.stage = "create_separate_output_buffer";
        s.output_buffer_result = vkCreateBuffer(
            s.device, &buffer_info, nullptr, &s.output_buffer);
        s.output_buffer_created =
            s.output_buffer_result == VK_SUCCESS &&
            s.output_buffer != VK_NULL_HANDLE;
        if (!s.output_buffer_created) return false;

        VkMemoryRequirements output_requirements{};
        vkGetBufferMemoryRequirements(
            s.device, s.output_buffer, &output_requirements);
        s.output_memory_type = select_host_memory(
            memory_props, output_requirements.memoryTypeBits,
            s.output_memory_flags, s.output_memory_coherent);
        s.output_memory_type_found =
            s.output_memory_type != UINT32_MAX;
        if (!s.output_memory_type_found) return false;

        VkMemoryAllocateInfo output_allocate_info{};
        output_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        output_allocate_info.allocationSize = output_requirements.size;
        output_allocate_info.memoryTypeIndex = s.output_memory_type;
        s.output_memory_result = vkAllocateMemory(
            s.device, &output_allocate_info, nullptr, &s.output_memory);
        s.output_memory_allocated =
            s.output_memory_result == VK_SUCCESS &&
            s.output_memory != VK_NULL_HANDLE;
        if (!s.output_memory_allocated) return false;

        s.output_bind_result = vkBindBufferMemory(
            s.device, s.output_buffer, s.output_memory, 0U);
        s.output_buffer_bound = s.output_bind_result == VK_SUCCESS;
        if (!s.output_buffer_bound) return false;
    }

    if (s.compiler_input_from_buffer) {
        s.stage = "upload_compiler_input";
        s.map_result = vkMapMemory(
            s.device, s.memory, 0U, VK_WHOLE_SIZE, 0U, &s.mapped);
        s.mapped_ok = s.map_result == VK_SUCCESS && s.mapped != nullptr;
        if (!s.mapped_ok) return false;
        if (s.compiler_parallel_invocations) {
            if (s.compiler_input_values.size() !=
                    s.compiler_invocation_count ||
                s.compiler_input_values.size() * sizeof(std::uint32_t) >
                    static_cast<std::size_t>(s.buffer_bytes)) {
                s.stage = "parallel_input_buffer_size_mismatch";
                return false;
            }
            std::memcpy(
                s.mapped, s.compiler_input_values.data(),
                s.compiler_input_values.size() * sizeof(std::uint32_t));
        } else {
            std::memcpy(s.mapped, &s.compiler_input, sizeof(s.compiler_input));
        }
        if (!s.memory_coherent) {
            VkMappedMemoryRange range{};
            range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
            range.memory = s.memory;
            range.size = VK_WHOLE_SIZE;
            s.flush_attempted = true;
            s.flush_result = vkFlushMappedMemoryRanges(s.device, 1U, &range);
            if (s.flush_result != VK_SUCCESS) return false;
        } else {
            s.flush_result = VK_SUCCESS;
        }
        s.compiler_input_uploaded = true;
    }

    s.stage = "create_descriptor";
    const std::uint32_t descriptor_binding_count =
        s.compiler_separate_input_output_buffers ? 2U : 1U;
    const std::uint32_t descriptor_set_count =
        s.compiler_separate_input_output_buffers ? 2U : 1U;
    VkDescriptorSetLayoutBinding bindings[2]{};
    for (std::uint32_t binding_index = 0U;
         binding_index < descriptor_binding_count; ++binding_index) {
        bindings[binding_index].binding = binding_index;
        bindings[binding_index].descriptorType =
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[binding_index].descriptorCount = 1U;
        bindings[binding_index].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo layout_info{};
    layout_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layout_info.bindingCount = descriptor_binding_count;
    layout_info.pBindings = bindings;
    s.set_layout_result = vkCreateDescriptorSetLayout(
        s.device, &layout_info, nullptr, &s.set_layout);
    s.set_layout_created =
        s.set_layout_result == VK_SUCCESS && s.set_layout != VK_NULL_HANDLE;
    if (!s.set_layout_created) return false;

    VkDescriptorPoolSize pool_size{};
    pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    pool_size.descriptorCount =
        descriptor_binding_count * descriptor_set_count;
    VkDescriptorPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.maxSets = descriptor_set_count;
    pool_info.poolSizeCount = 1U;
    pool_info.pPoolSizes = &pool_size;
    s.descriptor_pool_result = vkCreateDescriptorPool(
        s.device, &pool_info, nullptr, &s.descriptor_pool);
    s.descriptor_pool_created =
        s.descriptor_pool_result == VK_SUCCESS &&
        s.descriptor_pool != VK_NULL_HANDLE;
    if (!s.descriptor_pool_created) return false;

    VkDescriptorSetLayout set_layouts[2] = {s.set_layout, s.set_layout};
    VkDescriptorSet descriptor_sets[2] = {
        VK_NULL_HANDLE, VK_NULL_HANDLE};
    VkDescriptorSetAllocateInfo set_info{};
    set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    set_info.descriptorPool = s.descriptor_pool;
    set_info.descriptorSetCount = descriptor_set_count;
    set_info.pSetLayouts = set_layouts;
    s.descriptor_set_result =
        vkAllocateDescriptorSets(s.device, &set_info, descriptor_sets);
    s.descriptor_set = descriptor_sets[0];
    s.descriptor_set_reverse = descriptor_set_count == 2U
        ? descriptor_sets[1] : descriptor_sets[0];
    s.descriptor_set_allocated =
        s.descriptor_set_result == VK_SUCCESS &&
        s.descriptor_set != VK_NULL_HANDLE &&
        s.descriptor_set_reverse != VK_NULL_HANDLE;
    if (!s.descriptor_set_allocated) return false;

    VkDescriptorBufferInfo descriptor_buffers[4]{};
    descriptor_buffers[0].buffer = s.buffer;
    descriptor_buffers[0].range = s.buffer_bytes;
    descriptor_buffers[1].buffer =
        s.compiler_separate_input_output_buffers
            ? s.output_buffer : s.buffer;
    descriptor_buffers[1].range = s.buffer_bytes;
    descriptor_buffers[2].buffer =
        s.compiler_separate_input_output_buffers
            ? s.output_buffer : s.buffer;
    descriptor_buffers[2].range = s.buffer_bytes;
    descriptor_buffers[3].buffer = s.buffer;
    descriptor_buffers[3].range = s.buffer_bytes;

    const std::uint32_t descriptor_write_count =
        descriptor_binding_count * descriptor_set_count;
    VkWriteDescriptorSet writes[4]{};
    for (std::uint32_t write_index = 0U;
         write_index < descriptor_write_count; ++write_index) {
        const std::uint32_t set_index =
            write_index / descriptor_binding_count;
        const std::uint32_t binding_index =
            write_index % descriptor_binding_count;
        writes[write_index].sType =
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[write_index].dstSet =
            set_index == 0U ? s.descriptor_set : s.descriptor_set_reverse;
        writes[write_index].dstBinding = binding_index;
        writes[write_index].descriptorCount = 1U;
        writes[write_index].descriptorType =
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[write_index].pBufferInfo = &descriptor_buffers[write_index];
    }
    vkUpdateDescriptorSets(
        s.device, descriptor_write_count, writes, 0U, nullptr);

    s.stage = "create_shader_and_pipeline";
    VkShaderModuleCreateInfo shader_info{};
    shader_info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    const std::uint32_t* shader_data = s.shader_words.empty()
        ? rift::platform::kVulkanProbeComputeShader.data()
        : s.shader_words.data();
    const std::size_t shader_word_count = s.shader_words.empty()
        ? rift::platform::kVulkanProbeComputeShader.size()
        : s.shader_words.size();
    shader_info.codeSize = shader_word_count * sizeof(std::uint32_t);
    shader_info.pCode = shader_data;
    s.shader_result =
        vkCreateShaderModule(s.device, &shader_info, nullptr, &s.shader);
    s.shader_created =
        s.shader_result == VK_SUCCESS && s.shader != VK_NULL_HANDLE;
    if (!s.shader_created) return false;

    VkPipelineLayoutCreateInfo pipeline_layout_info{};
    pipeline_layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipeline_layout_info.setLayoutCount = 1U;
    pipeline_layout_info.pSetLayouts = &s.set_layout;
    s.pipeline_layout_result = vkCreatePipelineLayout(
        s.device, &pipeline_layout_info, nullptr, &s.pipeline_layout);
    s.pipeline_layout_created =
        s.pipeline_layout_result == VK_SUCCESS &&
        s.pipeline_layout != VK_NULL_HANDLE;
    if (!s.pipeline_layout_created) return false;

    VkPipelineShaderStageCreateInfo stage{};
    stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    stage.module = s.shader;
    stage.pName = s.entry_point_name.c_str();
    VkComputePipelineCreateInfo pipeline_info{};
    pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pipeline_info.stage = stage;
    pipeline_info.layout = s.pipeline_layout;
    s.pipeline_result = vkCreateComputePipelines(
        s.device, VK_NULL_HANDLE, 1U, &pipeline_info, nullptr, &s.pipeline);
    s.pipeline_created =
        s.pipeline_result == VK_SUCCESS && s.pipeline != VK_NULL_HANDLE;
    if (!s.pipeline_created) return false;
    if (s.compiler_requested) {
        collect_pipeline_executable_diagnostics(s, pipeline_info);
        collect_amd_shader_info(s);
    }
    if (s.compiler_requested && s.pipeline_binary_extension_enabled) {
        VkPipelineCreateFlags2CreateInfoKHR capture_data_flags{};
        capture_data_flags.sType =
            VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO_KHR;
        capture_data_flags.flags = VK_PIPELINE_CREATE_2_CAPTURE_DATA_BIT_KHR;
        VkComputePipelineCreateInfo binary_capture_info = pipeline_info;
        binary_capture_info.pNext = &capture_data_flags;
        s.pipeline_binary_capture_pipeline_result = vkCreateComputePipelines(
            s.device, VK_NULL_HANDLE, 1U, &binary_capture_info, nullptr,
            &s.pipeline_binary_capture_pipeline);
        s.pipeline_binary_capture_pipeline_created =
            s.pipeline_binary_capture_pipeline_result == VK_SUCCESS &&
            s.pipeline_binary_capture_pipeline != VK_NULL_HANDLE;
        if (s.pipeline_binary_capture_pipeline_created) {
            collect_pipeline_binary_diagnostics(s, binary_capture_info);
        }
    }

    std::uint32_t successful_sweep_variants = 0U;
    for (SubgroupSweepRecord& record : s.subgroup_sweep_records) {
        VkPipelineShaderStageRequiredSubgroupSizeCreateInfo required_size_info{};
        required_size_info.sType =
            VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO;
        required_size_info.requiredSubgroupSize = record.required_size;
        VkPipelineShaderStageCreateInfo subgroup_stage = stage;
        subgroup_stage.pNext = &required_size_info;
        subgroup_stage.flags = s.compute_full_subgroups_supported
            ? VK_PIPELINE_SHADER_STAGE_CREATE_REQUIRE_FULL_SUBGROUPS_BIT
            : 0U;

        VkComputePipelineCreateInfo subgroup_pipeline_info = pipeline_info;
        subgroup_pipeline_info.stage = subgroup_stage;
        record.pipeline_result = vkCreateComputePipelines(
            s.device, VK_NULL_HANDLE, 1U, &subgroup_pipeline_info,
            nullptr, &record.pipeline);
        if (record.pipeline_result == VK_SUCCESS &&
            record.pipeline != VK_NULL_HANDLE) {
            ++successful_sweep_variants;
            for (std::uint32_t dispatch = 0U;
                 dispatch < s.compiler_total_dispatch_count; ++dispatch) {
                for (std::uint32_t i = 0U;
                     i < s.compiler_invocation_count; ++i) {
                    std::uint32_t& expected = s.compiler_expected_values[i];
                    for (std::uint32_t operation = 0U;
                         operation < 64U; ++operation) {
                        expected = expected * 1664525U;
                        expected = expected + 1013904223U;
                        expected = expected ^ 0x9e3779b9U;
                    }
                }
            }
        }
    }
    s.expected_value = s.compiler_expected_values.empty()
        ? s.expected_value : s.compiler_expected_values.front();

    s.stage = "record_compute_command";
    VkCommandPoolCreateInfo command_pool_info{};
    command_pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    command_pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    command_pool_info.queueFamilyIndex = s.queue_family;
    s.command_pool_result = vkCreateCommandPool(
        s.device, &command_pool_info, nullptr, &s.command_pool);
    s.command_pool_created =
        s.command_pool_result == VK_SUCCESS &&
        s.command_pool != VK_NULL_HANDLE;
    if (!s.command_pool_created) return false;

    VkCommandBufferAllocateInfo command_allocate{};
    command_allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    command_allocate.commandPool = s.command_pool;
    command_allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_allocate.commandBufferCount = 1U;
    s.command_buffer_result = vkAllocateCommandBuffers(
        s.device, &command_allocate, &s.command_buffer);
    s.command_buffer_allocated =
        s.command_buffer_result == VK_SUCCESS &&
        s.command_buffer != VK_NULL_HANDLE;
    if (!s.command_buffer_allocated) return false;

    s.stage = "create_benchmark_resources";
    if (s.timestamps_supported) {
        VkQueryPoolCreateInfo query_info{};
        query_info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        query_info.queryType = VK_QUERY_TYPE_TIMESTAMP;
        query_info.queryCount =
            2U * s.compiler_timestamp_sample_count *
            (1U + successful_sweep_variants);
        s.timestamp_values.resize(query_info.queryCount);
        s.timestamp_pool_result = vkCreateQueryPool(
            s.device, &query_info, nullptr, &s.timestamp_query_pool);
        s.timestamp_query_pool_created =
            s.timestamp_pool_result == VK_SUCCESS &&
            s.timestamp_query_pool != VK_NULL_HANDLE;
    }

    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    s.command_begin_result = vkBeginCommandBuffer(s.command_buffer, &begin);
    if (s.command_begin_result != VK_SUCCESS) return false;

    vkCmdBindPipeline(
        s.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeline);
    vkCmdBindDescriptorSets(
        s.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
        s.pipeline_layout, 0U, 1U, &s.descriptor_set, 0U, nullptr);

    if (s.compiler_input_from_buffer) {
        VkBufferMemoryBarrier host_input_dependency{};
        host_input_dependency.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        host_input_dependency.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
        host_input_dependency.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        host_input_dependency.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        host_input_dependency.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        host_input_dependency.buffer = s.buffer;
        host_input_dependency.offset = 0U;
        host_input_dependency.size = s.buffer_bytes;
        vkCmdPipelineBarrier(
            s.command_buffer,
            VK_PIPELINE_STAGE_HOST_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0U, 0U, nullptr, 1U, &host_input_dependency, 0U, nullptr);
    }

    // One warm-up dispatch is excluded from the measured batch.
    vkCmdDispatch(s.command_buffer, s.compiler_group_count, 1U, 1U);
    VkMemoryBarrier warmup_dependency{};
    warmup_dependency.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    warmup_dependency.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    warmup_dependency.dstAccessMask =
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(
        s.command_buffer,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0U, 1U, &warmup_dependency, 0U, nullptr, 0U, nullptr);

    if (s.timestamp_query_pool_created) {
        vkCmdResetQueryPool(
            s.command_buffer, s.timestamp_query_pool, 0U,
            static_cast<std::uint32_t>(s.timestamp_values.size()));
    }

    const std::uint32_t timed_dispatches =
        s.compiler_requested ? s.compiler_timed_dispatch_count
                             : kBenchmarkDispatchCount;
    const auto record_compute_dependency = [&s]() {
        VkMemoryBarrier dependency{};
        dependency.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        dependency.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        dependency.dstAccessMask =
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(
            s.command_buffer,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0U, 1U, &dependency, 0U, nullptr, 0U, nullptr);
    };
    // The warm-up dispatch above already read s.buffer and wrote output_buffer.
    // Timed dispatches must therefore consume that warm-up result first, then
    // continue ping-ponging the latest value between the two allocations.
    bool latest_is_output_buffer = s.compiler_separate_input_output_buffers;
    const auto record_dispatch = [&]() {
        if (s.compiler_separate_input_output_buffers) {
            const VkDescriptorSet active_set = latest_is_output_buffer
                ? s.descriptor_set_reverse : s.descriptor_set;
            vkCmdBindDescriptorSets(
                s.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                s.pipeline_layout, 0U, 1U, &active_set, 0U, nullptr);
        }
        vkCmdDispatch(s.command_buffer, s.compiler_group_count, 1U, 1U);
        if (s.compiler_separate_input_output_buffers) {
            latest_is_output_buffer = !latest_is_output_buffer;
        }
    };
    const auto record_host_visibility = [&s, &latest_is_output_buffer]() {
        VkBufferMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = s.compiler_separate_input_output_buffers &&
                                 latest_is_output_buffer
            ? s.output_buffer : s.buffer;
        barrier.size = s.buffer_bytes;
        vkCmdPipelineBarrier(
            s.command_buffer,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_HOST_BIT,
            0U, 0U, nullptr, 1U, &barrier, 0U, nullptr);
    };

    if (s.compiler_parallel_invocations) {
        // Each sample has its own timestamp pair. Sample-to-sample dependency
        // barriers are outside the measured interval; the 7 barriers inside
        // each 8-dispatch sample remain part of that sample's timing.
        for (std::uint32_t sample = 0U;
             sample < s.compiler_timestamp_sample_count; ++sample) {
            if (s.timestamp_query_pool_created) {
                vkCmdWriteTimestamp(
                    s.command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    s.timestamp_query_pool, 2U * sample);
            }
            for (std::uint32_t i = 0U; i < timed_dispatches; ++i) {
                record_dispatch();
                if (i + 1U < timed_dispatches) {
                    record_compute_dependency();
                }
            }
            if (s.timestamp_query_pool_created) {
                vkCmdWriteTimestamp(
                    s.command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                    s.timestamp_query_pool, 2U * sample + 1U);
            }
            if (sample + 1U < s.compiler_timestamp_sample_count) {
                record_compute_dependency();
            }
        }
        // Required-size variants are measured after the baseline, each with
        // their own five timestamp pairs. No variant changes baseline timing.
        std::uint32_t sweep_variant_index = 0U;
        for (SubgroupSweepRecord& record : s.subgroup_sweep_records) {
            if (record.pipeline == VK_NULL_HANDLE) continue;
            record_compute_dependency();
            vkCmdBindPipeline(
                s.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                record.pipeline);
            record_dispatch();
            record_compute_dependency();

            const std::uint32_t pair_base =
                2U * s.compiler_timestamp_sample_count *
                (1U + sweep_variant_index);
            record.query_pair_base = pair_base;
            for (std::uint32_t sample = 0U;
                 sample < s.compiler_timestamp_sample_count; ++sample) {
                const std::uint32_t query_start = pair_base + 2U * sample;
                if (s.timestamp_query_pool_created) {
                    vkCmdWriteTimestamp(
                        s.command_buffer,
                        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        s.timestamp_query_pool, query_start);
                }
                for (std::uint32_t dispatch = 0U;
                     dispatch < timed_dispatches; ++dispatch) {
                    record_dispatch();
                    if (dispatch + 1U < timed_dispatches) {
                        record_compute_dependency();
                    }
                }
                if (s.timestamp_query_pool_created) {
                    vkCmdWriteTimestamp(
                        s.command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                        s.timestamp_query_pool, query_start + 1U);
                }
                if (sample + 1U < s.compiler_timestamp_sample_count) {
                    record_compute_dependency();
                }
            }
            ++sweep_variant_index;
        }
        // Host visibility is deliberately outside all timestamp windows.
        record_host_visibility();
    } else {
        if (s.timestamp_query_pool_created) {
            vkCmdWriteTimestamp(
                s.command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                s.timestamp_query_pool, 0U);
        }
        for (std::uint32_t i = 0U; i < timed_dispatches; ++i) {
            vkCmdDispatch(s.command_buffer, s.compiler_group_count, 1U, 1U);
            if (i + 1U < timed_dispatches) {
                record_compute_dependency();
            }
        }
        record_host_visibility();
        if (s.timestamp_query_pool_created) {
            vkCmdWriteTimestamp(
                s.command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                s.timestamp_query_pool, 1U);
        }
    }
    s.final_output_is_output_buffer =
        s.compiler_separate_input_output_buffers &&
        latest_is_output_buffer;
    s.command_end_result = vkEndCommandBuffer(s.command_buffer);
    s.command_recorded = s.command_end_result == VK_SUCCESS;
    if (!s.command_recorded) return false;

    s.stage = "submit_and_wait";
    VkFenceCreateInfo fence_info{};
    fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    s.fence_result = vkCreateFence(s.device, &fence_info, nullptr, &s.fence);
    s.fence_created = s.fence_result == VK_SUCCESS && s.fence != VK_NULL_HANDLE;
    if (!s.fence_created) return false;

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1U;
    submit.pCommandBuffers = &s.command_buffer;
    const auto host_start = std::chrono::steady_clock::now();
    s.submit_result = vkQueueSubmit(s.queue, 1U, &submit, s.fence);
    s.queue_submitted = s.submit_result == VK_SUCCESS;
    if (!s.queue_submitted) return false;

    s.wait_result =
        vkWaitForFences(s.device, 1U, &s.fence, VK_TRUE, kFenceTimeoutNs);
    const auto host_end = std::chrono::steady_clock::now();
    const auto host_elapsed =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            host_end - host_start).count();
    if (host_elapsed > 0) {
        s.host_submit_wait_ns = static_cast<std::uint64_t>(host_elapsed);
    }
    s.fence_completed = s.wait_result == VK_SUCCESS;
    if (!s.fence_completed) return false;

    if (s.timestamp_query_pool_created &&
        s.timestamp_values.size() >=
            2U * s.compiler_timestamp_sample_count) {
        s.timestamp_result = vkGetQueryPoolResults(
            s.device, s.timestamp_query_pool, 0U,
            static_cast<std::uint32_t>(s.timestamp_values.size()),
            s.timestamp_values.size() * sizeof(std::uint64_t),
            s.timestamp_values.data(), sizeof(std::uint64_t),
            VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
        if (s.timestamp_result == VK_SUCCESS) {
            const std::uint64_t mask =
                s.timestamp_valid_bits >= 64U
                    ? UINT64_MAX
                    : ((std::uint64_t{1U} << s.timestamp_valid_bits) - 1U);
            bool samples_valid = true;
            for (std::uint32_t sample = 0U;
                 sample < s.compiler_timestamp_sample_count; ++sample) {
                const std::uint64_t ticks =
                    (s.timestamp_values[2U * sample + 1U] -
                     s.timestamp_values[2U * sample]) & mask;
                const long double elapsed_ns =
                    static_cast<long double>(ticks) *
                    static_cast<long double>(s.timestamp_period_ns);
                if (!std::isfinite(static_cast<double>(elapsed_ns)) ||
                    elapsed_ns <= 0.0L ||
                    elapsed_ns > static_cast<long double>(UINT64_MAX)) {
                    samples_valid = false;
                    break;
                }
                s.gpu_elapsed_ticks_samples.push_back(ticks);
                s.gpu_elapsed_ns_samples.push_back(
                    static_cast<std::uint64_t>(elapsed_ns));
            }
            if (samples_valid &&
                s.gpu_elapsed_ns_samples.size() ==
                    s.compiler_timestamp_sample_count) {
                std::vector<std::uint64_t> sorted_ns =
                    s.gpu_elapsed_ns_samples;
                std::vector<std::uint64_t> sorted_ticks =
                    s.gpu_elapsed_ticks_samples;
                std::sort(sorted_ns.begin(), sorted_ns.end());
                std::sort(sorted_ticks.begin(), sorted_ticks.end());
                const std::size_t median_index = sorted_ns.size() / 2U;
                s.gpu_elapsed_ns_min = sorted_ns.front();
                s.gpu_elapsed_ns = sorted_ns[median_index];
                s.gpu_elapsed_ns_max = sorted_ns.back();
                s.gpu_elapsed_ticks = sorted_ticks[median_index];
                for (const std::uint64_t value : s.gpu_elapsed_ns_samples) {
                    s.gpu_elapsed_ns_sum += value;
                }
                s.timestamp_result_available = true;
            } else {
                s.gpu_elapsed_ticks_samples.clear();
                s.gpu_elapsed_ns_samples.clear();
            }
        }

        const std::uint64_t sweep_mask =
            s.timestamp_valid_bits >= 64U
                ? UINT64_MAX
                : ((std::uint64_t{1U} << s.timestamp_valid_bits) - 1U);
        for (SubgroupSweepRecord& record : s.subgroup_sweep_records) {
            if (record.pipeline == VK_NULL_HANDLE) continue;
            bool valid = true;
            for (std::uint32_t sample = 0U;
                 sample < s.compiler_timestamp_sample_count; ++sample) {
                const std::uint32_t query =
                    record.query_pair_base + 2U * sample;
                const std::uint64_t ticks =
                    (s.timestamp_values[query + 1U] -
                     s.timestamp_values[query]) & sweep_mask;
                const long double elapsed_ns =
                    static_cast<long double>(ticks) *
                    static_cast<long double>(s.timestamp_period_ns);
                if (!std::isfinite(static_cast<double>(elapsed_ns)) ||
                    elapsed_ns <= 0.0L ||
                    elapsed_ns > static_cast<long double>(UINT64_MAX)) {
                    valid = false;
                    break;
                }
                record.sample_elapsed_ns.push_back(
                    static_cast<std::uint64_t>(elapsed_ns));
            }
            if (valid && record.sample_elapsed_ns.size() ==
                    s.compiler_timestamp_sample_count) {
                std::vector<std::uint64_t> sorted =
                    record.sample_elapsed_ns;
                std::sort(sorted.begin(), sorted.end());
                record.min_elapsed_ns = sorted.front();
                record.median_elapsed_ns = sorted[sorted.size() / 2U];
                record.max_elapsed_ns = sorted.back();
                record.timestamps_valid = true;
            } else {
                record.sample_elapsed_ns.clear();
            }
        }
    }

    s.stage = "readback";
    void* readback_data = nullptr;
    if (s.compiler_separate_input_output_buffers &&
        s.final_output_is_output_buffer) {
        s.output_map_result = vkMapMemory(
            s.device, s.output_memory, 0U, VK_WHOLE_SIZE, 0U,
            &s.mapped_output);
        s.output_mapped_ok =
            s.output_map_result == VK_SUCCESS && s.mapped_output != nullptr;
        if (!s.output_mapped_ok) return false;
        if (!s.output_memory_coherent) {
            VkMappedMemoryRange output_range{};
            output_range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
            output_range.memory = s.output_memory;
            output_range.size = VK_WHOLE_SIZE;
            s.output_invalidate_attempted = true;
            s.output_invalidate_result = vkInvalidateMappedMemoryRanges(
                s.device, 1U, &output_range);
            s.output_host_visible =
                s.output_invalidate_result == VK_SUCCESS;
        } else {
            s.output_invalidate_result = VK_SUCCESS;
            s.output_host_visible = true;
        }
        if (!s.output_host_visible) return false;
        readback_data = s.mapped_output;
        s.host_visible = true;
    } else {
        if (s.mapped == nullptr) {
            s.map_result =
                vkMapMemory(s.device, s.memory, 0U, VK_WHOLE_SIZE, 0U, &s.mapped);
            s.mapped_ok = s.map_result == VK_SUCCESS && s.mapped != nullptr;
        } else {
            s.map_result = VK_SUCCESS;
            s.mapped_ok = true;
        }
        if (!s.mapped_ok) return false;
        if (!s.memory_coherent) {
            VkMappedMemoryRange range{};
            range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
            range.memory = s.memory;
            range.size = VK_WHOLE_SIZE;
            s.invalidate_attempted = true;
            s.invalidate_result =
                vkInvalidateMappedMemoryRanges(s.device, 1U, &range);
            s.host_visible = s.invalidate_result == VK_SUCCESS;
        } else {
            s.host_visible = true;
        }
        if (!s.host_visible) return false;
        readback_data = s.mapped;
    }

    if (readback_data == nullptr) return false;
    std::memcpy(&s.readback, readback_data, sizeof(s.readback));
    if (s.compiler_parallel_invocations) {
        s.verified =
            s.compiler_expected_values.size() == s.compiler_invocation_count &&
            std::memcmp(
                readback_data, s.compiler_expected_values.data(),
                s.compiler_expected_values.size() * sizeof(std::uint32_t)) == 0;
    } else {
        s.verified = s.readback == s.expected_value;
    }
    if (s.mapped != nullptr) {
        vkUnmapMemory(s.device, s.memory);
        s.mapped = nullptr;
    }
    if (s.mapped_output != nullptr) {
        vkUnmapMemory(s.device, s.output_memory);
        s.mapped_output = nullptr;
    }
    s.stage = s.verified ? "verified" : "readback_mismatch";
    return s.verified;
}

void cleanup(State& s) noexcept {
    const bool device_lost =
        s.submit_result == VK_ERROR_DEVICE_LOST ||
        s.wait_result == VK_ERROR_DEVICE_LOST;
    if (s.device != VK_NULL_HANDLE &&
        ((s.queue_submitted && !s.fence_completed) || device_lost)) {
        s.cleanup_deferred = true;
        return;
    }

    if (s.device != VK_NULL_HANDLE) {
        if (s.mapped != nullptr && s.memory != VK_NULL_HANDLE) {
            vkUnmapMemory(s.device, s.memory);
            s.mapped = nullptr;
        }
        if (s.mapped_output != nullptr && s.output_memory != VK_NULL_HANDLE) {
            vkUnmapMemory(s.device, s.output_memory);
            s.mapped_output = nullptr;
        }
        if (s.fence != VK_NULL_HANDLE)
            vkDestroyFence(s.device, s.fence, nullptr);
        if (s.timestamp_query_pool != VK_NULL_HANDLE)
            vkDestroyQueryPool(s.device, s.timestamp_query_pool, nullptr);
        if (s.destroy_pipeline_binary != nullptr) {
            for (const VkPipelineBinaryKHR binary : s.pipeline_binaries) {
                if (binary != VK_NULL_HANDLE) {
                    s.destroy_pipeline_binary(s.device, binary, nullptr);
                }
            }
            s.pipeline_binaries.clear();
        }
        if (s.executable_capture_pipeline != VK_NULL_HANDLE)
            vkDestroyPipeline(s.device, s.executable_capture_pipeline, nullptr);
        if (s.pipeline_binary_capture_pipeline != VK_NULL_HANDLE)
            vkDestroyPipeline(s.device, s.pipeline_binary_capture_pipeline, nullptr);
        for (const SubgroupSweepRecord& record : s.subgroup_sweep_records) {
            if (record.pipeline != VK_NULL_HANDLE)
                vkDestroyPipeline(s.device, record.pipeline, nullptr);
        }
        if (s.command_pool != VK_NULL_HANDLE)
            vkDestroyCommandPool(s.device, s.command_pool, nullptr);
        if (s.pipeline != VK_NULL_HANDLE)
            vkDestroyPipeline(s.device, s.pipeline, nullptr);
        if (s.pipeline_layout != VK_NULL_HANDLE)
            vkDestroyPipelineLayout(s.device, s.pipeline_layout, nullptr);
        if (s.shader != VK_NULL_HANDLE)
            vkDestroyShaderModule(s.device, s.shader, nullptr);
        if (s.descriptor_pool != VK_NULL_HANDLE)
            vkDestroyDescriptorPool(s.device, s.descriptor_pool, nullptr);
        if (s.set_layout != VK_NULL_HANDLE)
            vkDestroyDescriptorSetLayout(s.device, s.set_layout, nullptr);
        if (s.output_buffer != VK_NULL_HANDLE)
            vkDestroyBuffer(s.device, s.output_buffer, nullptr);
        if (s.buffer != VK_NULL_HANDLE)
            vkDestroyBuffer(s.device, s.buffer, nullptr);
        if (s.output_memory != VK_NULL_HANDLE)
            vkFreeMemory(s.device, s.output_memory, nullptr);
        if (s.memory != VK_NULL_HANDLE)
            vkFreeMemory(s.device, s.memory, nullptr);
        vkDestroyDevice(s.device, nullptr);
        s.device = VK_NULL_HANDLE;
    }
    if (s.instance != VK_NULL_HANDLE) {
        vkDestroyInstance(s.instance, nullptr);
        s.instance = VK_NULL_HANDLE;
    }
    s.resources_cleaned =
        s.device == VK_NULL_HANDLE && s.instance == VK_NULL_HANDLE;
}

std::string make_report(const State& s) {
    const std::uint64_t source_ir_ops_per_sample =
        s.compiler_timestamp_sample_count > 0U
            ? s.compiler_measured_integer_ops /
                  s.compiler_timestamp_sample_count
            : 0U;
    const std::uint64_t source_ir_ops_per_second =
        s.timestamp_result_available && s.gpu_elapsed_ns > 0U
            ? static_cast<std::uint64_t>(
                  static_cast<long double>(source_ir_ops_per_sample) *
                  1'000'000'000.0L /
                  static_cast<long double>(s.gpu_elapsed_ns))
            : 0U;
    const std::uint64_t source_ir_ops_per_second_aggregate =
        s.timestamp_result_available && s.gpu_elapsed_ns_sum > 0U
            ? static_cast<std::uint64_t>(
                  static_cast<long double>(s.compiler_measured_integer_ops) *
                  1'000'000'000.0L /
                  static_cast<long double>(s.gpu_elapsed_ns_sum))
            : 0U;
    const bool source_spirv_available =
        s.compiler_requested && !s.shader_words.empty();
    const std::size_t source_spirv_word_count =
        source_spirv_available ? s.shader_words.size() : 0U;
    const std::size_t source_spirv_byte_count =
        source_spirv_word_count * sizeof(std::uint32_t);
    const std::string source_spirv_base64 = source_spirv_available
        ? base64_encode(
              reinterpret_cast<const std::uint8_t*>(s.shader_words.data()),
              source_spirv_byte_count)
        : std::string{};
    const char* const source_spirv_byte_order =
        std::endian::native == std::endian::little ? "little" : "big";
    std::ostringstream o;
    o << "{\"schema\":\"rift-vulkan-compute-probe-v1\""
      << ",\"stage\":\"" << s.stage << "\""
      << ",\"instance\":{\"created\":" << b(s.instance_created)
      << ",\"result\":" << static_cast<int>(s.instance_result) << "}"
      << ",\"physical_device\":{\"enumeration_result\":"
      << static_cast<int>(s.enumerate_result)
      << ",\"count\":" << s.physical_count
      << ",\"selected\":" << b(s.physical_selected)
      << ",\"api_major\":" << VK_VERSION_MAJOR(s.properties.apiVersion)
      << ",\"api_minor\":" << VK_VERSION_MINOR(s.properties.apiVersion)
      << ",\"api_patch\":" << VK_VERSION_PATCH(s.properties.apiVersion)
      << ",\"vendor_id\":" << s.properties.vendorID
      << ",\"device_id\":" << s.properties.deviceID
      << ",\"driver_version\":" << s.properties.driverVersion
      << ",\"compute_queue_found\":" << b(s.compute_queue_found)
      << ",\"queue_family_index\":" << s.queue_family
      << ",\"instance_api_version\":" << s.instance_api_version
      << ",\"instance_version_result\":"
      << static_cast<int>(s.instance_version_result) << "}"
      << ",\"device_capabilities\":{\"extension_count\":"
      << s.device_extensions.size() << ",\"extensions\":[";
    for (std::size_t i = 0U; i < s.device_extensions.size(); ++i) {
        if (i != 0U) o << ",";
        o << "{\"name\":\"" << json_escape(s.device_extensions[i].name)
          << "\",\"spec_version\":" << s.device_extensions[i].spec_version
          << "}";
    }
    o << "],\"subgroup\":{\"size\":"
      << s.subgroup_properties.subgroupSize
      << ",\"supported_stages\":"
      << s.subgroup_properties.supportedStages
      << ",\"supported_operations\":"
      << s.subgroup_properties.supportedOperations
      << ",\"quad_operations_in_all_stages\":"
      << b(s.subgroup_properties.quadOperationsInAllStages == VK_TRUE)
      << "},\"compute_limits\":{\"max_workgroup_invocations\":"
      << s.properties.limits.maxComputeWorkGroupInvocations
      << ",\"max_workgroup_size_x\":"
      << s.properties.limits.maxComputeWorkGroupSize[0]
      << ",\"max_workgroup_size_y\":"
      << s.properties.limits.maxComputeWorkGroupSize[1]
      << ",\"max_workgroup_size_z\":"
      << s.properties.limits.maxComputeWorkGroupSize[2]
      << ",\"max_workgroup_count_x\":"
      << s.properties.limits.maxComputeWorkGroupCount[0]
      << ",\"max_shared_memory_bytes\":"
      << s.properties.limits.maxComputeSharedMemorySize
      << ",\"max_storage_buffer_range\":"
      << s.properties.limits.maxStorageBufferRange << "},\"subgroup_size_control\":{"
      << "\"query_available\":" << b(s.subgroup_size_control_query_available)
      << ",\"feature_supported\":" << b(s.subgroup_size_control_supported)
      << ",\"feature_enabled\":" << b(s.subgroup_size_control_enabled)
      << ",\"extension_supported\":"
      << b(s.subgroup_size_control_extension_supported)
      << ",\"compute_full_subgroups\":" << b(s.compute_full_subgroups_supported)
      << ",\"min_size\":" << s.subgroup_size_control_properties.minSubgroupSize
      << ",\"max_size\":" << s.subgroup_size_control_properties.maxSubgroupSize
      << ",\"max_compute_workgroup_subgroups\":"
      << s.subgroup_size_control_properties.maxComputeWorkgroupSubgroups
      << ",\"required_size_stages\":"
      << s.subgroup_size_control_properties.requiredSubgroupSizeStages
      << "},\"integer_dot_product\":{"
      << "\"query_available\":" << b(s.integer_dot_product_query_available)
      << ",\"feature_supported\":" << b(s.integer_dot_product_supported)
      << ",\"feature_enabled\":" << b(s.integer_dot_product_enabled)
      << ",\"extension_supported\":"
      << b(s.integer_dot_product_extension_supported)
      << ",\"8bit_unsigned_accelerated\":"
      << b(s.integer_dot_product_properties.integerDotProduct8BitUnsignedAccelerated == VK_TRUE)
      << ",\"8bit_signed_accelerated\":"
      << b(s.integer_dot_product_properties.integerDotProduct8BitSignedAccelerated == VK_TRUE)
      << ",\"8bit_mixed_accelerated\":"
      << b(s.integer_dot_product_properties.integerDotProduct8BitMixedSignednessAccelerated == VK_TRUE)
      << ",\"4x8_packed_unsigned_accelerated\":"
      << b(s.integer_dot_product_properties.integerDotProduct4x8BitPackedUnsignedAccelerated == VK_TRUE)
      << ",\"4x8_packed_signed_accelerated\":"
      << b(s.integer_dot_product_properties.integerDotProduct4x8BitPackedSignedAccelerated == VK_TRUE)
      << ",\"4x8_packed_mixed_accelerated\":"
      << b(s.integer_dot_product_properties.integerDotProduct4x8BitPackedMixedSignednessAccelerated == VK_TRUE)
      << ",\"16bit_unsigned_accelerated\":"
      << b(s.integer_dot_product_properties.integerDotProduct16BitUnsignedAccelerated == VK_TRUE)
      << ",\"16bit_signed_accelerated\":"
      << b(s.integer_dot_product_properties.integerDotProduct16BitSignedAccelerated == VK_TRUE)
      << ",\"16bit_mixed_accelerated\":"
      << b(s.integer_dot_product_properties.integerDotProduct16BitMixedSignednessAccelerated == VK_TRUE)
      << "}}"
      << ",\"device\":{\"created\":" << b(s.device_created)
      << ",\"result\":" << static_cast<int>(s.device_result)
      << ",\"queue_retrieved\":" << b(s.queue_retrieved) << "}"
      << ",\"buffer\":{\"created\":" << b(s.buffer_created)
      << ",\"result\":" << static_cast<int>(s.buffer_result)
      << ",\"bytes\":" << s.buffer_bytes
      << ",\"memory_type_found\":" << b(s.memory_type_found)
      << ",\"memory_type_index\":" << s.memory_type
      << ",\"memory_flags\":" << s.memory_flags
      << ",\"host_coherent\":" << b(s.memory_coherent)
      << ",\"allocated\":" << b(s.memory_allocated)
      << ",\"allocation_result\":" << static_cast<int>(s.memory_result)
      << ",\"bound\":" << b(s.buffer_bound)
      << ",\"bind_result\":" << static_cast<int>(s.bind_result) << "}"
      << ",\"separate_output_buffer\":{\"enabled\":"
      << b(s.compiler_separate_input_output_buffers)
      << ",\"created\":" << b(s.output_buffer_created)
      << ",\"create_result\":" << static_cast<int>(s.output_buffer_result)
      << ",\"memory_type_found\":" << b(s.output_memory_type_found)
      << ",\"memory_type_index\":" << s.output_memory_type
      << ",\"memory_flags\":" << s.output_memory_flags
      << ",\"host_coherent\":" << b(s.output_memory_coherent)
      << ",\"allocated\":" << b(s.output_memory_allocated)
      << ",\"allocation_result\":" << static_cast<int>(s.output_memory_result)
      << ",\"bound\":" << b(s.output_buffer_bound)
      << ",\"bind_result\":" << static_cast<int>(s.output_bind_result)
      << ",\"final_output_is_output_buffer\":"
      << b(s.final_output_is_output_buffer)
      << ",\"map_result\":" << static_cast<int>(s.output_map_result)
      << ",\"invalidate_attempted\":"
      << b(s.output_invalidate_attempted)
      << ",\"invalidate_result\":"
      << static_cast<int>(s.output_invalidate_result)
      << ",\"host_visible\":" << b(s.output_host_visible) << "}"
      << ",\"pipeline\":{\"descriptor_layout_created\":"
      << b(s.set_layout_created) << ",\"descriptor_layout_result\":"
      << static_cast<int>(s.set_layout_result)
      << ",\"descriptor_pool_created\":" << b(s.descriptor_pool_created)
      << ",\"descriptor_pool_result\":"
      << static_cast<int>(s.descriptor_pool_result)
      << ",\"descriptor_set_allocated\":" << b(s.descriptor_set_allocated)
      << ",\"descriptor_set_result\":"
      << static_cast<int>(s.descriptor_set_result)
      << ",\"shader_created\":" << b(s.shader_created)
      << ",\"shader_result\":" << static_cast<int>(s.shader_result)
      << ",\"pipeline_layout_created\":" << b(s.pipeline_layout_created)
      << ",\"pipeline_layout_result\":"
      << static_cast<int>(s.pipeline_layout_result)
      << ",\"compute_pipeline_created\":" << b(s.pipeline_created)
      << ",\"compute_pipeline_result\":"
      << static_cast<int>(s.pipeline_result) << "}"
      << ",\"submission\":{\"command_pool_created\":"
      << b(s.command_pool_created) << ",\"command_pool_result\":"
      << static_cast<int>(s.command_pool_result)
      << ",\"command_buffer_allocated\":" << b(s.command_buffer_allocated)
      << ",\"command_buffer_result\":"
      << static_cast<int>(s.command_buffer_result)
      << ",\"begin_result\":" << static_cast<int>(s.command_begin_result)
      << ",\"recorded\":" << b(s.command_recorded)
      << ",\"end_result\":" << static_cast<int>(s.command_end_result)
      << ",\"fence_created\":" << b(s.fence_created)
      << ",\"fence_result\":" << static_cast<int>(s.fence_result)
      << ",\"queue_submitted\":" << b(s.queue_submitted)
      << ",\"submit_result\":" << static_cast<int>(s.submit_result)
      << ",\"fence_completed\":" << b(s.fence_completed)
      << ",\"wait_result\":" << static_cast<int>(s.wait_result)
      << ",\"dispatch\":[" << s.compiler_group_count << ",1,1]}"
      << ",\"benchmark\":{\"dispatch_count\":"
      << (s.compiler_requested ? s.compiler_timed_dispatch_count
                               : kBenchmarkDispatchCount)
      << ",\"timestamps_supported\":" << b(s.timestamps_supported)
      << ",\"timestamp_compute_and_graphics\":" << b(s.timestamp_compute_and_graphics)
      << ",\"timestamp_valid_bits\":" << s.timestamp_valid_bits
      << ",\"timestamp_period_ns\":" << s.timestamp_period_ns
      << ",\"query_pool_created\":" << b(s.timestamp_query_pool_created)
      << ",\"query_pool_result\":" << static_cast<int>(s.timestamp_pool_result)
      << ",\"query_result\":" << static_cast<int>(s.timestamp_result)
      << ",\"result_available\":" << b(s.timestamp_result_available)
      << ",\"gpu_elapsed_ticks\":" << s.gpu_elapsed_ticks
      << ",\"gpu_elapsed_ns\":" << s.gpu_elapsed_ns
      << ",\"gpu_elapsed_ns_min\":" << s.gpu_elapsed_ns_min
      << ",\"gpu_elapsed_ns_median\":" << s.gpu_elapsed_ns
      << ",\"gpu_elapsed_ns_max\":" << s.gpu_elapsed_ns_max
      << ",\"gpu_elapsed_ns_sum\":" << s.gpu_elapsed_ns_sum
      << ",\"sample_count\":" << s.gpu_elapsed_ns_samples.size()
      << ",\"sample_gpu_elapsed_ns\":[";
    for (std::size_t sample = 0U;
         sample < s.gpu_elapsed_ns_samples.size(); ++sample) {
        if (sample != 0U) o << ",";
        o << s.gpu_elapsed_ns_samples[sample];
    }
    o << "]"
      << ",\"host_submit_wait_ns\":" << s.host_submit_wait_ns << "}"
      << ",\"rift_alu_benchmark\":{\"applicable\":"
      << b(s.compiler_input_from_buffer)
      << ",\"kind\":\""
      << (s.compiler_dot_product_workload
              ? "parallel_packed_u8x4_unsigned_dot_product_fanout_reduction"
              : s.compiler_scalar_dot_product_workload
                    ? "parallel_scalar_u8x4_unsigned_dot_product_fanout_reduction"
              : s.compiler_parallel_invocations
                    ? "parallel_u32_invocation_throughput"
                    : "serial_u32_dependency_chain")
      << "\""
      << ",\"input_from_storage_buffer\":"
      << b(s.compiler_input_from_buffer)
      << ",\"warmup_dispatches\":1"
      << ",\"timed_dispatches_per_sample\":"
      << s.compiler_timed_dispatch_count
      << ",\"timestamp_sample_count_requested\":"
      << s.compiler_timestamp_sample_count
      << ",\"invocations_per_dispatch\":" << s.compiler_invocation_count
      << ",\"workgroup_size_x\":" << s.compiler_workgroup_size
      << ",\"workgroups_x\":" << s.compiler_group_count
      << ",\"unique_storage_element_per_invocation\":"
      << b(s.compiler_parallel_invocations)
      << ",\"input_output_buffers_separate\":"
      << b(s.compiler_separate_input_output_buffers)
      << ",\"input_output_descriptors_separate\":"
      << b(s.compiler_separate_input_output_buffers)
      << ",\"final_output_is_output_buffer\":"
      << b(s.final_output_is_output_buffer)
      << ",\"total_dispatches_including_warmup\":"
      << s.compiler_total_dispatch_count
      << ",\"source_ir_integer_operations_per_invocation\":"
      << s.compiler_operation_count
      << ",\"emitted_integer_spirv_instruction_count_per_invocation\":"
      << s.compiler_lowered_operation_count
      << ",\"emitted_count_is_native_instruction_count\":false"
      << ",\"source_ir_integer_operations_in_timed_batch\":"
      << s.compiler_measured_integer_ops
      << ",\"source_ir_integer_operations_per_sample\":"
      << source_ir_ops_per_sample
      << ",\"source_ir_integer_operations_per_second\":"
      << source_ir_ops_per_second
      << ",\"source_ir_integer_operations_per_second_aggregate\":"
      << source_ir_ops_per_second_aggregate
      << ",\"rate_is_native_machine_instruction_throughput\":false"
      << ",\"single_invocation_per_dispatch\":"
      << b(s.compiler_invocation_count == 1U)
      << ",\"one_storage_read_and_write_per_invocation\":true"
      << ",\"timing_includes_inter_dispatch_barriers\":true"
      << ",\"timing_includes_sample_boundary_barriers\":false"
      << ",\"timing_includes_final_shader_to_host_barrier\":"
      << b(!s.compiler_parallel_invocations) << "}"
      << ",\"rift_packed_u8x4_dot_product_benchmark\":{\"applicable\":"
      << b(s.compiler_dot_product_workload)
      << ",\"operation\":\"OpUDotKHR\",\"packed_vector_format\":\"4x8-bit unsigned\""
      << ",\"weight_scheme\":\"64 deterministic distinct packed u8x4 constants\""
      << ",\"verification_model\":\"one_64_dot_fanout_plus_63_add_reduction_per_dispatch\""
      << ",\"dot_products_per_invocation\":"
      << (s.compiler_dot_product_workload ? s.compiler_dot_product_count : 0U)
      << ",\"reduction_adds_per_invocation\":"
      << (s.compiler_dot_product_workload
              ? s.compiler_dot_product_count - 1U : 0U)
      << ",\"dot_products_per_timed_sample\":"
      << (s.compiler_dot_product_workload
              ? static_cast<std::uint64_t>(s.compiler_dot_product_count) *
                    static_cast<std::uint64_t>(s.compiler_invocation_count) *
                    static_cast<std::uint64_t>(s.compiler_timed_dispatch_count)
              : 0U)
      << ",\"dot_products_per_second\":"
      << (s.compiler_dot_product_workload &&
                  s.timestamp_result_available && s.gpu_elapsed_ns > 0U
              ? static_cast<std::uint64_t>(
                    static_cast<long double>(s.compiler_dot_product_count) *
                    static_cast<long double>(s.compiler_invocation_count) *
                    static_cast<long double>(s.compiler_timed_dispatch_count) *
                    1'000'000'000.0L /
                    static_cast<long double>(s.gpu_elapsed_ns))
              : 0U)
      << ",\"feature_supported\":" << b(s.integer_dot_product_supported)
      << ",\"feature_enabled\":" << b(s.integer_dot_product_enabled)
      << ",\"packed_4x8_unsigned_accelerated\":"
      << b(s.integer_dot_product_properties
               .integerDotProduct4x8BitPackedUnsignedAccelerated == VK_TRUE)
      << ",\"verified_elements\":"
      << (s.compiler_dot_product_workload && s.verified
              ? s.compiler_expected_values.size() : 0U)
      << ",\"verified\":"
      << b(s.compiler_dot_product_workload && s.verified) << "}"
      << ",\"rift_scalar_u8x4_dot_product_benchmark\":{\"applicable\":"
      << b(s.compiler_scalar_dot_product_workload)
      << ",\"operation\":\"scalar_u8x4_unsigned_dot_reference\""
      << ",\"lowering\":\"6_shifts_8_masks_4_u32_multiply_3_u32_add_per_dot\""
      << ",\"spirv_scalar_instructions_per_dot_product\":21"
      << ",\"dot_products_per_invocation\":"
      << (s.compiler_scalar_dot_product_workload ? s.compiler_dot_product_count : 0U)
      << ",\"emitted_integer_spirv_instruction_count_per_invocation\":"
      << (s.compiler_scalar_dot_product_workload ? s.compiler_lowered_operation_count : 0U)
      << ",\"dot_products_per_timed_sample\":"
      << (s.compiler_scalar_dot_product_workload
              ? static_cast<std::uint64_t>(s.compiler_dot_product_count) *
                    static_cast<std::uint64_t>(s.compiler_invocation_count) *
                    static_cast<std::uint64_t>(s.compiler_timed_dispatch_count)
              : 0U)
      << ",\"dot_products_per_second\":"
      << (s.compiler_scalar_dot_product_workload && s.timestamp_result_available && s.gpu_elapsed_ns > 0U
              ? static_cast<std::uint64_t>(static_cast<long double>(s.compiler_dot_product_count) *
                    static_cast<long double>(s.compiler_invocation_count) *
                    static_cast<long double>(s.compiler_timed_dispatch_count) *
                    1'000'000'000.0L / static_cast<long double>(s.gpu_elapsed_ns))
              : 0U)
      << ",\"verified_elements\":"
      << (s.compiler_scalar_dot_product_workload && s.verified ? s.compiler_expected_values.size() : 0U)
      << ",\"verified\":"
      << b(s.compiler_scalar_dot_product_workload && s.verified) << "}"
      << ",\"rift_compiler\":{\"requested\":" << b(s.compiler_requested)
      << ",\"optimized\":" << b(s.compiler_optimized)
      << ",\"emitted\":" << b(s.compiler_emitted)
      << ",\"input\":" << s.compiler_input
      << ",\"input_from_storage_buffer\":"
      << b(s.compiler_input_from_buffer)
      << ",\"operation_chain_length\":" << s.compiler_operation_count
      << ",\"total_dispatches_including_warmup\":"
      << s.compiler_total_dispatch_count
      << ",\"spirv_words\":" << s.shader_words.size()
      << ",\"entry_point\":\"" << s.entry_point_name << "\""
      << ",\"expected_output\":" << s.expected_value << "}"
      << ",\"readback\":{\"mapped\":" << b(s.mapped_ok)
      << ",\"map_result\":" << static_cast<int>(s.map_result)
      << ",\"input_uploaded\":" << b(s.compiler_input_uploaded)
      << ",\"flush_attempted\":" << b(s.flush_attempted)
      << ",\"flush_result\":" << static_cast<int>(s.flush_result)
      << ",\"invalidate_attempted\":" << b(s.invalidate_attempted)
      << ",\"invalidate_result\":" << static_cast<int>(s.invalidate_result)
      << ",\"host_visible\":" << b(s.host_visible)
      << ",\"output_mapped\":" << b(s.output_mapped_ok)
      << ",\"output_invalidate_attempted\":"
      << b(s.output_invalidate_attempted)
      << ",\"output_invalidate_result\":"
      << static_cast<int>(s.output_invalidate_result)
      << ",\"output_host_visible\":" << b(s.output_host_visible)
      << ",\"verified_elements\":"
      << (s.verified
              ? (s.compiler_parallel_invocations
                     ? s.compiler_expected_values.size() : 1U)
              : 0U)
      << ",\"value\":\"0x" << std::hex << s.readback
      << "\",\"expected\":\"0x" << std::hex
      << s.expected_value << std::dec
      << "\",\"verified\":" << b(s.verified) << "}"

      << ",\"pipeline_executable_diagnostics\":{\"applicable\":"
      << b(s.compiler_requested)
      << ",\"extension_supported\":" << b(s.executable_extension_supported)
      << ",\"feature_supported\":" << b(s.executable_feature_supported)
      << ",\"extension_enabled\":" << b(s.executable_extension_enabled)
      << ",\"functions_loaded\":" << b(s.executable_functions_loaded)
      << ",\"extension_enumeration_result\":"
      << static_cast<int>(s.executable_extension_enumeration_result)
      << ",\"capture_pipeline_created\":"
      << b(s.executable_capture_pipeline_created)
      << ",\"capture_pipeline_result\":"
      << static_cast<int>(s.executable_capture_pipeline_result)
      << ",\"properties_result\":"
      << static_cast<int>(s.executable_properties_result)
      << ",\"statistics_result\":"
      << static_cast<int>(s.executable_statistics_result)
      << ",\"representations_result\":"
      << static_cast<int>(s.executable_representations_result)
      << ",\"properties_available\":"
      << b(s.executable_properties_available)
      << ",\"executable_count\":" << s.executable_records.size()
      << ",\"payload_export_budget_bytes\":"
      << kMaxRepresentationExportBytes
      << ",\"payload_exported_bytes\":"
      << s.executable_payload_exported_bytes
      << ",\"payload_exported_count\":"
      << s.executable_payload_exported_count
      << ",\"capture_role\":\"offline_reference_only_not_runtime_dependency\"";
    if (source_spirv_available) {
        o << ",\"source_spirv\":{\"encoding\":\"base64\""
          << ",\"byte_order\":\"" << source_spirv_byte_order << "\""
          << ",\"word_count\":" << source_spirv_word_count
          << ",\"byte_count\":" << source_spirv_byte_count
          << ",\"payload_base64\":\"" << source_spirv_base64 << "\"}";
    } else {
        o << ",\"source_spirv\":null";
    }
    o << ",\"executables\":[";
    for (std::size_t executable_index = 0U;
         executable_index < s.executable_records.size(); ++executable_index) {
        if (executable_index != 0U) o << ",";
        const ExecutableRecord& executable =
            s.executable_records[executable_index];
        o << "{\"name\":\"" << json_escape(executable.name)
          << "\",\"description\":\"" << json_escape(executable.description)
          << "\",\"stages\":" << executable.stages
          << ",\"subgroup_size\":" << executable.subgroup_size
          << ",\"statistics\":[";
        for (std::size_t statistic_index = 0U;
             statistic_index < executable.statistics.size(); ++statistic_index) {
            if (statistic_index != 0U) o << ",";
            const ExecutableStatisticRecord& statistic =
                executable.statistics[statistic_index];
            o << "{\"name\":\"" << json_escape(statistic.name)
              << "\",\"description\":\""
              << json_escape(statistic.description)
              << "\",\"value\":\"" << json_escape(statistic.value) << "\"}";
        }
        o << "],\"internal_representations\":[";
        for (std::size_t representation_index = 0U;
             representation_index < executable.representations.size();
             ++representation_index) {
            if (representation_index != 0U) o << ",";
            const ExecutableRepresentationRecord& representation =
                executable.representations[representation_index];
            o << "{\"name\":\"" << json_escape(representation.name)
              << "\",\"description\":\""
              << json_escape(representation.description)
              << "\",\"is_text\":" << b(representation.is_text)
              << ",\"data_size_bytes\":" << representation.data_size
              << ",\"data_retrieved\":" << b(representation.data_retrieved)
              << ",\"capture_truncated\":" << b(representation.capture_truncated)
              << ",\"data_exported\":" << b(representation.data_exported)
              << ",\"data_exported_bytes\":"
              << representation.data_exported_bytes
              << ",\"data_export_truncated\":"
              << b(representation.data_export_truncated)
              << ",\"data_encoding\":\"base64\""
              << ",\"data_base64\":\"" << representation.data_base64 << "\""
              << ",\"preview_truncated\":"
              << b(representation.preview_truncated)
              << ",\"text_preview\":\""
              << json_escape(representation.text_preview) << "\"}";
        }
        o << "]}";
    }
    o << "]"
      << ",\"capture_pipeline_submitted\":false"
      << ",\"capture_pipeline_used_for_timing\":false"
      << ",\"native_machine_code_exposed\":\"driver_dependent_not_assumed\"}"

      << ",\"pipeline_binary_diagnostics\":{\"applicable\":"
      << b(s.compiler_requested)
      << ",\"extension_supported\":" << b(s.pipeline_binary_extension_supported)
      << ",\"feature_supported\":" << b(s.pipeline_binary_feature_supported)
      << ",\"extended_flags_supported\":" << b(s.extended_flags_extension_supported)
      << ",\"extended_flags_feature_supported\":" << b(s.extended_flags_feature_supported)
      << ",\"extended_flags_enabled\":" << b(s.extended_flags_extension_enabled)
      << ",\"pipeline_binary_dependency_satisfied\":"
      << b(s.pipeline_binary_dependency_satisfied)
      << ",\"maintenance5_supported\":" << b(s.maintenance5_extension_supported)
      << ",\"maintenance5_feature_supported\":" << b(s.maintenance5_feature_supported)
      << ",\"extension_enabled\":" << b(s.pipeline_binary_extension_enabled)
      << ",\"functions_loaded\":" << b(s.pipeline_binary_functions_loaded)
      << ",\"capture_attempted\":" << b(s.pipeline_binary_capture_attempted)
      << ",\"capture_pipeline_created\":"
      << b(s.pipeline_binary_capture_pipeline_created)
      << ",\"capture_pipeline_result\":"
      << static_cast<int>(s.pipeline_binary_capture_pipeline_result)
      << ",\"capture_pipeline_submitted\":false"
      << ",\"key_result\":" << static_cast<int>(s.pipeline_binary_key_result)
      << ",\"pipeline_key_hex\":\"" << s.pipeline_binary_key_hex << "\""
      << ",\"count_query_result\":"
      << static_cast<int>(s.pipeline_binary_count_result)
      << ",\"reported_binary_count\":" << s.pipeline_binary_reported_count
      << ",\"create_result\":" << static_cast<int>(s.pipeline_binary_create_result)
      << ",\"created_binary_count\":" << s.pipeline_binaries.size()
      << ",\"binary_created\":" << b(s.pipeline_binary_created)
      << ",\"payload_capture_limit_bytes\":" << kMaxPipelineBinaryCaptureBytes
      << ",\"reported_payload_bytes\":" << s.pipeline_binary_reported_size
      << ",\"exported_payload_bytes\":" << s.pipeline_binary_exported_bytes
      << ",\"data_captured\":" << b(s.pipeline_binary_data_captured)
      << ",\"payload_truncated\":" << b(s.pipeline_binary_payload_truncated)
      << ",\"payload_encoding\":\"base64\""
      << ",\"binaries\":[";
    for (std::size_t i = 0U; i < s.pipeline_binary_records.size(); ++i) {
        if (i != 0U) o << ",";
        const PipelineBinaryRecord& record = s.pipeline_binary_records[i];
        o << "{\"key_hex\":\"" << record.key_hex
          << "\",\"size_result\":" << static_cast<int>(record.size_result)
          << ",\"reported_size_bytes\":" << record.reported_size
          << ",\"data_result\":" << static_cast<int>(record.data_result)
          << ",\"payload_bytes\":" << record.data.size()
          << ",\"payload_truncated\":" << b(record.truncated)
          << ",\"payload_base64\":\""
          << (record.data.empty()
                  ? std::string{}
                  : base64_encode(record.data.data(), record.data.size()))
          << "\"}";
    }
    o << "]"
      << ",\"properties\":{\"internal_cache\":"
      << b(s.pipeline_binary_properties_internal_cache)
      << ",\"internal_cache_control\":"
      << b(s.pipeline_binary_properties_internal_cache_control)
      << ",\"prefers_internal_cache\":"
      << b(s.pipeline_binary_properties_prefers_internal_cache)
      << ",\"precompiled_internal_cache\":"
      << b(s.pipeline_binary_properties_precompiled_internal_cache)
      << ",\"compressed_data\":"
      << b(s.pipeline_binary_properties_compressed_data) << "}"
      << ",\"semantics\":\"opaque_driver_specific_pipeline_binary_not_assumed_native_isa\""
      << ",\"capture_source\":\"existing_pipeline_created_with_capture_data_flag\""
      << ",\"runtime_dependency\":false"
      << ",\"capture_pipeline_submitted\":false"
      << ",\"capture_pipeline_used_for_timing\":false}"
      << ",\"amd_shader_info\":{\"extension_supported\":"
      << b(s.amd_shader_info_supported)
      << ",\"extension_enabled\":" << b(s.amd_shader_info_enabled)
      << ",\"function_loaded\":" << b(s.amd_shader_info_function_loaded)
      << ",\"statistics_result\":"
      << static_cast<int>(s.amd_shader_info_statistics_result)
      << ",\"statistics_available\":"
      << b(s.amd_shader_info_statistics_available)
      << ",\"statistics\":{\"vgpr_used\":" << s.amd_vgpr_used
      << ",\"sgpr_used\":" << s.amd_sgpr_used
      << ",\"lds_size_per_local_workgroup\":"
      << s.amd_lds_size_per_local_workgroup
      << ",\"lds_usage_size_bytes\":" << s.amd_lds_usage_size_bytes
      << ",\"scratch_memory_usage_size_bytes\":"
      << s.amd_scratch_memory_usage_size_bytes
      << ",\"physical_vgprs\":" << s.amd_physical_vgprs
      << ",\"physical_sgprs\":" << s.amd_physical_sgprs
      << ",\"available_vgprs\":" << s.amd_available_vgprs
      << ",\"available_sgprs\":" << s.amd_available_sgprs
      << ",\"workgroup_size\":[" << s.amd_workgroup_size[0] << ","
      << s.amd_workgroup_size[1] << "," << s.amd_workgroup_size[2] << "]}"
      << ",\"binary_size_result\":"
      << static_cast<int>(s.amd_shader_info_binary_size_result)
      << ",\"binary_result\":"
      << static_cast<int>(s.amd_shader_info_binary_result)
      << ",\"binary_size_bytes\":" << s.amd_shader_binary_size
      << ",\"binary_available\":" << b(s.amd_shader_info_binary_available)
      << ",\"binary_truncated\":" << b(s.amd_shader_info_binary_truncated)
      << ",\"binary_preview_hex\":\""
      << s.amd_shader_binary_preview_hex << "\""
      << ",\"disassembly_size_result\":"
      << static_cast<int>(s.amd_shader_info_disassembly_size_result)
      << ",\"disassembly_result\":"
      << static_cast<int>(s.amd_shader_info_disassembly_result)
      << ",\"disassembly_size_bytes\":"
      << s.amd_shader_disassembly_size
      << ",\"disassembly_available\":"
      << b(s.amd_shader_info_disassembly_available)
      << ",\"disassembly_truncated\":"
      << b(s.amd_shader_info_disassembly_truncated)
      << ",\"disassembly_preview\":\""
      << json_escape(s.amd_shader_disassembly_preview) << "\"}"
      << ",\"subgroup_size_sweep\":{\"feature_enabled\":"
      << b(s.subgroup_size_control_enabled)
      << ",\"compute_full_subgroups_enabled\":"
      << b(s.compute_full_subgroups_supported)
      << ",\"default_subgroup_size\":"
      << s.subgroup_properties.subgroupSize
      << ",\"minimum_supported_subgroup_size\":"
      << s.subgroup_size_control_properties.minSubgroupSize
      << ",\"maximum_supported_subgroup_size\":"
      << s.subgroup_size_control_properties.maxSubgroupSize
      << ",\"alternate_size_candidate_count\":"
      << s.subgroup_sweep_records.size()
      << ",\"no_alternate_size_available\":"
      << b(s.subgroup_size_control_supported &&
           s.subgroup_size_control_properties.minSubgroupSize ==
               s.subgroup_properties.subgroupSize &&
           s.subgroup_size_control_properties.maxSubgroupSize ==
               s.subgroup_properties.subgroupSize)
      << ",\"variant_count\":" << s.subgroup_sweep_records.size()
      << ",\"dispatches_per_variant\":"
      << (1U + s.compiler_timestamp_sample_count *
                    s.compiler_timed_dispatch_count)
      << ",\"combined_readback_verified\":" << b(s.verified)
      << ",\"variants\":[";
    for (std::size_t i = 0U; i < s.subgroup_sweep_records.size(); ++i) {
        if (i != 0U) o << ",";
        const SubgroupSweepRecord& record = s.subgroup_sweep_records[i];
        o << "{\"required_subgroup_size\":" << record.required_size
          << ",\"pipeline_result\":" << static_cast<int>(record.pipeline_result)
          << ",\"pipeline_created\":"
          << b(record.pipeline != VK_NULL_HANDLE)
          << ",\"timestamps_valid\":" << b(record.timestamps_valid)
          << ",\"sample_gpu_elapsed_ns\":[";
        for (std::size_t sample = 0U;
             sample < record.sample_elapsed_ns.size(); ++sample) {
            if (sample != 0U) o << ",";
            o << record.sample_elapsed_ns[sample];
        }
        o << "],\"min_gpu_elapsed_ns\":" << record.min_elapsed_ns
          << ",\"median_gpu_elapsed_ns\":" << record.median_elapsed_ns
          << ",\"max_gpu_elapsed_ns\":" << record.max_elapsed_ns << "}";
    }
    o << "]}"
      << ",\"gpu_commands_submitted\":" << b(s.queue_submitted)
      << ",\"user_data_touched\":false"
      << ",\"cleanup_deferred\":" << b(s.cleanup_deferred)
      << ",\"resources_cleaned\":" << b(s.resources_cleaned)
      << ",\"internal_error\":" << b(s.internal_error) << "}";
    return o.str();
}


std::string pipeline_statistic_value(
    const State& s, const std::string& statistic_name) {
    for (const ExecutableRecord& executable : s.executable_records) {
        for (const ExecutableStatisticRecord& statistic : executable.statistics) {
            if (statistic.name == statistic_name) return statistic.value;
        }
    }
    return {};
}

bool same_dot_product_device(const State& lhs, const State& rhs) noexcept {
    return lhs.physical_selected && rhs.physical_selected &&
        lhs.properties.vendorID == rhs.properties.vendorID &&
        lhs.properties.deviceID == rhs.properties.deviceID &&
        lhs.properties.driverVersion == rhs.properties.driverVersion &&
        lhs.properties.apiVersion == rhs.properties.apiVersion &&
        lhs.timestamp_period_ns == rhs.timestamp_period_ns;
}

void append_timestamp_quality_json(
    std::ostringstream& o,
    const std::vector<std::uint64_t>& samples) {
    const rift::platform::TimestampSummary summary =
        rift::platform::summarize_gpu_timestamps(samples);
    o << "{\"mean_gpu_elapsed_ns\":" << summary.mean_ns
      << ",\"median_absolute_deviation_ns\":"
      << summary.median_absolute_deviation_ns
      << ",\"coefficient_of_variation_basis_points\":"
      << summary.coefficient_of_variation_basis_points
      << ",\"robust_outlier_threshold_ns\":"
      << summary.robust_outlier_threshold_ns
      << ",\"suspicious_outlier_count\":"
      << summary.suspicious_outlier_count
      << ",\"suspicious_outlier_sample_indices\":[";
    bool first = true;
    for (std::size_t index = 0U; index < samples.size(); ++index) {
        if (!rift::platform::is_suspicious_timestamp_outlier(
                samples[index], summary)) {
            continue;
        }
        if (!first) o << ",";
        o << index;
        first = false;
    }
    o << "]}";
}

std::string make_dot_product_comparison_run_json(
    const State& s,
    const rift::platform::DotProductVariant variant,
    const std::size_t run_index) {
    const bool packed =
        variant == rift::platform::DotProductVariant::packed_udot;
    std::ostringstream o;
    o << "{\"run_index\":" << run_index
      << ",\"variant\":\"" << (packed ? "packed_udot" : "scalar_reference")
      << "\",\"stage\":\"" << json_escape(s.stage)
      << "\",\"verified\":" << b(s.verified)
      << ",\"verified_elements\":"
      << (s.verified ? s.compiler_expected_values.size() : 0U)
      << ",\"timestamps_supported\":" << b(s.timestamps_supported)
      << ",\"timestamp_result_available\":"
      << b(s.timestamp_result_available)
      << ",\"sample_gpu_elapsed_ns\":[";
    for (std::size_t i = 0U; i < s.gpu_elapsed_ns_samples.size(); ++i) {
        if (i != 0U) o << ",";
        o << s.gpu_elapsed_ns_samples[i];
    }
    o << "],\"gpu_elapsed_ns_min\":" << s.gpu_elapsed_ns_min
      << ",\"gpu_elapsed_ns_median\":" << s.gpu_elapsed_ns
      << ",\"gpu_elapsed_ns_max\":" << s.gpu_elapsed_ns_max
      << ",\"sample_quality\":";
    append_timestamp_quality_json(o, s.gpu_elapsed_ns_samples);
    o << ",\"host_submit_wait_ns\":" << s.host_submit_wait_ns
      << ",\"feature_enabled\":" << b(s.integer_dot_product_enabled)
      << ",\"integer_dot_product_supported\":"
      << b(s.integer_dot_product_supported)
      << ",\"packed_4x8_unsigned_accelerated\":"
      << b(s.integer_dot_product_properties
               .integerDotProduct4x8BitPackedUnsignedAccelerated == VK_TRUE)
      << ",\"spirv_words\":" << s.shader_words.size()
      << ",\"emitted_integer_spirv_instruction_count_per_invocation\":"
      << s.compiler_lowered_operation_count
      << ",\"pipeline_statistics\":{"
      << "\"instruction_count_all\":\""
      << json_escape(pipeline_statistic_value(s, "Instruction count all"))
      << "\",\"alu_instruction_count_32bit\":\""
      << json_escape(pipeline_statistic_value(s, "ALU instruction count 32bit"))
      << "\",\"register_footprint\":\""
      << json_escape(pipeline_statistic_value(
             s, "Overall register footprint per shader instance"))
      << "\",\"scratch_memory_usage\":\""
      << json_escape(pipeline_statistic_value(
             s, "Scratch memory usage per shader instance"))
      << "\",\"alu_fiber_occupancy_percent\":\""
      << json_escape(pipeline_statistic_value(s, "ALU fiber occupancy percentage"))
      << "\"}"
      << ",\"device\":{\"vendor_id\":" << s.properties.vendorID
      << ",\"device_id\":" << s.properties.deviceID
      << ",\"driver_version\":" << s.properties.driverVersion
      << ",\"api_version\":" << s.properties.apiVersion
      << ",\"name\":\"" << json_escape(s.properties.deviceName) << "\"}"
      << ",\"resources_cleaned\":" << b(s.resources_cleaned)
      << ",\"cleanup_deferred\":" << b(s.cleanup_deferred)
      << ",\"internal_error\":" << b(s.internal_error)
      << ",\"workload\":{\"invocations_per_dispatch\":"
      << s.compiler_invocation_count
      << ",\"workgroup_size_x\":" << s.compiler_workgroup_size
      << ",\"timed_dispatches_per_sample\":"
      << s.compiler_timed_dispatch_count
      << ",\"dot_products_per_invocation\":"
      << s.compiler_dot_product_count << "}}";
    return o.str();
}

std::string make_dot_product_comparison_variant_json(
    const char* variant_name,
    const std::vector<std::uint64_t>& samples,
    const std::uint32_t verified_runs,
    const std::uint32_t total_runs,
    const std::uint64_t equivalent_dot_products_per_sample) {
    const rift::platform::TimestampSummary summary =
        rift::platform::summarize_gpu_timestamps(samples);
    const bool all_verified = verified_runs == total_runs && total_runs > 0U;
    std::ostringstream o;
    o << "{\"variant\":\"" << variant_name
      << "\",\"sample_count\":" << samples.size()
      << ",\"sample_gpu_elapsed_ns\":[";
    for (std::size_t i = 0U; i < samples.size(); ++i) {
        if (i != 0U) o << ",";
        o << samples[i];
    }
    o << "],\"min_gpu_elapsed_ns\":" << summary.min_ns
      << ",\"median_gpu_elapsed_ns\":" << summary.median_ns
      << ",\"max_gpu_elapsed_ns\":" << summary.max_ns
      << ",\"sample_quality\":";
    append_timestamp_quality_json(o, samples);
    o << ",\"equivalent_dot_products_per_sample\":"
      << equivalent_dot_products_per_sample
      << ",\"equivalent_dot_products_per_second\":"
      << (summary.valid && summary.median_ns > 0U
              ? static_cast<std::uint64_t>(
                    static_cast<long double>(equivalent_dot_products_per_sample) *
                    1'000'000'000.0L /
                    static_cast<long double>(summary.median_ns))
              : 0U)
      << ",\"verified_runs\":" << verified_runs
      << ",\"total_runs\":" << total_runs
      << ",\"all_runs_verified\":" << b(all_verified) << "}";
    return o.str();
}

std::string make_dot_product_comparison_report(
    const std::array<State, 4U>& states) {
    std::array<std::vector<std::uint64_t>, 2U> samples{};
    std::array<std::uint32_t, 2U> verified_runs{};
    bool runs_complete = true;
    bool device_consistent = true;
    bool oracle_outputs_match = true;
    bool packed_feature_enabled = true;
    bool scalar_feature_not_enabled = true;

    for (std::size_t run = 0U;
         run < rift::platform::kDotProductPairedOrder.size(); ++run) {
        const State& state = states[run];
        const bool packed =
            rift::platform::kDotProductPairedOrder[run] ==
            rift::platform::DotProductVariant::packed_udot;
        const std::size_t variant_index = packed ? 0U : 1U;
        samples[variant_index].insert(
            samples[variant_index].end(),
            state.gpu_elapsed_ns_samples.begin(),
            state.gpu_elapsed_ns_samples.end());
        if (state.verified) ++verified_runs[variant_index];

        const bool expected_variant =
            packed ? state.compiler_dot_product_workload &&
                         !state.compiler_scalar_dot_product_workload
                   : state.compiler_scalar_dot_product_workload &&
                         !state.compiler_dot_product_workload;
        const bool complete =
            expected_variant && state.verified &&
            state.timestamp_result_available &&
            state.gpu_elapsed_ns_samples.size() ==
                state.compiler_timestamp_sample_count &&
            state.resources_cleaned && !state.cleanup_deferred &&
            !state.internal_error;
        runs_complete = runs_complete && complete;
        if (run > 0U) {
            device_consistent =
                device_consistent &&
                same_dot_product_device(states[0U], state);
            oracle_outputs_match =
                oracle_outputs_match &&
                states[0U].compiler_expected_values ==
                    state.compiler_expected_values;
        }
        if (packed) {
            packed_feature_enabled =
                packed_feature_enabled && state.integer_dot_product_enabled;
        } else {
            scalar_feature_not_enabled =
                scalar_feature_not_enabled &&
                !state.integer_dot_product_enabled;
        }
    }

    const std::uint64_t equivalent_dot_products_per_sample =
        static_cast<std::uint64_t>(states[0U].compiler_dot_product_count) *
        static_cast<std::uint64_t>(states[0U].compiler_invocation_count) *
        static_cast<std::uint64_t>(states[0U].compiler_timed_dispatch_count);
    const rift::platform::TimestampSummary packed_summary =
        rift::platform::summarize_gpu_timestamps(samples[0U]);
    const rift::platform::TimestampSummary scalar_summary =
        rift::platform::summarize_gpu_timestamps(samples[1U]);
    const bool comparison_valid =
        runs_complete && device_consistent && oracle_outputs_match &&
        packed_feature_enabled && scalar_feature_not_enabled &&
        packed_summary.valid && scalar_summary.valid;
    const long double speedup =
        packed_summary.valid && scalar_summary.valid &&
                packed_summary.median_ns > 0U
            ? static_cast<long double>(scalar_summary.median_ns) /
                  static_cast<long double>(packed_summary.median_ns)
            : 0.0L;
    const long double time_reduction_percent =
        scalar_summary.valid && scalar_summary.median_ns > 0U
            ? (static_cast<long double>(scalar_summary.median_ns) -
               static_cast<long double>(packed_summary.median_ns)) *
                  100.0L /
                  static_cast<long double>(scalar_summary.median_ns)
            : 0.0L;

    std::ostringstream o;
    o << "{\"schema\":\"rift-dot-product-paired-comparison-v1\""
      << ",\"stage\":\"" << (comparison_valid ? "verified" : "incomplete")
      << "\",\"comparison_valid\":" << b(comparison_valid)
      << ",\"protocol\":\"ABBA_balanced_order\""
      << ",\"run_order\":[\"packed_udot\",\"scalar_reference\","
         "\"scalar_reference\",\"packed_udot\"]"
      << ",\"runs\":[";
    for (std::size_t run = 0U; run < states.size(); ++run) {
        if (run != 0U) o << ",";
        o << make_dot_product_comparison_run_json(
            states[run], rift::platform::kDotProductPairedOrder[run], run);
    }
    o << "]"
      << ",\"device_identity_consistent\":" << b(device_consistent)
      << ",\"cpu_oracle_outputs_match_across_runs\":"
      << b(oracle_outputs_match)
      << ",\"packed_integer_dot_feature_enabled_for_both_runs\":"
      << b(packed_feature_enabled)
      << ",\"scalar_integer_dot_feature_disabled_for_both_runs\":"
      << b(scalar_feature_not_enabled)
      << ",\"measurement\":{\"runs_per_variant\":2"
      << ",\"timestamp_samples_per_run\":"
      << states[0U].compiler_timestamp_sample_count
      << ",\"combined_samples_per_variant\":" << samples[0U].size()
      << ",\"timed_dispatches_per_sample\":"
      << states[0U].compiler_timed_dispatch_count
      << ",\"timing_includes_inter_dispatch_barriers\":true"
      << ",\"timing_excludes_sample_boundary_barriers\":true"
      << ",\"timing_excludes_pipeline_creation_and_host_readback\":true"
      << ",\"sample_quality_policy\":\"flag when distance from median exceeds max(6*1.4826*MAD, 2% of median); never discard samples\""
      << ",\"coefficient_of_variation_unit\":\"basis_points; 100 = 1 percent\""
      << ",\"each_run_uses_a_fresh_vulkan_instance_and_device\":true"
      << ",\"all_runs_completed_and_verified\":" << b(runs_complete) << "}"
      << ",\"packed_udot\":"
      << make_dot_product_comparison_variant_json(
             "packed_udot", samples[0U], verified_runs[0U], 2U,
             equivalent_dot_products_per_sample)
      << ",\"scalar_reference\":"
      << make_dot_product_comparison_variant_json(
             "scalar_reference", samples[1U], verified_runs[1U], 2U,
             equivalent_dot_products_per_sample)
      << ",\"packed_speedup_over_scalar\":"
      << std::fixed << std::setprecision(4) << static_cast<double>(speedup)
      << ",\"packed_gpu_time_reduction_percent\":"
      << std::fixed << std::setprecision(2)
      << static_cast<double>(time_reduction_percent)
      << ",\"user_data_touched\":false}";
    return o.str();
}

}  // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_org_a840forge_riftprobe_MainActivity_nativeVulkanComputeProbeJson(
    JNIEnv* env, jobject /* thiz */) {
    State state;
    try {
        (void)execute(state);
    } catch (...) {
        state.internal_error = true;
        state.stage = "internal_exception";
    }
    cleanup(state);

    try {
        const std::string report = make_report(state);
        return env->NewStringUTF(report.c_str());
    } catch (...) {
        return env->NewStringUTF(
            "{\"schema\":\"rift-vulkan-compute-probe-v1\","
            "\"stage\":\"report_allocation_failed\","
            "\"internal_error\":true}");
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_a840forge_riftprobe_MainActivity_nativeRiftCompilerProbeJson(
    JNIEnv* env, jobject /* thiz */) {
    State state;
    try {
        if (prepare_rift_compiler_shader(state)) {
            (void)execute(state);
        }
    } catch (...) {
        state.internal_error = true;
        state.stage = "internal_exception";
    }
    cleanup(state);

    try {
        const std::string report = make_report(state);
        return env->NewStringUTF(report.c_str());
    } catch (...) {
        return env->NewStringUTF(
            "{\"schema\":\"rift-vulkan-compute-probe-v1\","
            "\"stage\":\"report_allocation_failed\","
            "\"internal_error\":true}");
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_a840forge_riftprobe_MainActivity_nativeRiftPackedDotProductProbeJson(
    JNIEnv* env, jobject /* thiz */) {
    State state;
    try {
        if (prepare_rift_packed_dot_product_shader(state)) {
            (void)execute(state);
        }
    } catch (...) {
        state.internal_error = true;
        state.stage = "internal_exception";
    }
    cleanup(state);

    try {
        const std::string report = make_report(state);
        return env->NewStringUTF(report.c_str());
    } catch (...) {
        return env->NewStringUTF(
            "{\"schema\":\"rift-vulkan-compute-probe-v1\","
            "\"stage\":\"report_allocation_failed\","
            "\"internal_error\":true}");
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_a840forge_riftprobe_MainActivity_nativeRiftScalarDotProductProbeJson(
    JNIEnv* env, jobject /* thiz */) {
    State state;
    try {
        if (prepare_rift_scalar_dot_product_shader(state)) (void)execute(state);
    } catch (...) {
        state.internal_error = true;
        state.stage = "internal_exception";
    }
    cleanup(state);
    try {
        const std::string report = make_report(state);
        return env->NewStringUTF(report.c_str());
    } catch (...) {
        return env->NewStringUTF(
            "{\"schema\":\"rift-vulkan-compute-probe-v1\","
            "\"stage\":\"report_allocation_failed\","
            "\"internal_error\":true}");
    }
}


extern "C" JNIEXPORT jstring JNICALL
Java_org_a840forge_riftprobe_MainActivity_nativeRiftDotProductComparisonProbeJson(
    JNIEnv* env, jobject /* thiz */) {
    std::array<State, 4U> states{};
    for (std::size_t run = 0U;
         run < rift::platform::kDotProductPairedOrder.size(); ++run) {
        State& state = states[run];
        try {
            const bool packed =
                rift::platform::kDotProductPairedOrder[run] ==
                rift::platform::DotProductVariant::packed_udot;
            const bool prepared = packed
                ? prepare_rift_packed_dot_product_shader(state)
                : prepare_rift_scalar_dot_product_shader(state);
            if (prepared) {
                (void)execute(state);
            } else {
                state.stage = "shader_prepare_failed";
            }
        } catch (...) {
            state.internal_error = true;
            state.stage = "internal_exception";
        }
        cleanup(state);
    }

    try {
        const std::string report = make_dot_product_comparison_report(states);
        return env->NewStringUTF(report.c_str());
    } catch (...) {
        return env->NewStringUTF(
            "{\"schema\":\"rift-dot-product-paired-comparison-v1\","
            "\"stage\":\"report_allocation_failed\","
            "\"comparison_valid\":false,\"internal_error\":true}");
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_a840forge_riftprobe_MainActivity_nativeRiftParallelAluProbeJson(
    JNIEnv* env, jobject /* thiz */) {
    State state;
    try {
        if (prepare_rift_parallel_alu_shader(state)) {
            (void)execute(state);
        }
    } catch (...) {
        state.internal_error = true;
        state.stage = "internal_exception";
    }
    cleanup(state);

    try {
        const std::string report = make_report(state);
        return env->NewStringUTF(report.c_str());
    } catch (...) {
        return env->NewStringUTF(
            "{\"schema\":\"rift-vulkan-compute-probe-v1\","
            "\"stage\":\"report_allocation_failed\","
            "\"internal_error\":true}");
    }
}
