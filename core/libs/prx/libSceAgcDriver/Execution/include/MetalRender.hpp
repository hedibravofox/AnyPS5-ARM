#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALRENDER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALRENDER_HPP

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <cstdint>
#include <span>

namespace AgcDriver::Metal {

void BeginRenderPass(VkCommandBuffer commands, const VkRenderPassBeginInfo& begin, VkSubpassContents contents);
void EndRenderPass(VkCommandBuffer commands);
void BindVertexBuffers(VkCommandBuffer commands, std::uint32_t first, std::span<const VkBuffer> buffers, std::span<const VkDeviceSize> offsets);
void BindIndexBuffer(VkCommandBuffer commands, VkBuffer indices, std::uint64_t offset, VkIndexType type);
void Draw(VkCommandBuffer commands, std::uint32_t vertices, std::uint32_t instances, std::uint32_t firstVertex, std::uint32_t firstInstance);
void DrawIndexed(VkCommandBuffer commands, std::uint32_t indices, std::uint32_t instances, std::uint32_t firstIndex, std::int32_t vertexOffset, std::uint32_t firstInstance);
void DrawIndirect(VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, std::uint32_t count, std::uint32_t stride);
void DrawIndexedIndirect(VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, std::uint32_t count, std::uint32_t stride);
void SetViewports(VkCommandBuffer commands, std::uint32_t first, std::span<const VkViewport> viewports);
void SetScissors(VkCommandBuffer commands, std::uint32_t first, std::span<const VkRect2D> scissors);
void SetStencilReference(VkCommandBuffer commands, VkStencilFaceFlags faces, std::uint32_t reference);
void SetStencilCompareMask(VkCommandBuffer commands, VkStencilFaceFlags faces, std::uint32_t mask);
void SetStencilWriteMask(VkCommandBuffer commands, VkStencilFaceFlags faces, std::uint32_t mask);
void SetDepthBias(VkCommandBuffer commands, float constant, float clamp, float slope);
void SetDepthBounds(VkCommandBuffer commands, float minimum, float maximum);
void ClearAttachments(VkCommandBuffer commands, std::span<const VkClearAttachment> attachments, std::span<const VkClearRect> rects);
void ExecuteCommands(VkCommandBuffer commands, std::span<const VkCommandBuffer> secondaries);

}

#endif
