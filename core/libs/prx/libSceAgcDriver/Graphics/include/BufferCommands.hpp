#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_BUFFERCOMMANDS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_BUFFERCOMMANDS_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#ifdef __APPLE__
#include "prx/libSceAgcDriver/Execution/include/MetalBuffers.hpp"
#endif
#include <cstddef>
#include <cstdint>
#include <span>

namespace AgcDriver::Graphics {

inline void CopyBuffer(const Context& context, VkCommandBuffer commands, VkBuffer source, VkBuffer destination, std::uint32_t count, const VkBufferCopy* regions) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::CopyBuffer(commands, source, destination, std::span(regions, count));
#else
    context.Resolved(&DeviceFunctions::cmdCopyBuffer, "vkCmdCopyBuffer")(commands, source, destination, count, regions);
#endif
}

inline void FillBuffer(const Context& context, VkCommandBuffer commands, VkBuffer destination, VkDeviceSize offset, VkDeviceSize bytes, std::uint32_t word) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::FillBuffer(commands, destination, offset, bytes, word);
#else
    context.Resolved(&DeviceFunctions::cmdFillBuffer, "vkCmdFillBuffer")(commands, destination, offset, bytes, word);
#endif
}

inline void UpdateBuffer(const Context& context, VkCommandBuffer commands, VkBuffer destination, VkDeviceSize offset, VkDeviceSize bytes, const void* data) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::UpdateBuffer(commands, destination, offset, std::span(static_cast<const std::byte*>(data), static_cast<std::size_t>(bytes)));
#else
    context.Resolved(&DeviceFunctions::cmdUpdateBuffer, "vkCmdUpdateBuffer")(commands, destination, offset, bytes, data);
#endif
}

}

#endif
