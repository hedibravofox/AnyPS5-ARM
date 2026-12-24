#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_SYNCOBJECTS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_SYNCOBJECTS_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include "prx/libSceAgcDriver/Graphics/include/DeferredDestruction.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalSync.hpp"
#include <cstddef>
#include <cstdint>
#include <span>

namespace AgcDriver::Graphics {

inline constexpr std::uint64_t WaitForever = ~std::uint64_t{0};

inline VkResult CreateFence(const Context& context, bool signaled, VkFence& fence) {
    return Metal::CreateFence(context.device, signaled, fence);
}

inline void DestroyFence(const Context& context, VkFence fence) {
    if (fence == VK_NULL_HANDLE) return;
    ForgetSubmittedFence(fence);
    Metal::DestroyFence(context.device, fence);
}

struct FenceDestroyer {
    VkDevice device = VK_NULL_HANDLE;
    void operator()(VkFence fence) const {
        if (fence == VK_NULL_HANDLE) return;
        ForgetSubmittedFence(fence);
        Metal::DestroyFence(device, fence);
    }
};

inline FenceDestroyer DestroyerOf(const Context& context) {
    return {context.device};
}

inline VkResult ResetFences(const Context& context, std::span<const VkFence> fences) {
    return Metal::ResetFences(context.device, fences);
}

inline VkResult ResetFence(const Context& context, VkFence fence) {
    return ResetFences(context, std::span(&fence, 1));
}

inline VkResult FenceStatus(const Context& context, VkFence fence) {
    return Metal::FenceStatus(context.device, fence);
}

inline VkResult WaitForFences(const Context& context, std::span<const VkFence> fences, bool all, std::uint64_t timeout = WaitForever) {
    return Metal::WaitForFences(context.device, fences, all, timeout);
}

inline VkResult WaitForFence(const Context& context, VkFence fence, std::uint64_t timeout = WaitForever) {
    return WaitForFences(context, std::span(&fence, 1), true, timeout);
}

inline VkResult CreateSemaphore(const Context& context, bool timeline, std::uint64_t initial, VkSemaphore& semaphore) {
    return Metal::CreateSemaphore(context.device, timeline, initial, semaphore);
}

inline void DestroySemaphore(const Context& context, VkSemaphore semaphore) {
    if (semaphore == VK_NULL_HANDLE) return;
    Metal::DestroySemaphore(context.device, semaphore);
}

inline VkResult SemaphoreValue(const Context& context, VkSemaphore semaphore, std::uint64_t& value) {
    return Metal::SemaphoreValue(context.device, semaphore, value);
}

inline VkResult WaitSemaphores(const Context& context, std::span<const VkSemaphore> semaphores, std::span<const std::uint64_t> values, bool any, std::uint64_t timeout) {
    return Metal::WaitSemaphores(context.device, semaphores, values, any, timeout);
}

inline VkResult WaitSemaphore(const Context& context, VkSemaphore semaphore, std::uint64_t value, std::uint64_t timeout) {
    return WaitSemaphores(context, std::span(&semaphore, 1), std::span(&value, 1), false, timeout);
}

inline VkResult WatchSemaphore(const Context& context, VkSemaphore semaphore, std::uint64_t value, std::uint64_t timeout, std::uint64_t& reached) {
#ifdef __APPLE__
    return Metal::WatchSemaphore(context.device, semaphore, value, timeout, reached);
#else
    const auto waited = WaitSemaphore(context, semaphore, value, timeout);
    if (waited != VK_SUCCESS) return waited;
    if (SemaphoreValue(context, semaphore, reached) != VK_SUCCESS) reached = value;
    return VK_SUCCESS;
#endif
}

struct SemaphoreWaiter {
    VkDevice device = VK_NULL_HANDLE;
    VkResult operator()(VkSemaphore semaphore, std::uint64_t value, std::uint64_t timeout) const {
        return Metal::WaitSemaphores(device, std::span(&semaphore, 1), std::span(&value, 1), false, timeout);
    }
};

inline SemaphoreWaiter WaiterOf(const Context& context) {
    return {context.device};
}

inline VkResult CreateQueryPool(const Context& context, VkQueryType type, std::uint32_t count, VkQueryPool& pool) {
    return Metal::CreateQueryPool(context.device, type, count, pool);
}

inline void DestroyQueryPool(const Context& context, VkQueryPool pool) {
    if (pool == VK_NULL_HANDLE) return;
    Metal::DestroyQueryPool(context.device, pool);
}

inline VkResult QueryPoolResults(const Context& context, VkQueryPool pool, std::uint32_t first, std::uint32_t count, std::span<std::byte> data, std::uint64_t stride, VkQueryResultFlags flags) {
    return Metal::QueryPoolResults(context.device, pool, first, count, data, stride, flags);
}

inline void ResetQueryPool(const Context& context, VkCommandBuffer commands, VkQueryPool pool, std::uint32_t first, std::uint32_t count) {
    static_cast<void>(context);
    Metal::ResetQueryPool(commands, pool, first, count);
}

inline void BeginQuery(const Context& context, VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query, bool precise) {
    static_cast<void>(context);
    Metal::BeginQuery(commands, pool, query, precise);
}

inline void EndQuery(const Context& context, VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query) {
    static_cast<void>(context);
    Metal::EndQuery(commands, pool, query);
}

inline void WriteTimestamp(const Context& context, VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query) {
    static_cast<void>(context);
    Metal::WriteTimestamp(commands, pool, query);
}

inline void CopyQueryPoolResults(const Context& context, VkCommandBuffer commands, VkQueryPool pool, std::uint32_t first, std::uint32_t count, VkBuffer destination, VkDeviceSize offset, VkDeviceSize stride, VkQueryResultFlags flags) {
    static_cast<void>(context);
    Metal::CopyQueryPoolResults(commands, pool, first, count, destination, offset, stride, flags);
}

}

#endif
