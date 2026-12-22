#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_BUFFERHANDLES_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_BUFFERHANDLES_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include "prx/libSceAgcDriver/Graphics/include/DeferredDestruction.hpp"
#include "prx/libSceAgcDriver/Graphics/include/MemoryAccounting.hpp"
#ifdef __APPLE__
#include "prx/libSceAgcDriver/Execution/include/MetalBuffers.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalTestHooks.hpp"
#endif

namespace AgcDriver::Graphics {

#ifdef __APPLE__
inline bool TestHookDestroysBuffer(VkDevice device, VkBuffer buffer) {
    const auto* hooks = Metal::ActiveTestHooks();
    return hooks != nullptr && buffer != VK_NULL_HANDLE && hooks->destroyBuffer != nullptr && hooks->destroyBuffer(device, buffer);
}

inline bool TestHookFreesMemory(VkDevice device, VkDeviceMemory memory) {
    const auto* hooks = Metal::ActiveTestHooks();
    return hooks != nullptr && memory != VK_NULL_HANDLE && hooks->freeMemory != nullptr && hooks->freeMemory(device, memory);
}
#endif

inline void DestroyBuffer(const Context& context, VkBuffer buffer) {
#ifdef __APPLE__
    if (TestHookDestroysBuffer(context.device, buffer) || DeferBufferDestruction(context.device, buffer)) return;
    Metal::DestroyBuffer(context.device, buffer);
#else
    context.Resolved(&DeviceFunctions::destroyBuffer, "vkDestroyBuffer")(context.device, buffer, nullptr);
#endif
}

inline void ReleaseBuffer(VkDevice device, PFN_vkDestroyBuffer destroyBuffer, VkBuffer buffer) {
#ifdef __APPLE__
    static_cast<void>(destroyBuffer);
    if (TestHookDestroysBuffer(device, buffer) || DeferBufferDestruction(device, buffer)) return;
    Metal::DestroyBuffer(device, buffer);
#else
    destroyBuffer(device, buffer, nullptr);
#endif
}

inline void ReleaseMemory(VkDevice device, PFN_vkFreeMemory freeMemory, VkDeviceMemory memory) {
#ifdef __APPLE__
    static_cast<void>(freeMemory);
    if (TestHookFreesMemory(device, memory)) {
        MemoryAccounting::Forget(device, memory);
        return;
    }
    if (DeferMemoryFree(device, memory)) return;
    MemoryAccounting::Forget(device, memory);
    Metal::FreeMemory(device, memory);
#else
    MemoryAccounting::Free(freeMemory, device, memory);
#endif
}

inline void ReleaseMemory(const Context& context, VkDeviceMemory memory) {
#ifdef __APPLE__
    ReleaseMemory(context.device, nullptr, memory);
#else
    MemoryAccounting::Free(context, memory);
#endif
}

#ifdef __APPLE__
inline VkMemoryRequirements MetalBufferRequirements(const Context& context, VkDeviceSize bytes) {
    return {(bytes + Metal::BufferAlignment - 1) / Metal::BufferAlignment * Metal::BufferAlignment, Metal::BufferAlignment, (1u << context.memory.memoryTypeCount) - 1u};
}

inline VkResult AllocateBuffer(const Context& context, const VkMemoryAllocateInfo& allocation, VkDeviceSize bufferBytes, VkBufferUsageFlags usage, const char* category, VkBuffer* buffer, VkDeviceMemory* memory, void** contents = nullptr) {
    Metal::MadeBuffer made;
    const auto result = Metal::MakeBuffer(context.device, allocation.allocationSize, bufferBytes, usage, allocation.memoryTypeIndex, made);
    if (result != VK_SUCCESS) return result;
    MemoryAccounting::Record(context.device, made.memory, allocation, context.memory, category);
    *buffer = made.buffer;
    *memory = made.memory;
    if (contents != nullptr) *contents = made.contents;
    return VK_SUCCESS;
}
#endif

}

#endif
