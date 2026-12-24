#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALRENDER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALRENDER_HPP

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <cstdint>
#include <span>

namespace AgcDriver::Metal {

struct PassTarget {
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkAttachmentLoadOp load = VK_ATTACHMENT_LOAD_OP_LOAD;
    VkAttachmentStoreOp store = VK_ATTACHMENT_STORE_OP_STORE;
    VkClearValue clear{};
    VkImageView resolve = VK_NULL_HANDLE;
};

struct PassTargets {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t layers = 1;
    std::uint32_t samples = 1;
    std::span<const PassTarget> colors;
    PassTarget depth;
    VkAttachmentLoadOp stencilLoad = VK_ATTACHMENT_LOAD_OP_LOAD;
    VkAttachmentStoreOp stencilStore = VK_ATTACHMENT_STORE_OP_STORE;
};

void BeginPass(VkCommandBuffer commands, const PassTargets& targets, VkSubpassContents contents);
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
void BeginRendering(VkCommandBuffer commands, const VkRenderingInfo& rendering);
void EndRendering(VkCommandBuffer commands);
void DrawMeshTasks(VkCommandBuffer commands, std::uint32_t x, std::uint32_t y, std::uint32_t z);
void DrawMeshTasksIndirect(VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, std::uint32_t count, std::uint32_t stride);
void DrawIndirectCount(VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, VkBuffer counts, std::uint64_t countOffset, std::uint32_t maximum, std::uint32_t stride);
void DrawIndexedIndirectCount(VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, VkBuffer counts, std::uint64_t countOffset, std::uint32_t maximum, std::uint32_t stride);
void SetCullMode(VkCommandBuffer commands, VkCullModeFlags mode);
void SetFrontFace(VkCommandBuffer commands, VkFrontFace face);
void SetDepthTestEnable(VkCommandBuffer commands, VkBool32 enable);
void SetDepthBiasEnable(VkCommandBuffer commands, VkBool32 enable);
void SetDepthWriteEnable(VkCommandBuffer commands, VkBool32 enable);
void SetDepthCompareOp(VkCommandBuffer commands, VkCompareOp compare);
void SetDepthBoundsTestEnable(VkCommandBuffer commands, VkBool32 enable);
void SetStencilTestEnable(VkCommandBuffer commands, VkBool32 enable);
void SetStencilOp(VkCommandBuffer commands, VkStencilFaceFlags faces, VkStencilOp failOp, VkStencilOp passOp, VkStencilOp depthFailOp, VkCompareOp compareOp);
void SetColorWriteMasks(VkCommandBuffer commands, std::uint32_t first, std::span<const VkColorComponentFlags> masks);

}

#endif
