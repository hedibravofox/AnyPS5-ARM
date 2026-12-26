#pragma once

#include "prx/libSceAgcDriver/Execution/include/MetalBuffers.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalCompute.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalImages.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalRender.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalSubmit.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalSync.hpp"
#include <utility>

namespace AgcDriver::Metal {

struct TestHooks {
    bool (*hideDevices)() = nullptr;
    PFN_vkVoidFunction (*deviceFunction)(VkDevice device, const char* name) = nullptr;
    PFN_vkVoidFunction (*commandFunction)(VkCommandBuffer commands, const char* name) = nullptr;
    PFN_vkVoidFunction (*queueFunction)(VkQueue queue, const char* name) = nullptr;
    bool (*makeBuffer)(VkDevice device, std::uint64_t memoryBytes, std::uint64_t bufferBytes, VkBufferUsageFlags usage, std::uint32_t memoryType, MadeBuffer& made, VkResult& result) = nullptr;
    bool (*importHostBuffer)(VkDevice device, void* host, std::uint64_t bytes, VkBufferUsageFlags usage, std::uint32_t memoryType, MadeBuffer& made, VkResult& result) = nullptr;
    bool (*bindBuffer)(VkDevice device, VkDeviceMemory memory, std::uint64_t offset, std::uint64_t bufferBytes, VkBufferUsageFlags usage, VkBuffer& buffer, VkResult& result) = nullptr;
    bool (*bufferAddress)(VkDevice device, VkBuffer buffer, VkDeviceAddress& address) = nullptr;
    bool (*destroyBuffer)(VkDevice device, VkBuffer buffer) = nullptr;
    bool (*freeMemory)(VkDevice device, VkDeviceMemory memory) = nullptr;
    bool (*makeImage)(VkDevice device, const VkImageCreateInfo& info, VkImage& image, VkResult& result) = nullptr;
    bool (*imageRequirements)(VkDevice device, VkImage image, VkMemoryRequirements& requirements) = nullptr;
    bool (*bindImage)(VkDevice device, VkImage image, VkDeviceMemory memory, std::uint64_t offset, VkResult& result) = nullptr;
    bool (*makeImageView)(VkDevice device, const VkImageViewCreateInfo& info, VkImageView& view, VkResult& result) = nullptr;
    bool (*makeSampler)(VkDevice device, const VkSamplerCreateInfo& info, VkSampler& sampler, VkResult& result) = nullptr;
    bool (*destroyImage)(VkDevice device, VkImage image) = nullptr;
    bool (*destroyImageView)(VkDevice device, VkImageView view) = nullptr;
    bool (*destroySampler)(VkDevice device, VkSampler sampler) = nullptr;
    bool (*memoryBarrier)(VkCommandBuffer commands, VkPipelineStageFlags sourceStages, VkPipelineStageFlags destinationStages, VkAccessFlags sourceAccess, VkAccessFlags destinationAccess) = nullptr;
    bool (*copyBuffer)(VkCommandBuffer commands, VkBuffer source, VkBuffer destination, std::span<const VkBufferCopy> copies) = nullptr;
    bool (*fillBuffer)(VkCommandBuffer commands, VkBuffer destination, std::uint64_t offset, std::uint64_t bytes, std::uint32_t word) = nullptr;
    bool (*pipelineBarrier)(VkCommandBuffer commands, VkPipelineStageFlags sourceStages, VkPipelineStageFlags destinationStages, std::span<const VkMemoryBarrier> memory, std::span<const VkBufferMemoryBarrier> buffers, std::span<const VkImageMemoryBarrier> images) = nullptr;
    bool (*copyBufferToImage)(VkCommandBuffer commands, VkBuffer source, VkImage destination, std::span<const VkBufferImageCopy> regions) = nullptr;
    bool (*copyImageToBuffer)(VkCommandBuffer commands, VkImage source, VkBuffer destination, std::span<const VkBufferImageCopy> regions) = nullptr;
    bool (*copyImage)(VkCommandBuffer commands, VkImage source, VkImage destination, std::span<const VkImageCopy> regions) = nullptr;
    bool (*blitImage)(VkCommandBuffer commands, VkImage source, VkImage destination, std::span<const VkImageBlit> regions, VkFilter filter) = nullptr;
    bool (*resolveImage)(VkCommandBuffer commands, VkImage source, VkImage destination, std::span<const VkImageResolve> regions) = nullptr;
    bool (*clearColorImage)(VkCommandBuffer commands, VkImage image, const VkClearColorValue& color, std::span<const VkImageSubresourceRange> ranges) = nullptr;
    bool (*clearDepthStencilImage)(VkCommandBuffer commands, VkImage image, const VkClearDepthStencilValue& value, std::span<const VkImageSubresourceRange> ranges) = nullptr;
    bool (*updateBuffer)(VkCommandBuffer commands, VkBuffer destination, std::uint64_t offset, std::span<const std::byte> bytes) = nullptr;
    bool (*bindPipeline)(VkCommandBuffer commands, VkPipelineBindPoint point, VkPipeline pipeline) = nullptr;
    bool (*bindDescriptorSets)(VkCommandBuffer commands, VkPipelineBindPoint point, std::uint32_t first, std::span<const VkDescriptorSet> sets) = nullptr;
    bool (*pushDescriptorSet)(VkCommandBuffer commands, VkPipelineBindPoint point, VkPipelineLayout layout, std::uint32_t set, std::span<const VkWriteDescriptorSet> writes) = nullptr;
    bool (*pushConstants)(VkCommandBuffer commands, std::uint32_t offset, std::span<const std::byte> bytes) = nullptr;
    bool (*dispatch)(VkCommandBuffer commands, std::uint32_t baseX, std::uint32_t baseY, std::uint32_t baseZ, std::uint32_t x, std::uint32_t y, std::uint32_t z) = nullptr;
    bool (*dispatchIndirect)(VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset) = nullptr;
    bool (*beginPass)(VkCommandBuffer commands, const PassTargets& targets) = nullptr;
    bool (*endRenderPass)(VkCommandBuffer commands) = nullptr;
    bool (*bindVertexBuffers)(VkCommandBuffer commands, std::uint32_t first, std::span<const VkBuffer> buffers, std::span<const VkDeviceSize> offsets) = nullptr;
    bool (*bindIndexBuffer)(VkCommandBuffer commands, VkBuffer indices, std::uint64_t offset, VkIndexType type) = nullptr;
    bool (*draw)(VkCommandBuffer commands, std::uint32_t vertices, std::uint32_t instances, std::uint32_t firstVertex, std::uint32_t firstInstance) = nullptr;
    bool (*drawIndexed)(VkCommandBuffer commands, std::uint32_t indices, std::uint32_t instances, std::uint32_t firstIndex, std::int32_t vertexOffset, std::uint32_t firstInstance) = nullptr;
    bool (*drawIndirect)(VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, std::uint32_t count, std::uint32_t stride) = nullptr;
    bool (*drawIndexedIndirect)(VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, std::uint32_t count, std::uint32_t stride) = nullptr;
    bool (*setViewports)(VkCommandBuffer commands, std::uint32_t first, std::span<const VkViewport> viewports) = nullptr;
    bool (*setScissors)(VkCommandBuffer commands, std::uint32_t first, std::span<const VkRect2D> scissors) = nullptr;
    bool (*setStencilReference)(VkCommandBuffer commands, VkStencilFaceFlags faces, std::uint32_t reference) = nullptr;
    bool (*setStencilCompareMask)(VkCommandBuffer commands, VkStencilFaceFlags faces, std::uint32_t mask) = nullptr;
    bool (*setStencilWriteMask)(VkCommandBuffer commands, VkStencilFaceFlags faces, std::uint32_t mask) = nullptr;
    bool (*setDepthBias)(VkCommandBuffer commands, float constant, float clamp, float slope) = nullptr;
    bool (*setDepthBounds)(VkCommandBuffer commands, float minimum, float maximum) = nullptr;
    bool (*clearAttachments)(VkCommandBuffer commands, std::span<const VkClearAttachment> attachments, std::span<const VkClearRect> rects) = nullptr;
    bool (*drawMeshTasks)(VkCommandBuffer commands, std::uint32_t x, std::uint32_t y, std::uint32_t z) = nullptr;
    bool (*drawMeshTasksIndirect)(VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, std::uint32_t count, std::uint32_t stride) = nullptr;
    bool (*drawIndirectCount)(VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, VkBuffer counts, std::uint64_t countOffset, std::uint32_t maximum, std::uint32_t stride) = nullptr;
    bool (*drawIndexedIndirectCount)(VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, VkBuffer counts, std::uint64_t countOffset, std::uint32_t maximum, std::uint32_t stride) = nullptr;
    bool (*setCullMode)(VkCommandBuffer commands, VkCullModeFlags mode) = nullptr;
    bool (*setFrontFace)(VkCommandBuffer commands, VkFrontFace face) = nullptr;
    bool (*setDepthTestEnable)(VkCommandBuffer commands, VkBool32 enable) = nullptr;
    bool (*setDepthBiasEnable)(VkCommandBuffer commands, VkBool32 enable) = nullptr;
    bool (*setDepthWriteEnable)(VkCommandBuffer commands, VkBool32 enable) = nullptr;
    bool (*setDepthCompareOp)(VkCommandBuffer commands, VkCompareOp compare) = nullptr;
    bool (*setDepthBoundsTestEnable)(VkCommandBuffer commands, VkBool32 enable) = nullptr;
    bool (*setStencilTestEnable)(VkCommandBuffer commands, VkBool32 enable) = nullptr;
    bool (*setStencilOp)(VkCommandBuffer commands, VkStencilFaceFlags faces, VkStencilOp failOp, VkStencilOp passOp, VkStencilOp depthFailOp, VkCompareOp compareOp) = nullptr;
    bool (*createFence)(VkDevice device, bool signaled, VkFence& fence, VkResult& result) = nullptr;
    bool (*destroyFence)(VkDevice device, VkFence fence) = nullptr;
    bool (*resetFences)(VkDevice device, std::span<const VkFence> fences, VkResult& result) = nullptr;
    bool (*fenceStatus)(VkDevice device, VkFence fence, VkResult& result) = nullptr;
    bool (*waitForFences)(VkDevice device, std::span<const VkFence> fences, bool all, std::uint64_t timeout, VkResult& result) = nullptr;
    bool (*createSemaphore)(VkDevice device, bool timeline, std::uint64_t initial, VkSemaphore& semaphore, VkResult& result) = nullptr;
    bool (*destroySemaphore)(VkDevice device, VkSemaphore semaphore) = nullptr;
    bool (*semaphoreValue)(VkDevice device, VkSemaphore semaphore, std::uint64_t& value, VkResult& result) = nullptr;
    bool (*signalSemaphore)(VkDevice device, VkSemaphore semaphore, std::uint64_t value, VkResult& result) = nullptr;
    bool (*waitSemaphores)(VkDevice device, std::span<const VkSemaphore> semaphores, std::span<const std::uint64_t> values, bool any, std::uint64_t timeout, VkResult& result) = nullptr;
    bool (*createQueryPool)(VkDevice device, VkQueryType type, std::uint32_t count, VkQueryPool& pool, VkResult& result) = nullptr;
    bool (*destroyQueryPool)(VkDevice device, VkQueryPool pool) = nullptr;
    bool (*queryPoolResults)(VkDevice device, VkQueryPool pool, std::uint32_t first, std::uint32_t count, std::span<std::byte> data, std::uint64_t stride, VkQueryResultFlags flags, VkResult& result) = nullptr;
    bool (*resetQueryPool)(VkCommandBuffer commands, VkQueryPool pool, std::uint32_t first, std::uint32_t count) = nullptr;
    bool (*beginQuery)(VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query, bool precise) = nullptr;
    bool (*endQuery)(VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query) = nullptr;
    bool (*writeTimestamp)(VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query) = nullptr;
    bool (*copyQueryPoolResults)(VkCommandBuffer commands, VkQueryPool pool, std::uint32_t first, std::uint32_t count, VkBuffer destination, std::uint64_t offset, std::uint64_t stride, VkQueryResultFlags flags) = nullptr;
    bool (*makeCommandList)(VkDevice device, VkCommandBuffer& commands) = nullptr;
    bool (*destroyCommandList)(VkCommandBuffer commands) = nullptr;
    bool (*submitLists)(VkQueue queue, std::span<const VkCommandBuffer> lists, std::span<const SubmitPoint> waits, std::span<const SubmitPoint> signals, QueueSerial& serial) = nullptr;
    bool (*lastSubmitted)(VkQueue queue, QueueSerial& serial) = nullptr;
    bool (*reachedSerial)(VkQueue queue, QueueSerial& serial) = nullptr;
    bool (*waitForSerial)(VkQueue queue, QueueSerial serial, std::uint64_t timeout, QueueWait& outcome) = nullptr;
    bool (*watchSerial)(VkQueue queue, QueueSerial serial, std::uint64_t timeout, QueueWait& outcome) = nullptr;
    bool (*waitUntilIdle)(VkQueue queue, QueueWait& outcome) = nullptr;
    bool (*queueLost)(VkQueue queue, bool& lost) = nullptr;
    bool (*readMemoryUse)(VkDevice device, MemoryUse& use) = nullptr;
};

inline constexpr const char* TestHooksSymbol = "aps5_metal_test_hooks";

using FindTestHooks = const TestHooks* (*)();

const TestHooks* ActiveTestHooks();

template<auto Hook, typename... TArguments>
bool Hooked(TArguments&&... arguments) {
    const auto* hooks = ActiveTestHooks();
    return hooks != nullptr && hooks->*Hook != nullptr && (hooks->*Hook)(std::forward<TArguments>(arguments)...);
}

}
