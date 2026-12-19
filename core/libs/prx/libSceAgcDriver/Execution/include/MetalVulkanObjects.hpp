#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALVULKANOBJECTS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALVULKANOBJECTS_HPP

#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"

#import <Metal/Metal.h>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string_view>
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

void SignalFence(Fence* fence);
void RegisterMemoryFunctions(const Register& use);
void RegisterSubmitFunctions(const Register& use);

}

#endif
