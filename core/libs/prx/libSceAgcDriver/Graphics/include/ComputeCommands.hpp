#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_COMPUTECOMMANDS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_COMPUTECOMMANDS_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalCompute.hpp"
#include <cstddef>
#include <cstdint>
#include <span>

namespace AgcDriver::Graphics {

inline void RecordBindDescriptorSets(const Context& context, VkCommandBuffer commands, VkPipelineBindPoint point, VkPipelineLayout layout, std::uint32_t first, std::uint32_t count, const VkDescriptorSet* sets, std::uint32_t dynamicCount, const std::uint32_t* dynamicOffsets) {
    static_cast<void>(context);
    static_cast<void>(layout);
    static_cast<void>(dynamicOffsets);
    Require(dynamicCount == 0, "Metal backend: dynamic descriptor offsets are not implemented");
    Metal::BindDescriptorSets(commands, point, first, std::span(sets, count));
}

inline void RecordPushDescriptorSet(const Context& context, VkCommandBuffer commands, VkPipelineBindPoint point, VkPipelineLayout layout, std::uint32_t set, std::uint32_t count, const VkWriteDescriptorSet* writes) {
    static_cast<void>(context);
    Metal::PushDescriptorSet(commands, point, layout, set, std::span(writes, count));
}

inline void RecordPushConstants(const Context& context, VkCommandBuffer commands, VkPipelineLayout layout, VkShaderStageFlags stages, std::uint32_t offset, std::uint32_t size, const void* values) {
    static_cast<void>(context);
    static_cast<void>(layout);
    static_cast<void>(stages);
    Metal::PushConstants(commands, offset, std::span(static_cast<const std::byte*>(values), size));
}

inline void RecordDispatch(const Context& context, VkCommandBuffer commands, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
    static_cast<void>(context);
    Metal::Dispatch(commands, 0, 0, 0, x, y, z);
}

inline void RecordDispatchBase(const Context& context, VkCommandBuffer commands, std::uint32_t baseX, std::uint32_t baseY, std::uint32_t baseZ, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
    static_cast<void>(context);
    Metal::Dispatch(commands, baseX, baseY, baseZ, x, y, z);
}

inline void RecordDispatchIndirect(const Context& context, VkCommandBuffer commands, VkBuffer arguments, VkDeviceSize offset) {
    static_cast<void>(context);
    Metal::DispatchIndirect(commands, arguments, offset);
}

}

#endif
