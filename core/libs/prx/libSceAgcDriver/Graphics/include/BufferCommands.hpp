#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_BUFFERCOMMANDS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_BUFFERCOMMANDS_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalBuffers.hpp"
#include <cstddef>
#include <cstdint>
#include <span>

namespace AgcDriver::Graphics {

inline void PipelineBarrier(const Context& context, VkCommandBuffer commands, VkPipelineStageFlags sourceStages, VkPipelineStageFlags destinationStages, std::span<const VkMemoryBarrier> memory, std::span<const VkBufferMemoryBarrier> buffers, bool byName = false) {
    static_cast<void>(context);
    static_cast<void>(byName);
    VkAccessFlags sourceAccess = 0;
    VkAccessFlags destinationAccess = 0;
    for (const auto& barrier : memory) {
        sourceAccess |= barrier.srcAccessMask;
        destinationAccess |= barrier.dstAccessMask;
    }
    for (const auto& barrier : buffers) {
        sourceAccess |= barrier.srcAccessMask;
        destinationAccess |= barrier.dstAccessMask;
    }
    Metal::MemoryBarrier(commands, sourceStages, destinationStages, sourceAccess, destinationAccess);
}

inline void CopyBuffer(const Context& context, VkCommandBuffer commands, VkBuffer source, VkBuffer destination, std::uint32_t count, const VkBufferCopy* regions) {
    static_cast<void>(context);
    Metal::CopyBuffer(commands, source, destination, std::span(regions, count));
}

inline void FillBuffer(const Context& context, VkCommandBuffer commands, VkBuffer destination, VkDeviceSize offset, VkDeviceSize bytes, std::uint32_t word) {
    static_cast<void>(context);
    Metal::FillBuffer(commands, destination, offset, bytes, word);
}

inline void UpdateBuffer(const Context& context, VkCommandBuffer commands, VkBuffer destination, VkDeviceSize offset, VkDeviceSize bytes, const void* data) {
    static_cast<void>(context);
    Metal::UpdateBuffer(commands, destination, offset, std::span(static_cast<const std::byte*>(data), static_cast<std::size_t>(bytes)));
}

}

#endif
