#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_TESTS_METALBUFFERDOUBLE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_TESTS_METALBUFFERDOUBLE_HPP

#ifdef __APPLE__
#include "prx/libSceAgcDriver/Execution/include/MetalTestHooks.hpp"
#include <algorithm>
#include <cstdint>
#include <map>
#include <mutex>
#include <utility>

inline bool MakeBufferThroughProcs(PFN_vkGetDeviceProcAddr proc, VkDevice device, std::uint64_t memoryBytes, std::uint64_t bufferBytes, VkBufferUsageFlags usage, std::uint32_t memoryType, std::uint32_t hostVisibleTypes, AgcDriver::Metal::MadeBuffer& made, VkResult& result) {
    const auto function = [&]<typename TFunction>(const char* name) { return reinterpret_cast<TFunction>(proc(device, name)); };
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = bufferBytes;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer buffer = VK_NULL_HANDLE;
    result = function.template operator()<PFN_vkCreateBuffer>("vkCreateBuffer")(device, &info, nullptr, &buffer);
    if (result != VK_SUCCESS) return true;
    VkMemoryRequirements requirements{};
    function.template operator()<PFN_vkGetBufferMemoryRequirements>("vkGetBufferMemoryRequirements")(device, buffer, &requirements);
    const bool addressable = (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) != 0;
    const VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, nullptr, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0};
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    if (addressable) allocation.pNext = &flags;
    allocation.allocationSize = std::max<VkDeviceSize>(memoryBytes, requirements.size);
    allocation.memoryTypeIndex = memoryType;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    result = function.template operator()<PFN_vkAllocateMemory>("vkAllocateMemory")(device, &allocation, nullptr, &memory);
    const bool allocated = result == VK_SUCCESS;
    if (result == VK_SUCCESS) result = function.template operator()<PFN_vkBindBufferMemory>("vkBindBufferMemory")(device, buffer, memory, 0);
    void* contents = nullptr;
    if (result == VK_SUCCESS && memoryType < 32u && (hostVisibleTypes & (1u << memoryType)) != 0) result = function.template operator()<PFN_vkMapMemory>("vkMapMemory")(device, memory, 0, VK_WHOLE_SIZE, 0, &contents);
    if (result != VK_SUCCESS) {
        function.template operator()<PFN_vkDestroyBuffer>("vkDestroyBuffer")(device, buffer, nullptr);
        if (allocated) function.template operator()<PFN_vkFreeMemory>("vkFreeMemory")(device, memory, nullptr);
        return true;
    }
    made.buffer = buffer;
    made.memory = memory;
    made.contents = contents;
    made.bytes = allocation.allocationSize;
    made.address = 0;
    if (addressable) {
        const VkBufferDeviceAddressInfo address{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, buffer};
        made.address = function.template operator()<PFN_vkGetBufferDeviceAddressKHR>("vkGetBufferDeviceAddressKHR")(device, &address);
    }
    return true;
}

struct MockBufferDevice {
    PFN_vkGetDeviceProcAddr proc = nullptr;
    std::uint32_t hostVisibleTypes = ~0u;
};

struct MockBufferDevices {
    std::mutex mutex;
    std::map<VkDevice, MockBufferDevice> procs;
};

inline MockBufferDevices& RegisteredMockBufferDevices() {
    static MockBufferDevices devices;
    return devices;
}

inline void RegisterMockBufferDevice(VkDevice device, PFN_vkGetDeviceProcAddr proc, std::uint32_t hostVisibleTypes = ~0u) {
    auto& devices = RegisteredMockBufferDevices();
    std::lock_guard lock(devices.mutex);
    devices.procs[device] = {proc, hostVisibleTypes};
}

struct NativeBufferRoute {
    PFN_vkGetDeviceProcAddr proc = nullptr;
    std::uint32_t hostVisibleTypes = 0;
};

inline NativeBufferRoute& RoutedNativeBuffers() {
    static NativeBufferRoute route;
    return route;
}

struct MockNativeBufferScope {
    MockNativeBufferScope(PFN_vkGetDeviceProcAddr proc, std::uint32_t hostVisibleTypes) : previous(std::exchange(RoutedNativeBuffers(), {proc, hostVisibleTypes})) {}
    ~MockNativeBufferScope() { RoutedNativeBuffers() = previous; }
    MockNativeBufferScope(const MockNativeBufferScope&) = delete;
    MockNativeBufferScope& operator=(const MockNativeBufferScope&) = delete;
    NativeBufferRoute previous;
};

inline bool NativeBufferRouted(VkDevice device, MockBufferDevice& mock) {
    const auto route = RoutedNativeBuffers();
    if (route.proc == nullptr || reinterpret_cast<std::uintptr_t>(device) < (std::uintptr_t{1} << 32u)) return false;
    mock = {route.proc, route.hostVisibleTypes};
    return true;
}

template<PFN_vkGetDeviceProcAddr Proc, std::uint32_t HostVisibleTypes = ~0u>
const AgcDriver::Metal::TestHooks* MockBufferHooks() {
    static const AgcDriver::Metal::TestHooks hooks{nullptr, +[](VkDevice device, std::uint64_t memoryBytes, std::uint64_t bufferBytes, VkBufferUsageFlags usage, std::uint32_t memoryType, AgcDriver::Metal::MadeBuffer& made, VkResult& result) {
        MockBufferDevice mock{reinterpret_cast<std::uintptr_t>(device) < (std::uintptr_t{1} << 32u) ? Proc : nullptr, HostVisibleTypes};
        if (NativeBufferRouted(device, mock)) return MakeBufferThroughProcs(mock.proc, device, memoryBytes, bufferBytes, usage, memoryType, mock.hostVisibleTypes, made, result);
        {
            auto& devices = RegisteredMockBufferDevices();
            std::lock_guard lock(devices.mutex);
            if (const auto found = devices.procs.find(device); found != devices.procs.end()) mock = found->second;
        }
        if (mock.proc == nullptr) return false;
        return MakeBufferThroughProcs(mock.proc, device, memoryBytes, bufferBytes, usage, memoryType, mock.hostVisibleTypes, made, result);
    }};
    return &hooks;
}

#endif
#endif
