#include <jni.h>
#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <android/log.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include "adrenotools/driver.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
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
#include <unistd.h>

struct VulkanDispatch {
    PFN_vkAllocateCommandBuffers AllocateCommandBuffers = nullptr;
    PFN_vkAllocateDescriptorSets AllocateDescriptorSets = nullptr;
    PFN_vkAllocateMemory AllocateMemory = nullptr;
    PFN_vkBeginCommandBuffer BeginCommandBuffer = nullptr;
    PFN_vkBindBufferMemory BindBufferMemory = nullptr;
    PFN_vkCmdBindDescriptorSets CmdBindDescriptorSets = nullptr;
    PFN_vkCmdBindPipeline CmdBindPipeline = nullptr;
    PFN_vkCmdDispatch CmdDispatch = nullptr;
    PFN_vkCmdPipelineBarrier CmdPipelineBarrier = nullptr;
    PFN_vkCmdResetQueryPool CmdResetQueryPool = nullptr;
    PFN_vkCmdWriteTimestamp CmdWriteTimestamp = nullptr;
    PFN_vkCreateBuffer CreateBuffer = nullptr;
    PFN_vkCreateCommandPool CreateCommandPool = nullptr;
    PFN_vkCreateComputePipelines CreateComputePipelines = nullptr;
    PFN_vkCreateDescriptorPool CreateDescriptorPool = nullptr;
    PFN_vkCreateDescriptorSetLayout CreateDescriptorSetLayout = nullptr;
    PFN_vkCreateDevice CreateDevice = nullptr;
    PFN_vkCreateFence CreateFence = nullptr;
    PFN_vkCreateInstance CreateInstance = nullptr;
    PFN_vkCreatePipelineLayout CreatePipelineLayout = nullptr;
    PFN_vkCreateQueryPool CreateQueryPool = nullptr;
    PFN_vkCreateShaderModule CreateShaderModule = nullptr;
    PFN_vkDestroyBuffer DestroyBuffer = nullptr;
    PFN_vkDestroyCommandPool DestroyCommandPool = nullptr;
    PFN_vkDestroyDescriptorPool DestroyDescriptorPool = nullptr;
    PFN_vkDestroyDescriptorSetLayout DestroyDescriptorSetLayout = nullptr;
    PFN_vkDestroyDevice DestroyDevice = nullptr;
    PFN_vkDestroyFence DestroyFence = nullptr;
    PFN_vkDestroyInstance DestroyInstance = nullptr;
    PFN_vkDestroyPipeline DestroyPipeline = nullptr;
    PFN_vkDestroyPipelineLayout DestroyPipelineLayout = nullptr;
    PFN_vkDestroyQueryPool DestroyQueryPool = nullptr;
    PFN_vkDestroyShaderModule DestroyShaderModule = nullptr;
    PFN_vkDeviceWaitIdle DeviceWaitIdle = nullptr;
    PFN_vkEndCommandBuffer EndCommandBuffer = nullptr;
    PFN_vkEnumeratePhysicalDevices EnumeratePhysicalDevices = nullptr;
    PFN_vkFlushMappedMemoryRanges FlushMappedMemoryRanges = nullptr;
    PFN_vkFreeCommandBuffers FreeCommandBuffers = nullptr;
    PFN_vkFreeDescriptorSets FreeDescriptorSets = nullptr;
    PFN_vkFreeMemory FreeMemory = nullptr;
    PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements = nullptr;
    PFN_vkGetDeviceProcAddr GetDeviceProcAddr = nullptr;
    PFN_vkGetDeviceQueue GetDeviceQueue = nullptr;
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties = nullptr;
    PFN_vkGetPhysicalDeviceProperties2 GetPhysicalDeviceProperties2 = nullptr;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties GetPhysicalDeviceQueueFamilyProperties = nullptr;
    PFN_vkGetQueryPoolResults GetQueryPoolResults = nullptr;
    PFN_vkInvalidateMappedMemoryRanges InvalidateMappedMemoryRanges = nullptr;
    PFN_vkMapMemory MapMemory = nullptr;
    PFN_vkQueueSubmit QueueSubmit = nullptr;
    PFN_vkResetCommandBuffer ResetCommandBuffer = nullptr;
    PFN_vkResetFences ResetFences = nullptr;
    PFN_vkUnmapMemory UnmapMemory = nullptr;
    PFN_vkUpdateDescriptorSets UpdateDescriptorSets = nullptr;
    PFN_vkWaitForFences WaitForFences = nullptr;
};
static VulkanDispatch g_vk{};
static void record_vk_failure(const char* call, VkResult result);
#define vkAllocateCommandBuffers (g_vk.AllocateCommandBuffers)
#define vkAllocateDescriptorSets (g_vk.AllocateDescriptorSets)
#define vkAllocateMemory (g_vk.AllocateMemory)
#define vkBeginCommandBuffer (g_vk.BeginCommandBuffer)
#define vkBindBufferMemory (g_vk.BindBufferMemory)
#define vkCmdBindDescriptorSets (g_vk.CmdBindDescriptorSets)
#define vkCmdBindPipeline (g_vk.CmdBindPipeline)
#define vkCmdDispatch (g_vk.CmdDispatch)
#define vkCmdPipelineBarrier (g_vk.CmdPipelineBarrier)
#define vkCmdResetQueryPool (g_vk.CmdResetQueryPool)
#define vkCmdWriteTimestamp (g_vk.CmdWriteTimestamp)
#define vkCreateBuffer (g_vk.CreateBuffer)
#define vkCreateCommandPool (g_vk.CreateCommandPool)
#define vkCreateComputePipelines (g_vk.CreateComputePipelines)
#define vkCreateDescriptorPool (g_vk.CreateDescriptorPool)
#define vkCreateDescriptorSetLayout (g_vk.CreateDescriptorSetLayout)
#define vkCreateDevice (g_vk.CreateDevice)
#define vkCreateFence (g_vk.CreateFence)
#define vkCreateInstance (g_vk.CreateInstance)
#define vkCreatePipelineLayout (g_vk.CreatePipelineLayout)
#define vkCreateQueryPool (g_vk.CreateQueryPool)
#define vkCreateShaderModule (g_vk.CreateShaderModule)
#define vkDestroyBuffer (g_vk.DestroyBuffer)
#define vkDestroyCommandPool (g_vk.DestroyCommandPool)
#define vkDestroyDescriptorPool (g_vk.DestroyDescriptorPool)
#define vkDestroyDescriptorSetLayout (g_vk.DestroyDescriptorSetLayout)
#define vkDestroyDevice (g_vk.DestroyDevice)
#define vkDestroyFence (g_vk.DestroyFence)
#define vkDestroyInstance (g_vk.DestroyInstance)
#define vkDestroyPipeline (g_vk.DestroyPipeline)
#define vkDestroyPipelineLayout (g_vk.DestroyPipelineLayout)
#define vkDestroyQueryPool (g_vk.DestroyQueryPool)
#define vkDestroyShaderModule (g_vk.DestroyShaderModule)
#define vkDeviceWaitIdle (g_vk.DeviceWaitIdle)
#define vkEndCommandBuffer (g_vk.EndCommandBuffer)
#define vkEnumeratePhysicalDevices (g_vk.EnumeratePhysicalDevices)
#define vkFlushMappedMemoryRanges (g_vk.FlushMappedMemoryRanges)
#define vkFreeCommandBuffers (g_vk.FreeCommandBuffers)
#define vkFreeDescriptorSets (g_vk.FreeDescriptorSets)
#define vkFreeMemory (g_vk.FreeMemory)
#define vkGetBufferMemoryRequirements (g_vk.GetBufferMemoryRequirements)
#define vkGetDeviceProcAddr (g_vk.GetDeviceProcAddr)
#define vkGetDeviceQueue (g_vk.GetDeviceQueue)
#define vkGetInstanceProcAddr (g_vk.GetInstanceProcAddr)
#define vkGetPhysicalDeviceMemoryProperties (g_vk.GetPhysicalDeviceMemoryProperties)
#define vkGetPhysicalDeviceProperties2 (g_vk.GetPhysicalDeviceProperties2)
#define vkGetPhysicalDeviceQueueFamilyProperties (g_vk.GetPhysicalDeviceQueueFamilyProperties)
#define vkGetQueryPoolResults (g_vk.GetQueryPoolResults)
#define vkInvalidateMappedMemoryRanges (g_vk.InvalidateMappedMemoryRanges)
#define vkMapMemory (g_vk.MapMemory)
#define vkQueueSubmit (g_vk.QueueSubmit)
#define vkResetCommandBuffer (g_vk.ResetCommandBuffer)
#define vkResetFences (g_vk.ResetFences)
#define vkUnmapMemory (g_vk.UnmapMemory)
#define vkUpdateDescriptorSets (g_vk.UpdateDescriptorSets)
#define vkWaitForFences (g_vk.WaitForFences)

template <typename T> T require_symbol(void* library,const char* name){
    void* symbol=dlsym(library,name);
    if(!symbol){const char* e=dlerror();throw std::runtime_error(std::string("Vulkan loader missing ")+name+(e?std::string(": ")+e:std::string()));}
    return reinterpret_cast<T>(symbol);
}
template <typename T> T require_instance_proc(VkInstance instance,const char* name){
    auto symbol=vkGetInstanceProcAddr(instance,name);
    if(!symbol) throw std::runtime_error(std::string("Vulkan instance dispatch missing ")+name);
    return reinterpret_cast<T>(symbol);
}
template <typename T> T require_device_proc(VkDevice device,const char* name){
    auto symbol=vkGetDeviceProcAddr(device,name);
    if(!symbol) throw std::runtime_error(std::string("Vulkan device dispatch missing ")+name);
    return reinterpret_cast<T>(symbol);
}

#define LOG_TAG "A840ForgeLab"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define VK_CHECK(call) do { \
    VkResult vk_result__ = (call); \
    if (vk_result__ != VK_SUCCESS) { \
        record_vk_failure(#call, vk_result__); \
        std::ostringstream vk_error__; \
        vk_error__ << #call << " failed with VkResult " << static_cast<int>(vk_result__); \
        throw std::runtime_error(vk_error__.str()); \
    } \
} while (0)

namespace {

// Reduced-load profile for first on-device diagnosis; full profile is restored
// only after all kernels are confirmed stable on the handset.
constexpr uint32_t kElementCount = 8192;
constexpr uint32_t kLocalSize = 64;
constexpr uint32_t kWarmupRuns = 2;
constexpr uint32_t kMeasuredRuns = 12;

std::string g_progress_report_path;
std::string g_last_stage = "native_entry";
uint32_t g_completed_probes = 0;

std::string json_quote(const std::string& input);

void persist_report(const std::string& path, const std::string& report) {
    if (path.empty()) return;
    const std::string temp_path = path + ".tmp";
    {
        std::ofstream file(temp_path, std::ios::trunc);
        if (!file) {
            __android_log_print(ANDROID_LOG_ERROR, LOG_TAG,
                                "Could not open checkpoint temp file: %s", temp_path.c_str());
            return;
        }
        file << report;
        file.flush();
        if (!file) {
            __android_log_print(ANDROID_LOG_ERROR, LOG_TAG,
                                "Could not flush checkpoint temp file: %s", temp_path.c_str());
            file.close();
            std::remove(temp_path.c_str());
            return;
        }
    }

    const int fd = ::open(temp_path.c_str(), O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        if (::fsync(fd) != 0) {
            __android_log_print(ANDROID_LOG_WARN, LOG_TAG,
                                "Checkpoint fsync failed: errno=%d", errno);
        }
        ::close(fd);
    }
    if (std::rename(temp_path.c_str(), path.c_str()) != 0) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG,
                            "Atomic checkpoint rename failed: errno=%d", errno);
        std::ofstream fallback(path, std::ios::trunc);
        if (fallback) {
            fallback << report;
            fallback.flush();
        }
        std::remove(temp_path.c_str());
    }
}

void write_progress(const std::string& stage, const std::string& detail) {
    g_last_stage = stage;
    LOGI("Progress: stage=%s completed_probes=%u detail=%s",
         stage.c_str(), g_completed_probes, detail.c_str());
    if (g_progress_report_path.empty()) return;
    std::ostringstream report;
    report << "{\n"
           << "  \"schema\": \"a840-ondevice-vulkan-lab-v5\",\n"
           << "  \"status\": \"running\",\n"
           << "  \"progress\": {\n"
           << "    \"last_stage\": " << json_quote(stage) << ",\n"
           << "    \"detail\": " << json_quote(detail) << ",\n"
           << "    \"completed_probes\": " << g_completed_probes << ",\n"
           << "    \"planned_probes\": 6\n"
           << "  },\n"
           << "  \"note\": \"If this checkpoint remains after reopening the app, the previous native run did not reach normal completion.\"\n"
           << "}\n";
    persist_report(g_progress_report_path, report.str());
}

static void record_vk_failure(const char* call, VkResult result) {
    std::ostringstream detail;
    detail << call << " returned VkResult " << static_cast<int>(result);
    write_progress("vulkan_call_failed", detail.str());
    LOGI("Vulkan call failure: %s", detail.str().c_str());
}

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
    bool use_turnip = false;
    void* vulkan_library = nullptr;
    bool close_vulkan_library = false;
    std::string loader_source;
    std::string driver_library_sha256;

    ~Context() {
        if (device != VK_NULL_HANDLE) {
            if (vkDeviceWaitIdle) vkDeviceWaitIdle(device);
            if (command_pool != VK_NULL_HANDLE && vkDestroyCommandPool) vkDestroyCommandPool(device, command_pool, nullptr);
            if (descriptor_pool != VK_NULL_HANDLE && vkDestroyDescriptorPool) vkDestroyDescriptorPool(device, descriptor_pool, nullptr);
            if (pipeline_layout != VK_NULL_HANDLE && vkDestroyPipelineLayout) vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
            if (descriptor_layout != VK_NULL_HANDLE && vkDestroyDescriptorSetLayout) vkDestroyDescriptorSetLayout(device, descriptor_layout, nullptr);
            if (vkDestroyDevice) vkDestroyDevice(device, nullptr);
        }
        if (instance != VK_NULL_HANDLE && vkDestroyInstance) vkDestroyInstance(instance, nullptr);
        // Keep the AdrenoTools namespace loader resident until process exit.
        if (vulkan_library && close_vulkan_library) dlclose(vulkan_library);
    }
};

void load_instance_dispatch(Context& ctx) {
#define A840_LOAD_INSTANCE(name) g_vk.name = require_instance_proc<PFN_vk##name>(ctx.instance, "vk" #name)
    A840_LOAD_INSTANCE(DestroyInstance);
    A840_LOAD_INSTANCE(EnumeratePhysicalDevices);
    A840_LOAD_INSTANCE(GetPhysicalDeviceProperties2);
    A840_LOAD_INSTANCE(GetPhysicalDeviceQueueFamilyProperties);
    A840_LOAD_INSTANCE(GetPhysicalDeviceMemoryProperties);
    A840_LOAD_INSTANCE(CreateDevice);
    A840_LOAD_INSTANCE(GetDeviceProcAddr);
#undef A840_LOAD_INSTANCE
}
void load_device_dispatch(Context& ctx) {
#define A840_LOAD_DEVICE(name) g_vk.name = require_device_proc<PFN_vk##name>(ctx.device, "vk" #name)
    A840_LOAD_DEVICE(DestroyDevice);
    A840_LOAD_DEVICE(DeviceWaitIdle);
    A840_LOAD_DEVICE(DestroyCommandPool);
    A840_LOAD_DEVICE(DestroyDescriptorPool);
    A840_LOAD_DEVICE(DestroyPipelineLayout);
    A840_LOAD_DEVICE(DestroyDescriptorSetLayout);
    A840_LOAD_DEVICE(CreateDescriptorSetLayout);
    A840_LOAD_DEVICE(CreatePipelineLayout);
    A840_LOAD_DEVICE(CreateDescriptorPool);
    A840_LOAD_DEVICE(CreateCommandPool);
    A840_LOAD_DEVICE(CreateBuffer);
    A840_LOAD_DEVICE(GetBufferMemoryRequirements);
    A840_LOAD_DEVICE(AllocateMemory);
    A840_LOAD_DEVICE(BindBufferMemory);
    A840_LOAD_DEVICE(MapMemory);
    A840_LOAD_DEVICE(FlushMappedMemoryRanges);
    A840_LOAD_DEVICE(UnmapMemory);
    A840_LOAD_DEVICE(DestroyBuffer);
    A840_LOAD_DEVICE(FreeMemory);
    A840_LOAD_DEVICE(InvalidateMappedMemoryRanges);
    A840_LOAD_DEVICE(CreateShaderModule);
    A840_LOAD_DEVICE(CreateComputePipelines);
    A840_LOAD_DEVICE(DestroyShaderModule);
    A840_LOAD_DEVICE(AllocateDescriptorSets);
    A840_LOAD_DEVICE(UpdateDescriptorSets);
    A840_LOAD_DEVICE(CreateQueryPool);
    A840_LOAD_DEVICE(AllocateCommandBuffers);
    A840_LOAD_DEVICE(CreateFence);
    A840_LOAD_DEVICE(WaitForFences);
    A840_LOAD_DEVICE(ResetFences);
    A840_LOAD_DEVICE(ResetCommandBuffer);
    A840_LOAD_DEVICE(BeginCommandBuffer);
    A840_LOAD_DEVICE(CmdResetQueryPool);
    A840_LOAD_DEVICE(CmdPipelineBarrier);
    A840_LOAD_DEVICE(CmdWriteTimestamp);
    A840_LOAD_DEVICE(CmdBindPipeline);
    A840_LOAD_DEVICE(CmdBindDescriptorSets);
    A840_LOAD_DEVICE(CmdDispatch);
    A840_LOAD_DEVICE(EndCommandBuffer);
    A840_LOAD_DEVICE(QueueSubmit);
    A840_LOAD_DEVICE(GetQueryPoolResults);
    A840_LOAD_DEVICE(DestroyFence);
    A840_LOAD_DEVICE(FreeCommandBuffers);
    A840_LOAD_DEVICE(DestroyQueryPool);
    A840_LOAD_DEVICE(DestroyPipeline);
    A840_LOAD_DEVICE(FreeDescriptorSets);
#undef A840_LOAD_DEVICE
}
void initialize(Context& ctx,bool use_turnip,const std::string& native_library_dir,
                const std::string& custom_driver_dir,const std::string& driver_sha256) {
    g_vk=VulkanDispatch{};
    ctx.use_turnip=use_turnip;
    ctx.driver_library_sha256=driver_sha256;
    write_progress("loader_open", use_turnip ? "Opening private Mesa Turnip loader" : "Opening Android system Vulkan loader");
    if(use_turnip){
        if(native_library_dir.empty()||custom_driver_dir.empty())
            throw std::runtime_error("Turnip selected but private driver or native hook directory is missing");
        std::string driver_dir=custom_driver_dir;
        if(driver_dir.back()!='/')driver_dir.push_back('/');
        ctx.vulkan_library=adrenotools_open_libvulkan(RTLD_NOW|RTLD_LOCAL,
            ADRENOTOOLS_DRIVER_CUSTOM,nullptr,native_library_dir.c_str(),
            driver_dir.c_str(),"libvulkan_freedreno.so",nullptr,nullptr);
        ctx.loader_source="adrenotools_custom_driver";
        if(!ctx.vulkan_library)
            throw std::runtime_error("AdrenoTools could not load the selected Turnip library. Check APK hook libraries and imported ZIP.");
    }else{
        ctx.vulkan_library=dlopen("libvulkan.so",RTLD_NOW|RTLD_LOCAL);
        ctx.close_vulkan_library=true;
        ctx.loader_source="android_system_loader";
        if(!ctx.vulkan_library){const char* e=dlerror();throw std::runtime_error(std::string("Could not open Android system libvulkan.so")+(e?std::string(": ")+e:std::string()));}
    }
    g_vk.CreateInstance=require_symbol<PFN_vkCreateInstance>(ctx.vulkan_library,"vkCreateInstance");
    g_vk.GetInstanceProcAddr=require_symbol<PFN_vkGetInstanceProcAddr>(ctx.vulkan_library,"vkGetInstanceProcAddr");
    write_progress("loader_ready", ctx.loader_source);

    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "A840 FORGE Vulkan Lab";
    app.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    app.pEngineName = "A840 FORGE";
    app.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    app.apiVersion = VK_API_VERSION_1_3;

    VkInstanceCreateInfo instance_info{};
    instance_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instance_info.pApplicationInfo = &app;
    VK_CHECK(vkCreateInstance(&instance_info, nullptr, &ctx.instance));
    load_instance_dispatch(ctx);
    write_progress("instance_ready", "Vulkan instance and instance dispatch loaded");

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

    write_progress("physical_device_selected", ctx.properties.deviceName);

    if (VK_VERSION_MAJOR(ctx.properties.apiVersion) < 1 ||
        (VK_VERSION_MAJOR(ctx.properties.apiVersion) == 1 &&
         VK_VERSION_MINOR(ctx.properties.apiVersion) < 3)) {
        throw std::runtime_error(
            "The selected Adreno 840 driver reports Vulkan below 1.3. "
            "This APK uses SPIR-V 1.6 probes and requires Vulkan 1.3 or newer."
        );
    }

    std::string dname(ctx.driver_properties.driverName), dinfo(ctx.driver_properties.driverInfo);
    auto lower=[](std::string value){std::transform(value.begin(),value.end(),value.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});return value;};
    const std::string name_lower=lower(dname), info_lower=lower(dinfo);
    ctx.turnip_detected=ctx.use_turnip &&
        (name_lower.find("turnip")!=std::string::npos ||
         info_lower.find("turnip")!=std::string::npos ||
         ctx.driver_properties.driverID==VK_DRIVER_ID_MESA_TURNIP);
    if(ctx.use_turnip&&!ctx.turnip_detected)
        throw std::runtime_error("Custom driver was selected but Vulkan Driver Properties did not confirm Mesa Turnip. Benchmark aborted to prevent a false Turnip result.");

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
    load_device_dispatch(ctx);
    write_progress("logical_device_ready", "Vulkan logical device created and device dispatch loaded");

    write_progress("get_device_queue_begin", "Calling vkGetDeviceQueue for the selected compute queue family");
    vkGetDeviceQueue(ctx.device, ctx.queue_family, 0, &ctx.queue);
    if (ctx.queue == VK_NULL_HANDLE) {
        throw std::runtime_error("vkGetDeviceQueue returned a null queue for the selected compute family");
    }
    write_progress("get_device_queue_ready", "vkGetDeviceQueue completed and returned a valid queue");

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
    write_progress("descriptor_set_layout_create_begin", "Creating a three-binding storage-buffer descriptor set layout");
    VK_CHECK(vkCreateDescriptorSetLayout(ctx.device, &descriptor_info, nullptr, &ctx.descriptor_layout));
    write_progress("descriptor_set_layout_ready", "Storage-buffer descriptor set layout created");

    VkPipelineLayoutCreateInfo pipeline_layout_info{};
    pipeline_layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipeline_layout_info.setLayoutCount = 1;
    pipeline_layout_info.pSetLayouts = &ctx.descriptor_layout;
    write_progress("pipeline_layout_create_begin", "Creating the compute pipeline layout");
    VK_CHECK(vkCreatePipelineLayout(ctx.device, &pipeline_layout_info, nullptr, &ctx.pipeline_layout));
    write_progress("pipeline_layout_ready", "Compute pipeline layout created");

    VkDescriptorPoolSize pool_size{};
    pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    pool_size.descriptorCount = 3 * 8;
    VkDescriptorPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pool_info.maxSets = 8;
    pool_info.poolSizeCount = 1;
    pool_info.pPoolSizes = &pool_size;
    write_progress("descriptor_pool_create_begin", "Creating the descriptor pool for eight probe sets");
    VK_CHECK(vkCreateDescriptorPool(ctx.device, &pool_info, nullptr, &ctx.descriptor_pool));
    write_progress("descriptor_pool_ready", "Descriptor pool created");

    VkCommandPoolCreateInfo command_pool_info{};
    command_pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    command_pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    command_pool_info.queueFamilyIndex = ctx.queue_family;
    write_progress("command_pool_create_begin", "Creating the resettable command pool for the compute family");
    VK_CHECK(vkCreateCommandPool(ctx.device, &command_pool_info, nullptr, &ctx.command_pool));
    write_progress("command_pool_ready", "Command pool created");

    write_progress("device_limit_check_begin", "Checking compute workgroup limits before probe setup");
    if (ctx.properties.limits.maxComputeWorkGroupInvocations < kLocalSize ||
        ctx.properties.limits.maxComputeWorkGroupSize[0] < kLocalSize) {
        throw std::runtime_error("Adreno 840 reports an incompatible compute workgroup limit");
    }
    write_progress("vulkan_context_ready", "Queue, descriptors, command pool and device limits verified");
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
    write_progress("probe_setup", name);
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
    write_progress("pipeline_ready", name);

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
    bool first_dispatch_completed = false;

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
        if (!first_dispatch_completed) {
            first_dispatch_completed = true;
            write_progress("first_dispatch_complete", name);
        }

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
    write_progress("dispatches_complete", name);

    VK_CHECK(vkWaitForFences(ctx.device, 1, &fence, VK_TRUE, UINT64_MAX));
    invalidate_buffer(ctx, output);
    result.correctness = validate_probe(
        kind,
        static_cast<const uint32_t*>(input.mapped),
        static_cast<const uint32_t*>(output.mapped),
        input_count,
        stride
    );
    write_progress("correctness_checked", name + (result.correctness ? ": pass" : ": fail"));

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
        << "  \"schema\": \"a840-ondevice-vulkan-lab-v5\",\n"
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
        << "    \"loader_source\": " << json_quote(ctx.loader_source) << ",\n"
        << "    \"requested_driver\": " << json_quote(ctx.use_turnip ? "Mesa Turnip (custom)" : "Android system driver") << ",\n"
        << "    \"custom_driver_sha256\": " << json_quote(ctx.driver_library_sha256) << ",\n"
        << "    \"turnip_detected\": " << (ctx.turnip_detected ? "true" : "false") << ",\n"
        << "    \"chip_id_status\": \"not exposed by standard Vulkan physical-device properties\"\n"
        << "  },\n"
        << "  \"capture\": {\n"
        << "    \"run_profile\": \"reduced_load_diagnostic\",\n"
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
                   ? "Mesa Turnip was loaded through AdrenoTools and confirmed by Vulkan Driver Properties"
                   : "Android system Vulkan driver selected; these timings are not evidence of FORGE Turnip performance"
           ) << ",\n"
        << "    \"timing_note\": \"GPU timestamps measure the single compute dispatch; host submit/wait time is reported separately.\",\n"
        << "    \"correctness_note\": \"Every output element is checked against CPU reference calculations.\",\n"
        << "    \"thermal_note\": \"Compare captures only at similar thermal status and ambient/device state.\"\n"
        << "  }\n"
        << "}\n";
    return out.str();
}

std::string write_error(const std::string& message, const std::string& path) {
    std::string report =
        "{\n  \"schema\": \"a840-ondevice-vulkan-lab-v5\",\n  \"status\": \"error\",\n  \"last_stage\": " + json_quote(g_last_stage) + ",\n  \"completed_probes\": " + std::to_string(g_completed_probes) + ",\n  \"error\": " + json_quote(message) + "\n}\n";
    persist_report(path, report);
    return report;
}

} // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_org_a840forge_lab_MainActivity_nativeRun(
    JNIEnv* env, jobject,
    jobject java_asset_manager,
    jstring java_report_path,
    jint thermal_status,
    jstring java_native_library_dir,
    jstring java_custom_driver_dir,
    jboolean use_turnip,
    jstring java_driver_sha256) {

    const char* report_chars = env->GetStringUTFChars(java_report_path, nullptr);
    std::string report_path = report_chars ? report_chars : "";
    if (report_chars) env->ReleaseStringUTFChars(java_report_path, report_chars);

    auto read_java_string=[&](jstring value)->std::string{
        if(!value)return {};
        const char* chars=env->GetStringUTFChars(value,nullptr);
        if(!chars)return {};
        std::string result(chars);env->ReleaseStringUTFChars(value,chars);return result;
    };
    const std::string native_library_dir=read_java_string(java_native_library_dir);
    const std::string custom_driver_dir=read_java_string(java_custom_driver_dir);
    const std::string driver_sha256=read_java_string(java_driver_sha256);
    g_progress_report_path = report_path;
    g_completed_probes = 0;
    write_progress("native_entry", "JNI entry reached; preparing Vulkan diagnostic run");
    try {
        AAssetManager* manager = AAssetManager_fromJava(env, java_asset_manager);
        if (!manager) throw std::runtime_error("Android AssetManager is unavailable");
        write_progress("asset_manager_ready", "Android shader assets are accessible");
        std::string report;
        {
        Context context;
        initialize(context,use_turnip==JNI_TRUE,native_library_dir,custom_driver_dir,driver_sha256);
        LOGI("Using Vulkan device: %s; driver: %s; loader: %s",
             context.properties.deviceName,context.driver_properties.driverName,context.loader_source.c_str());

        std::vector<ProbeResult> results;
        results.reserve(6);
        auto run_and_checkpoint = [&](const std::string& name, ProbeKind kind, uint32_t stride) {
            write_progress("probe_start", name + " stride=" + std::to_string(stride));
            results.push_back(run_probe(context, manager, name, kind, stride));
            ++g_completed_probes;
            write_progress("probe_complete", name + " stride=" + std::to_string(stride));
        };
        run_and_checkpoint("affine_lsr_probe", ProbeKind::Affine, 1);
        run_and_checkpoint("divergent_loop_probe", ProbeKind::Divergent, 1);
        run_and_checkpoint("memory_stride_probe", ProbeKind::Memory, 1);
        run_and_checkpoint("memory_stride_probe", ProbeKind::Memory, 4);
        run_and_checkpoint("memory_stride_probe", ProbeKind::Memory, 16);
        run_and_checkpoint("shared_reduce_probe", ProbeKind::Shared, 1);

        write_progress("context_teardown", "All six probes completed; releasing Vulkan resources");
        report = make_report(context, thermal_status, results);
        }
        if (!report_path.empty()) {
            std::ofstream file(report_path);
            if (!file) throw std::runtime_error("Could not write report to " + report_path);
            file << report;
        }
        g_last_stage = "report_saved";
        return env->NewStringUTF(report.c_str());
    } catch (const std::exception& error) {
        LOGI("Vulkan laboratory failed at %s after %u probes: %s",
             g_last_stage.c_str(), g_completed_probes, error.what());
        std::string report = write_error(error.what(), report_path);
        return env->NewStringUTF(report.c_str());
    }
}
