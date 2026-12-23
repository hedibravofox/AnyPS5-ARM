#pragma once

#include "prx/libSceAgcDriver/Execution/include/MetalBuffers.hpp"

namespace AgcDriver::Metal {

struct TestHooks {
    bool (*hideDevices)() = nullptr;
    bool (*makeBuffer)(VkDevice device, std::uint64_t memoryBytes, std::uint64_t bufferBytes, VkBufferUsageFlags usage, std::uint32_t memoryType, MadeBuffer& made, VkResult& result) = nullptr;
    bool (*importHostBuffer)(VkDevice device, void* host, std::uint64_t bytes, VkBufferUsageFlags usage, std::uint32_t memoryType, MadeBuffer& made, VkResult& result) = nullptr;
    bool (*bindBuffer)(VkDevice device, VkDeviceMemory memory, std::uint64_t offset, std::uint64_t bufferBytes, VkBufferUsageFlags usage, VkBuffer& buffer, VkResult& result) = nullptr;
    bool (*bufferAddress)(VkDevice device, VkBuffer buffer, VkDeviceAddress& address) = nullptr;
    bool (*destroyBuffer)(VkDevice device, VkBuffer buffer) = nullptr;
    bool (*freeMemory)(VkDevice device, VkDeviceMemory memory) = nullptr;
    bool (*memoryBarrier)(VkCommandBuffer commands, VkPipelineStageFlags sourceStages, VkPipelineStageFlags destinationStages, VkAccessFlags sourceAccess, VkAccessFlags destinationAccess) = nullptr;
    bool (*copyBuffer)(VkCommandBuffer commands, VkBuffer source, VkBuffer destination, std::span<const VkBufferCopy> copies) = nullptr;
    bool (*fillBuffer)(VkCommandBuffer commands, VkBuffer destination, std::uint64_t offset, std::uint64_t bytes, std::uint32_t word) = nullptr;
    bool (*updateBuffer)(VkCommandBuffer commands, VkBuffer destination, std::uint64_t offset, std::span<const std::byte> bytes) = nullptr;
};

inline constexpr const char* TestHooksSymbol = "aps5_metal_test_hooks";

using FindTestHooks = const TestHooks* (*)();

const TestHooks* ActiveTestHooks();

}
