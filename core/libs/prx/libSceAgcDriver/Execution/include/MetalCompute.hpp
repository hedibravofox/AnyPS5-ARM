#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALCOMPUTE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALCOMPUTE_HPP

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <cstddef>
#include <cstdint>
#include <span>

namespace AgcDriver::Metal {

void BindPipeline(VkCommandBuffer commands, VkPipelineBindPoint point, VkPipeline pipeline);
void BindDescriptorSets(VkCommandBuffer commands, VkPipelineBindPoint point, std::uint32_t first, std::span<const VkDescriptorSet> sets);
void PushDescriptorSet(VkCommandBuffer commands, VkPipelineBindPoint point, VkPipelineLayout layout, std::uint32_t set, std::span<const VkWriteDescriptorSet> writes);
void PushConstants(VkCommandBuffer commands, std::uint32_t offset, std::span<const std::byte> bytes);
void Dispatch(VkCommandBuffer commands, std::uint32_t baseX, std::uint32_t baseY, std::uint32_t baseZ, std::uint32_t x, std::uint32_t y, std::uint32_t z);
void DispatchIndirect(VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset);

}

#endif
