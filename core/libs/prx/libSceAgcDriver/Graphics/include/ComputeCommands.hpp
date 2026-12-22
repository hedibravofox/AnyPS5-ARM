#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_COMPUTECOMMANDS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_COMPUTECOMMANDS_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#ifdef __APPLE__
#include "prx/libSceAgcDriver/Execution/include/MetalCompute.hpp"
#endif
#include <cstddef>
#include <cstdint>
#include <span>

namespace AgcDriver::Graphics {

inline void RecordBindDescriptorSets(const Context& context, VkCommandBuffer commands, VkPipelineBindPoint point, VkPipelineLayout layout, std::uint32_t first, std::uint32_t count, const VkDescriptorSet* sets, std::uint32_t dynamicCount, const std::uint32_t* dynamicOffsets) {
#ifdef __APPLE__
    static_cast<void>(context);
    static_cast<void>(layout);
    static_cast<void>(dynamicOffsets);
    Require(dynamicCount == 0, "Metal backend: dynamic descriptor offsets are not implemented");
    Metal::BindDescriptorSets(commands, point, first, std::span(sets, count));
#else
    context.Resolved(&DeviceFunctions::cmdBindDescriptorSets, "vkCmdBindDescriptorSets")(commands, point, layout, first, count, sets, dynamicCount, dynamicOffsets);
#endif
}

inline void RecordPushDescriptorSet(const Context& context, VkCommandBuffer commands, VkPipelineBindPoint point, VkPipelineLayout layout, std::uint32_t set, std::uint32_t count, const VkWriteDescriptorSet* writes) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::PushDescriptorSet(commands, point, layout, set, std::span(writes, count));
#else
    context.Resolved(&DeviceFunctions::cmdPushDescriptorSet, "vkCmdPushDescriptorSetKHR")(commands, point, layout, set, count, writes);
#endif
}

inline void RecordPushConstants(const Context& context, VkCommandBuffer commands, VkPipelineLayout layout, VkShaderStageFlags stages, std::uint32_t offset, std::uint32_t size, const void* values) {
#ifdef __APPLE__
    static_cast<void>(context);
    static_cast<void>(layout);
    static_cast<void>(stages);
    Metal::PushConstants(commands, offset, std::span(static_cast<const std::byte*>(values), size));
#else
    context.Resolved(&DeviceFunctions::cmdPushConstants, "vkCmdPushConstants")(commands, layout, stages, offset, size, values);
#endif
}

inline void RecordDispatch(const Context& context, VkCommandBuffer commands, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::Dispatch(commands, 0, 0, 0, x, y, z);
#else
    context.Resolved(&DeviceFunctions::cmdDispatch, "vkCmdDispatch")(commands, x, y, z);
#endif
}

inline void RecordDispatchBase(const Context& context, VkCommandBuffer commands, std::uint32_t baseX, std::uint32_t baseY, std::uint32_t baseZ, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::Dispatch(commands, baseX, baseY, baseZ, x, y, z);
#else
    context.Function<PFN_vkCmdDispatchBase>("vkCmdDispatchBase")(commands, baseX, baseY, baseZ, x, y, z);
#endif
}

inline void RecordDispatchIndirect(const Context& context, VkCommandBuffer commands, VkBuffer arguments, VkDeviceSize offset) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::DispatchIndirect(commands, arguments, offset);
#else
    context.Resolved(&DeviceFunctions::cmdDispatchIndirect, "vkCmdDispatchIndirect")(commands, arguments, offset);
#endif
}

}

#endif
