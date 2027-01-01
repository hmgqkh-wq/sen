#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <android/log.h>
#include <dlfcn.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
constexpr char kTag[] = "RIFT-ICD";
constexpr std::uint32_t kMaxLoaderInterfaceVersion = 5U;
using PfnIcdNegotiate = VkResult (VKAPI_PTR *)(std::uint32_t*);
using PfnIcdGetInstanceProcAddr =
    PFN_vkVoidFunction (VKAPI_PTR *)(VkInstance, const char*);
using PfnIcdGetPhysicalDeviceProcAddr =
    PFN_vkVoidFunction (VKAPI_PTR *)(VkInstance, const char*);
using PfnEnumeratePhysicalDeviceGroups = VkResult (VKAPI_PTR *)(
    VkInstance, std::uint32_t*, VkPhysicalDeviceGroupProperties*);

struct VendorIcd final {
    void* library{nullptr};
    PfnIcdGetInstanceProcAddr gipa{nullptr};
    PfnIcdGetPhysicalDeviceProcAddr physical_gpa{nullptr};
    std::uint32_t interface_version{0U};
    bool ready{false};
};
VendorIcd g_vendor;
std::once_flag g_vendor_once;

struct DeviceState final {
    PFN_vkGetDeviceProcAddr gdpa{nullptr};
};
struct CommandBufferState final {
    VkDevice device{VK_NULL_HANDLE};
    VkCommandPool pool{VK_NULL_HANDLE};
    std::mutex mutex;
    std::unordered_map<std::uint32_t, VkPipeline> pipelines;
};

std::mutex g_state_mutex;
std::unordered_map<VkPhysicalDevice, VkInstance> g_physical_devices;
std::unordered_map<VkDevice, DeviceState> g_devices;
std::unordered_map<void*, VkDevice> g_dispatch_devices;
std::unordered_map<VkCommandBuffer, std::shared_ptr<CommandBufferState>>
    g_command_buffers;

void log_error(const char* message) noexcept {
    __android_log_write(ANDROID_LOG_ERROR, kTag, message);
}
template <typename T>
PFN_vkVoidFunction as_void_function(T function) noexcept {
    return reinterpret_cast<PFN_vkVoidFunction>(function);
}

bool load_vendor_icd() noexcept {
    const char* override_path = std::getenv("RIFT_VENDOR_ICD_PATH");
    const std::array<const char*, 5U> candidates{
        override_path,
        "vulkan.adreno.so",
        "/vendor/lib64/hw/vulkan.adreno.so",
        "/vendor/lib64/hw/vulkan.qcom.so",
        "/system/vendor/lib64/hw/vulkan.adreno.so"
    };
    for (const char* path : candidates) {
        if (path == nullptr || path[0] == '\0') continue;
        (void)dlerror();
        void* library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (library == nullptr) {
            const char* error = dlerror();
            if (error != nullptr)
                __android_log_print(ANDROID_LOG_WARN, kTag,
                                    "vendor ICD load failed at %s: %s", path, error);
            continue;
        }
        auto gipa = reinterpret_cast<PfnIcdGetInstanceProcAddr>(
            dlsym(library, "vk_icdGetInstanceProcAddr"));
        if (gipa == nullptr)
            gipa = reinterpret_cast<PfnIcdGetInstanceProcAddr>(
                dlsym(library, "vkGetInstanceProcAddr"));
        if (gipa == nullptr) {
            __android_log_print(ANDROID_LOG_WARN, kTag,
                                "%s has no Vulkan proc-address symbol", path);
            (void)dlclose(library);
            continue;
        }

        auto negotiate = reinterpret_cast<PfnIcdNegotiate>(
            dlsym(library, "vk_icdNegotiateLoaderICDInterfaceVersion"));
        if (negotiate == nullptr) {
            negotiate = reinterpret_cast<PfnIcdNegotiate>(
                gipa(VK_NULL_HANDLE,
                     "vk_icdNegotiateLoaderICDInterfaceVersion"));
        }
        if (negotiate == nullptr) {
            __android_log_print(ANDROID_LOG_ERROR, kTag,
                                "%s does not expose ICD interface negotiation",
                                path);
            (void)dlclose(library);
            continue;
        }
        std::uint32_t downstream_version = kMaxLoaderInterfaceVersion;
        const VkResult negotiation_result = negotiate(&downstream_version);
        if (negotiation_result != VK_SUCCESS ||
            downstream_version < kMaxLoaderInterfaceVersion) {
            __android_log_print(ANDROID_LOG_ERROR, kTag,
                                "vendor ICD at %s cannot provide loader interface v5 (result=%d, version=%u)",
                                path, negotiation_result, downstream_version);
            (void)dlclose(library);
            continue;
        }

        g_vendor.library = library;
        g_vendor.gipa = gipa;
        g_vendor.physical_gpa =
            reinterpret_cast<PfnIcdGetPhysicalDeviceProcAddr>(
                dlsym(library, "vk_icdGetPhysicalDeviceProcAddr"));
        if (g_vendor.physical_gpa == nullptr) {
            g_vendor.physical_gpa =
                reinterpret_cast<PfnIcdGetPhysicalDeviceProcAddr>(
                    gipa(VK_NULL_HANDLE, "vk_icdGetPhysicalDeviceProcAddr"));
        }
        g_vendor.interface_version =
            std::min(downstream_version, kMaxLoaderInterfaceVersion);
        g_vendor.ready = true;
        __android_log_print(ANDROID_LOG_INFO, kTag,
                            "RIFT ICD proxy chained to Qualcomm ICD %s (loader interface %u)",
                            path, g_vendor.interface_version);
        return true;
    }
    log_error("Unable to load Qualcomm Adreno vendor ICD in this linker namespace");
    return false;
}

bool ensure_vendor() noexcept {
    std::call_once(g_vendor_once, [] { (void)load_vendor_icd(); });
    return g_vendor.ready;
}
PFN_vkVoidFunction vendor_gipa(VkInstance instance, const char* name) noexcept {
    return name != nullptr && ensure_vendor()
        ? g_vendor.gipa(instance, name) : nullptr;
}
bool get_device_state(VkDevice device, DeviceState& out) noexcept {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    const auto it = g_devices.find(device);
    if (it == g_devices.end()) return false;
    out = it->second;
    return true;
}
PFN_vkVoidFunction device_function(VkDevice device, const char* name) noexcept {
    DeviceState state;
    if (!get_device_state(device, state) || state.gdpa == nullptr) return nullptr;
    return state.gdpa(device, name);
}
std::shared_ptr<CommandBufferState> get_command_state(
    VkCommandBuffer command_buffer) noexcept {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    const auto it = g_command_buffers.find(command_buffer);
    return it == g_command_buffers.end() ? nullptr : it->second;
}
void* device_dispatch_key(VkDevice device) noexcept {
    return device == VK_NULL_HANDLE ? nullptr
        : *reinterpret_cast<void**>(device);
}
void* command_dispatch_key(VkCommandBuffer command_buffer) noexcept {
    return command_buffer == VK_NULL_HANDLE ? nullptr
        : *reinterpret_cast<void**>(command_buffer);
}
VkDevice command_buffer_device(VkCommandBuffer command_buffer) noexcept {
    const auto state = get_command_state(command_buffer);
    if (state != nullptr) return state->device;
    // The loader contract places its dispatch-table pointer in the first
    // word of every dispatchable object. Use that to recover the correct
    // downstream device when a valid command buffer is not in our cache.
    void* dispatch_key = command_dispatch_key(command_buffer);
    if (dispatch_key == nullptr) return VK_NULL_HANDLE;
    std::lock_guard<std::mutex> lock(g_state_mutex);
    const auto it = g_dispatch_devices.find(dispatch_key);
    return it == g_dispatch_devices.end() ? VK_NULL_HANDLE : it->second;
}
PFN_vkVoidFunction command_buffer_function(
    VkCommandBuffer command_buffer, const char* name) noexcept {
    const VkDevice device = command_buffer_device(command_buffer);
    return device == VK_NULL_HANDLE ? nullptr : device_function(device, name);
}
void clear_pool_state(VkDevice device, VkCommandPool pool) noexcept {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    for (const auto& entry : g_command_buffers) {
        if (entry.second->device != device || entry.second->pool != pool)
            continue;
        std::lock_guard<std::mutex> state_lock(entry.second->mutex);
        entry.second->pipelines.clear();
    }
}
void erase_pool(VkDevice device, VkCommandPool pool) noexcept {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    for (auto it = g_command_buffers.begin(); it != g_command_buffers.end();) {
        if (it->second->device == device && it->second->pool == pool)
            it = g_command_buffers.erase(it);
        else
            ++it;
    }
}
void erase_device(VkDevice device) noexcept {
    void* dispatch_key = device_dispatch_key(device);
    std::lock_guard<std::mutex> lock(g_state_mutex);
    for (auto it = g_command_buffers.begin(); it != g_command_buffers.end();) {
        if (it->second->device == device) it = g_command_buffers.erase(it);
        else ++it;
    }
    if (dispatch_key != nullptr)
        g_dispatch_devices.erase(dispatch_key);
    g_devices.erase(device);
}
void erase_instance(VkInstance instance) noexcept {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    for (auto it = g_physical_devices.begin(); it != g_physical_devices.end();) {
        if (it->second == instance) it = g_physical_devices.erase(it);
        else ++it;
    }
}
void map_physical_devices(VkInstance instance, std::uint32_t capacity,
                          const VkPhysicalDevice* devices,
                          VkResult result) noexcept {
    if (devices == nullptr || (result != VK_SUCCESS && result != VK_INCOMPLETE))
        return;
    std::lock_guard<std::mutex> lock(g_state_mutex);
    for (std::uint32_t i = 0U; i < capacity; ++i)
        if (devices[i] != VK_NULL_HANDLE)
            g_physical_devices.insert_or_assign(devices[i], instance);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL rift_gipa(
    VkInstance instance, const char* name);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL rift_gdpa(
    VkDevice device, const char* name);

VKAPI_ATTR VkResult VKAPI_CALL rift_create_instance(
    const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator,
    VkInstance* instance) {
    auto fn = reinterpret_cast<PFN_vkCreateInstance>(
        vendor_gipa(VK_NULL_HANDLE, "vkCreateInstance"));
    if (fn == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    return fn(info, allocator, instance);
}
VKAPI_ATTR void VKAPI_CALL rift_destroy_instance(
    VkInstance instance, const VkAllocationCallbacks* allocator) {
    auto fn = reinterpret_cast<PFN_vkDestroyInstance>(
        vendor_gipa(instance, "vkDestroyInstance"));
    if (fn != nullptr) fn(instance, allocator);
    erase_instance(instance);
}
VKAPI_ATTR VkResult VKAPI_CALL rift_enumerate_physical_devices(
    VkInstance instance, std::uint32_t* count, VkPhysicalDevice* devices) {
    auto fn = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
        vendor_gipa(instance, "vkEnumeratePhysicalDevices"));
    if (fn == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    const std::uint32_t capacity =
        count == nullptr || devices == nullptr ? 0U : *count;
    const VkResult result = fn(instance, count, devices);
    const std::uint32_t written =
        count == nullptr || devices == nullptr ? 0U : std::min(capacity, *count);
    map_physical_devices(instance, written, devices, result);
    return result;
}
VKAPI_ATTR VkResult VKAPI_CALL rift_enumerate_physical_device_groups(
    VkInstance instance, std::uint32_t* count,
    VkPhysicalDeviceGroupProperties* groups) {
    auto fn = reinterpret_cast<PfnEnumeratePhysicalDeviceGroups>(
        vendor_gipa(instance, "vkEnumeratePhysicalDeviceGroups"));
    if (fn == nullptr)
        fn = reinterpret_cast<PfnEnumeratePhysicalDeviceGroups>(
            vendor_gipa(instance, "vkEnumeratePhysicalDeviceGroupsKHR"));
    if (fn == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    const std::uint32_t capacity =
        count == nullptr || groups == nullptr ? 0U : *count;
    const VkResult result = fn(instance, count, groups);
    if (count != nullptr && groups != nullptr &&
        (result == VK_SUCCESS || result == VK_INCOMPLETE)) {
        const std::uint32_t written = std::min(capacity, *count);
        std::lock_guard<std::mutex> lock(g_state_mutex);
        for (std::uint32_t g = 0U; g < written; ++g) {
            const auto members = std::min(
                groups[g].physicalDeviceCount,
                static_cast<std::uint32_t>(VK_MAX_DEVICE_GROUP_SIZE));
            for (std::uint32_t m = 0U; m < members; ++m) {
                const VkPhysicalDevice physical = groups[g].physicalDevices[m];
                if (physical != VK_NULL_HANDLE)
                    g_physical_devices.insert_or_assign(physical, instance);
            }
        }
    }
    return result;
}
VKAPI_ATTR VkResult VKAPI_CALL rift_create_device(
    VkPhysicalDevice physical, const VkDeviceCreateInfo* info,
    const VkAllocationCallbacks* allocator, VkDevice* device) {
    VkInstance instance = VK_NULL_HANDLE;
    {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        const auto it = g_physical_devices.find(physical);
        if (it != g_physical_devices.end()) instance = it->second;
    }
    if (instance == VK_NULL_HANDLE) return VK_ERROR_INITIALIZATION_FAILED;
    auto create = reinterpret_cast<PFN_vkCreateDevice>(
        vendor_gipa(instance, "vkCreateDevice"));
    auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
        vendor_gipa(instance, "vkGetDeviceProcAddr"));
    if (create == nullptr || gdpa == nullptr)
        return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult result = create(physical, info, allocator, device);
    if (result == VK_SUCCESS && device != nullptr && *device != VK_NULL_HANDLE) {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        g_devices.insert_or_assign(*device, DeviceState{gdpa});
    }
    return result;
}
VKAPI_ATTR void VKAPI_CALL rift_destroy_device(
    VkDevice device, const VkAllocationCallbacks* allocator) {
    DeviceState state;
    if (get_device_state(device, state) && state.gdpa != nullptr) {
        auto fn = reinterpret_cast<PFN_vkDestroyDevice>(
            state.gdpa(device, "vkDestroyDevice"));
        if (fn != nullptr) fn(device, allocator);
    }
    erase_device(device);
}

VKAPI_ATTR VkResult VKAPI_CALL rift_allocate_command_buffers(
    VkDevice device, const VkCommandBufferAllocateInfo* info,
    VkCommandBuffer* buffers) {
    const void* dispatch_key = device_dispatch_key(device);
    if (dispatch_key == nullptr) {
        log_error("loader did not initialize VkDevice dispatch data before command-buffer allocation");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    auto fn = reinterpret_cast<PFN_vkAllocateCommandBuffers>(
        device_function(device, "vkAllocateCommandBuffers"));
    auto free_fn = reinterpret_cast<PFN_vkFreeCommandBuffers>(
        device_function(device, "vkFreeCommandBuffers"));
    if (fn == nullptr || free_fn == nullptr)
        return VK_ERROR_INITIALIZATION_FAILED;
    {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        g_dispatch_devices.insert_or_assign(dispatch_key, device);
    }
    const VkResult result = fn(device, info, buffers);
    if (result != VK_SUCCESS || info == nullptr || buffers == nullptr)
        return result;

    bool tracking_failed = false;
    try {
        for (std::uint32_t i = 0U; i < info->commandBufferCount; ++i) {
            if (buffers[i] == VK_NULL_HANDLE) {
                tracking_failed = true;
                break;
            }
            auto state = std::make_shared<CommandBufferState>();
            state->device = device;
            state->pool = info->commandPool;
            std::lock_guard<std::mutex> lock(g_state_mutex);
            g_command_buffers.insert_or_assign(buffers[i], std::move(state));
        }
    } catch (...) {
        tracking_failed = true;
    }
    if (tracking_failed) {
        {
            std::lock_guard<std::mutex> lock(g_state_mutex);
            for (std::uint32_t i = 0U; i < info->commandBufferCount; ++i)
                if (buffers[i] != VK_NULL_HANDLE)
                    g_command_buffers.erase(buffers[i]);
        }
        free_fn(device, info->commandPool, info->commandBufferCount, buffers);
        log_error("command-buffer tracking allocation failed; downstream buffers were rolled back");
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    return result;
}
VKAPI_ATTR void VKAPI_CALL rift_free_command_buffers(
    VkDevice device, VkCommandPool pool, std::uint32_t count,
    const VkCommandBuffer* buffers) {
    auto fn = reinterpret_cast<PFN_vkFreeCommandBuffers>(
        device_function(device, "vkFreeCommandBuffers"));
    if (fn != nullptr) fn(device, pool, count, buffers);
    if (buffers == nullptr) return;
    std::lock_guard<std::mutex> lock(g_state_mutex);
    for (std::uint32_t i = 0U; i < count; ++i) g_command_buffers.erase(buffers[i]);
}
VKAPI_ATTR VkResult VKAPI_CALL rift_begin_command_buffer(
    VkCommandBuffer command_buffer, const VkCommandBufferBeginInfo* info) {
    auto state = get_command_state(command_buffer);
    auto fn = reinterpret_cast<PFN_vkBeginCommandBuffer>(
        state != nullptr
            ? device_function(state->device, "vkBeginCommandBuffer")
            : command_buffer_function(command_buffer, "vkBeginCommandBuffer"));
    if (fn == nullptr) {
        log_error("untracked command buffer cannot be safely routed to vkBeginCommandBuffer");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    if (state != nullptr) {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->pipelines.clear();
    }
    return fn(command_buffer, info);
}
VKAPI_ATTR VkResult VKAPI_CALL rift_reset_command_buffer(
    VkCommandBuffer command_buffer, VkCommandBufferResetFlags flags) {
    auto state = get_command_state(command_buffer);
    auto fn = reinterpret_cast<PFN_vkResetCommandBuffer>(
        state != nullptr
            ? device_function(state->device, "vkResetCommandBuffer")
            : command_buffer_function(command_buffer, "vkResetCommandBuffer"));
    if (fn == nullptr) {
        log_error("untracked command buffer cannot be safely routed to vkResetCommandBuffer");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const VkResult result = fn(command_buffer, flags);
    if (result == VK_SUCCESS && state != nullptr) {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->pipelines.clear();
    }
    return result;
}
VKAPI_ATTR VkResult VKAPI_CALL rift_reset_command_pool(
    VkDevice device, VkCommandPool pool, VkCommandPoolResetFlags flags) {
    auto fn = reinterpret_cast<PFN_vkResetCommandPool>(
        device_function(device, "vkResetCommandPool"));
    if (fn == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult result = fn(device, pool, flags);
    if (result == VK_SUCCESS) clear_pool_state(device, pool);
    return result;
}
VKAPI_ATTR void VKAPI_CALL rift_destroy_command_pool(
    VkDevice device, VkCommandPool pool, const VkAllocationCallbacks* allocator) {
    auto fn = reinterpret_cast<PFN_vkDestroyCommandPool>(
        device_function(device, "vkDestroyCommandPool"));
    if (fn != nullptr) fn(device, pool, allocator);
    erase_pool(device, pool);
}
VKAPI_ATTR void VKAPI_CALL rift_cmd_execute_commands(
    VkCommandBuffer command_buffer, std::uint32_t count,
    const VkCommandBuffer* secondary) {
    auto state = get_command_state(command_buffer);
    auto fn = reinterpret_cast<PFN_vkCmdExecuteCommands>(
        state != nullptr
            ? device_function(state->device, "vkCmdExecuteCommands")
            : command_buffer_function(command_buffer, "vkCmdExecuteCommands"));
    if (fn == nullptr) {
        log_error("untracked command buffer cannot be safely routed to vkCmdExecuteCommands");
        return;
    }
    fn(command_buffer, count, secondary);
    if (state != nullptr) {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->pipelines.clear();
    }
}
VKAPI_ATTR void VKAPI_CALL rift_cmd_bind_pipeline(
    VkCommandBuffer command_buffer, VkPipelineBindPoint bind_point,
    VkPipeline pipeline) {
    auto state = get_command_state(command_buffer);
    auto fn = reinterpret_cast<PFN_vkCmdBindPipeline>(
        state != nullptr
            ? device_function(state->device, "vkCmdBindPipeline")
            : command_buffer_function(command_buffer, "vkCmdBindPipeline"));
    if (fn == nullptr) {
        log_error("untracked command buffer cannot be safely routed to vkCmdBindPipeline");
        return;
    }

    if (state == nullptr) {
        fn(command_buffer, bind_point, pipeline);
        return;
    }
    std::lock_guard<std::mutex> lock(state->mutex);
    const auto key = static_cast<std::uint32_t>(bind_point);
    const auto previous = state->pipelines.find(key);
    if (previous != state->pipelines.end() && previous->second == pipeline)
        return;
    fn(command_buffer, bind_point, pipeline);
    state->pipelines.insert_or_assign(key, pipeline);
}
VKAPI_ATTR void VKAPI_CALL rift_destroy_pipeline(
    VkDevice device, VkPipeline pipeline,
    const VkAllocationCallbacks* allocator) {
    auto fn = reinterpret_cast<PFN_vkDestroyPipeline>(
        device_function(device, "vkDestroyPipeline"));
    if (fn != nullptr) fn(device, pipeline, allocator);

    std::vector<std::shared_ptr<CommandBufferState>> states;
    {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        states.reserve(g_command_buffers.size());
        for (const auto& entry : g_command_buffers)
            if (entry.second->device == device) states.push_back(entry.second);
    }
    for (const auto& state : states) {
        std::lock_guard<std::mutex> lock(state->mutex);
        for (auto it = state->pipelines.begin(); it != state->pipelines.end();) {
            if (it->second == pipeline) it = state->pipelines.erase(it);
            else ++it;
        }
    }
}

PFN_vkVoidFunction instance_wrapper(const char* name) noexcept {
    if (name == nullptr) return nullptr;
    if (std::strcmp(name, "vkGetInstanceProcAddr") == 0)
        return as_void_function(&rift_gipa);
    if (std::strcmp(name, "vkCreateInstance") == 0)
        return as_void_function(&rift_create_instance);
    if (std::strcmp(name, "vkDestroyInstance") == 0)
        return as_void_function(&rift_destroy_instance);
    if (std::strcmp(name, "vkEnumeratePhysicalDevices") == 0)
        return as_void_function(&rift_enumerate_physical_devices);
    if (std::strcmp(name, "vkEnumeratePhysicalDeviceGroups") == 0 ||
        std::strcmp(name, "vkEnumeratePhysicalDeviceGroupsKHR") == 0)
        return as_void_function(&rift_enumerate_physical_device_groups);
    if (std::strcmp(name, "vkCreateDevice") == 0)
        return as_void_function(&rift_create_device);
    return nullptr;
}
PFN_vkVoidFunction device_wrapper(const char* name) noexcept {
    if (name == nullptr) return nullptr;
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0)
        return as_void_function(&rift_gdpa);
    if (std::strcmp(name, "vkDestroyDevice") == 0)
        return as_void_function(&rift_destroy_device);
    if (std::strcmp(name, "vkAllocateCommandBuffers") == 0)
        return as_void_function(&rift_allocate_command_buffers);
    if (std::strcmp(name, "vkFreeCommandBuffers") == 0)
        return as_void_function(&rift_free_command_buffers);
    if (std::strcmp(name, "vkBeginCommandBuffer") == 0)
        return as_void_function(&rift_begin_command_buffer);
    if (std::strcmp(name, "vkResetCommandBuffer") == 0)
        return as_void_function(&rift_reset_command_buffer);
    if (std::strcmp(name, "vkResetCommandPool") == 0)
        return as_void_function(&rift_reset_command_pool);
    if (std::strcmp(name, "vkDestroyCommandPool") == 0)
        return as_void_function(&rift_destroy_command_pool);
    if (std::strcmp(name, "vkCmdExecuteCommands") == 0)
        return as_void_function(&rift_cmd_execute_commands);
    if (std::strcmp(name, "vkCmdBindPipeline") == 0)
        return as_void_function(&rift_cmd_bind_pipeline);
    if (std::strcmp(name, "vkDestroyPipeline") == 0)
        return as_void_function(&rift_destroy_pipeline);
    return nullptr;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL rift_gdpa(
    VkDevice device, const char* name) {
    DeviceState state;
    if (get_device_state(device, state)) {
        void* dispatch_key = device_dispatch_key(device);
        if (dispatch_key != nullptr) {
            std::lock_guard<std::mutex> lock(g_state_mutex);
            g_dispatch_devices.insert_or_assign(dispatch_key, device);
        }
    }
    const auto wrapper = device_wrapper(name);
    if (wrapper != nullptr) return wrapper;
    return device_function(device, name);
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL rift_gipa(
    VkInstance instance, const char* name) {
    const auto wrapper = instance_wrapper(name);
    if (wrapper != nullptr) return wrapper;
    const auto device = device_wrapper(name);
    if (device != nullptr) return device;
    return vendor_gipa(instance, name);
}
}  // namespace

extern "C" __attribute__((visibility("default")))
VKAPI_ATTR VkResult VKAPI_CALL vk_icdNegotiateLoaderICDInterfaceVersion(
    std::uint32_t* version) {
    if (version == nullptr || !ensure_vendor()) return VK_ERROR_INCOMPATIBLE_DRIVER;
    const std::uint32_t supported = std::min(
        {*version, kMaxLoaderInterfaceVersion, g_vendor.interface_version});
    if (supported < 5U) return VK_ERROR_INCOMPATIBLE_DRIVER;
    *version = supported;
    return VK_SUCCESS;
}
extern "C" __attribute__((visibility("default")))
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(
    VkInstance instance, const char* name) {
    return rift_gipa(instance, name);
}
extern "C" __attribute__((visibility("default")))
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetPhysicalDeviceProcAddr(
    VkInstance instance, const char* name) {
    if (name == nullptr || !ensure_vendor()) return nullptr;
    if (g_vendor.physical_gpa != nullptr)
        return g_vendor.physical_gpa(instance, name);
    return g_vendor.gipa(instance, name);
}
