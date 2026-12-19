#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALVULKANOBJECTS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALVULKANOBJECTS_HPP

#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkanShaders.hpp"

#import <Metal/Metal.h>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace AgcDriver::Metal {

constexpr std::uint32_t QueueFamily = 0;
constexpr VkDeviceSize ResourceAlignment = 256;

using Register = std::function<void(std::string_view, PFN_vkVoidFunction)>;

struct PhysicalDevice {
    id<MTLDevice> device = nil;
    VkPhysicalDeviceProperties properties{};
    VkPhysicalDeviceFeatures features{};
    VkPhysicalDeviceMemoryProperties memory{};
};

struct Queue;

struct Device {
    PhysicalDevice* physical = nullptr;
    id<MTLDevice> metal = nil;
    id<MTLCommandQueue> commands = nil;
    id<MTLResidencySet> residency = nil;
    std::unique_ptr<Queue> queue;
    std::mutex residencyMutex;
    std::mutex libraryMutex;
    std::unordered_map<std::string, id<MTLLibrary>> libraries;
    id<MTLFence> order = nil;
    bool residencyDirty = false;
    void MakeResident(id<MTLAllocation> allocation);
    void Evict(id<MTLAllocation> allocation);
    void CommitResidency();
};

struct Queue {
    Device* device = nullptr;
    std::mutex mutex;
    id<MTLCommandBuffer> last = nil;
};

struct DeviceMemory {
    id<MTLHeap> heap = nil;
    id<MTLBuffer> buffer = nil;
    VkDeviceSize size = 0;
    std::uint32_t type = 0;
    std::uint64_t address = 0;
    std::byte* contents = nullptr;
};

struct Buffer {
    VkDeviceSize size = 0;
    VkBufferUsageFlags usage = 0;
    DeviceMemory* memory = nullptr;
    VkDeviceSize offset = 0;
};

struct Image {
    MTLTextureDescriptor* descriptor = nil;
    id<MTLTexture> texture = nil;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent3D extent{};
    std::uint32_t levels = 1;
    std::uint32_t layers = 1;
    VkImageType type = VK_IMAGE_TYPE_2D;
    VkImageTiling tiling = VK_IMAGE_TILING_OPTIMAL;
    DeviceMemory* memory = nullptr;
    VkDeviceSize offset = 0;
};

struct ImageView {
    id<MTLTexture> texture = nil;
    Image* image = nullptr;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageSubresourceRange range{};
};

struct Sampler {
    id<MTLSamplerState> state = nil;
};

struct Fence {
    std::mutex mutex;
    std::condition_variable changed;
    bool signaled = false;
    std::uint64_t pending = 0;
};

struct Semaphore {
    id<MTLSharedEvent> event = nil;
    bool timeline = false;
    std::uint64_t binaryValue = 0;
};

struct ShaderModule {
    std::vector<std::uint32_t> words;
};

struct SetLayout {
    std::vector<ShaderBinding> bindings;
    std::uint32_t slots = 0;
    bool push = false;
    bool variable = false;
    const ShaderBinding* Find(std::uint32_t binding) const;
};

struct SetLayoutHandle {
    std::shared_ptr<const SetLayout> layout;
};

struct PipelineLayout {
    std::vector<SetLayout> sets;
    std::uint32_t pushBytes = 0;
};

struct Pipeline {
    VkPipelineBindPoint bindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;
    id<MTLComputePipelineState> compute = nil;
    MTLSize workgroup{1, 1, 1};
};

struct DescriptorSet;

struct DescriptorPool {
    id<MTLBuffer> storage = nil;
    std::byte* contents = nullptr;
    NSUInteger capacity = 0;
    NSUInteger used = 0;
    bool freeable = false;
    std::multimap<NSUInteger, NSUInteger> released;
    std::unordered_set<DescriptorSet*> sets;
};

struct DescriptorSet {
    DescriptorPool* pool = nullptr;
    std::shared_ptr<const SetLayout> layout;
    NSUInteger offset = 0;
    NSUInteger bytes = 0;
    std::uint64_t* slots = nullptr;
};

struct CommandBuffer;

struct CommandPool {
    std::unordered_set<CommandBuffer*> buffers;
};

template <typename Object, typename Handle>
Object* As(Handle handle) {
    return reinterpret_cast<Object*>(handle);
}

template <typename Handle, typename Object>
Handle To(Object* object) {
    return reinterpret_cast<Handle>(object);
}

template <typename Struct>
const Struct* FindIn(const void* chain, VkStructureType type) {
    for (auto* item = static_cast<const VkBaseInStructure*>(chain); item != nullptr; item = item->pNext) {
        if (item->sType == type) return reinterpret_cast<const Struct*>(item);
    }
    return nullptr;
}

template <typename Struct>
Struct* FindOut(void* chain, VkStructureType type) {
    for (auto* item = static_cast<VkBaseOutStructure*>(chain); item != nullptr; item = item->pNext) {
        if (item->sType == type) return reinterpret_cast<Struct*>(item);
    }
    return nullptr;
}

MTLPixelFormat PixelFormatOf(VkFormat format);
void RegisterImageFunctions(const Register& use);
std::uint64_t TextureDescriptor(VkImageView view);
std::uint64_t SamplerDescriptor(VkSampler sampler);
void SignalFence(Fence* fence);
void RegisterMemoryFunctions(const Register& use);
void RegisterSubmitFunctions(const Register& use);
void RegisterPipelineFunctions(const Register& use);
void RegisterCommandFunctions(const Register& use);
id<MTLLibrary> CompileLibrary(Device& device, const std::string& source);
void WriteDescriptors(const SetLayout& layout, std::uint64_t* slots, const VkWriteDescriptorSet& write);

}

#endif
