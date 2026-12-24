#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_SYNCOBJECTS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_SYNCOBJECTS_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include "prx/libSceAgcDriver/Graphics/include/DeferredDestruction.hpp"
#ifdef __APPLE__
#include "prx/libSceAgcDriver/Execution/include/MetalSync.hpp"
#endif
#include <cstddef>
#include <cstdint>
#include <span>

namespace AgcDriver::Graphics {

inline constexpr std::uint64_t WaitForever = ~std::uint64_t{0};

inline VkResult CreateFence(const Context& context, bool signaled, VkFence& fence) {
#ifdef __APPLE__
    return Metal::CreateFence(context.device, signaled, fence);
#else
    const VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, signaled ? static_cast<VkFenceCreateFlags>(VK_FENCE_CREATE_SIGNALED_BIT) : 0u};
    return context.Function<PFN_vkCreateFence>("vkCreateFence")(context.device, &info, nullptr, &fence);
#endif
}

inline void DestroyFence(const Context& context, VkFence fence) {
    if (fence == VK_NULL_HANDLE) return;
#ifdef __APPLE__
    ForgetSubmittedFence(fence);
    Metal::DestroyFence(context.device, fence);
#else
    context.Function<PFN_vkDestroyFence>("vkDestroyFence")(context.device, fence, nullptr);
#endif
}

struct FenceDestroyer {
    VkDevice device = VK_NULL_HANDLE;
#ifndef __APPLE__
    PFN_vkDestroyFence destroy = nullptr;
#endif
    void operator()(VkFence fence) const {
        if (fence == VK_NULL_HANDLE) return;
#ifdef __APPLE__
        ForgetSubmittedFence(fence);
        Metal::DestroyFence(device, fence);
#else
        destroy(device, fence, nullptr);
#endif
    }
};

inline FenceDestroyer DestroyerOf(const Context& context) {
#ifdef __APPLE__
    return {context.device};
#else
    return {context.device, context.Function<PFN_vkDestroyFence>("vkDestroyFence")};
#endif
}

inline VkResult ResetFences(const Context& context, std::span<const VkFence> fences) {
#ifdef __APPLE__
    return Metal::ResetFences(context.device, fences);
#else
    return context.Function<PFN_vkResetFences>("vkResetFences")(context.device, static_cast<std::uint32_t>(fences.size()), fences.data());
#endif
}

inline VkResult ResetFence(const Context& context, VkFence fence) {
    return ResetFences(context, std::span(&fence, 1));
}

inline VkResult FenceStatus(const Context& context, VkFence fence) {
#ifdef __APPLE__
    return Metal::FenceStatus(context.device, fence);
#else
    return context.Function<PFN_vkGetFenceStatus>("vkGetFenceStatus")(context.device, fence);
#endif
}

inline VkResult WaitForFences(const Context& context, std::span<const VkFence> fences, bool all, std::uint64_t timeout = WaitForever) {
#ifdef __APPLE__
    return Metal::WaitForFences(context.device, fences, all, timeout);
#else
    return context.Function<PFN_vkWaitForFences>("vkWaitForFences")(context.device, static_cast<std::uint32_t>(fences.size()), fences.data(), all ? VK_TRUE : VK_FALSE, timeout);
#endif
}

inline VkResult WaitForFence(const Context& context, VkFence fence, std::uint64_t timeout = WaitForever) {
    return WaitForFences(context, std::span(&fence, 1), true, timeout);
}

inline VkResult CreateSemaphore(const Context& context, bool timeline, std::uint64_t initial, VkSemaphore& semaphore) {
#ifdef __APPLE__
    return Metal::CreateSemaphore(context.device, timeline, initial, semaphore);
#else
    const VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, nullptr, timeline ? VK_SEMAPHORE_TYPE_TIMELINE : VK_SEMAPHORE_TYPE_BINARY, initial};
    const VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type, 0};
    return context.Function<PFN_vkCreateSemaphore>("vkCreateSemaphore")(context.device, &info, nullptr, &semaphore);
#endif
}

inline void DestroySemaphore(const Context& context, VkSemaphore semaphore) {
    if (semaphore == VK_NULL_HANDLE) return;
#ifdef __APPLE__
    Metal::DestroySemaphore(context.device, semaphore);
#else
    context.Function<PFN_vkDestroySemaphore>("vkDestroySemaphore")(context.device, semaphore, nullptr);
#endif
}

inline VkResult SemaphoreValue(const Context& context, VkSemaphore semaphore, std::uint64_t& value) {
#ifdef __APPLE__
    return Metal::SemaphoreValue(context.device, semaphore, value);
#else
    return context.Function<PFN_vkGetSemaphoreCounterValueKHR>("vkGetSemaphoreCounterValueKHR")(context.device, semaphore, &value);
#endif
}

inline VkResult WaitSemaphores(const Context& context, std::span<const VkSemaphore> semaphores, std::span<const std::uint64_t> values, bool any, std::uint64_t timeout) {
#ifdef __APPLE__
    return Metal::WaitSemaphores(context.device, semaphores, values, any, timeout);
#else
    const VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, nullptr, any ? static_cast<VkSemaphoreWaitFlags>(VK_SEMAPHORE_WAIT_ANY_BIT) : 0u, static_cast<std::uint32_t>(semaphores.size()), semaphores.data(), values.data()};
    return context.Function<PFN_vkWaitSemaphoresKHR>("vkWaitSemaphoresKHR")(context.device, &info, timeout);
#endif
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
#ifndef __APPLE__
    PFN_vkWaitSemaphoresKHR wait = nullptr;
#endif
    VkResult operator()(VkSemaphore semaphore, std::uint64_t value, std::uint64_t timeout) const {
#ifdef __APPLE__
        return Metal::WaitSemaphores(device, std::span(&semaphore, 1), std::span(&value, 1), false, timeout);
#else
        const VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, nullptr, 0u, 1u, &semaphore, &value};
        return wait(device, &info, timeout);
#endif
    }
};

inline SemaphoreWaiter WaiterOf(const Context& context) {
#ifdef __APPLE__
    return {context.device};
#else
    return {context.device, context.Function<PFN_vkWaitSemaphoresKHR>("vkWaitSemaphoresKHR")};
#endif
}

inline VkResult CreateQueryPool(const Context& context, VkQueryType type, std::uint32_t count, VkQueryPool& pool) {
#ifdef __APPLE__
    return Metal::CreateQueryPool(context.device, type, count, pool);
#else
    VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = type;
    info.queryCount = count;
    return context.Function<PFN_vkCreateQueryPool>("vkCreateQueryPool")(context.device, &info, nullptr, &pool);
#endif
}

inline void DestroyQueryPool(const Context& context, VkQueryPool pool) {
    if (pool == VK_NULL_HANDLE) return;
#ifdef __APPLE__
    Metal::DestroyQueryPool(context.device, pool);
#else
    context.Function<PFN_vkDestroyQueryPool>("vkDestroyQueryPool")(context.device, pool, nullptr);
#endif
}

inline VkResult QueryPoolResults(const Context& context, VkQueryPool pool, std::uint32_t first, std::uint32_t count, std::span<std::byte> data, std::uint64_t stride, VkQueryResultFlags flags) {
#ifdef __APPLE__
    return Metal::QueryPoolResults(context.device, pool, first, count, data, stride, flags);
#else
    return context.Function<PFN_vkGetQueryPoolResults>("vkGetQueryPoolResults")(context.device, pool, first, count, data.size(), data.data(), stride, flags);
#endif
}

inline void ResetQueryPool(const Context& context, VkCommandBuffer commands, VkQueryPool pool, std::uint32_t first, std::uint32_t count) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::ResetQueryPool(commands, pool, first, count);
#else
    context.Function<PFN_vkCmdResetQueryPool>("vkCmdResetQueryPool")(commands, pool, first, count);
#endif
}

inline void BeginQuery(const Context& context, VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query, bool precise) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::BeginQuery(commands, pool, query, precise);
#else
    context.Function<PFN_vkCmdBeginQuery>("vkCmdBeginQuery")(commands, pool, query, precise ? static_cast<VkQueryControlFlags>(VK_QUERY_CONTROL_PRECISE_BIT) : 0u);
#endif
}

inline void EndQuery(const Context& context, VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::EndQuery(commands, pool, query);
#else
    context.Function<PFN_vkCmdEndQuery>("vkCmdEndQuery")(commands, pool, query);
#endif
}

inline void WriteTimestamp(const Context& context, VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::WriteTimestamp(commands, pool, query);
#else
    context.Function<PFN_vkCmdWriteTimestamp>("vkCmdWriteTimestamp")(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, query);
#endif
}

inline void CopyQueryPoolResults(const Context& context, VkCommandBuffer commands, VkQueryPool pool, std::uint32_t first, std::uint32_t count, VkBuffer destination, VkDeviceSize offset, VkDeviceSize stride, VkQueryResultFlags flags) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::CopyQueryPoolResults(commands, pool, first, count, destination, offset, stride, flags);
#else
    context.Function<PFN_vkCmdCopyQueryPoolResults>("vkCmdCopyQueryPoolResults")(commands, pool, first, count, destination, offset, stride, flags);
#endif
}

}

#endif
