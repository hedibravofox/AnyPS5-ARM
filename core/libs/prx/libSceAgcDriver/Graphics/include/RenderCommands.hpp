#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_RENDERCOMMANDS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_RENDERCOMMANDS_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalRender.hpp"
#include <cstdint>
#include <span>

namespace AgcDriver::Graphics {

inline void RecordBeginRenderPass(const Context& context, VkCommandBuffer commands, const VkRenderPassBeginInfo* begin, VkSubpassContents contents) {
    static_cast<void>(context);
    Metal::BeginRenderPass(commands, *begin, contents);
}

inline void RecordBeginPass(const Context& context, VkCommandBuffer commands, const Metal::PassTargets& targets) {
    static_cast<void>(context);
    Metal::BeginPass(commands, targets, VK_SUBPASS_CONTENTS_INLINE);
}

inline void RecordEndRenderPass(const Context& context, VkCommandBuffer commands) {
    static_cast<void>(context);
    Metal::EndRenderPass(commands);
}

inline void RecordBindVertexBuffers(const Context& context, VkCommandBuffer commands, std::uint32_t first, std::uint32_t count, const VkBuffer* buffers, const VkDeviceSize* offsets) {
    static_cast<void>(context);
    Metal::BindVertexBuffers(commands, first, std::span(buffers, count), std::span(offsets, count));
}

inline void RecordBindIndexBuffer(const Context& context, VkCommandBuffer commands, VkBuffer indices, VkDeviceSize offset, VkIndexType type) {
    static_cast<void>(context);
    Metal::BindIndexBuffer(commands, indices, offset, type);
}

inline void RecordDraw(const Context& context, VkCommandBuffer commands, std::uint32_t vertices, std::uint32_t instances, std::uint32_t firstVertex, std::uint32_t firstInstance) {
    static_cast<void>(context);
    Metal::Draw(commands, vertices, instances, firstVertex, firstInstance);
}

inline void RecordDrawIndexed(const Context& context, VkCommandBuffer commands, std::uint32_t indices, std::uint32_t instances, std::uint32_t firstIndex, std::int32_t vertexOffset, std::uint32_t firstInstance) {
    static_cast<void>(context);
    Metal::DrawIndexed(commands, indices, instances, firstIndex, vertexOffset, firstInstance);
}

inline void RecordDrawIndirect(const Context& context, VkCommandBuffer commands, VkBuffer arguments, VkDeviceSize offset, std::uint32_t count, std::uint32_t stride) {
    static_cast<void>(context);
    Metal::DrawIndirect(commands, arguments, offset, count, stride);
}

inline void RecordDrawIndexedIndirect(const Context& context, VkCommandBuffer commands, VkBuffer arguments, VkDeviceSize offset, std::uint32_t count, std::uint32_t stride) {
    static_cast<void>(context);
    Metal::DrawIndexedIndirect(commands, arguments, offset, count, stride);
}

inline void RecordSetViewport(const Context& context, VkCommandBuffer commands, std::uint32_t first, std::uint32_t count, const VkViewport* viewports) {
    static_cast<void>(context);
    Metal::SetViewports(commands, first, std::span(viewports, count));
}

inline void RecordSetScissor(const Context& context, VkCommandBuffer commands, std::uint32_t first, std::uint32_t count, const VkRect2D* scissors) {
    static_cast<void>(context);
    Metal::SetScissors(commands, first, std::span(scissors, count));
}

inline void RecordSetStencilReference(const Context& context, VkCommandBuffer commands, VkStencilFaceFlags faces, std::uint32_t reference) {
    static_cast<void>(context);
    Metal::SetStencilReference(commands, faces, reference);
}

inline void RecordSetStencilCompareMask(const Context& context, VkCommandBuffer commands, VkStencilFaceFlags faces, std::uint32_t mask) {
    static_cast<void>(context);
    Metal::SetStencilCompareMask(commands, faces, mask);
}

inline void RecordSetStencilWriteMask(const Context& context, VkCommandBuffer commands, VkStencilFaceFlags faces, std::uint32_t mask) {
    static_cast<void>(context);
    Metal::SetStencilWriteMask(commands, faces, mask);
}

inline void RecordSetDepthBias(const Context& context, VkCommandBuffer commands, float constant, float clamp, float slope) {
    static_cast<void>(context);
    Metal::SetDepthBias(commands, constant, clamp, slope);
}

inline void RecordSetDepthBounds(const Context& context, VkCommandBuffer commands, float minimum, float maximum) {
    static_cast<void>(context);
    Metal::SetDepthBounds(commands, minimum, maximum);
}

inline void RecordClearAttachments(const Context& context, VkCommandBuffer commands, std::uint32_t count, const VkClearAttachment* attachments, std::uint32_t rectCount, const VkClearRect* rects) {
    static_cast<void>(context);
    Metal::ClearAttachments(commands, std::span(attachments, count), std::span(rects, rectCount));
}

inline void RecordExecuteCommands(const Context& context, VkCommandBuffer commands, std::uint32_t count, const VkCommandBuffer* secondaries) {
    static_cast<void>(context);
    Metal::ExecuteCommands(commands, std::span(secondaries, count));
}

inline void RecordBindPipeline(const Context& context, VkCommandBuffer commands, VkPipelineBindPoint point, VkPipeline pipeline) {
    static_cast<void>(context);
    Metal::BindPipeline(commands, point, pipeline);
}

inline void RecordBeginRendering(const Context& context, VkCommandBuffer commands, const VkRenderingInfoKHR* rendering) {
    static_cast<void>(context);
    Metal::BeginRendering(commands, *rendering);
}

inline void RecordEndRendering(const Context& context, VkCommandBuffer commands) {
    static_cast<void>(context);
    Metal::EndRendering(commands);
}

inline void RecordDrawMeshTasks(const Context& context, VkCommandBuffer commands, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
    static_cast<void>(context);
    Metal::DrawMeshTasks(commands, x, y, z);
}

inline void RecordDrawMeshTasksIndirect(const Context& context, VkCommandBuffer commands, VkBuffer arguments, VkDeviceSize offset, std::uint32_t count, std::uint32_t stride) {
    static_cast<void>(context);
    Metal::DrawMeshTasksIndirect(commands, arguments, offset, count, stride);
}

inline void RecordDrawIndirectCount(const Context& context, VkCommandBuffer commands, VkBuffer arguments, VkDeviceSize offset, VkBuffer counts, VkDeviceSize countOffset, std::uint32_t maximum, std::uint32_t stride) {
    static_cast<void>(context);
    Metal::DrawIndirectCount(commands, arguments, offset, counts, countOffset, maximum, stride);
}

inline void RecordDrawIndexedIndirectCount(const Context& context, VkCommandBuffer commands, VkBuffer arguments, VkDeviceSize offset, VkBuffer counts, VkDeviceSize countOffset, std::uint32_t maximum, std::uint32_t stride) {
    static_cast<void>(context);
    Metal::DrawIndexedIndirectCount(commands, arguments, offset, counts, countOffset, maximum, stride);
}

inline void RecordSetCullMode(const Context& context, VkCommandBuffer commands, VkCullModeFlags mode) {
    static_cast<void>(context);
    Metal::SetCullMode(commands, mode);
}

inline void RecordSetFrontFace(const Context& context, VkCommandBuffer commands, VkFrontFace face) {
    static_cast<void>(context);
    Metal::SetFrontFace(commands, face);
}

inline void RecordSetDepthTestEnable(const Context& context, VkCommandBuffer commands, VkBool32 enable) {
    static_cast<void>(context);
    Metal::SetDepthTestEnable(commands, enable);
}

inline void RecordSetDepthBiasEnable(const Context& context, VkCommandBuffer commands, VkBool32 enable) {
    static_cast<void>(context);
    Metal::SetDepthBiasEnable(commands, enable);
}

inline void RecordSetDepthWriteEnable(const Context& context, VkCommandBuffer commands, VkBool32 enable) {
    static_cast<void>(context);
    Metal::SetDepthWriteEnable(commands, enable);
}

inline void RecordSetDepthCompareOp(const Context& context, VkCommandBuffer commands, VkCompareOp compare) {
    static_cast<void>(context);
    Metal::SetDepthCompareOp(commands, compare);
}

inline void RecordSetDepthBoundsTestEnable(const Context& context, VkCommandBuffer commands, VkBool32 enable) {
    static_cast<void>(context);
    Metal::SetDepthBoundsTestEnable(commands, enable);
}

inline void RecordSetStencilTestEnable(const Context& context, VkCommandBuffer commands, VkBool32 enable) {
    static_cast<void>(context);
    Metal::SetStencilTestEnable(commands, enable);
}

inline void RecordSetStencilOp(const Context& context, VkCommandBuffer commands, VkStencilFaceFlags faces, VkStencilOp failOp, VkStencilOp passOp, VkStencilOp depthFailOp, VkCompareOp compareOp) {
    static_cast<void>(context);
    Metal::SetStencilOp(commands, faces, failOp, passOp, depthFailOp, compareOp);
}

inline void RecordSetColorWriteMask(const Context& context, VkCommandBuffer commands, std::uint32_t first, std::uint32_t count, const VkColorComponentFlags* masks) {
    static_cast<void>(context);
    Metal::SetColorWriteMasks(commands, first, std::span(masks, count));
}

}

#endif
