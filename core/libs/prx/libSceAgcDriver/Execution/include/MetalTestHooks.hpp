#pragma once

#include "prx/libSceAgcDriver/Execution/include/MetalBuffers.hpp"

namespace AgcDriver::Metal {

struct TestHooks {
    bool (*hideDevices)() = nullptr;
    bool (*makeBuffer)(VkDevice device, std::uint64_t memoryBytes, std::uint64_t bufferBytes, VkBufferUsageFlags usage, std::uint32_t memoryType, MadeBuffer& made, VkResult& result) = nullptr;
};

inline constexpr const char* TestHooksSymbol = "aps5_metal_test_hooks";

using FindTestHooks = const TestHooks* (*)();

const TestHooks* ActiveTestHooks();

}
