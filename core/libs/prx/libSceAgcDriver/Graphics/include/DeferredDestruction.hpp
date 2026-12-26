#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_DEFERREDDESTRUCTION_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_DEFERREDDESTRUCTION_HPP

#include "prx/libSceAgcDriver/Execution/include/MetalSubmit.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include <chrono>
#include <cstddef>
#include <span>

namespace AgcDriver::Graphics {

PFN_vkGetDeviceProcAddr DeferDestructionToIdle(VkDevice device, PFN_vkGetDeviceProcAddr resolver);
PFN_vkGetDeviceProcAddr TrackSubmissionsForDeferredDestruction();
void DestroyDeferredAtIdle(const Context& context, std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
void DestroyDeferredObjects(VkDevice device) noexcept;
bool IsDeferredMemoryFree(PFN_vkFreeMemory freeMemory);
bool DeferBufferDestruction(VkDevice device, VkBuffer buffer);
bool DeferMemoryFree(VkDevice device, VkDeviceMemory memory);
bool DeferImageDestruction(VkDevice device, VkImage image);
bool DeferImageViewDestruction(VkDevice device, VkImageView view);
bool DeferSamplerDestruction(VkDevice device, VkSampler sampler);
PFN_vkFreeMemory DeferringNativeFreeMemory();
PFN_vkQueueSubmit TrackedNativeQueueSubmit();
Metal::QueueSerial SubmitTracked(VkQueue queue, std::span<const VkCommandBuffer> lists);
void ForgetSubmittedFence(VkFence fence);
void ForgetQueue(VkQueue queue) noexcept;
std::size_t DeferredObjects(VkDevice device);

}

#endif
