#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALBUFFERS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALBUFFERS_HPP

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <cstddef>
#include <cstdint>
#include <span>

namespace AgcDriver::Metal {

inline constexpr std::uint64_t ToEnd = ~std::uint64_t{0};
inline constexpr std::uint64_t BufferAlignment = 256;

struct MadeBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* contents = nullptr;
    std::uint64_t address = 0;
    std::uint64_t bytes = 0;
};

struct MemoryUse {
    std::uint64_t allocated = 0;
    std::uint64_t recommended = 0;
    std::uint64_t argumentBuffers = 0;
    std::uint64_t commandScratch = 0;
    std::uint64_t pipelines = 0;
    std::uint64_t libraries = 0;
    std::uint64_t librarySources = 0;
    std::uint64_t footprint = 0;
    std::uint64_t compressed = 0;
    std::uint64_t heapInUse = 0;
    std::uint64_t heapReserved = 0;
};

MemoryUse ReadMemoryUse(VkDevice device);
VkResult MakeBuffer(VkDevice device, std::uint64_t memoryBytes, std::uint64_t bufferBytes, VkBufferUsageFlags usage, std::uint32_t memoryType, MadeBuffer& made);
VkResult ImportHostBuffer(VkDevice device, void* host, std::uint64_t bytes, VkBufferUsageFlags usage, std::uint32_t memoryType, MadeBuffer& made);
VkResult BindBuffer(VkDevice device, VkDeviceMemory memory, std::uint64_t offset, std::uint64_t bufferBytes, VkBufferUsageFlags usage, VkBuffer& buffer);
VkDeviceAddress BufferAddress(VkDevice device, VkBuffer buffer);
void DestroyBuffer(VkDevice device, VkBuffer buffer);
void FreeMemory(VkDevice device, VkDeviceMemory memory);
void MemoryBarrier(VkCommandBuffer commands, VkPipelineStageFlags sourceStages, VkPipelineStageFlags destinationStages, VkAccessFlags sourceAccess, VkAccessFlags destinationAccess);
void CopyBuffer(VkCommandBuffer commands, VkBuffer source, VkBuffer destination, std::span<const VkBufferCopy> copies);
void CopyBuffer(VkCommandBuffer commands, VkBuffer source, std::uint64_t from, VkBuffer destination, std::uint64_t to, std::uint64_t bytes);
void FillBuffer(VkCommandBuffer commands, VkBuffer destination, std::uint64_t offset, std::uint64_t bytes, std::uint32_t word);
void UpdateBuffer(VkCommandBuffer commands, VkBuffer destination, std::uint64_t offset, std::span<const std::byte> bytes);

}

#endif
