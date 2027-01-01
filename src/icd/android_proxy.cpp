#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <android/log.h>
#include <dlfcn.h>
#include <sys/system_properties.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
namespace rift_hal {
constexpr std::uint32_t kModuleTag =
    (static_cast<std::uint32_t>('H') << 24U) |
    (static_cast<std::uint32_t>('W') << 16U) |
    (static_cast<std::uint32_t>('M') << 8U) | static_cast<std::uint32_t>('T');
constexpr std::uint32_t kDeviceTag =
    (static_cast<std::uint32_t>('H') << 24U) |
    (static_cast<std::uint32_t>('W') << 16U) |
    (static_cast<std::uint32_t>('D') << 8U) | static_cast<std::uint32_t>('T');
constexpr std::uint16_t kModuleApiVersion = 0x0001U;
constexpr std::uint16_t kHalApiVersion = 0x0100U;
constexpr std::uint32_t kVulkanDeviceApiVersion = 0x00010000U;
constexpr char kTag[] = "RIFT-HAL";
struct HwModule;
struct HwDevice;
struct HwModuleMethods final {
    int (*open)(const HwModule* module, const char* id, HwDevice** device);
};
struct HwModule final {
    std::uint32_t tag;
    std::uint16_t module_api_version;
    std::uint16_t hal_api_version;
    const char* id;
    const char* name;
    const char* author;
    HwModuleMethods* methods;
    void* dso;
    std::uint64_t reserved[25];
};
struct HwDevice final {
    std::uint32_t tag;
    std::uint32_t version;
    HwModule* module;
    std::uint64_t reserved[12];
    int (*close)(HwDevice* device);
};
struct HwVulkanModule final { HwModule common; };
struct HwVulkanDevice final {
    HwDevice common;
    PFN_vkEnumerateInstanceExtensionProperties EnumerateInstanceExtensionProperties;
    PFN_vkCreateInstance CreateInstance;
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr;
};
using HwGetModule = int (*)(const char* id, const HwModule** module);
static_assert(sizeof(void*) == 8U, "RIFT Android Vulkan HAL proxy is arm64-only");
static_assert(sizeof(HwModule) == 248U, "Android LP64 hw_module_t ABI mismatch");
static_assert(offsetof(HwDevice, close) == 112U,
              "Android LP64 hw_device_t close offset mismatch");
static_assert(sizeof(HwDevice) == 120U, "Android LP64 hw_device_t ABI mismatch");
static_assert(sizeof(HwVulkanDevice) == 144U,
              "Android hwvulkan_device_t ABI mismatch");
}  // namespace rift_hal
extern "C" rift_hal::HwVulkanModule HMI;
namespace rift_hal {
int proxy_open_device(const HwModule* module, const char* id,
                      HwDevice** device) noexcept;
int proxy_close_device(HwDevice* device) noexcept;
HwModuleMethods g_proxy_module_methods{&proxy_open_device};
std::mutex g_mutex;
HwVulkanDevice g_proxy_device{};
HwVulkanDevice* g_vendor_device = nullptr;
void* g_vendor_library = nullptr;
void* g_libhardware_library = nullptr;
std::uint32_t g_open_count = 0U;
void log_error(const char* message) noexcept {
    __android_log_write(ANDROID_LOG_ERROR, kTag, message);
}
bool valid_module(const HwModule* module) noexcept {
    return module != nullptr && module->tag == kModuleTag &&
           module->id != nullptr && std::strcmp(module->id, "vulkan") == 0 &&
           module->methods != nullptr && module->methods->open != nullptr;
}
bool open_vendor_module(const HwModule* module, void* library_handle) noexcept {
    if (!valid_module(module)) {
        if (library_handle != nullptr) (void)dlclose(library_handle);
        return false;
    }
    HwDevice* raw_device = nullptr;
    const int result = module->methods->open(module, "vk0", &raw_device);
    if (result != 0 || raw_device == nullptr) {
        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "vendor HAL open(vk0) failed: result=%d", result);
        if (raw_device != nullptr && raw_device->close != nullptr)
            (void)raw_device->close(raw_device);
        if (library_handle != nullptr) (void)dlclose(library_handle);
        return false;
    }
    auto* device = reinterpret_cast<HwVulkanDevice*>(raw_device);
    if (raw_device->tag != kDeviceTag ||
        device->EnumerateInstanceExtensionProperties == nullptr ||
        device->CreateInstance == nullptr ||
        device->GetInstanceProcAddr == nullptr) {
        log_error("vendor HAL returned an invalid hwvulkan_device_t");
        if (raw_device->close != nullptr) (void)raw_device->close(raw_device);
        if (library_handle != nullptr) (void)dlclose(library_handle);
        return false;
    }
    g_vendor_device = device;
    g_vendor_library = library_handle;
    __android_log_write(ANDROID_LOG_INFO, kTag,
                        "opened downstream Android Vulkan HAL device");
    return true;
}
bool try_hw_get_module() noexcept {
    auto get_module = reinterpret_cast<HwGetModule>(
        dlsym(RTLD_DEFAULT, "hw_get_module"));
    if (get_module == nullptr) {
        if (g_libhardware_library == nullptr)
            g_libhardware_library = dlopen("libhardware.so", RTLD_NOW | RTLD_LOCAL);
        if (g_libhardware_library != nullptr)
            get_module = reinterpret_cast<HwGetModule>(
                dlsym(g_libhardware_library, "hw_get_module"));
    }
    if (get_module == nullptr) {
        const char* error = dlerror();
        if (error != nullptr)
            __android_log_print(ANDROID_LOG_WARN, kTag,
                                "hw_get_module unavailable: %s", error);
        return false;
    }
    const HwModule* module = nullptr;
    const int result = get_module("vulkan", &module);
    if (result != 0 || !valid_module(module)) {
        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "hw_get_module(vulkan) failed: result=%d", result);
        return false;
    }
    return open_vendor_module(module, nullptr);
}
void append_candidate(std::vector<std::string>& candidates,
                      const std::string& candidate) {
    if (candidate.empty()) return;
    for (const std::string& existing : candidates)
        if (existing == candidate) return;
    candidates.push_back(candidate);
}
bool try_direct_vendor_module() {
    std::vector<std::string> candidates;
    const std::array<const char*, 2U> properties{
        "ro.hardware.vulkan", "ro.board.platform"
    };
    for (const char* property : properties) {
        std::array<char, 96U> value{};
        const int length = __system_property_get(property, value.data());
        if (length <= 0) continue;
        const std::string filename = "vulkan." + std::string(value.data()) + ".so";
        append_candidate(candidates, filename);
        append_candidate(candidates, "/vendor/lib64/hw/" + filename);
        append_candidate(candidates, "/odm/lib64/hw/" + filename);
    }
    append_candidate(candidates, "vulkan.adreno.so");
    append_candidate(candidates, "/vendor/lib64/hw/vulkan.adreno.so");
    append_candidate(candidates, "/vendor/lib64/hw/vulkan.qcom.so");
    append_candidate(candidates, "/odm/lib64/hw/vulkan.adreno.so");
    append_candidate(candidates, "/system/vendor/lib64/hw/vulkan.adreno.so");
    for (const std::string& path : candidates) {
        (void)dlerror();
        void* library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (library == nullptr) {
            const char* error = dlerror();
            if (error != nullptr)
                __android_log_print(ANDROID_LOG_WARN, kTag,
                                    "vendor HAL dlopen failed at %s: %s",
                                    path.c_str(), error);
            continue;
        }
        const auto* module = reinterpret_cast<const HwModule*>(
            dlsym(library, "HMI"));
        if (open_vendor_module(module, library)) {
            __android_log_print(ANDROID_LOG_INFO, kTag,
                                "vendor HAL resolved from %s", path.c_str());
            return true;
        }
    }
    return false;
}
bool ensure_vendor_device_locked() {
    if (g_vendor_device != nullptr) return true;
    if (try_hw_get_module()) return true;
    if (try_direct_vendor_module()) return true;
    log_error("no accessible Qualcomm Android Vulkan HAL; GPU enumeration unavailable");
    return false;
}
HwVulkanDevice* get_vendor_device() noexcept {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_vendor_device;
}
VkResult VKAPI_CALL proxy_enumerate_instance_extensions(
    const char* layer_name, std::uint32_t* property_count,
    VkExtensionProperties* properties) {
    HwVulkanDevice* vendor = get_vendor_device();
    if (vendor == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    return vendor->EnumerateInstanceExtensionProperties(
        layer_name, property_count, properties);
}
VkResult VKAPI_CALL proxy_create_instance(
    const VkInstanceCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkInstance* instance) {
    HwVulkanDevice* vendor = get_vendor_device();
    if (vendor == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    return vendor->CreateInstance(create_info, allocator, instance);
}
PFN_vkVoidFunction VKAPI_CALL proxy_get_instance_proc_addr(
    VkInstance instance, const char* name) {
    HwVulkanDevice* vendor = get_vendor_device();
    if (vendor == nullptr || name == nullptr) return nullptr;
    return vendor->GetInstanceProcAddr(instance, name);
}
int proxy_open_device(const HwModule* module, const char* id,
                      HwDevice** device) noexcept {
    if (module != &::HMI.common || id == nullptr || device == nullptr ||
        std::strcmp(id, "vk0") != 0) return -22;
    *device = nullptr;
    try {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!ensure_vendor_device_locked()) return -19;
        g_proxy_device.common.tag = kDeviceTag;
        g_proxy_device.common.version = kVulkanDeviceApiVersion;
        g_proxy_device.common.module = &::HMI.common;
        g_proxy_device.common.close = &proxy_close_device;
        g_proxy_device.EnumerateInstanceExtensionProperties =
            &proxy_enumerate_instance_extensions;
        g_proxy_device.CreateInstance = &proxy_create_instance;
        g_proxy_device.GetInstanceProcAddr = &proxy_get_instance_proc_addr;
        ++g_open_count;
        *device = &g_proxy_device.common;
        __android_log_write(ANDROID_LOG_INFO, kTag,
                            "RIFT hwvulkan_device_t opened successfully");
        return 0;
    } catch (...) {
        log_error("exception while opening RIFT Vulkan HAL proxy");
        return -12;
    }
}
int proxy_close_device(HwDevice* device) noexcept {
    if (device != &g_proxy_device.common) return -22;
    HwVulkanDevice* vendor = nullptr;
    void* vendor_library = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_open_count == 0U) return 0;
        --g_open_count;
        if (g_open_count != 0U) return 0;
        vendor = g_vendor_device;
        vendor_library = g_vendor_library;
        g_vendor_device = nullptr;
        g_vendor_library = nullptr;
    }
    int result = 0;
    if (vendor != nullptr && vendor->common.close != nullptr)
        result = vendor->common.close(&vendor->common);
    if (vendor_library != nullptr) (void)dlclose(vendor_library);
    return result;
}
}  // namespace rift_hal
extern "C" {
__attribute__((visibility("default"))) rift_hal::HwVulkanModule HMI = {
    {
        rift_hal::kModuleTag,
        rift_hal::kModuleApiVersion,
        rift_hal::kHalApiVersion,
        "vulkan",
        "RIFT A840 Android Vulkan HAL Proxy",
        "RIFT A840 Project",
        &rift_hal::g_proxy_module_methods,
        nullptr,
        {}
    }
};
}
