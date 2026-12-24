#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALSYNC_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALSYNC_HPP

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <cstddef>
#include <cstdint>
#include <span>

namespace AgcDriver::Metal {

inline constexpr std::uint64_t WaitForever = ~std::uint64_t{0};

VkResult CreateFence(VkDevice device, bool signaled, VkFence& fence);
void DestroyFence(VkDevice device, VkFence fence);
VkResult ResetFences(VkDevice device, std::span<const VkFence> fences);
VkResult FenceStatus(VkDevice device, VkFence fence);
VkResult WaitForFences(VkDevice device, std::span<const VkFence> fences, bool all, std::uint64_t timeout);

VkResult CreateSemaphore(VkDevice device, bool timeline, std::uint64_t initial, VkSemaphore& semaphore);
void DestroySemaphore(VkDevice device, VkSemaphore semaphore);
VkResult SemaphoreValue(VkDevice device, VkSemaphore semaphore, std::uint64_t& value);
VkResult SignalSemaphore(VkDevice device, VkSemaphore semaphore, std::uint64_t value);
VkResult WaitSemaphores(VkDevice device, std::span<const VkSemaphore> semaphores, std::span<const std::uint64_t> values, bool any, std::uint64_t timeout);
VkResult WatchSemaphore(VkDevice device, VkSemaphore semaphore, std::uint64_t value, std::uint64_t timeout, std::uint64_t& reached);

VkResult CreateQueryPool(VkDevice device, VkQueryType type, std::uint32_t count, VkQueryPool& pool);
void DestroyQueryPool(VkDevice device, VkQueryPool pool);
VkResult QueryPoolResults(VkDevice device, VkQueryPool pool, std::uint32_t first, std::uint32_t count, std::span<std::byte> data, std::uint64_t stride, VkQueryResultFlags flags);
void ResetQueryPool(VkCommandBuffer commands, VkQueryPool pool, std::uint32_t first, std::uint32_t count);
void BeginQuery(VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query, bool precise);
void EndQuery(VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query);
void WriteTimestamp(VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query);
void CopyQueryPoolResults(VkCommandBuffer commands, VkQueryPool pool, std::uint32_t first, std::uint32_t count, VkBuffer destination, std::uint64_t offset, std::uint64_t stride, VkQueryResultFlags flags);

}

#endif
