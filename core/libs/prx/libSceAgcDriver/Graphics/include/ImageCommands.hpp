#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_IMAGECOMMANDS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_IMAGECOMMANDS_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#ifdef __APPLE__
#include "prx/libSceAgcDriver/Execution/include/MetalImages.hpp"
#endif
#include <cstdint>
#include <span>

namespace AgcDriver::Graphics {

struct PipelineBarrierCall {
#ifdef __APPLE__
    void operator()(VkCommandBuffer commands, VkPipelineStageFlags sourceStages, VkPipelineStageFlags destinationStages, VkDependencyFlags, std::uint32_t memoryCount, const VkMemoryBarrier* memory, std::uint32_t bufferCount, const VkBufferMemoryBarrier* buffers, std::uint32_t imageCount, const VkImageMemoryBarrier* images) const {
        Metal::PipelineBarrier(commands, sourceStages, destinationStages, std::span(memory, memoryCount), std::span(buffers, bufferCount), std::span(images, imageCount));
    }
#else
    void operator()(VkCommandBuffer commands, VkPipelineStageFlags sourceStages, VkPipelineStageFlags destinationStages, VkDependencyFlags dependencies, std::uint32_t memoryCount, const VkMemoryBarrier* memory, std::uint32_t bufferCount, const VkBufferMemoryBarrier* buffers, std::uint32_t imageCount, const VkImageMemoryBarrier* images) const {
        function(commands, sourceStages, destinationStages, dependencies, memoryCount, memory, bufferCount, buffers, imageCount, images);
    }
    PFN_vkCmdPipelineBarrier function = nullptr;
#endif
};

inline PipelineBarrierCall PipelineBarrierFunction(const Context& context, bool byName = true) {
#ifdef __APPLE__
    static_cast<void>(context);
    static_cast<void>(byName);
    return {};
#else
    return {byName ? context.Function<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier") : context.Resolved(&DeviceFunctions::cmdPipelineBarrier, "vkCmdPipelineBarrier")};
#endif
}

inline void CopyBufferToImage(const Context& context, VkCommandBuffer commands, VkBuffer source, VkImage destination, VkImageLayout layout, std::uint32_t count, const VkBufferImageCopy* regions, bool byName = true) {
#ifdef __APPLE__
    static_cast<void>(context);
    static_cast<void>(layout);
    static_cast<void>(byName);
    Metal::CopyBufferToImage(commands, source, destination, std::span(regions, count));
#else
    const auto copy = byName ? context.Function<PFN_vkCmdCopyBufferToImage>("vkCmdCopyBufferToImage") : context.Resolved(&DeviceFunctions::cmdCopyBufferToImage, "vkCmdCopyBufferToImage");
    copy(commands, source, destination, layout, count, regions);
#endif
}

inline void CopyImageToBuffer(const Context& context, VkCommandBuffer commands, VkImage source, VkImageLayout layout, VkBuffer destination, std::uint32_t count, const VkBufferImageCopy* regions, bool byName = true) {
#ifdef __APPLE__
    static_cast<void>(context);
    static_cast<void>(layout);
    static_cast<void>(byName);
    Metal::CopyImageToBuffer(commands, source, destination, std::span(regions, count));
#else
    const auto copy = byName ? context.Function<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer") : context.Resolved(&DeviceFunctions::cmdCopyImageToBuffer, "vkCmdCopyImageToBuffer");
    copy(commands, source, layout, destination, count, regions);
#endif
}

inline void CopyImage(const Context& context, VkCommandBuffer commands, VkImage source, VkImageLayout sourceLayout, VkImage destination, VkImageLayout destinationLayout, std::uint32_t count, const VkImageCopy* regions) {
#ifdef __APPLE__
    static_cast<void>(context);
    static_cast<void>(sourceLayout);
    static_cast<void>(destinationLayout);
    Metal::CopyImage(commands, source, destination, std::span(regions, count));
#else
    const auto copy = context.Function<PFN_vkCmdCopyImage>("vkCmdCopyImage");
    copy(commands, source, sourceLayout, destination, destinationLayout, count, regions);
#endif
}

inline void BlitImage(const Context& context, VkCommandBuffer commands, VkImage source, VkImageLayout sourceLayout, VkImage destination, VkImageLayout destinationLayout, std::uint32_t count, const VkImageBlit* regions, VkFilter filter) {
#ifdef __APPLE__
    static_cast<void>(context);
    static_cast<void>(sourceLayout);
    static_cast<void>(destinationLayout);
    Metal::BlitImage(commands, source, destination, std::span(regions, count), filter);
#else
    const auto blit = context.Function<PFN_vkCmdBlitImage>("vkCmdBlitImage");
    blit(commands, source, sourceLayout, destination, destinationLayout, count, regions, filter);
#endif
}

inline void ResolveImage(const Context& context, VkCommandBuffer commands, VkImage source, VkImageLayout sourceLayout, VkImage destination, VkImageLayout destinationLayout, std::uint32_t count, const VkImageResolve* regions) {
#ifdef __APPLE__
    static_cast<void>(context);
    static_cast<void>(sourceLayout);
    static_cast<void>(destinationLayout);
    Metal::ResolveImage(commands, source, destination, std::span(regions, count));
#else
    const auto resolve = context.Function<PFN_vkCmdResolveImage>("vkCmdResolveImage");
    resolve(commands, source, sourceLayout, destination, destinationLayout, count, regions);
#endif
}

inline void ClearColorImage(const Context& context, VkCommandBuffer commands, VkImage image, VkImageLayout layout, const VkClearColorValue* color, std::uint32_t count, const VkImageSubresourceRange* ranges, bool byName = true) {
#ifdef __APPLE__
    static_cast<void>(context);
    static_cast<void>(layout);
    static_cast<void>(byName);
    Metal::ClearColorImage(commands, image, *color, std::span(ranges, count));
#else
    const auto clear = byName ? context.Function<PFN_vkCmdClearColorImage>("vkCmdClearColorImage") : context.Resolved(&DeviceFunctions::cmdClearColorImage, "vkCmdClearColorImage");
    clear(commands, image, layout, color, count, ranges);
#endif
}

inline void ClearDepthStencilImage(const Context& context, VkCommandBuffer commands, VkImage image, VkImageLayout layout, const VkClearDepthStencilValue* value, std::uint32_t count, const VkImageSubresourceRange* ranges) {
#ifdef __APPLE__
    static_cast<void>(context);
    static_cast<void>(layout);
    Metal::ClearDepthStencilImage(commands, image, *value, std::span(ranges, count));
#else
    const auto clear = context.Function<PFN_vkCmdClearDepthStencilImage>("vkCmdClearDepthStencilImage");
    clear(commands, image, layout, value, count, ranges);
#endif
}

}

#endif
