#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_IMAGECOMMANDS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_IMAGECOMMANDS_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalImages.hpp"
#include <cstdint>
#include <span>

namespace AgcDriver::Graphics {

struct PipelineBarrierCall {
    void operator()(VkCommandBuffer commands, VkPipelineStageFlags sourceStages, VkPipelineStageFlags destinationStages, VkDependencyFlags, std::uint32_t memoryCount, const VkMemoryBarrier* memory, std::uint32_t bufferCount, const VkBufferMemoryBarrier* buffers, std::uint32_t imageCount, const VkImageMemoryBarrier* images) const {
        Metal::PipelineBarrier(commands, sourceStages, destinationStages, std::span(memory, memoryCount), std::span(buffers, bufferCount), std::span(images, imageCount));
    }
};

inline PipelineBarrierCall PipelineBarrierFunction(const Context& context, bool byName = true) {
    static_cast<void>(context);
    static_cast<void>(byName);
    return {};
}

inline void CopyBufferToImage(const Context& context, VkCommandBuffer commands, VkBuffer source, VkImage destination, VkImageLayout layout, std::uint32_t count, const VkBufferImageCopy* regions, bool byName = true) {
    static_cast<void>(context);
    static_cast<void>(layout);
    static_cast<void>(byName);
    Metal::CopyBufferToImage(commands, source, destination, std::span(regions, count));
}

inline void CopyImageToBuffer(const Context& context, VkCommandBuffer commands, VkImage source, VkImageLayout layout, VkBuffer destination, std::uint32_t count, const VkBufferImageCopy* regions, bool byName = true) {
    static_cast<void>(context);
    static_cast<void>(layout);
    static_cast<void>(byName);
    Metal::CopyImageToBuffer(commands, source, destination, std::span(regions, count));
}

inline void CopyImage(const Context& context, VkCommandBuffer commands, VkImage source, VkImageLayout sourceLayout, VkImage destination, VkImageLayout destinationLayout, std::uint32_t count, const VkImageCopy* regions) {
    static_cast<void>(context);
    static_cast<void>(sourceLayout);
    static_cast<void>(destinationLayout);
    Metal::CopyImage(commands, source, destination, std::span(regions, count));
}

inline void BlitImage(const Context& context, VkCommandBuffer commands, VkImage source, VkImageLayout sourceLayout, VkImage destination, VkImageLayout destinationLayout, std::uint32_t count, const VkImageBlit* regions, VkFilter filter) {
    static_cast<void>(context);
    static_cast<void>(sourceLayout);
    static_cast<void>(destinationLayout);
    Metal::BlitImage(commands, source, destination, std::span(regions, count), filter);
}

inline void ResolveImage(const Context& context, VkCommandBuffer commands, VkImage source, VkImageLayout sourceLayout, VkImage destination, VkImageLayout destinationLayout, std::uint32_t count, const VkImageResolve* regions) {
    static_cast<void>(context);
    static_cast<void>(sourceLayout);
    static_cast<void>(destinationLayout);
    Metal::ResolveImage(commands, source, destination, std::span(regions, count));
}

inline void ClearColorImage(const Context& context, VkCommandBuffer commands, VkImage image, VkImageLayout layout, const VkClearColorValue* color, std::uint32_t count, const VkImageSubresourceRange* ranges, bool byName = true) {
    static_cast<void>(context);
    static_cast<void>(layout);
    static_cast<void>(byName);
    Metal::ClearColorImage(commands, image, *color, std::span(ranges, count));
}

inline void ClearDepthStencilImage(const Context& context, VkCommandBuffer commands, VkImage image, VkImageLayout layout, const VkClearDepthStencilValue* value, std::uint32_t count, const VkImageSubresourceRange* ranges) {
    static_cast<void>(context);
    static_cast<void>(layout);
    Metal::ClearDepthStencilImage(commands, image, *value, std::span(ranges, count));
}

}

#endif
