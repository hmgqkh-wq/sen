#include <jni.h>
#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <android/log.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#define LOG_TAG "A840ForgeLab"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define VK_CHECK(call) do { \
    VkResult vk_result__ = (call); \
    if (vk_result__ != VK_SUCCESS) { \
        std::ostringstream vk_error__; \
        vk_error__ << #call << " failed with VkResult " << static_cast<int>(vk_result__); \
        throw std::runtime_error(vk_error__.str()); \
    } \
} while (0)

namespace {

constexpr uint32_t kElementCount = 65536;
constexpr uint32_t kLocalSize = 64;
constexpr uint32_t kWarmupRuns = 5;
constexpr uint32_t kMeasuredRuns = 40;

std::string json_quote(const std::string& input) {
    std::ostringstream out;
    out << '"';
    for (unsigned char c : input) {
        switch (c) {
            case '"': out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            case '\b': out << "\\b"; break;
            case '\f': out << "\\f"; break;
            case '\n': out << "\\n"; break;
            case '\r': out << "\\r"; break;
            case '\t': out << "\\t"; break;
            default:
                if (c < 0x20) {
                    out << "\\u" << std::hex << std::setw(4) << std::setfill('0')
                        << static_cast<int>(c) << std::dec;
                } else {
                    out << static_cast<char>(c);
                }
        }
    }
    out << '"';
    return out.str();
}

double percentile(std::vector<double> values, double p) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    size_t index = static_cast<size_t>(std::ceil(p * values.size()));
    if (index == 0) index = 1;
    if (index > values.size()) index = values.size();
    return values[index - 1];
}

struct Buffer {
    VkBuffer handle = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkDeviceSize size = 0;
    bool coherent = false;
};

struct Context {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    uint32_t timestamp_valid_bits = 0;
    VkPhysicalDeviceProperties properties{};
    VkPhysicalDeviceDriverProperties driver_properties{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES
    };
    VkPhysicalDeviceMemoryProperties memory_properties{};
    VkDescriptorSetLayout descriptor_layout = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
    VkCommandPool command_pool = VK_NULL_HANDLE;
    bool turnip_detected = false;

    ~Context() {
        if (device != VK_NULL_HANDLE) {
            vkDeviceWaitIdle(device);
            if (command_pool != VK_NULL_HANDLE) vkDestroyCommandPool(device, command_pool, nullptr);
            if (descriptor_pool != VK_NULL_HANDLE) vkDestroyDescriptorPool(device, descriptor_pool, nullptr);
            if (pipeline_layout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
            if (descriptor_layout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, descriptor_layout, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (instance != VK_NULL_HANDLE) vkDestroyInstance(instance, nullptr);
    }
};

void initialize(Context& ctx) {
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "A840 FORGE Vulkan Lab";
    app.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    app.pEngineName = "A840 FORGE";
    app.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    app.apiVersion = VK_API_VERSION_1_2;

    VkInstanceCreateInfo instance_info{};
    instance_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instance_info.pApplicationInfo = &app;
    VK_CHECK(vkCreateInstance(&instance_info, nullptr, &ctx.instance));

    uint32_t physical_count = 0;
    VK_CHECK(vkEnumeratePhysicalDevices(ctx.instance, &physical_count, nullptr));
    if (physical_count == 0) throw std::runtime_error("Vulkan loader found no physical devices");

    std::vector<VkPhysicalDevice> devices(physical_count);
    VK_CHECK(vkEnumeratePhysicalDevices(ctx.instance, &physical_count, devices.data()));

    bool selected = false;
    for (VkPhysicalDevice candidate : devices) {
        VkPhysicalDeviceDriverProperties driver{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES
        };
        VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        props2.pNext = &driver;
        vkGetPhysicalDeviceProperties2(candidate, &props2);

        std::string name(props2.properties.deviceName);
        if (name.find("840") == std::string::npos || name.find("Adreno") == std::string::npos) {
            continue;
        }

        uint32_t family_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, nullptr);
        std::vector<VkQueueFamilyProperties> families(family_count);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, families.data());

        for (uint32_t i = 0; i < family_count; ++i) {
            if ((families[i].queueFlags & VK_QUEUE_COMPUTE_BIT) &&
                families[i].timestampValidBits != 0) {
                ctx.physical = candidate;
                ctx.properties = props2.properties;
                ctx.driver_properties = driver;
                ctx.queue_family = i;
                ctx.timestamp_valid_bits = families[i].timestampValidBits;
                selected = true;
                break;
            }
        }
        if (selected) break;
    }

    if (!selected) {
        throw std::runtime_error(
            "Adreno 840 with a compute queue supporting Vulkan timestamps was not found. "
            "The app will not benchmark a different GPU as an A840 result."
        );
    }

    if (!ctx.properties.limits.timestampComputeAndGraphics ||
        !std::isfinite(ctx.properties.limits.timestampPeriod) ||
        ctx.properties.limits.timestampPeriod <= 0.0f) {
        throw std::runtime_error("The selected Vulkan device does not provide valid compute timestamp support");
    }

    vkGetPhysicalDeviceMemoryProperties(ctx.physical, &ctx.memory_properties);

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info{};
    queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue_info.queueFamilyIndex = ctx.queue_family;
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &priority;

    VkDeviceCreateInfo device_info{};
    device_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    device_info.queueCreateInfoCount = 1;
    device_info.pQueueCreateInfos = &queue_info;
    VK_CHECK(vkCreateDevice(ctx.physical, &device_info, nullptr, &ctx.device));
    vkGetDeviceQueue(ctx.device, ctx.queue_family, 0, &ctx.queue);

    std::string driver_name(ctx.driver_properties.driverName);
    std::transform(driver_name.begin(), driver_name.end(), driver_name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    ctx.turnip_detected = driver_name.find("turnip") != std::string::npos;

    std::array<VkDescriptorSetLayoutBinding, 3> bindings{};
    for (uint32_t i = 0; i < bindings.size(); ++i) {
        bindings[i].binding = i;
        bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }

    VkDescriptorSetLayoutCreateInfo descriptor_info{};
    descriptor_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    descriptor_info.bindingCount = static_cast<uint32_t>(bindings.size());
    descriptor_info.pBindings = bindings.data();
    VK_CHECK(vkCreateDescriptorSetLayout(ctx.device, &descriptor_info, nullptr, &ctx.descriptor_layout));

    VkPipelineLayoutCreateInfo pipeline_layout_info{};
    pipeline_layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipeline_layout_info.setLayoutCount = 1;
    pipeline_layout_info.pSetLayouts = &ctx.descriptor_layout;
    VK_CHECK(vkCreatePipelineLayout(ctx.device, &pipeline_layout_info, nullptr, &ctx.pipeline_layout));

    VkDescriptorPoolSize pool_size{};
    pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    pool_size.descriptorCount = 3 * 8;
    VkDescriptorPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pool_info.maxSets = 8;
    pool_info.poolSizeCount = 1;
    pool_info.pPoolSizes = &pool_size;
    VK_CHECK(vkCreateDescriptorPool(ctx.device, &pool_info, nullptr, &ctx.descriptor_pool));

    VkCommandPoolCreateInfo command_pool_info{};
    command_pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    command_pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    command_pool_info.queueFamilyIndex = ctx.queue_family;
    VK_CHECK(vkCreateCommandPool(ctx.device, &command_pool_info, nullptr, &ctx.command_pool));

    if (ctx.properties.limits.maxComputeWorkGroupInvocations < kLocalSize ||
        ctx.properties.limits.maxComputeWorkGroupSize[0] < kLocalSize) {
        throw std::runtime_error("Adreno 840 reports an incompatible compute workgroup limit");
    }
}

uint32_t choose_memory_type(const Context& ctx, uint32_t type_bits, bool* coherent) {
    int coherent_fallback = -1;
    int visible_fallback = -1;
    for (uint32_t i = 0; i < ctx.memory_properties.memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) == 0) continue;
        VkMemoryPropertyFlags flags = ctx.memory_properties.memoryTypes[i].propertyFlags;
        if ((flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) == 0) continue;
        const bool is_coherent = (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
        const bool is_local = (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0;
        if (is_coherent && is_local) {
            *coherent = true;
            return i;
        }
        if (is_coherent && coherent_fallback < 0) coherent_fallback = static_cast<int>(i);
        if (!is_coherent && visible_fallback < 0) visible_fallback = static_cast<int>(i);
    }
    if (coherent_fallback >= 0) {
        *coherent = true;
        return static_cast<uint32_t>(coherent_fallback);
    }
    if (visible_fallback >= 0) {
        *coherent = false;
        return static_cast<uint32_t>(visible_fallback);
    }
    throw std::runtime_error("No host-visible Vulkan memory type is available for the test buffers");
}

Buffer create_buffer(Context& ctx, VkDeviceSize size, const void* initial_data = nullptr) {
    Buffer buffer{};
    buffer.size = std::max<VkDeviceSize>(size, sizeof(uint32_t));

    VkBufferCreateInfo buffer_info{};
    buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buffer_info.size = buffer.size;
    buffer_info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VK_CHECK(vkCreateBuffer(ctx.device, &buffer_info, nullptr, &buffer.handle));

    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(ctx.device, buffer.handle, &requirements);
    uint32_t memory_index = choose_memory_type(ctx, requirements.memoryTypeBits, &buffer.coherent);

    VkMemoryAllocateInfo allocation{};
    allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex = memory_index;
    VK_CHECK(vkAllocateMemory(ctx.device, &allocation, nullptr, &buffer.memory));
    VK_CHECK(vkBindBufferMemory(ctx.device, buffer.handle, buffer.memory, 0));
    VK_CHECK(vkMapMemory(ctx.device, buffer.memory, 0, VK_WHOLE_SIZE, 0, &buffer.mapped));

    if (initial_data) {
        std::memcpy(buffer.mapped, initial_data, static_cast<size_t>(buffer.size));
        if (!buffer.coherent) {
            VkMappedMemoryRange range{};
            range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
            range.memory = buffer.memory;
            range.offset = 0;
            range.size = VK_WHOLE_SIZE;
            VK_CHECK(vkFlushMappedMemoryRanges(ctx.device, 1, &range));
        }
    }
    return buffer;
}

void destroy_buffer(Context& ctx, Buffer& buffer) {
    if (buffer.mapped && buffer.memory != VK_NULL_HANDLE) {
        vkUnmapMemory(ctx.device, buffer.memory);
        buffer.mapped = nullptr;
    }
    if (buffer.handle != VK_NULL_HANDLE) {
        vkDestroyBuffer(ctx.device, buffer.handle, nullptr);
        buffer.handle = VK_NULL_HANDLE;
    }
    if (buffer.memory != VK_NULL_HANDLE) {
        vkFreeMemory(ctx.device, buffer.memory, nullptr);
        buffer.memory = VK_NULL_HANDLE;
    }
}

void invalidate_buffer(Context& ctx, const Buffer& buffer) {
    if (!buffer.coherent) {
        VkMappedMemoryRange range{};
        range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        range.memory = buffer.memory;
        range.offset = 0;
        range.size = VK_WHOLE_SIZE;
        VK_CHECK(vkInvalidateMappedMemoryRanges(ctx.device, 1, &range));
    }
}

std::vector<uint32_t> load_spirv(AAssetManager* manager, const std::string& entry) {
    const std::string path = "shaders/" + entry + ".spv";
    AAsset* asset = AAssetManager_open(manager, path.c_str(), AASSET_MODE_BUFFER);
    if (!asset) throw std::runtime_error("Missing packaged SPIR-V asset: " + path);

    const off_t length = AAsset_getLength(asset);
    if (length < 20 || (length % 4) != 0) {
        AAsset_close(asset);
        throw std::runtime_error("Invalid SPIR-V byte length for " + path);
    }

    std::vector<uint32_t> words(static_cast<size_t>(length / 4));
    int64_t read_bytes = AAsset_read(asset, words.data(), static_cast<size_t>(length));
    AAsset_close(asset);
    if (read_bytes != length) throw std::runtime_error("Could not read all bytes from " + path);
    return words;
}

VkPipeline create_compute_pipeline(Context& ctx,
                                   const std::vector<uint32_t>& code,
                                   const char* entry) {
    VkShaderModuleCreateInfo shader_info{};
    shader_info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    shader_info.codeSize = code.size() * sizeof(uint32_t);
    shader_info.pCode = code.data();

    VkShaderModule shader = VK_NULL_HANDLE;
    VK_CHECK(vkCreateShaderModule(ctx.device, &shader_info, nullptr, &shader));

    VkPipelineShaderStageCreateInfo stage{};
    stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    stage.module = shader;
    stage.pName = entry;

    VkComputePipelineCreateInfo pipeline_info{};
    pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pipeline_info.stage = stage;
    pipeline_info.layout = ctx.pipeline_layout;

    VkPipeline pipeline = VK_NULL_HANDLE;
    VkResult result = vkCreateComputePipelines(
        ctx.device, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline
    );
    vkDestroyShaderModule(ctx.device, shader, nullptr);
    if (result != VK_SUCCESS) {
        std::ostringstream message;
        message << "vkCreateComputePipelines(" << entry << ") failed with VkResult "
                << static_cast<int>(result);
        throw std::runtime_error(message.str());
    }
    return pipeline;
}

struct ProbeResult {
    std::string name;
    uint32_t workgroups = 0;
    uint32_t stride = 0;
    uint64_t input_elements = 0;
    uint64_t output_elements = 0;
    uint64_t correctness_checks = 0;
    double pipeline_build_ms = 0.0;
    double gpu_p50_ms = 0.0;
    double gpu_p95_ms = 0.0;
    double gpu_min_ms = 0.0;
    double host_p50_ms = 0.0;
    bool correctness = false;
};

enum class ProbeKind { Affine, Divergent, Memory, Shared };

bool validate_probe(ProbeKind kind,
                    const uint32_t* input,
                    const uint32_t* output,
                    uint64_t input_elements,
                    uint32_t stride) {
    if (kind == ProbeKind::Affine) {
        for (uint32_t i = 0; i < kElementCount; ++i) {
            uint32_t acc = 0;
            for (uint32_t iteration = 0; iteration < 32; ++iteration) {
                uint32_t induction = 3u + i + iteration * 5u;
                uint32_t term = (induction + 11u) * 7u;
                acc += term;
            }
            if (output[i] != acc) return false;
        }
        return true;
    }

    if (kind == ProbeKind::Divergent) {
        for (uint32_t i = 0; i < kElementCount; ++i) {
            uint32_t expected = input[i];
            if ((i & 1u) == 0) {
                for (uint32_t lane_step = 0; lane_step < 16; ++lane_step) {
                    expected += (lane_step + 1u) * 33u;
                }
            } else {
                for (uint32_t lane_step = 0; lane_step < 16; ++lane_step) {
                    expected = (expected << 1u) | (expected >> 31u);
                    expected ^= lane_step * 17u;
                }
            }
            if (output[i] != expected) return false;
        }
        return true;
    }

    if (kind == ProbeKind::Memory) {
        for (uint32_t i = 0; i < kElementCount; ++i) {
            uint64_t source = static_cast<uint64_t>(i) * stride;
            if (source >= input_elements) return false;
            uint32_t expected = input[source] + i;
            if (output[i] != expected) return false;
        }
        return true;
    }

    const uint32_t groups = (kElementCount + kLocalSize - 1u) / kLocalSize;
    for (uint32_t group = 0; group < groups; ++group) {
        uint32_t expected = 0;
        uint32_t start = group * kLocalSize;
        for (uint32_t i = 0; i < kLocalSize; ++i)
            expected += input[start + i];
        if (output[group] != expected) return false;
    }
    return true;
}

ProbeResult run_probe(Context& ctx,
                      AAssetManager* manager,
                      const std::string& name,
                      ProbeKind kind,
                      uint32_t stride) {
    ProbeResult result{};
    result.name = name;
    result.stride = stride;
    result.workgroups = (kElementCount + kLocalSize - 1u) / kLocalSize;

    const uint64_t input_count = kind == ProbeKind::Memory
        ? static_cast<uint64_t>(kElementCount) * stride
        : kElementCount;
    std::vector<uint32_t> input_data(static_cast<size_t>(input_count));
    for (uint64_t i = 0; i < input_count; ++i) {
        input_data[static_cast<size_t>(i)] =
            static_cast<uint32_t>(i) * 17u + 101u;
    }

    std::array<uint32_t, 4> params = {3u, 5u, 7u, 11u};
    if (kind == ProbeKind::Memory) params[0] = stride;

    const uint32_t output_count = kind == ProbeKind::Shared ? result.workgroups : kElementCount;
    result.input_elements = input_count;
    result.output_elements = output_count;
    Buffer input = create_buffer(ctx, input_data.size() * sizeof(uint32_t), input_data.data());
    Buffer output = create_buffer(ctx, output_count * sizeof(uint32_t));
    Buffer parameter = create_buffer(ctx, params.size() * sizeof(uint32_t), params.data());

    std::array<VkDescriptorBufferInfo, 3> buffer_infos{};
    if (kind == ProbeKind::Affine) {
        buffer_infos[0] = {output.handle, 0, output.size};
        buffer_infos[1] = {parameter.handle, 0, parameter.size};
        buffer_infos[2] = {input.handle, 0, input.size};
    } else {
        buffer_infos[0] = {input.handle, 0, input.size};
        buffer_infos[1] = {output.handle, 0, output.size};
        buffer_infos[2] = {parameter.handle, 0, parameter.size};
    }

    VkDescriptorSetAllocateInfo set_allocation{};
    set_allocation.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    set_allocation.descriptorPool = ctx.descriptor_pool;
    set_allocation.descriptorSetCount = 1;
    set_allocation.pSetLayouts = &ctx.descriptor_layout;
    VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
    VK_CHECK(vkAllocateDescriptorSets(ctx.device, &set_allocation, &descriptor_set));

    std::array<VkWriteDescriptorSet, 3> writes{};
    for (uint32_t i = 0; i < writes.size(); ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = descriptor_set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[i].pBufferInfo = &buffer_infos[i];
    }
    vkUpdateDescriptorSets(ctx.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);

    std::vector<uint32_t> code = load_spirv(manager, name);
    auto build_start = std::chrono::steady_clock::now();
    VkPipeline pipeline = create_compute_pipeline(ctx, code, name.c_str());
    auto build_end = std::chrono::steady_clock::now();
    result.pipeline_build_ms =
        std::chrono::duration<double, std::milli>(build_end - build_start).count();

    VkQueryPoolCreateInfo query_info{};
    query_info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    query_info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    query_info.queryCount = 2;
    VkQueryPool query_pool = VK_NULL_HANDLE;
    VK_CHECK(vkCreateQueryPool(ctx.device, &query_info, nullptr, &query_pool));

    VkCommandBufferAllocateInfo command_allocation{};
    command_allocation.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    command_allocation.commandPool = ctx.command_pool;
    command_allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_allocation.commandBufferCount = 1;
    VkCommandBuffer command = VK_NULL_HANDLE;
    VK_CHECK(vkAllocateCommandBuffers(ctx.device, &command_allocation, &command));

    VkFenceCreateInfo fence_info{};
    fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VkFence fence = VK_NULL_HANDLE;
    VK_CHECK(vkCreateFence(ctx.device, &fence_info, nullptr, &fence));

    std::vector<double> gpu_samples;
    std::vector<double> host_samples;
    gpu_samples.reserve(kMeasuredRuns);
    host_samples.reserve(kMeasuredRuns);
    const uint64_t timestamp_mask = ctx.timestamp_valid_bits >= 64
        ? UINT64_MAX
        : ((1ull << ctx.timestamp_valid_bits) - 1ull);

    auto execute_once = [&](bool collect) {
        VK_CHECK(vkWaitForFences(ctx.device, 1, &fence, VK_TRUE, UINT64_MAX));
        VK_CHECK(vkResetFences(ctx.device, 1, &fence));
        VK_CHECK(vkResetCommandBuffer(command, 0));

        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK_CHECK(vkBeginCommandBuffer(command, &begin));

        vkCmdResetQueryPool(command, query_pool, 0, 2);

        VkMemoryBarrier write_after_write{};
        write_after_write.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        write_after_write.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        write_after_write.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(
            command,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0,
            1, &write_after_write,
            0, nullptr,
            0, nullptr
        );

        vkCmdWriteTimestamp(
            command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, query_pool, 0
        );
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(
            command, VK_PIPELINE_BIND_POINT_COMPUTE, ctx.pipeline_layout,
            0, 1, &descriptor_set, 0, nullptr
        );
        vkCmdDispatch(command, result.workgroups, 1, 1);
        vkCmdWriteTimestamp(
            command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, query_pool, 1
        );

        VkMemoryBarrier host_read{};
        host_read.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        host_read.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        host_read.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(
            command,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_HOST_BIT,
            0,
            1, &host_read,
            0, nullptr,
            0, nullptr
        );

        VK_CHECK(vkEndCommandBuffer(command));
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command;

        auto host_start = std::chrono::steady_clock::now();
        VK_CHECK(vkQueueSubmit(ctx.queue, 1, &submit, fence));
        VK_CHECK(vkWaitForFences(ctx.device, 1, &fence, VK_TRUE, UINT64_MAX));
        auto host_end = std::chrono::steady_clock::now();

        if (collect) {
            std::array<uint64_t, 2> timestamps{};
            VK_CHECK(vkGetQueryPoolResults(
                ctx.device, query_pool, 0, 2,
                sizeof(timestamps), timestamps.data(),
                sizeof(uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT
            ));
            uint64_t ticks = (timestamps[1] - timestamps[0]) & timestamp_mask;
            double gpu_ms = (static_cast<double>(ticks) *
                             static_cast<double>(ctx.properties.limits.timestampPeriod)) / 1.0e6;
            double host_ms =
                std::chrono::duration<double, std::milli>(host_end - host_start).count();
            if (!std::isfinite(gpu_ms) || gpu_ms <= 0.0) {
                throw std::runtime_error(name + ": invalid Vulkan GPU timestamp interval");
            }
            gpu_samples.push_back(gpu_ms);
            host_samples.push_back(host_ms);
        }
    };

    for (uint32_t i = 0; i < kWarmupRuns; ++i) execute_once(false);
    for (uint32_t i = 0; i < kMeasuredRuns; ++i) execute_once(true);

    VK_CHECK(vkWaitForFences(ctx.device, 1, &fence, VK_TRUE, UINT64_MAX));
    invalidate_buffer(ctx, output);
    result.correctness = validate_probe(
        kind,
        static_cast<const uint32_t*>(input.mapped),
        static_cast<const uint32_t*>(output.mapped),
        input_count,
        stride
    );

    result.gpu_p50_ms = percentile(gpu_samples, 0.50);
    result.gpu_p95_ms = percentile(gpu_samples, 0.95);
    result.gpu_min_ms = *std::min_element(gpu_samples.begin(), gpu_samples.end());
    result.host_p50_ms = percentile(host_samples, 0.50);

    vkDestroyFence(ctx.device, fence, nullptr);
    vkFreeCommandBuffers(ctx.device, ctx.command_pool, 1, &command);
    vkDestroyQueryPool(ctx.device, query_pool, nullptr);
    vkDestroyPipeline(ctx.device, pipeline, nullptr);
    vkFreeDescriptorSets(ctx.device, ctx.descriptor_pool, 1, &descriptor_set);
    destroy_buffer(ctx, parameter);
    destroy_buffer(ctx, output);
    destroy_buffer(ctx, input);

    if (!result.correctness) {
        throw std::runtime_error(name + ": exhaustive CPU reference validation failed");
    }
    result.correctness_checks = result.output_elements;
    return result;
}

std::string make_report(const Context& ctx, int thermal_status,
                        const std::vector<ProbeResult>& results) {
    const auto& p = ctx.properties;
    const auto& d = ctx.driver_properties;
    const uint32_t api_major = VK_VERSION_MAJOR(p.apiVersion);
    const uint32_t api_minor = VK_VERSION_MINOR(p.apiVersion);
    const uint32_t api_patch = VK_VERSION_PATCH(p.apiVersion);
    std::ostringstream out;
    out << std::fixed << std::setprecision(6);
    out << "{\n"
        << "  \"schema\": \"a840-ondevice-vulkan-lab-v4\",\n"
        << "  \"target\": {\n"
        << "    \"expected_gpu\": \"Adreno 840\",\n"
        << "    \"device_name\": " << json_quote(p.deviceName) << ",\n"
        << "    \"device_name_match\": true,\n"
        << "    \"vendor_id\": " << p.vendorID << ",\n"
        << "    \"vulkan_device_id\": " << p.deviceID << ",\n"
        << "    \"vulkan_api\": \"" << api_major << "." << api_minor << "." << api_patch << "\",\n"
        << "    \"driver_name\": " << json_quote(d.driverName) << ",\n"
        << "    \"driver_info\": " << json_quote(d.driverInfo) << ",\n"
        << "    \"driver_id\": " << static_cast<uint32_t>(d.driverID) << ",\n"
        << "    \"turnip_detected\": " << (ctx.turnip_detected ? "true" : "false") << ",\n"
        << "    \"chip_id_status\": \"not exposed by standard Vulkan physical-device properties\"\n"
        << "  },\n"
        << "  \"capture\": {\n"
        << "    \"warmup_runs\": " << kWarmupRuns << ",\n"
        << "    \"measured_runs\": " << kMeasuredRuns << ",\n"
        << "    \"global_invocations\": " << kElementCount << ",\n"
        << "    \"workgroup_size\": " << kLocalSize << ",\n"
        << "    \"timestamp_valid_bits\": " << ctx.timestamp_valid_bits << ",\n"
        << "    \"timestamp_compute_graphics_supported\": "
        << (p.limits.timestampComputeAndGraphics ? "true" : "false") << ",\n"
        << "    \"timestamp_period_ns\": " << p.limits.timestampPeriod << ",\n"
        << "    \"thermal_status_start\": " << thermal_status << "\n"
        << "  },\n"
        << "  \"results\": [\n";

    for (size_t i = 0; i < results.size(); ++i) {
        const ProbeResult& r = results[i];
        out << "    {\n"
            << "      \"shader\": " << json_quote(r.name) << ",\n"
            << "      \"workgroup_size\": [" << kLocalSize << ", 1, 1],\n"
            << "      \"workgroups\": " << r.workgroups << ",\n"
            << "      \"stride\": " << r.stride << ",\n"
            << "      \"input_elements\": " << r.input_elements << ",\n"
            << "      \"output_elements\": " << r.output_elements << ",\n"
            << "      \"input_bytes\": " << r.input_elements * sizeof(uint32_t) << ",\n"
            << "      \"output_bytes\": " << r.output_elements * sizeof(uint32_t) << ",\n"
            << "      \"correctness_checks\": " << r.correctness_checks << ",\n"
            << "      \"pipeline_build_ms\": " << r.pipeline_build_ms << ",\n"
            << "      \"gpu_time_ms\": {\"min\": " << r.gpu_min_ms
            << ", \"p50\": " << r.gpu_p50_ms
            << ", \"p95\": " << r.gpu_p95_ms << "},\n"
            << "      \"host_submit_wait_p50_ms\": " << r.host_p50_ms << ",\n"
            << "      \"correctness\": \"" << (r.correctness ? "pass" : "fail") << "\"\n"
            << "    }" << (i + 1 == results.size() ? "\n" : ",\n");
    }

    out << "  ],\n"
        << "  \"interpretation\": {\n"
        << "    \"status\": \"device_measured\",\n"
        << "    \"turnip_result\": " << json_quote(
               ctx.turnip_detected
                   ? "Turnip driver name detected by Vulkan"
                   : "Non-Turnip system driver detected; these timings are not evidence of FORGE Turnip performance"
           ) << ",\n"
        << "    \"timing_note\": \"GPU timestamps measure the single compute dispatch; host submit/wait time is reported separately.\",\n"
        << "    \"correctness_note\": \"Selected output elements are checked against CPU reference calculations.\",\n"
        << "    \"thermal_note\": \"Compare captures only at similar thermal status and ambient/device state.\"\n"
        << "  }\n"
        << "}\n";
    return out.str();
}

std::string write_error(const std::string& message, const std::string& path) {
    std::string report =
        "{\n  \"schema\": \"a840-ondevice-vulkan-lab-v4\",\n  \"status\": \"error\",\n  \"error\": " + json_quote(message) + "\n}\n";
    if (!path.empty()) {
        std::ofstream file(path);
        if (file) file << report;
    }
    return report;
}

} // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_org_a840forge_lab_MainActivity_nativeRun(
    JNIEnv* env, jobject,
    jobject java_asset_manager,
    jstring java_report_path,
    jint thermal_status) {

    const char* report_chars = env->GetStringUTFChars(java_report_path, nullptr);
    std::string report_path = report_chars ? report_chars : "";
    if (report_chars) env->ReleaseStringUTFChars(java_report_path, report_chars);

    try {
        AAssetManager* manager = AAssetManager_fromJava(env, java_asset_manager);
        if (!manager) throw std::runtime_error("Android AssetManager is unavailable");

        Context context;
        initialize(context);
        LOGI("Using Vulkan device: %s; driver: %s",
             context.properties.deviceName, context.driver_properties.driverName);

        std::vector<ProbeResult> results;
        results.reserve(6);
        results.push_back(run_probe(context, manager, "affine_lsr_probe", ProbeKind::Affine, 1));
        results.push_back(run_probe(context, manager, "divergent_loop_probe", ProbeKind::Divergent, 1));
        results.push_back(run_probe(context, manager, "memory_stride_probe", ProbeKind::Memory, 1));
        results.push_back(run_probe(context, manager, "memory_stride_probe", ProbeKind::Memory, 4));
        results.push_back(run_probe(context, manager, "memory_stride_probe", ProbeKind::Memory, 16));
        results.push_back(run_probe(context, manager, "shared_reduce_probe", ProbeKind::Shared, 1));

        std::string report = make_report(context, thermal_status, results);
        if (!report_path.empty()) {
            std::ofstream file(report_path);
            if (!file) throw std::runtime_error("Could not write report to " + report_path);
            file << report;
        }
        return env->NewStringUTF(report.c_str());
    } catch (const std::exception& error) {
        LOGI("Vulkan laboratory failed: %s", error.what());
        std::string report = write_error(error.what(), report_path);
        return env->NewStringUTF(report.c_str());
    }
}
