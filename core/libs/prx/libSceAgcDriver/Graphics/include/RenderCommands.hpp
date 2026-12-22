#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_RENDERCOMMANDS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_RENDERCOMMANDS_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#ifdef __APPLE__
#include "prx/libSceAgcDriver/Execution/include/MetalRender.hpp"
#endif
#include <cstdint>
#include <span>

namespace AgcDriver::Graphics {

inline void RecordBeginRenderPass(const Context& context, VkCommandBuffer commands, const VkRenderPassBeginInfo* begin, VkSubpassContents contents) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::BeginRenderPass(commands, *begin, contents);
#else
    context.Resolved(&DeviceFunctions::cmdBeginRenderPass, "vkCmdBeginRenderPass")(commands, begin, contents);
#endif
}

inline void RecordEndRenderPass(const Context& context, VkCommandBuffer commands) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::EndRenderPass(commands);
#else
    context.Resolved(&DeviceFunctions::cmdEndRenderPass, "vkCmdEndRenderPass")(commands);
#endif
}

inline void RecordBindVertexBuffers(const Context& context, VkCommandBuffer commands, std::uint32_t first, std::uint32_t count, const VkBuffer* buffers, const VkDeviceSize* offsets) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::BindVertexBuffers(commands, first, std::span(buffers, count), std::span(offsets, count));
#else
    context.Resolved(&DeviceFunctions::cmdBindVertexBuffers, "vkCmdBindVertexBuffers")(commands, first, count, buffers, offsets);
#endif
}

inline void RecordBindIndexBuffer(const Context& context, VkCommandBuffer commands, VkBuffer indices, VkDeviceSize offset, VkIndexType type) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::BindIndexBuffer(commands, indices, offset, type);
#else
    context.Resolved(&DeviceFunctions::cmdBindIndexBuffer, "vkCmdBindIndexBuffer")(commands, indices, offset, type);
#endif
}

inline void RecordDraw(const Context& context, VkCommandBuffer commands, std::uint32_t vertices, std::uint32_t instances, std::uint32_t firstVertex, std::uint32_t firstInstance) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::Draw(commands, vertices, instances, firstVertex, firstInstance);
#else
    context.Resolved(&DeviceFunctions::cmdDraw, "vkCmdDraw")(commands, vertices, instances, firstVertex, firstInstance);
#endif
}

inline void RecordDrawIndexed(const Context& context, VkCommandBuffer commands, std::uint32_t indices, std::uint32_t instances, std::uint32_t firstIndex, std::int32_t vertexOffset, std::uint32_t firstInstance) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::DrawIndexed(commands, indices, instances, firstIndex, vertexOffset, firstInstance);
#else
    context.Resolved(&DeviceFunctions::cmdDrawIndexed, "vkCmdDrawIndexed")(commands, indices, instances, firstIndex, vertexOffset, firstInstance);
#endif
}

inline void RecordDrawIndirect(const Context& context, VkCommandBuffer commands, VkBuffer arguments, VkDeviceSize offset, std::uint32_t count, std::uint32_t stride) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::DrawIndirect(commands, arguments, offset, count, stride);
#else
    context.Resolved(&DeviceFunctions::cmdDrawIndirect, "vkCmdDrawIndirect")(commands, arguments, offset, count, stride);
#endif
}

inline void RecordDrawIndexedIndirect(const Context& context, VkCommandBuffer commands, VkBuffer arguments, VkDeviceSize offset, std::uint32_t count, std::uint32_t stride) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::DrawIndexedIndirect(commands, arguments, offset, count, stride);
#else
    context.Resolved(&DeviceFunctions::cmdDrawIndexedIndirect, "vkCmdDrawIndexedIndirect")(commands, arguments, offset, count, stride);
#endif
}

inline void RecordSetViewport(const Context& context, VkCommandBuffer commands, std::uint32_t first, std::uint32_t count, const VkViewport* viewports) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::SetViewports(commands, first, std::span(viewports, count));
#else
    context.tracked(&DeviceFunctions::cmdSetViewport, "vkCmdSetViewport")(commands, first, count, viewports);
#endif
}

inline void RecordSetScissor(const Context& context, VkCommandBuffer commands, std::uint32_t first, std::uint32_t count, const VkRect2D* scissors) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::SetScissors(commands, first, std::span(scissors, count));
#else
    context.tracked(&DeviceFunctions::cmdSetScissor, "vkCmdSetScissor")(commands, first, count, scissors);
#endif
}

inline void RecordSetStencilReference(const Context& context, VkCommandBuffer commands, VkStencilFaceFlags faces, std::uint32_t reference) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::SetStencilReference(commands, faces, reference);
#else
    context.tracked(&DeviceFunctions::cmdSetStencilReference, "vkCmdSetStencilReference")(commands, faces, reference);
#endif
}

inline void RecordSetStencilCompareMask(const Context& context, VkCommandBuffer commands, VkStencilFaceFlags faces, std::uint32_t mask) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::SetStencilCompareMask(commands, faces, mask);
#else
    context.tracked(&DeviceFunctions::cmdSetStencilCompareMask, "vkCmdSetStencilCompareMask")(commands, faces, mask);
#endif
}

inline void RecordSetStencilWriteMask(const Context& context, VkCommandBuffer commands, VkStencilFaceFlags faces, std::uint32_t mask) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::SetStencilWriteMask(commands, faces, mask);
#else
    context.tracked(&DeviceFunctions::cmdSetStencilWriteMask, "vkCmdSetStencilWriteMask")(commands, faces, mask);
#endif
}

inline void RecordSetDepthBias(const Context& context, VkCommandBuffer commands, float constant, float clamp, float slope) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::SetDepthBias(commands, constant, clamp, slope);
#else
    context.tracked(&DeviceFunctions::cmdSetDepthBias, "vkCmdSetDepthBias")(commands, constant, clamp, slope);
#endif
}

inline void RecordSetDepthBounds(const Context& context, VkCommandBuffer commands, float minimum, float maximum) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::SetDepthBounds(commands, minimum, maximum);
#else
    context.tracked(&DeviceFunctions::cmdSetDepthBounds, "vkCmdSetDepthBounds")(commands, minimum, maximum);
#endif
}

inline void RecordClearAttachments(const Context& context, VkCommandBuffer commands, std::uint32_t count, const VkClearAttachment* attachments, std::uint32_t rectCount, const VkClearRect* rects) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::ClearAttachments(commands, std::span(attachments, count), std::span(rects, rectCount));
#else
    context.Function<PFN_vkCmdClearAttachments>("vkCmdClearAttachments")(commands, count, attachments, rectCount, rects);
#endif
}

inline void RecordExecuteCommands(const Context& context, VkCommandBuffer commands, std::uint32_t count, const VkCommandBuffer* secondaries) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::ExecuteCommands(commands, std::span(secondaries, count));
#else
    context.tracked(&DeviceFunctions::cmdExecuteCommands, "vkCmdExecuteCommands")(commands, count, secondaries);
#endif
}

}

#endif
