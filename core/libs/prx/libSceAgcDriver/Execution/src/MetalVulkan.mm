#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalArguments.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalDevice.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalDriver.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkanEntryPoints.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkanObjects.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalTestHooks.hpp"

#import <Metal/Metal.h>
#include <algorithm>
#include <chrono>
#include <thread>
#include <limits>
#include <array>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <memory>
#include <mutex>
#include <time.h>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace AgcDriver::Metal {

namespace {

[[noreturn]] void Missing(const char* name) {
    throw MetalUnsupported(std::string("Metal backend: ") + name + " is not implemented");
}

template <typename Function, const char* Name>
struct Stub;

template <typename Result, typename... Arguments, const char* Name>
struct Stub<Result(VKAPI_PTR*)(Arguments...), Name> {
    static Result VKAPI_CALL Call(Arguments...) { Missing(Name); }
};

#define APS5_METAL_VULKAN_NAME(name) constexpr char name##Name[] = #name;
APS5_METAL_VULKAN_ENTRY_POINTS(APS5_METAL_VULKAN_NAME)
#undef APS5_METAL_VULKAN_NAME

constexpr std::uint32_t VendorApple = 0x106b;

struct Instance {
    std::vector<VkPhysicalDevice> physicalDevices;
};

Instance* AsInstance(VkInstance instance) { return reinterpret_cast<Instance*>(instance); }
PhysicalDevice* AsPhysical(VkPhysicalDevice physical) { return reinterpret_cast<PhysicalDevice*>(physical); }

constexpr std::array<VkExtensionProperties, 4> InstanceExtensions{{
    {VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME, VK_KHR_PORTABILITY_ENUMERATION_SPEC_VERSION},
    {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_SURFACE_SPEC_VERSION},
    {VK_EXT_METAL_SURFACE_EXTENSION_NAME, VK_EXT_METAL_SURFACE_SPEC_VERSION},
    {VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME, VK_EXT_HEADLESS_SURFACE_SPEC_VERSION},
}};

constexpr std::array<VkExtensionProperties, 27> DeviceExtensions{{
    {VK_KHR_FORMAT_FEATURE_FLAGS_2_EXTENSION_NAME, VK_KHR_FORMAT_FEATURE_FLAGS_2_SPEC_VERSION},
    {VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME, VK_EXT_DEPTH_CLIP_CONTROL_SPEC_VERSION},
    {VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME, VK_EXT_FRAGMENT_SHADER_INTERLOCK_SPEC_VERSION},
    {VK_KHR_FRAGMENT_SHADER_BARYCENTRIC_EXTENSION_NAME, VK_KHR_FRAGMENT_SHADER_BARYCENTRIC_SPEC_VERSION},
    {VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_EXTENSION_NAME, VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_SPEC_VERSION},
    {VK_KHR_MAINTENANCE_8_EXTENSION_NAME, VK_KHR_MAINTENANCE_8_SPEC_VERSION},
    {VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME, VK_KHR_CALIBRATED_TIMESTAMPS_SPEC_VERSION},
    {VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME, VK_EXT_SUBGROUP_SIZE_CONTROL_SPEC_VERSION},
    {VK_KHR_SHADER_FMA_EXTENSION_NAME, VK_KHR_SHADER_FMA_SPEC_VERSION},
    {VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME, VK_EXT_DESCRIPTOR_INDEXING_SPEC_VERSION},
    {VK_KHR_MAINTENANCE_3_EXTENSION_NAME, VK_KHR_MAINTENANCE_3_SPEC_VERSION},
    {VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME, VK_KHR_SHADER_FLOAT16_INT8_SPEC_VERSION},
    {VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME, VK_KHR_TIMELINE_SEMAPHORE_SPEC_VERSION},
    {VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME, VK_KHR_PUSH_DESCRIPTOR_SPEC_VERSION},
    {VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME, VK_KHR_IMAGE_FORMAT_LIST_SPEC_VERSION},
    {VK_EXT_SHADER_DEMOTE_TO_HELPER_INVOCATION_EXTENSION_NAME, VK_EXT_SHADER_DEMOTE_TO_HELPER_INVOCATION_SPEC_VERSION},
    {VK_KHR_SHADER_TERMINATE_INVOCATION_EXTENSION_NAME, VK_KHR_SHADER_TERMINATE_INVOCATION_SPEC_VERSION},
    {VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME, VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_SPEC_VERSION},
    {VK_EXT_SHADER_STENCIL_EXPORT_EXTENSION_NAME, VK_EXT_SHADER_STENCIL_EXPORT_SPEC_VERSION},
    {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_SWAPCHAIN_SPEC_VERSION},
    {VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME, VK_KHR_EXTERNAL_MEMORY_SPEC_VERSION},
    {VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME, VK_EXT_EXTERNAL_MEMORY_HOST_SPEC_VERSION},
    {VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME, VK_KHR_SHADER_FLOAT_CONTROLS_SPEC_VERSION},
    {VK_KHR_8BIT_STORAGE_EXTENSION_NAME, VK_KHR_8BIT_STORAGE_SPEC_VERSION},
    {VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME, VK_KHR_BUFFER_DEVICE_ADDRESS_SPEC_VERSION},
    {VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME, VK_KHR_DRIVER_PROPERTIES_SPEC_VERSION},
    {VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME, VK_KHR_PORTABILITY_SUBSET_SPEC_VERSION},
}};

VkResult Enumerate(std::span<const VkExtensionProperties> available, std::uint32_t* count, VkExtensionProperties* properties) {
    if (properties == nullptr) {
        *count = static_cast<std::uint32_t>(available.size());
        return VK_SUCCESS;
    }
    const auto written = std::min<std::uint32_t>(*count, static_cast<std::uint32_t>(available.size()));
    std::copy_n(available.begin(), written, properties);
    *count = written;
    return written < available.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

bool SamplerReductionAvailable() {
    if (@available(macOS 26.0, *)) return true;
    return false;
}

const std::vector<VkExtensionProperties>& OfferedDeviceExtensions() {
    static const std::vector<VkExtensionProperties> offered = [] {
        std::vector<VkExtensionProperties> list(DeviceExtensions.begin(), DeviceExtensions.end());
        if (SamplerReductionAvailable()) list.push_back({VK_EXT_SAMPLER_FILTER_MINMAX_EXTENSION_NAME, VK_EXT_SAMPLER_FILTER_MINMAX_SPEC_VERSION});
        return list;
    }();
    return offered;
}

void CopyName(char* destination, std::size_t capacity, const char* source) {
    std::strncpy(destination, source, capacity - 1);
    destination[capacity - 1] = '\0';
}

void Describe(PhysicalDevice& physical) {
    auto& properties = physical.properties;
    properties.apiVersion = VK_API_VERSION_1_2;
    properties.driverVersion = 1;
    properties.vendorID = VendorApple;
    properties.deviceID = static_cast<std::uint32_t>(physical.device.registryID & 0xffffffffu);
    properties.deviceType = physical.device.hasUnifiedMemory ? VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU : VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    CopyName(properties.deviceName, sizeof(properties.deviceName), physical.device.name.UTF8String);
    auto& limits = properties.limits;
    limits.maxImageDimension1D = 16384;
    limits.maxImageDimension2D = 16384;
    limits.maxImageDimension3D = 2048;
    limits.maxImageDimensionCube = 16384;
    limits.maxImageArrayLayers = 2048;
    limits.maxTexelBufferElements = 1u << 26u;
    limits.maxUniformBufferRange = 1u << 30u;
    limits.maxStorageBufferRange = static_cast<std::uint32_t>(std::min<NSUInteger>(physical.device.maxBufferLength, 0xffffffffu));
    limits.maxPushConstantsSize = 4096;
    limits.maxMemoryAllocationCount = 1u << 20u;
    limits.maxSamplerAllocationCount = 1024;
    limits.bufferImageGranularity = 1;
    limits.maxBoundDescriptorSets = 8;
    limits.maxPerStageDescriptorSamplers = 1024;
    limits.maxPerStageDescriptorUniformBuffers = 1u << 20u;
    limits.maxPerStageDescriptorStorageBuffers = 1u << 20u;
    limits.maxPerStageDescriptorSampledImages = 1u << 20u;
    limits.maxPerStageDescriptorStorageImages = 1u << 20u;
    limits.maxPerStageResources = 1u << 20u;
    limits.maxDescriptorSetSamplers = 1024;
    limits.maxDescriptorSetUniformBuffers = 1u << 20u;
    limits.maxDescriptorSetStorageBuffers = 1u << 20u;
    limits.maxDescriptorSetSampledImages = 1u << 20u;
    limits.maxDescriptorSetStorageImages = 1u << 20u;
    limits.maxVertexInputAttributes = 31;
    limits.maxVertexInputBindings = MaxVertexBindings;
    limits.maxVertexInputAttributeOffset = 2047;
    limits.maxVertexInputBindingStride = 2048;
    limits.maxVertexOutputComponents = 124;
    limits.maxFragmentInputComponents = 124;
    limits.maxTessellationGenerationLevel = 64;
    limits.maxTessellationPatchSize = 32;
    limits.maxTessellationControlPerVertexInputComponents = 124;
    limits.maxTessellationControlPerVertexOutputComponents = 124;
    limits.maxTessellationControlPerPatchOutputComponents = 120;
    limits.maxTessellationControlTotalOutputComponents = 32 * 124;
    limits.maxTessellationEvaluationInputComponents = 124;
    limits.maxTessellationEvaluationOutputComponents = 124;
    limits.maxFragmentOutputAttachments = 8;
    limits.maxFragmentCombinedOutputResources = 1u << 20u;
    limits.maxComputeSharedMemorySize = static_cast<std::uint32_t>(physical.device.maxThreadgroupMemoryLength);
    limits.maxComputeWorkGroupCount[0] = limits.maxComputeWorkGroupCount[1] = limits.maxComputeWorkGroupCount[2] = 1u << 30u;
    const auto threads = physical.device.maxThreadsPerThreadgroup;
    limits.maxComputeWorkGroupInvocations = 1024;
    limits.maxComputeWorkGroupSize[0] = static_cast<std::uint32_t>(threads.width);
    limits.maxComputeWorkGroupSize[1] = static_cast<std::uint32_t>(threads.height);
    limits.maxComputeWorkGroupSize[2] = static_cast<std::uint32_t>(threads.depth);
    limits.subPixelPrecisionBits = 4;
    limits.subTexelPrecisionBits = 4;
    limits.mipmapPrecisionBits = 4;
    limits.maxDrawIndexedIndexValue = 0xffffffffu;
    limits.maxDrawIndirectCount = 1u << 30u;
    limits.maxFragmentDualSrcAttachments = 1;
    limits.maxSamplerLodBias = 16.0f;
    limits.maxSamplerAnisotropy = 16.0f;
    limits.maxViewports = 1;
    limits.maxViewportDimensions[0] = limits.maxViewportDimensions[1] = 16384;
    limits.viewportBoundsRange[0] = -32768.0f;
    limits.viewportBoundsRange[1] = 32767.0f;
    limits.minMemoryMapAlignment = 64;
    limits.minTexelBufferOffsetAlignment = 16;
    limits.minUniformBufferOffsetAlignment = 16;
    limits.minStorageBufferOffsetAlignment = 16;
    limits.maxFramebufferWidth = 16384;
    limits.maxFramebufferHeight = 16384;
    limits.maxFramebufferLayers = 2048;
    for (const auto count : {VK_SAMPLE_COUNT_2_BIT, VK_SAMPLE_COUNT_4_BIT, VK_SAMPLE_COUNT_8_BIT}) {
        if ([physical.device supportsTextureSampleCount:static_cast<NSUInteger>(count)]) physical.sampleCounts |= count;
    }
    limits.framebufferColorSampleCounts = physical.sampleCounts;
    limits.framebufferDepthSampleCounts = limits.framebufferColorSampleCounts;
    limits.framebufferStencilSampleCounts = limits.framebufferColorSampleCounts;
    limits.framebufferNoAttachmentsSampleCounts = limits.framebufferColorSampleCounts;
    limits.maxColorAttachments = 8;
    limits.sampledImageColorSampleCounts = limits.framebufferColorSampleCounts;
    limits.sampledImageIntegerSampleCounts = limits.framebufferColorSampleCounts;
    limits.sampledImageDepthSampleCounts = limits.framebufferColorSampleCounts;
    limits.sampledImageStencilSampleCounts = limits.framebufferColorSampleCounts;
    limits.storageImageSampleCounts = VK_SAMPLE_COUNT_1_BIT;
    limits.maxSampleMaskWords = 1;
    limits.timestampComputeAndGraphics = VK_FALSE;
    for (id<MTLCounterSet> set in physical.device.counterSets) {
        if ([set.name isEqualToString:MTLCommonCounterSetTimestamp] && [physical.device supportsCounterSampling:MTLCounterSamplingPointAtStageBoundary]) physical.timestamps = set;
    }
    if (physical.timestamps != nil) {
        MTLTimestamp cpuFirst = 0;
        MTLTimestamp gpuFirst = 0;
        MTLTimestamp cpuLast = 0;
        MTLTimestamp gpuLast = 0;
        const auto clockFirst = std::chrono::steady_clock::now();
        [physical.device sampleTimestamps:&cpuFirst gpuTimestamp:&gpuFirst];
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        [physical.device sampleTimestamps:&cpuLast gpuTimestamp:&gpuLast];
        const auto clockLast = std::chrono::steady_clock::now();
        const auto elapsed = std::chrono::duration<double, std::nano>(clockLast - clockFirst).count();
        if (gpuLast > gpuFirst) {
            limits.timestampComputeAndGraphics = VK_TRUE;
            limits.timestampPeriod = static_cast<float>(elapsed / static_cast<double>(gpuLast - gpuFirst));
        } else {
            physical.timestamps = nil;
        }
    }
    limits.maxClipDistances = 8;
    limits.maxCombinedClipAndCullDistances = 8;
    limits.discreteQueuePriorities = 2;
    limits.pointSizeRange[0] = 1.0f;
    limits.pointSizeRange[1] = 511.0f;
    limits.lineWidthRange[0] = limits.lineWidthRange[1] = 1.0f;
    limits.pointSizeGranularity = 1.0f;
    limits.strictLines = VK_FALSE;
    limits.standardSampleLocations = VK_TRUE;
    limits.optimalBufferCopyOffsetAlignment = 16;
    limits.optimalBufferCopyRowPitchAlignment = 16;
    limits.nonCoherentAtomSize = 64;
    auto& features = physical.features;
    features.independentBlend = VK_TRUE;
    features.tessellationShader = VK_TRUE;
    features.samplerAnisotropy = VK_TRUE;
    features.textureCompressionBC = physical.device.supportsBCTextureCompression ? VK_TRUE : VK_FALSE;
    features.vertexPipelineStoresAndAtomics = VK_TRUE;
    features.fragmentStoresAndAtomics = VK_TRUE;
    features.fullDrawIndexUint32 = VK_TRUE;
    features.imageCubeArray = VK_TRUE;
    features.shaderInt16 = VK_TRUE;
    features.shaderInt64 = VK_TRUE;
    features.depthClamp = VK_TRUE;
    features.fillModeNonSolid = VK_TRUE;
    features.drawIndirectFirstInstance = VK_TRUE;
    features.robustBufferAccess = VK_FALSE;
    features.shaderStorageImageExtendedFormats = VK_TRUE;
    features.depthBiasClamp = VK_TRUE;
    if (@available(macOS 26.0, *)) features.depthBounds = VK_TRUE;
    features.dualSrcBlend = VK_TRUE;
    features.multiDrawIndirect = VK_TRUE;
    features.occlusionQueryPrecise = VK_TRUE;
    features.shaderClipDistance = VK_TRUE;
    features.shaderImageGatherExtended = VK_TRUE;
    features.shaderResourceMinLod = VK_TRUE;
    features.shaderUniformBufferArrayDynamicIndexing = VK_TRUE;
    features.shaderSampledImageArrayDynamicIndexing = VK_TRUE;
    features.shaderStorageBufferArrayDynamicIndexing = VK_TRUE;
    features.shaderStorageImageArrayDynamicIndexing = VK_TRUE;
    features.shaderStorageImageReadWithoutFormat = VK_TRUE;
    features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
    features.largePoints = VK_TRUE;
    features.sampleRateShading = VK_TRUE;
    auto& memory = physical.memory;
    memory.memoryHeapCount = 1;
    memory.memoryHeaps[0] = {physical.device.recommendedMaxWorkingSetSize, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT};
    memory.memoryTypeCount = 2;
    memory.memoryTypes[0] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0};
    memory.memoryTypes[1] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 0};
}

template <typename Struct>
Struct* Find(void* chain, VkStructureType type) {
    for (auto* item = static_cast<VkBaseOutStructure*>(chain); item != nullptr; item = item->pNext) {
        if (item->sType == type) return reinterpret_cast<Struct*>(item);
    }
    return nullptr;
}

VkResult VKAPI_CALL EnumerateInstanceExtensionProperties(const char* layer, std::uint32_t* count, VkExtensionProperties* properties) {
    if (layer != nullptr) return VK_ERROR_LAYER_NOT_PRESENT;
    return Enumerate(InstanceExtensions, count, properties);
}

VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks*, VkInstance* result) {
    for (std::uint32_t i = 0; i < info->enabledExtensionCount; ++i) {
        const std::string_view name(info->ppEnabledExtensionNames[i]);
        if (std::none_of(InstanceExtensions.begin(), InstanceExtensions.end(), [&](const VkExtensionProperties& item) { return name == item.extensionName; })) return VK_ERROR_EXTENSION_NOT_PRESENT;
    }
    if (info->enabledLayerCount != 0) return VK_ERROR_LAYER_NOT_PRESENT;
    if (@available(macOS 15.0, *)) {
    } else {
        return VK_ERROR_INCOMPATIBLE_DRIVER;
    }
    auto instance = std::make_unique<Instance>();
    @autoreleasepool {
        const auto* hooks = ActiveTestHooks();
        NSArray<id<MTLDevice>>* devices = hooks != nullptr && hooks->hideDevices != nullptr && hooks->hideDevices() ? @[] : MTLCopyAllDevices();
        for (id<MTLDevice> device in devices) {
            auto physical = new PhysicalDevice;
            physical->device = device;
            Describe(*physical);
            instance->physicalDevices.push_back(reinterpret_cast<VkPhysicalDevice>(physical));
        }
    }
    if (instance->physicalDevices.empty()) return VK_ERROR_INCOMPATIBLE_DRIVER;
    *result = reinterpret_cast<VkInstance>(instance.release());
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyInstance(VkInstance instance, const VkAllocationCallbacks*) {
    if (instance == VK_NULL_HANDLE) return;
    for (auto physical : AsInstance(instance)->physicalDevices) delete AsPhysical(physical);
    delete AsInstance(instance);
}

VkResult VKAPI_CALL EnumeratePhysicalDevices(VkInstance instance, std::uint32_t* count, VkPhysicalDevice* devices) {
    const auto& available = AsInstance(instance)->physicalDevices;
    if (devices == nullptr) {
        *count = static_cast<std::uint32_t>(available.size());
        return VK_SUCCESS;
    }
    const auto written = std::min<std::uint32_t>(*count, static_cast<std::uint32_t>(available.size()));
    std::copy_n(available.begin(), written, devices);
    *count = written;
    return written < available.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

void VKAPI_CALL GetPhysicalDeviceProperties(VkPhysicalDevice physical, VkPhysicalDeviceProperties* properties) {
    *properties = AsPhysical(physical)->properties;
}

void VKAPI_CALL GetPhysicalDeviceProperties2(VkPhysicalDevice physical, VkPhysicalDeviceProperties2* properties) {
    properties->properties = AsPhysical(physical)->properties;
    if (auto* driver = Find<VkPhysicalDeviceDriverProperties>(properties->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES)) {
        driver->driverID = MetalDriverId;
        CopyName(driver->driverName, sizeof(driver->driverName), "AnyPS5 Metal");
        CopyName(driver->driverInfo, sizeof(driver->driverInfo), "Vulkan subset on Metal");
        driver->conformanceVersion = {};
    }
    if (auto* minmax = Find<VkPhysicalDeviceSamplerFilterMinmaxProperties>(properties->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_FILTER_MINMAX_PROPERTIES)) {
        minmax->filterMinmaxSingleComponentFormats = SamplerReductionAvailable() ? VK_TRUE : VK_FALSE;
        minmax->filterMinmaxImageComponentMapping = SamplerReductionAvailable() ? VK_TRUE : VK_FALSE;
    }
    if (auto* barycentric = Find<VkPhysicalDeviceFragmentShaderBarycentricPropertiesKHR>(properties->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_BARYCENTRIC_PROPERTIES_KHR)) {
        barycentric->triStripVertexOrderIndependentOfProvokingVertex = VK_FALSE;
    }
    if (auto* host = Find<VkPhysicalDeviceExternalMemoryHostPropertiesEXT>(properties->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT)) {
        host->minImportedHostPointerAlignment = HostPageSize();
    }
    if (auto* indexing = Find<VkPhysicalDeviceDescriptorIndexingProperties>(properties->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES)) {
        const auto& limits = AsPhysical(physical)->properties.limits;
        indexing->maxUpdateAfterBindDescriptorsInAllPools = limits.maxPerStageResources;
        indexing->shaderUniformBufferArrayNonUniformIndexingNative = VK_TRUE;
        indexing->shaderSampledImageArrayNonUniformIndexingNative = VK_TRUE;
        indexing->shaderStorageBufferArrayNonUniformIndexingNative = VK_TRUE;
        indexing->shaderStorageImageArrayNonUniformIndexingNative = VK_TRUE;
        indexing->shaderInputAttachmentArrayNonUniformIndexingNative = VK_FALSE;
        indexing->robustBufferAccessUpdateAfterBind = VK_FALSE;
        indexing->quadDivergentImplicitLod = VK_FALSE;
        indexing->maxPerStageDescriptorUpdateAfterBindSamplers = limits.maxPerStageDescriptorSamplers;
        indexing->maxPerStageDescriptorUpdateAfterBindUniformBuffers = limits.maxPerStageDescriptorUniformBuffers;
        indexing->maxPerStageDescriptorUpdateAfterBindStorageBuffers = limits.maxPerStageDescriptorStorageBuffers;
        indexing->maxPerStageDescriptorUpdateAfterBindSampledImages = limits.maxPerStageDescriptorSampledImages;
        indexing->maxPerStageDescriptorUpdateAfterBindStorageImages = limits.maxPerStageDescriptorStorageImages;
        indexing->maxPerStageDescriptorUpdateAfterBindInputAttachments = 0;
        indexing->maxPerStageUpdateAfterBindResources = limits.maxPerStageResources;
        indexing->maxDescriptorSetUpdateAfterBindSamplers = limits.maxDescriptorSetSamplers;
        indexing->maxDescriptorSetUpdateAfterBindUniformBuffers = limits.maxDescriptorSetUniformBuffers;
        indexing->maxDescriptorSetUpdateAfterBindUniformBuffersDynamic = limits.maxDescriptorSetUniformBuffersDynamic;
        indexing->maxDescriptorSetUpdateAfterBindStorageBuffers = limits.maxDescriptorSetStorageBuffers;
        indexing->maxDescriptorSetUpdateAfterBindStorageBuffersDynamic = limits.maxDescriptorSetStorageBuffersDynamic;
        indexing->maxDescriptorSetUpdateAfterBindSampledImages = limits.maxDescriptorSetSampledImages;
        indexing->maxDescriptorSetUpdateAfterBindStorageImages = limits.maxDescriptorSetStorageImages;
        indexing->maxDescriptorSetUpdateAfterBindInputAttachments = 0;
    }
    if (auto* maintenance = Find<VkPhysicalDeviceMaintenance3Properties>(properties->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES)) {
        maintenance->maxPerSetDescriptors = AsPhysical(physical)->properties.limits.maxPerStageResources;
        maintenance->maxMemoryAllocationSize = AsPhysical(physical)->device.maxBufferLength;
    }
    if (auto* size = Find<VkPhysicalDeviceSubgroupSizeControlProperties>(properties->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES)) {
        size->minSubgroupSize = 4;
        size->maxSubgroupSize = 32;
        size->maxComputeWorkgroupSubgroups = AsPhysical(physical)->properties.limits.maxComputeWorkGroupInvocations / 4;
        size->requiredSubgroupSizeStages = 0;
    }
    if (auto* push = Find<VkPhysicalDevicePushDescriptorPropertiesKHR>(properties->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR)) {
        push->maxPushDescriptors = 32;
    }
    if (auto* timeline = Find<VkPhysicalDeviceTimelineSemaphoreProperties>(properties->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_PROPERTIES)) {
        timeline->maxTimelineSemaphoreValueDifference = std::numeric_limits<std::uint64_t>::max();
    }
    if (auto* subgroup = Find<VkPhysicalDeviceSubgroupProperties>(properties->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES)) {
        subgroup->subgroupSize = 32;
        subgroup->supportedStages = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        subgroup->supportedOperations = VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_VOTE_BIT | VK_SUBGROUP_FEATURE_ARITHMETIC_BIT | VK_SUBGROUP_FEATURE_BALLOT_BIT | VK_SUBGROUP_FEATURE_SHUFFLE_BIT | VK_SUBGROUP_FEATURE_SHUFFLE_RELATIVE_BIT | VK_SUBGROUP_FEATURE_QUAD_BIT;
        subgroup->quadOperationsInAllStages = VK_FALSE;
    }
    if (auto* floats = Find<VkPhysicalDeviceFloatControlsProperties>(properties->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT_CONTROLS_PROPERTIES)) {
        floats->denormBehaviorIndependence = VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_NONE;
        floats->roundingModeIndependence = VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_NONE;
        floats->shaderSignedZeroInfNanPreserveFloat16 = VK_TRUE;
        floats->shaderSignedZeroInfNanPreserveFloat32 = VK_TRUE;
        floats->shaderRoundingModeRTEFloat32 = VK_TRUE;
        floats->shaderRoundingModeRTEFloat16 = VK_TRUE;
        floats->shaderDenormFlushToZeroFloat32 = VK_TRUE;
    }
}

void VKAPI_CALL GetPhysicalDeviceFeatures(VkPhysicalDevice physical, VkPhysicalDeviceFeatures* features) {
    *features = AsPhysical(physical)->features;
}

void VKAPI_CALL GetPhysicalDeviceFeatures2(VkPhysicalDevice physical, VkPhysicalDeviceFeatures2* features) {
    features->features = AsPhysical(physical)->features;
    if (auto* bytes = Find<VkPhysicalDevice8BitStorageFeatures>(features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES)) {
        bytes->storageBuffer8BitAccess = VK_TRUE;
        bytes->uniformAndStorageBuffer8BitAccess = VK_TRUE;
        bytes->storagePushConstant8 = VK_FALSE;
    }
    if (auto* address = Find<VkPhysicalDeviceBufferDeviceAddressFeatures>(features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES)) {
        address->bufferDeviceAddress = VK_TRUE;
        address->bufferDeviceAddressCaptureReplay = VK_FALSE;
        address->bufferDeviceAddressMultiDevice = VK_FALSE;
    }
    if (auto* float16 = Find<VkPhysicalDeviceShaderFloat16Int8Features>(features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES)) {
        float16->shaderFloat16 = VK_TRUE;
        float16->shaderInt8 = VK_TRUE;
    }
    if (auto* indexing = Find<VkPhysicalDeviceDescriptorIndexingFeatures>(features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES)) {
        indexing->shaderInputAttachmentArrayDynamicIndexing = VK_FALSE;
        indexing->shaderUniformTexelBufferArrayDynamicIndexing = VK_TRUE;
        indexing->shaderStorageTexelBufferArrayDynamicIndexing = VK_TRUE;
        indexing->shaderUniformBufferArrayNonUniformIndexing = VK_TRUE;
        indexing->shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
        indexing->shaderStorageBufferArrayNonUniformIndexing = VK_TRUE;
        indexing->shaderStorageImageArrayNonUniformIndexing = VK_TRUE;
        indexing->shaderInputAttachmentArrayNonUniformIndexing = VK_FALSE;
        indexing->shaderUniformTexelBufferArrayNonUniformIndexing = VK_TRUE;
        indexing->shaderStorageTexelBufferArrayNonUniformIndexing = VK_TRUE;
        indexing->descriptorBindingUniformBufferUpdateAfterBind = VK_TRUE;
        indexing->descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
        indexing->descriptorBindingStorageImageUpdateAfterBind = VK_TRUE;
        indexing->descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
        indexing->descriptorBindingUniformTexelBufferUpdateAfterBind = VK_TRUE;
        indexing->descriptorBindingStorageTexelBufferUpdateAfterBind = VK_TRUE;
        indexing->descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
        indexing->descriptorBindingPartiallyBound = VK_TRUE;
        indexing->descriptorBindingVariableDescriptorCount = VK_TRUE;
        indexing->runtimeDescriptorArray = VK_TRUE;
    }
    if (auto* size = Find<VkPhysicalDeviceSubgroupSizeControlFeatures>(features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES)) {
        size->subgroupSizeControl = VK_TRUE;
        size->computeFullSubgroups = VK_TRUE;
    }
    if (auto* fma = Find<VkPhysicalDeviceShaderFmaFeaturesKHR>(features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FMA_FEATURES_KHR)) {
        fma->shaderFmaFloat16 = VK_TRUE;
        fma->shaderFmaFloat32 = VK_TRUE;
        fma->shaderFmaFloat64 = VK_FALSE;
    }
    if (auto* interlock = Find<VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT>(features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT)) {
        interlock->fragmentShaderPixelInterlock = VK_TRUE;
        interlock->fragmentShaderSampleInterlock = VK_TRUE;
        interlock->fragmentShaderShadingRateInterlock = VK_FALSE;
    }
    if (auto* barycentric = Find<VkPhysicalDeviceFragmentShaderBarycentricFeaturesKHR>(features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_BARYCENTRIC_FEATURES_KHR)) {
        barycentric->fragmentShaderBarycentric = AsPhysical(physical)->device.supportsShaderBarycentricCoordinates ? VK_TRUE : VK_FALSE;
    }
    if (auto* maintenance = Find<VkPhysicalDeviceMaintenance8FeaturesKHR>(features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_8_FEATURES_KHR)) {
        maintenance->maintenance8 = VK_TRUE;
    }
    if (auto* clip = Find<VkPhysicalDeviceDepthClipControlFeaturesEXT>(features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT)) {
        clip->depthClipControl = VK_TRUE;
    }
    if (auto* timeline = Find<VkPhysicalDeviceTimelineSemaphoreFeatures>(features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES)) {
        timeline->timelineSemaphore = VK_TRUE;
    }
    if (auto* demote = Find<VkPhysicalDeviceShaderDemoteToHelperInvocationFeatures>(features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DEMOTE_TO_HELPER_INVOCATION_FEATURES)) {
        demote->shaderDemoteToHelperInvocation = VK_TRUE;
    }
    if (auto* terminate = Find<VkPhysicalDeviceShaderTerminateInvocationFeatures>(features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_TERMINATE_INVOCATION_FEATURES)) {
        terminate->shaderTerminateInvocation = VK_TRUE;
    }
    if (auto* draw = Find<VkPhysicalDeviceShaderDrawParametersFeatures>(features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES)) {
        draw->shaderDrawParameters = VK_TRUE;
    }
    if (auto* portability = Find<VkPhysicalDevicePortabilitySubsetFeaturesKHR>(features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR)) {
        portability->constantAlphaColorBlendFactors = VK_TRUE;
        portability->events = VK_TRUE;
        portability->imageViewFormatReinterpretation = VK_TRUE;
        portability->imageViewFormatSwizzle = VK_TRUE;
        portability->imageView2DOn3DImage = VK_FALSE;
        portability->multisampleArrayImage = VK_TRUE;
        portability->mutableComparisonSamplers = VK_TRUE;
        portability->pointPolygons = VK_FALSE;
        portability->samplerMipLodBias = SamplerReductionAvailable() ? VK_TRUE : VK_FALSE;
        portability->separateStencilMaskRef = VK_TRUE;
        portability->shaderSampleRateInterpolationFunctions = VK_TRUE;
        portability->tessellationIsolines = VK_FALSE;
        portability->tessellationPointMode = VK_FALSE;
        portability->triangleFans = VK_FALSE;
        portability->vertexAttributeAccessBeyondStride = VK_TRUE;
    }
}

struct Format {
    VkFormat format;
    MTLPixelFormat pixel;
    VkFormatFeatureFlags optimal;
    VkFormatFeatureFlags buffer;
};

constexpr VkFormatFeatureFlags Sampled = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT;
constexpr VkFormatFeatureFlags Filtered = Sampled | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
constexpr VkFormatFeatureFlags Rendered = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
constexpr VkFormatFeatureFlags Blended = Rendered | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
constexpr VkFormatFeatureFlags Storage = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
constexpr VkFormatFeatureFlags Depth = Sampled | VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
constexpr VkFormatFeatureFlags Vertex = VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT;
constexpr VkFormatFeatureFlags Texel = VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT;
constexpr VkFormatFeatureFlags StorageTexel = VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT;

constexpr std::array Formats{
    Format{VK_FORMAT_R8_UNORM, MTLPixelFormatR8Unorm, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R8_SNORM, MTLPixelFormatR8Snorm, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R8_UINT, MTLPixelFormatR8Uint, Sampled | Rendered | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R8_SINT, MTLPixelFormatR8Sint, Sampled | Rendered | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R8G8_UNORM, MTLPixelFormatRG8Unorm, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R8G8_SNORM, MTLPixelFormatRG8Snorm, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R8G8_UINT, MTLPixelFormatRG8Uint, Sampled | Rendered | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R8G8_SINT, MTLPixelFormatRG8Sint, Sampled | Rendered | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R8G8B8A8_UNORM, MTLPixelFormatRGBA8Unorm, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R8G8B8A8_SNORM, MTLPixelFormatRGBA8Snorm, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R8G8B8A8_UINT, MTLPixelFormatRGBA8Uint, Sampled | Rendered | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R8G8B8A8_SINT, MTLPixelFormatRGBA8Sint, Sampled | Rendered | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R8G8B8A8_SRGB, MTLPixelFormatRGBA8Unorm_sRGB, Filtered | Blended, 0},
    Format{VK_FORMAT_A8B8G8R8_UNORM_PACK32, MTLPixelFormatRGBA8Unorm, Filtered | Blended | Storage, Texel | StorageTexel},
    Format{VK_FORMAT_A8B8G8R8_SNORM_PACK32, MTLPixelFormatRGBA8Snorm, Filtered | Blended | Storage, Texel | StorageTexel},
    Format{VK_FORMAT_A8B8G8R8_UINT_PACK32, MTLPixelFormatRGBA8Uint, Sampled | Rendered | Storage, Texel | StorageTexel},
    Format{VK_FORMAT_A8B8G8R8_SINT_PACK32, MTLPixelFormatRGBA8Sint, Sampled | Rendered | Storage, Texel | StorageTexel},
    Format{VK_FORMAT_A8B8G8R8_SRGB_PACK32, MTLPixelFormatRGBA8Unorm_sRGB, Filtered | Blended, 0},
    Format{VK_FORMAT_A2R10G10B10_UNORM_PACK32, MTLPixelFormatBGR10A2Unorm, Filtered | Blended, 0},
    Format{VK_FORMAT_R8_SRGB, MTLPixelFormatR8Unorm_sRGB, Filtered | Blended, 0},
    Format{VK_FORMAT_R8G8_SRGB, MTLPixelFormatRG8Unorm_sRGB, Filtered | Blended, 0},
    Format{VK_FORMAT_B8G8R8A8_UNORM, MTLPixelFormatBGRA8Unorm, Filtered | Blended | Storage, Vertex},
    Format{VK_FORMAT_B8G8R8A8_SRGB, MTLPixelFormatBGRA8Unorm_sRGB, Filtered | Blended, 0},
    Format{VK_FORMAT_A2B10G10R10_UNORM_PACK32, MTLPixelFormatRGB10A2Unorm, Filtered | Blended | Storage, Vertex | Texel},
    Format{VK_FORMAT_A2B10G10R10_UINT_PACK32, MTLPixelFormatRGB10A2Uint, Sampled | Rendered | Storage, Vertex | Texel},
    Format{VK_FORMAT_B10G11R11_UFLOAT_PACK32, MTLPixelFormatRG11B10Float, Filtered | Blended | Storage, Texel},
    Format{VK_FORMAT_E5B9G9R9_UFLOAT_PACK32, MTLPixelFormatRGB9E5Float, Filtered | Blended, Texel},
    Format{VK_FORMAT_R5G6B5_UNORM_PACK16, MTLPixelFormatB5G6R5Unorm, Filtered | Blended, 0},
    Format{VK_FORMAT_A1R5G5B5_UNORM_PACK16, MTLPixelFormatBGR5A1Unorm, Filtered | Blended, 0},
    Format{VK_FORMAT_R5G5B5A1_UNORM_PACK16, MTLPixelFormatA1BGR5Unorm, Filtered | Blended, 0},
    Format{VK_FORMAT_R4G4B4A4_UNORM_PACK16, MTLPixelFormatABGR4Unorm, Filtered | Blended, 0},
    Format{VK_FORMAT_B4G4R4A4_UNORM_PACK16, MTLPixelFormatABGR4Unorm, Filtered, 0},
    Format{VK_FORMAT_R16_UNORM, MTLPixelFormatR16Unorm, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R16_SNORM, MTLPixelFormatR16Snorm, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R16_UINT, MTLPixelFormatR16Uint, Sampled | Rendered | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R16_SINT, MTLPixelFormatR16Sint, Sampled | Rendered | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R16_SFLOAT, MTLPixelFormatR16Float, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R16G16_UNORM, MTLPixelFormatRG16Unorm, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R16G16_SNORM, MTLPixelFormatRG16Snorm, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R16G16_UINT, MTLPixelFormatRG16Uint, Sampled | Rendered | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R16G16_SINT, MTLPixelFormatRG16Sint, Sampled | Rendered | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R16G16_SFLOAT, MTLPixelFormatRG16Float, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R16G16B16A16_UNORM, MTLPixelFormatRGBA16Unorm, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R16G16B16A16_SNORM, MTLPixelFormatRGBA16Snorm, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R16G16B16A16_UINT, MTLPixelFormatRGBA16Uint, Sampled | Rendered | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R16G16B16A16_SINT, MTLPixelFormatRGBA16Sint, Sampled | Rendered | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R16G16B16A16_SFLOAT, MTLPixelFormatRGBA16Float, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R32_UINT, MTLPixelFormatR32Uint, Sampled | Rendered | Storage | VK_FORMAT_FEATURE_STORAGE_IMAGE_ATOMIC_BIT, Vertex | Texel | StorageTexel | VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_ATOMIC_BIT},
    Format{VK_FORMAT_R32_SINT, MTLPixelFormatR32Sint, Sampled | Rendered | Storage | VK_FORMAT_FEATURE_STORAGE_IMAGE_ATOMIC_BIT, Vertex | Texel | StorageTexel | VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_ATOMIC_BIT},
    Format{VK_FORMAT_R32_SFLOAT, MTLPixelFormatR32Float, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R32G32_UINT, MTLPixelFormatRG32Uint, Sampled | Rendered | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R32G32_SINT, MTLPixelFormatRG32Sint, Sampled | Rendered | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R32G32_SFLOAT, MTLPixelFormatRG32Float, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R32G32B32_UINT, MTLPixelFormatInvalid, 0, Vertex},
    Format{VK_FORMAT_R32G32B32_SINT, MTLPixelFormatInvalid, 0, Vertex},
    Format{VK_FORMAT_R32G32B32_SFLOAT, MTLPixelFormatInvalid, 0, Vertex},
    Format{VK_FORMAT_R32G32B32A32_UINT, MTLPixelFormatRGBA32Uint, Sampled | Rendered | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R32G32B32A32_SINT, MTLPixelFormatRGBA32Sint, Sampled | Rendered | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_R32G32B32A32_SFLOAT, MTLPixelFormatRGBA32Float, Filtered | Blended | Storage, Vertex | Texel | StorageTexel},
    Format{VK_FORMAT_D16_UNORM, MTLPixelFormatDepth16Unorm, Depth | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT, 0},
    Format{VK_FORMAT_D32_SFLOAT, MTLPixelFormatDepth32Float, Depth | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT, 0},
    Format{VK_FORMAT_S8_UINT, MTLPixelFormatStencil8, Depth, 0},
    Format{VK_FORMAT_D32_SFLOAT_S8_UINT, MTLPixelFormatDepth32Float_Stencil8, Depth | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT, 0},
    Format{VK_FORMAT_BC1_RGBA_UNORM_BLOCK, MTLPixelFormatBC1_RGBA, Filtered, 0},
    Format{VK_FORMAT_BC1_RGBA_SRGB_BLOCK, MTLPixelFormatBC1_RGBA_sRGB, Filtered, 0},
    Format{VK_FORMAT_BC2_UNORM_BLOCK, MTLPixelFormatBC2_RGBA, Filtered, 0},
    Format{VK_FORMAT_BC2_SRGB_BLOCK, MTLPixelFormatBC2_RGBA_sRGB, Filtered, 0},
    Format{VK_FORMAT_BC3_UNORM_BLOCK, MTLPixelFormatBC3_RGBA, Filtered, 0},
    Format{VK_FORMAT_BC3_SRGB_BLOCK, MTLPixelFormatBC3_RGBA_sRGB, Filtered, 0},
    Format{VK_FORMAT_BC4_UNORM_BLOCK, MTLPixelFormatBC4_RUnorm, Filtered, 0},
    Format{VK_FORMAT_BC4_SNORM_BLOCK, MTLPixelFormatBC4_RSnorm, Filtered, 0},
    Format{VK_FORMAT_BC5_UNORM_BLOCK, MTLPixelFormatBC5_RGUnorm, Filtered, 0},
    Format{VK_FORMAT_BC5_SNORM_BLOCK, MTLPixelFormatBC5_RGSnorm, Filtered, 0},
    Format{VK_FORMAT_BC6H_UFLOAT_BLOCK, MTLPixelFormatBC6H_RGBUfloat, Filtered, 0},
    Format{VK_FORMAT_BC6H_SFLOAT_BLOCK, MTLPixelFormatBC6H_RGBFloat, Filtered, 0},
    Format{VK_FORMAT_BC7_UNORM_BLOCK, MTLPixelFormatBC7_RGBAUnorm, Filtered, 0},
    Format{VK_FORMAT_BC7_SRGB_BLOCK, MTLPixelFormatBC7_RGBAUnorm_sRGB, Filtered, 0},
    Format{VK_FORMAT_R8G8B8A8_USCALED, MTLPixelFormatInvalid, 0, Vertex},
    Format{VK_FORMAT_R8G8B8A8_SSCALED, MTLPixelFormatInvalid, 0, Vertex},
    Format{VK_FORMAT_R16G16B16A16_USCALED, MTLPixelFormatInvalid, 0, Vertex},
    Format{VK_FORMAT_R16G16B16A16_SSCALED, MTLPixelFormatInvalid, 0, Vertex},
};

const Format* FindFormat(VkFormat format) {
    const auto found = std::find_if(Formats.begin(), Formats.end(), [&](const Format& item) { return item.format == format; });
    return found == Formats.end() ? nullptr : &*found;
}

VkFormatProperties FormatPropertiesOf(const PhysicalDevice& physical, VkFormat format) {
    const auto* found = FindFormat(format);
    if (found == nullptr) return {};
    if (found->pixel >= MTLPixelFormatBC1_RGBA && found->pixel <= MTLPixelFormatBC7_RGBAUnorm_sRGB && !physical.device.supportsBCTextureCompression) return {};
    const VkFormatFeatureFlags minmax = SamplerReductionAvailable() && (found->optimal & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0 ? VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_MINMAX_BIT : 0;
    return {found->optimal | minmax, found->optimal | minmax, found->buffer};
}

void VKAPI_CALL GetPhysicalDeviceFormatProperties(VkPhysicalDevice physical, VkFormat format, VkFormatProperties* properties) {
    *properties = FormatPropertiesOf(*AsPhysical(physical), format);
}

bool ReadWritePixelFormat(id<MTLDevice> device, MTLPixelFormat pixel) {
    switch (pixel) {
        case MTLPixelFormatR32Float:
        case MTLPixelFormatR32Uint:
        case MTLPixelFormatR32Sint:
            return device.readWriteTextureSupport >= MTLReadWriteTextureTier1;
        case MTLPixelFormatRGBA32Float:
        case MTLPixelFormatRGBA32Uint:
        case MTLPixelFormatRGBA32Sint:
        case MTLPixelFormatRGBA16Float:
        case MTLPixelFormatRGBA16Uint:
        case MTLPixelFormatRGBA16Sint:
        case MTLPixelFormatRGBA8Unorm:
        case MTLPixelFormatRGBA8Uint:
        case MTLPixelFormatRGBA8Sint:
        case MTLPixelFormatR16Float:
        case MTLPixelFormatR16Uint:
        case MTLPixelFormatR16Sint:
        case MTLPixelFormatR8Unorm:
        case MTLPixelFormatR8Uint:
        case MTLPixelFormatR8Sint:
            return device.readWriteTextureSupport >= MTLReadWriteTextureTier2;
        default:
            return false;
    }
}

VkFormatFeatureFlags2 FormatFeatures2Of(const PhysicalDevice& physical, VkFormat format, VkFormatFeatureFlags features) {
    VkFormatFeatureFlags2 result = features;
    if ((features & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) == 0) return result;
    result |= VK_FORMAT_FEATURE_2_STORAGE_WRITE_WITHOUT_FORMAT_BIT;
    const auto* found = FindFormat(format);
    if (found != nullptr && ReadWritePixelFormat(physical.device, found->pixel)) result |= VK_FORMAT_FEATURE_2_STORAGE_READ_WITHOUT_FORMAT_BIT;
    return result;
}

void VKAPI_CALL GetPhysicalDeviceFormatProperties2(VkPhysicalDevice physical, VkFormat format, VkFormatProperties2* properties) {
    const auto& device = *AsPhysical(physical);
    properties->formatProperties = FormatPropertiesOf(device, format);
    if (auto* three = Find<VkFormatProperties3>(properties->pNext, VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3)) {
        three->linearTilingFeatures = FormatFeatures2Of(device, format, properties->formatProperties.linearTilingFeatures);
        three->optimalTilingFeatures = FormatFeatures2Of(device, format, properties->formatProperties.optimalTilingFeatures);
        three->bufferFeatures = properties->formatProperties.bufferFeatures;
    }
}

Device* AsDevice(VkDevice device) { return reinterpret_cast<Device*>(device); }

VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo* info, const VkAllocationCallbacks*, VkDevice* result) {
    for (std::uint32_t i = 0; i < info->enabledExtensionCount; ++i) {
        const std::string_view name(info->ppEnabledExtensionNames[i]);
        const auto& offered = OfferedDeviceExtensions();
        if (std::none_of(offered.begin(), offered.end(), [&](const VkExtensionProperties& item) { return name == item.extensionName; })) return VK_ERROR_EXTENSION_NOT_PRESENT;
    }
    for (std::uint32_t i = 0; i < info->queueCreateInfoCount; ++i) {
        if (info->pQueueCreateInfos[i].queueFamilyIndex != QueueFamily || info->pQueueCreateInfos[i].queueCount != 1) return VK_ERROR_INITIALIZATION_FAILED;
    }
    auto device = std::make_unique<Device>();
    device->physical = AsPhysical(physical);
    device->metal = device->physical->device;
    device->loopGuard.rounds = LoopGuardRounds(std::getenv("APS5_METAL_LOOP_GUARD"));
    if (device->loopGuard.rounds == 0) OpenPipelineArchive(device->pipelines, device->metal, PipelineArchiveDirectory(device->metal));
    OpenLibraryStore(device->store, LibraryStoreDirectory(device->metal));
    device->commands = [device->metal newCommandQueueWithMaxCommandBufferCount:1024];
    if (device->commands == nil) return VK_ERROR_INITIALIZATION_FAILED;
    MTLResidencySetDescriptor* residency = [MTLResidencySetDescriptor new];
    residency.label = @"AnyPS5 Vulkan on Metal";
    residency.initialCapacity = 4096;
    NSError* error = nil;
    device->residency = [device->metal newResidencySetWithDescriptor:residency error:&error];
    if (device->residency == nil) return VK_ERROR_INITIALIZATION_FAILED;
    [device->commands addResidencySet:device->residency];
    device->order = [device->metal newFence];
    device->loopGuard.Open(*device);
    device->queue = std::make_unique<Queue>();
    device->queue->device = device.get();
    *result = reinterpret_cast<VkDevice>(device.release());
    NoteDevice(*result, true);
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyDevice(VkDevice device, const VkAllocationCallbacks*) {
    if (device == VK_NULL_HANDLE) return;
    NoteDevice(device, false);
    auto* owned = AsDevice(device);
    static_cast<void>(SettleQueue(*owned->queue));
    owned->loopGuard.Close();
    owned->queue->StopEncoder();
    [owned->commands removeResidencySet:owned->residency];
    std::shared_ptr<ArgumentChunk> lastArguments;
    {
        std::lock_guard lock(owned->arguments->mutex);
        lastArguments = std::move(owned->arguments->current);
    }
    lastArguments.reset();
    static_cast<void>(SavePipelineArchive(owned->pipelines));
    static_cast<void>(CloseLibraryStore(owned->store));
    delete owned;
}

void VKAPI_CALL GetDeviceQueue(VkDevice device, std::uint32_t family, std::uint32_t index, VkQueue* queue) {
    *queue = family == QueueFamily && index == 0 ? reinterpret_cast<VkQueue>(AsDevice(device)->queue.get()) : VK_NULL_HANDLE;
}

void VKAPI_CALL GetPhysicalDeviceMemoryProperties(VkPhysicalDevice physical, VkPhysicalDeviceMemoryProperties* memory) {
    *memory = AsPhysical(physical)->memory;
}

void VKAPI_CALL GetPhysicalDeviceMemoryProperties2(VkPhysicalDevice physical, VkPhysicalDeviceMemoryProperties2* memory) {
    memory->memoryProperties = AsPhysical(physical)->memory;
}

void VKAPI_CALL GetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice physical, std::uint32_t* count, VkQueueFamilyProperties* families) {
    if (families == nullptr) {
        *count = 1;
        return;
    }
    if (*count == 0) return;
    families[QueueFamily] = {VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT, 1, AsPhysical(physical)->timestamps != nil ? 64u : 0u, {1, 1, 1}};
    *count = 1;
}

VkResult VKAPI_CALL EnumerateDeviceExtensionProperties(VkPhysicalDevice, const char* layer, std::uint32_t* count, VkExtensionProperties* properties) {
    if (layer != nullptr) return VK_ERROR_LAYER_NOT_PRESENT;
    return Enumerate(OfferedDeviceExtensions(), count, properties);
}

VkResult VKAPI_CALL GetPhysicalDeviceCalibrateableTimeDomains(VkPhysicalDevice physical, std::uint32_t* count, VkTimeDomainKHR* domains) {
    if (AsPhysical(physical)->timestamps == nil) {
        *count = 0;
        return VK_SUCCESS;
    }
    constexpr std::array<VkTimeDomainKHR, 2> available{VK_TIME_DOMAIN_DEVICE_KHR, VK_TIME_DOMAIN_CLOCK_MONOTONIC_RAW_KHR};
    if (domains == nullptr) {
        *count = static_cast<std::uint32_t>(available.size());
        return VK_SUCCESS;
    }
    const auto written = std::min<std::uint32_t>(*count, static_cast<std::uint32_t>(available.size()));
    std::copy_n(available.begin(), written, domains);
    *count = written;
    return written < available.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

VkResult VKAPI_CALL GetCalibratedTimestamps(VkDevice device, std::uint32_t count, const VkCalibratedTimestampInfoKHR* infos, std::uint64_t* timestamps, std::uint64_t* deviation) {
    MTLTimestamp cpu = 0;
    MTLTimestamp gpu = 0;
    const auto before = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
    [AsDevice(device)->metal sampleTimestamps:&cpu gpuTimestamp:&gpu];
    const auto after = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
    for (std::uint32_t i = 0; i < count; ++i) {
        switch (infos[i].timeDomain) {
        case VK_TIME_DOMAIN_DEVICE_KHR:
            timestamps[i] = gpu;
            break;
        case VK_TIME_DOMAIN_CLOCK_MONOTONIC_RAW_KHR:
            timestamps[i] = before + (after - before) / 2;
            break;
        default:
            throw std::runtime_error("Metal backend: vkGetCalibratedTimestamps for an unsupported time domain");
        }
    }
    *deviation = after - before;
    return VK_SUCCESS;
}

PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice, const char* name);
PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance, const char* name);

struct Table {
    std::unordered_map<std::string_view, PFN_vkVoidFunction> functions;
    std::vector<std::string> implemented;
    Table() {
#define APS5_METAL_VULKAN_STUB(name) functions.emplace(#name, reinterpret_cast<PFN_vkVoidFunction>(&Stub<PFN_##name, name##Name>::Call));
        APS5_METAL_VULKAN_ENTRY_POINTS(APS5_METAL_VULKAN_STUB)
#undef APS5_METAL_VULKAN_STUB
        const auto use = [&](std::string_view name, auto function) {
            functions[name] = reinterpret_cast<PFN_vkVoidFunction>(function);
            implemented.emplace_back(name);
        };
        use("vkGetInstanceProcAddr", &GetInstanceProcAddr);
        use("vkGetDeviceProcAddr", &GetDeviceProcAddr);
        use("vkGetPhysicalDeviceCalibrateableTimeDomainsKHR", &GetPhysicalDeviceCalibrateableTimeDomains);
        use("vkGetPhysicalDeviceCalibrateableTimeDomainsEXT", &GetPhysicalDeviceCalibrateableTimeDomains);
        use("vkGetCalibratedTimestampsKHR", &GetCalibratedTimestamps);
        use("vkGetCalibratedTimestampsEXT", &GetCalibratedTimestamps);
        use("vkEnumerateInstanceExtensionProperties", &EnumerateInstanceExtensionProperties);
        use("vkCreateInstance", &CreateInstance);
        use("vkDestroyInstance", &DestroyInstance);
        use("vkEnumeratePhysicalDevices", &EnumeratePhysicalDevices);
        use("vkGetPhysicalDeviceProperties", &GetPhysicalDeviceProperties);
        use("vkGetPhysicalDeviceProperties2", &GetPhysicalDeviceProperties2);
        use("vkGetPhysicalDeviceFeatures", &GetPhysicalDeviceFeatures);
        use("vkGetPhysicalDeviceFeatures2", &GetPhysicalDeviceFeatures2);
        use("vkGetPhysicalDeviceMemoryProperties", &GetPhysicalDeviceMemoryProperties);
        use("vkGetPhysicalDeviceMemoryProperties2", &GetPhysicalDeviceMemoryProperties2);
        use("vkGetPhysicalDeviceQueueFamilyProperties", &GetPhysicalDeviceQueueFamilyProperties);
        use("vkEnumerateDeviceExtensionProperties", &EnumerateDeviceExtensionProperties);
        use("vkGetPhysicalDeviceFormatProperties", &GetPhysicalDeviceFormatProperties);
        use("vkGetPhysicalDeviceFormatProperties2", &GetPhysicalDeviceFormatProperties2);
        use("vkCreateDevice", &CreateDevice);
        use("vkDestroyDevice", &DestroyDevice);
        use("vkGetDeviceQueue", &GetDeviceQueue);
        const Register add = [&](std::string_view name, PFN_vkVoidFunction function) { use(name, function); };
        RegisterMemoryFunctions(add);
        RegisterPipelineFunctions(add);
        RegisterCommandFunctions(add);
        RegisterImageFunctions(add);
        RegisterGraphicsFunctions(add);
        RegisterPresentFunctions(add);
    }
};

const Table& Functions() {
    static const Table table;
    return table;
}

PFN_vkVoidFunction Lookup(const char* name) {
    const auto& functions = Functions().functions;
    const auto found = functions.find(name);
    return found == functions.end() ? nullptr : found->second;
}

PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance, const char* name) {
    return Lookup(name);
}

PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice, const char* name) {
    return Lookup(name);
}

}

namespace {

template<const char* Name, typename TFunction>
struct Routed;

PFN_vkVoidFunction HookedFunction(const TestHooks& hooks, VkDevice device, const char* name) {
    return hooks.deviceFunction != nullptr ? hooks.deviceFunction(device, name) : nullptr;
}

PFN_vkVoidFunction HookedFunction(const TestHooks& hooks, VkCommandBuffer commands, const char* name) {
    return hooks.commandFunction != nullptr ? hooks.commandFunction(commands, name) : nullptr;
}

PFN_vkVoidFunction HookedFunction(const TestHooks& hooks, VkQueue queue, const char* name) {
    return hooks.queueFunction != nullptr ? hooks.queueFunction(queue, name) : nullptr;
}

template<const char* Name, typename TResult, typename THandle, typename... TArguments>
struct Routed<Name, TResult (VKAPI_PTR*)(THandle, TArguments...)> {
    using Function = TResult (VKAPI_PTR*)(THandle, TArguments...);
    static TResult VKAPI_CALL Call(THandle handle, TArguments... arguments) {
        if (const auto* hooks = ActiveTestHooks(); hooks != nullptr) {
            if (const auto routed = reinterpret_cast<Function>(HookedFunction(*hooks, handle, Name))) return routed(handle, arguments...);
        }
        static const auto layer = reinterpret_cast<Function>(Lookup(Name));
        return layer(handle, arguments...);
    }
};

constexpr char CreateImageName[] = "vkCreateImage";
constexpr char DestroyImageName[] = "vkDestroyImage";
constexpr char ImageRequirementsName[] = "vkGetImageMemoryRequirements";
constexpr char ImageRequirements2Name[] = "vkGetImageMemoryRequirements2";
constexpr char BindImageName[] = "vkBindImageMemory";
constexpr char AllocateMemoryName[] = "vkAllocateMemory";
constexpr char FreeMemoryName[] = "vkFreeMemory";
constexpr char MapMemoryName[] = "vkMapMemory";
constexpr char UnmapMemoryName[] = "vkUnmapMemory";
constexpr char FlushRangesName[] = "vkFlushMappedMemoryRanges";
constexpr char InvalidateRangesName[] = "vkInvalidateMappedMemoryRanges";
constexpr char CreateViewName[] = "vkCreateImageView";
constexpr char DestroyViewName[] = "vkDestroyImageView";
constexpr char CreateSamplerName[] = "vkCreateSampler";
constexpr char DestroySamplerName[] = "vkDestroySampler";
constexpr char CreateCommandPoolName[] = "vkCreateCommandPool";
constexpr char DestroyCommandPoolName[] = "vkDestroyCommandPool";
constexpr char AllocateCommandBuffersName[] = "vkAllocateCommandBuffers";
constexpr char FreeCommandBuffersName[] = "vkFreeCommandBuffers";
constexpr char BeginCommandBufferName[] = "vkBeginCommandBuffer";
constexpr char EndCommandBufferName[] = "vkEndCommandBuffer";
constexpr char ResetCommandBufferName[] = "vkResetCommandBuffer";
constexpr char QueueSubmitName[] = "vkQueueSubmit";
constexpr char QueueWaitIdleName[] = "vkQueueWaitIdle";
constexpr char DeviceWaitIdleName[] = "vkDeviceWaitIdle";
constexpr char CreateFenceName[] = "vkCreateFence";
constexpr char DestroyFenceName[] = "vkDestroyFence";
constexpr char WaitForFencesName[] = "vkWaitForFences";
constexpr char ResetFencesName[] = "vkResetFences";
constexpr char GetFenceStatusName[] = "vkGetFenceStatus";
constexpr char CreateSemaphoreName[] = "vkCreateSemaphore";
constexpr char DestroySemaphoreName[] = "vkDestroySemaphore";
constexpr char CmdWriteTimestampName[] = "vkCmdWriteTimestamp";
constexpr char CreateQueryPoolName[] = "vkCreateQueryPool";
constexpr char DestroyQueryPoolName[] = "vkDestroyQueryPool";
constexpr char GetQueryPoolResultsName[] = "vkGetQueryPoolResults";
constexpr char CmdResetQueryPoolName[] = "vkCmdResetQueryPool";
constexpr char CreateDescriptorSetLayoutName[] = "vkCreateDescriptorSetLayout";
constexpr char DestroyDescriptorSetLayoutName[] = "vkDestroyDescriptorSetLayout";
constexpr char CreatePipelineLayoutName[] = "vkCreatePipelineLayout";
constexpr char DestroyPipelineLayoutName[] = "vkDestroyPipelineLayout";
constexpr char CreateDescriptorPoolName[] = "vkCreateDescriptorPool";
constexpr char DestroyDescriptorPoolName[] = "vkDestroyDescriptorPool";
constexpr char ResetDescriptorPoolName[] = "vkResetDescriptorPool";
constexpr char AllocateDescriptorSetsName[] = "vkAllocateDescriptorSets";
constexpr char FreeDescriptorSetsName[] = "vkFreeDescriptorSets";
constexpr char UpdateDescriptorSetsName[] = "vkUpdateDescriptorSets";
constexpr char CreateGraphicsPipelinesName[] = "vkCreateGraphicsPipelines";
constexpr char CreateComputePipelinesName[] = "vkCreateComputePipelines";
constexpr char DestroyPipelineName[] = "vkDestroyPipeline";
constexpr char CreateShaderModuleName[] = "vkCreateShaderModule";
constexpr char DestroyShaderModuleName[] = "vkDestroyShaderModule";
constexpr char CreatePipelineCacheName[] = "vkCreatePipelineCache";
constexpr char DestroyPipelineCacheName[] = "vkDestroyPipelineCache";
constexpr char GetPipelineCacheDataName[] = "vkGetPipelineCacheData";
constexpr char MergePipelineCachesName[] = "vkMergePipelineCaches";
constexpr char CreateRenderPassName[] = "vkCreateRenderPass";
constexpr char DestroyRenderPassName[] = "vkDestroyRenderPass";
constexpr char CreateFramebufferName[] = "vkCreateFramebuffer";
constexpr char DestroyFramebufferName[] = "vkDestroyFramebuffer";

template<const char* Name, typename TFunction>
std::pair<std::string_view, PFN_vkVoidFunction> RoutedEntry() {
    return {Name, reinterpret_cast<PFN_vkVoidFunction>(&Routed<Name, TFunction>::Call)};
}

}

PFN_vkVoidFunction NativeDeviceFunction(const char* name) {
    static const std::unordered_map<std::string_view, PFN_vkVoidFunction> natives{
        RoutedEntry<CreateImageName, PFN_vkCreateImage>(),
        RoutedEntry<DestroyImageName, PFN_vkDestroyImage>(),
        RoutedEntry<ImageRequirementsName, PFN_vkGetImageMemoryRequirements>(),
        RoutedEntry<ImageRequirements2Name, PFN_vkGetImageMemoryRequirements2>(),
        RoutedEntry<BindImageName, PFN_vkBindImageMemory>(),
        RoutedEntry<AllocateMemoryName, PFN_vkAllocateMemory>(),
        RoutedEntry<FreeMemoryName, PFN_vkFreeMemory>(),
        RoutedEntry<MapMemoryName, PFN_vkMapMemory>(),
        RoutedEntry<UnmapMemoryName, PFN_vkUnmapMemory>(),
        RoutedEntry<FlushRangesName, PFN_vkFlushMappedMemoryRanges>(),
        RoutedEntry<InvalidateRangesName, PFN_vkInvalidateMappedMemoryRanges>(),
        RoutedEntry<CreateViewName, PFN_vkCreateImageView>(),
        RoutedEntry<DestroyViewName, PFN_vkDestroyImageView>(),
        RoutedEntry<CreateSamplerName, PFN_vkCreateSampler>(),
        RoutedEntry<DestroySamplerName, PFN_vkDestroySampler>(),
        RoutedEntry<CreateCommandPoolName, PFN_vkCreateCommandPool>(),
        RoutedEntry<DestroyCommandPoolName, PFN_vkDestroyCommandPool>(),
        RoutedEntry<AllocateCommandBuffersName, PFN_vkAllocateCommandBuffers>(),
        RoutedEntry<FreeCommandBuffersName, PFN_vkFreeCommandBuffers>(),
        RoutedEntry<BeginCommandBufferName, PFN_vkBeginCommandBuffer>(),
        RoutedEntry<EndCommandBufferName, PFN_vkEndCommandBuffer>(),
        RoutedEntry<ResetCommandBufferName, PFN_vkResetCommandBuffer>(),
        RoutedEntry<QueueSubmitName, PFN_vkQueueSubmit>(),
        RoutedEntry<QueueWaitIdleName, PFN_vkQueueWaitIdle>(),
        RoutedEntry<DeviceWaitIdleName, PFN_vkDeviceWaitIdle>(),
        RoutedEntry<CreateFenceName, PFN_vkCreateFence>(),
        RoutedEntry<DestroyFenceName, PFN_vkDestroyFence>(),
        RoutedEntry<WaitForFencesName, PFN_vkWaitForFences>(),
        RoutedEntry<ResetFencesName, PFN_vkResetFences>(),
        RoutedEntry<GetFenceStatusName, PFN_vkGetFenceStatus>(),
        RoutedEntry<CreateSemaphoreName, PFN_vkCreateSemaphore>(),
        RoutedEntry<DestroySemaphoreName, PFN_vkDestroySemaphore>(),
        RoutedEntry<CmdWriteTimestampName, PFN_vkCmdWriteTimestamp>(),
        RoutedEntry<CreateQueryPoolName, PFN_vkCreateQueryPool>(),
        RoutedEntry<DestroyQueryPoolName, PFN_vkDestroyQueryPool>(),
        RoutedEntry<GetQueryPoolResultsName, PFN_vkGetQueryPoolResults>(),
        RoutedEntry<CmdResetQueryPoolName, PFN_vkCmdResetQueryPool>(),
        RoutedEntry<CreateDescriptorSetLayoutName, PFN_vkCreateDescriptorSetLayout>(),
        RoutedEntry<DestroyDescriptorSetLayoutName, PFN_vkDestroyDescriptorSetLayout>(),
        RoutedEntry<CreatePipelineLayoutName, PFN_vkCreatePipelineLayout>(),
        RoutedEntry<DestroyPipelineLayoutName, PFN_vkDestroyPipelineLayout>(),
        RoutedEntry<CreateDescriptorPoolName, PFN_vkCreateDescriptorPool>(),
        RoutedEntry<DestroyDescriptorPoolName, PFN_vkDestroyDescriptorPool>(),
        RoutedEntry<ResetDescriptorPoolName, PFN_vkResetDescriptorPool>(),
        RoutedEntry<AllocateDescriptorSetsName, PFN_vkAllocateDescriptorSets>(),
        RoutedEntry<FreeDescriptorSetsName, PFN_vkFreeDescriptorSets>(),
        RoutedEntry<UpdateDescriptorSetsName, PFN_vkUpdateDescriptorSets>(),
        RoutedEntry<CreateGraphicsPipelinesName, PFN_vkCreateGraphicsPipelines>(),
        RoutedEntry<CreateComputePipelinesName, PFN_vkCreateComputePipelines>(),
        RoutedEntry<DestroyPipelineName, PFN_vkDestroyPipeline>(),
        RoutedEntry<CreateShaderModuleName, PFN_vkCreateShaderModule>(),
        RoutedEntry<DestroyShaderModuleName, PFN_vkDestroyShaderModule>(),
        RoutedEntry<CreatePipelineCacheName, PFN_vkCreatePipelineCache>(),
        RoutedEntry<DestroyPipelineCacheName, PFN_vkDestroyPipelineCache>(),
        RoutedEntry<GetPipelineCacheDataName, PFN_vkGetPipelineCacheData>(),
        RoutedEntry<MergePipelineCachesName, PFN_vkMergePipelineCaches>(),
        RoutedEntry<CreateRenderPassName, PFN_vkCreateRenderPass>(),
        RoutedEntry<DestroyRenderPassName, PFN_vkDestroyRenderPass>(),
        RoutedEntry<CreateFramebufferName, PFN_vkCreateFramebuffer>(),
        RoutedEntry<DestroyFramebufferName, PFN_vkDestroyFramebuffer>(),
    };
    const auto found = natives.find(name);
    if (found == natives.end()) throw std::logic_error(std::string("Metal backend: no native device function ") + name);
    return found->second;
}

MTLPixelFormat PixelFormatOf(VkFormat format) {
    const auto* found = FindFormat(format);
    return found == nullptr ? MTLPixelFormatInvalid : found->pixel;
}

PFN_vkGetInstanceProcAddr VulkanOnMetalInstanceProcAddr() {
    return &GetInstanceProcAddr;
}

std::vector<std::string> VulkanOnMetalImplementedEntryPoints() {
    return Functions().implemented;
}

const TestHooks* ActiveTestHooks() {
    static const TestHooks* const hooks = [] {
        const auto find = reinterpret_cast<FindTestHooks>(dlsym(RTLD_DEFAULT, TestHooksSymbol));
        return find != nullptr ? find() : nullptr;
    }();
    return hooks;
}

}
