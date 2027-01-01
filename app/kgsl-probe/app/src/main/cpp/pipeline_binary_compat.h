#pragma once
#include <vulkan/vulkan.h>

#ifndef VK_KHR_pipeline_binary
#define VK_KHR_pipeline_binary 1
#define VK_KHR_PIPELINE_BINARY_SPEC_VERSION 1
#define VK_KHR_PIPELINE_BINARY_EXTENSION_NAME "VK_KHR_pipeline_binary"
#define VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR 32U

// Values generated from Khronos Vulkan registry vk.xml, extension 484.
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_BINARY_FEATURES_KHR static_cast<VkStructureType>(1000483000)
#define VK_STRUCTURE_TYPE_PIPELINE_BINARY_CREATE_INFO_KHR static_cast<VkStructureType>(1000483001)
#define VK_STRUCTURE_TYPE_PIPELINE_BINARY_INFO_KHR static_cast<VkStructureType>(1000483002)
#define VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR static_cast<VkStructureType>(1000483003)
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_BINARY_PROPERTIES_KHR static_cast<VkStructureType>(1000483004)
#define VK_STRUCTURE_TYPE_RELEASE_CAPTURED_PIPELINE_DATA_INFO_KHR static_cast<VkStructureType>(1000483005)
#define VK_STRUCTURE_TYPE_PIPELINE_BINARY_DATA_INFO_KHR static_cast<VkStructureType>(1000483006)
#define VK_STRUCTURE_TYPE_PIPELINE_CREATE_INFO_KHR static_cast<VkStructureType>(1000483007)
#define VK_STRUCTURE_TYPE_DEVICE_PIPELINE_BINARY_INTERNAL_CACHE_CONTROL_KHR static_cast<VkStructureType>(1000483008)
#define VK_STRUCTURE_TYPE_PIPELINE_BINARY_HANDLES_INFO_KHR static_cast<VkStructureType>(1000483009)

VK_DEFINE_NON_DISPATCHABLE_HANDLE(VkPipelineBinaryKHR)

typedef struct VkPhysicalDevicePipelineBinaryFeaturesKHR {
    VkStructureType sType;
    void* pNext;
    VkBool32 pipelineBinaries;
} VkPhysicalDevicePipelineBinaryFeaturesKHR;

typedef struct VkPhysicalDevicePipelineBinaryPropertiesKHR {
    VkStructureType sType;
    void* pNext;
    VkBool32 pipelineBinaryInternalCache;
    VkBool32 pipelineBinaryInternalCacheControl;
    VkBool32 pipelineBinaryPrefersInternalCache;
    VkBool32 pipelineBinaryPrecompiledInternalCache;
    VkBool32 pipelineBinaryCompressedData;
} VkPhysicalDevicePipelineBinaryPropertiesKHR;

typedef struct VkPipelineBinaryKeyKHR {
    VkStructureType sType;
    void* pNext;
    uint32_t keySize;
    uint8_t key[VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR];
} VkPipelineBinaryKeyKHR;

typedef struct VkPipelineCreateInfoKHR {
    VkStructureType sType;
    void* pNext;
} VkPipelineCreateInfoKHR;

typedef struct VkPipelineBinaryKeysAndDataKHR VkPipelineBinaryKeysAndDataKHR;
typedef struct VkPipelineBinaryCreateInfoKHR {
    VkStructureType sType;
    const void* pNext;
    const VkPipelineBinaryKeysAndDataKHR* pKeysAndDataInfo;
    VkPipeline pipeline;
    const VkPipelineCreateInfoKHR* pPipelineCreateInfo;
} VkPipelineBinaryCreateInfoKHR;

typedef struct VkPipelineBinaryDataInfoKHR {
    VkStructureType sType;
    void* pNext;
    VkPipelineBinaryKHR pipelineBinary;
} VkPipelineBinaryDataInfoKHR;

typedef struct VkPipelineBinaryHandlesInfoKHR {
    VkStructureType sType;
    const void* pNext;
    uint32_t pipelineBinaryCount;
    VkPipelineBinaryKHR* pPipelineBinaries;
} VkPipelineBinaryHandlesInfoKHR;

typedef VkResult (VKAPI_PTR *PFN_vkCreatePipelineBinariesKHR)(
    VkDevice, const VkPipelineBinaryCreateInfoKHR*,
    const VkAllocationCallbacks*, VkPipelineBinaryHandlesInfoKHR*);
typedef void (VKAPI_PTR *PFN_vkDestroyPipelineBinaryKHR)(
    VkDevice, VkPipelineBinaryKHR, const VkAllocationCallbacks*);
typedef VkResult (VKAPI_PTR *PFN_vkGetPipelineKeyKHR)(
    VkDevice, const VkPipelineCreateInfoKHR*, VkPipelineBinaryKeyKHR*);
typedef VkResult (VKAPI_PTR *PFN_vkGetPipelineBinaryDataKHR)(
    VkDevice, const VkPipelineBinaryDataInfoKHR*, VkPipelineBinaryKeyKHR*,
    size_t*, void*);
#endif


#if !defined(VK_KHR_maintenance5) && !defined(VK_VERSION_1_4)
typedef VkFlags64 VkPipelineCreateFlags2KHR;
typedef struct VkPipelineCreateFlags2CreateInfoKHR {
    VkStructureType sType;
    const void* pNext;
    VkPipelineCreateFlags2KHR flags;
} VkPipelineCreateFlags2CreateInfoKHR;
#define VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO_KHR \
    static_cast<VkStructureType>(1000470005)
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR \
    static_cast<VkStructureType>(1000470000)
typedef struct VkPhysicalDeviceMaintenance5FeaturesKHR {
    VkStructureType sType;
    void* pNext;
    VkBool32 maintenance5;
} VkPhysicalDeviceMaintenance5FeaturesKHR;
#endif

#ifndef VK_PIPELINE_CREATE_2_CAPTURE_DATA_BIT_KHR
#define VK_PIPELINE_CREATE_2_CAPTURE_DATA_BIT_KHR \
    (static_cast<VkFlags64>(0x80000000ULL))
#endif


#ifndef VK_KHR_extended_flags
#define VK_KHR_extended_flags 1
#define VK_KHR_EXTENDED_FLAGS_SPEC_VERSION 1
#define VK_KHR_EXTENDED_FLAGS_EXTENSION_NAME "VK_KHR_extended_flags"
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_FLAGS_FEATURES_KHR \
    static_cast<VkStructureType>(1000668004)
typedef struct VkPhysicalDeviceExtendedFlagsFeaturesKHR {
    VkStructureType sType;
    void* pNext;
    VkBool32 extendedFlags;
} VkPhysicalDeviceExtendedFlagsFeaturesKHR;
#endif
