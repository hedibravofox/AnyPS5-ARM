#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALBUFFERS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALBUFFERS_HPP

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <cstddef>
#include <cstdint>
#include <span>

namespace AgcDriver::Metal {

inline constexpr std::uint64_t ToEnd = ~std::uint64_t{0};

struct BufferCopy {
    std::uint64_t from = 0;
    std::uint64_t to = 0;
    std::uint64_t bytes = 0;
};

void CopyBuffer(VkCommandBuffer commands, VkBuffer source, VkBuffer destination, std::span<const BufferCopy> copies);
void CopyBuffer(VkCommandBuffer commands, VkBuffer source, std::uint64_t from, VkBuffer destination, std::uint64_t to, std::uint64_t bytes);
void FillBuffer(VkCommandBuffer commands, VkBuffer destination, std::uint64_t offset, std::uint64_t bytes, std::uint32_t word);
void UpdateBuffer(VkCommandBuffer commands, VkBuffer destination, std::uint64_t offset, std::span<const std::byte> bytes);

}

#endif
