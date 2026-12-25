#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_TESTS_METALBUFFERDOUBLE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_TESTS_METALBUFFERDOUBLE_HPP

#include "prx/libSceAgcDriver/Execution/include/MetalTestHooks.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <map>
#include <type_traits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <span>
#include <utility>
#include <vector>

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

inline bool IsMockHandle(const void* handle) {
    return reinterpret_cast<std::uintptr_t>(handle) < (std::uintptr_t{1} << 32u);
}

inline bool IsMockDevice(VkDevice device) {
    if (IsMockHandle(device)) return true;
    auto& devices = RegisteredMockBufferDevices();
    std::lock_guard lock(devices.mutex);
    return devices.procs.contains(device);
}

inline std::atomic<PFN_vkGetDeviceProcAddr>& MockCommandProc() {
    static std::atomic<PFN_vkGetDeviceProcAddr> proc{nullptr};
    return proc;
}

struct MockCommandProcScope {
    explicit MockCommandProcScope(PFN_vkGetDeviceProcAddr proc) { MockCommandProc().store(proc); }
    ~MockCommandProcScope() { MockCommandProc().store(nullptr); }
    MockCommandProcScope(const MockCommandProcScope&) = delete;
    MockCommandProcScope& operator=(const MockCommandProcScope&) = delete;
};

inline std::atomic<PFN_vkGetDeviceProcAddr>& MockDeviceProc() {
    static std::atomic<PFN_vkGetDeviceProcAddr> proc{nullptr};
    return proc;
}

struct MockDeviceProcScope {
    explicit MockDeviceProcScope(PFN_vkGetDeviceProcAddr proc) { MockDeviceProc().store(proc); }
    ~MockDeviceProcScope() { MockDeviceProc().store(nullptr); }
    MockDeviceProcScope(const MockDeviceProcScope&) = delete;
    MockDeviceProcScope& operator=(const MockDeviceProcScope&) = delete;
};

inline std::atomic<PFN_vkGetDeviceProcAddr>& MockNativeProc() {
    static std::atomic<PFN_vkGetDeviceProcAddr> proc{nullptr};
    return proc;
}

struct MockNativeProcScope {
    explicit MockNativeProcScope(PFN_vkGetDeviceProcAddr proc) : previous(MockNativeProc().exchange(proc)) {}
    ~MockNativeProcScope() { MockNativeProc().store(previous); }
    PFN_vkGetDeviceProcAddr previous;
    MockNativeProcScope(const MockNativeProcScope&) = delete;
    MockNativeProcScope& operator=(const MockNativeProcScope&) = delete;
};

struct MockProcScope {
    explicit MockProcScope(PFN_vkGetDeviceProcAddr proc) : commands(proc), natives(proc) {}
    MockCommandProcScope commands;
    MockNativeProcScope natives;
};

inline constexpr std::uintptr_t UndefinedImportHandle = 0xdeadbeef;

struct ImportFailureInjection {
    std::atomic<VkResult> next{VK_SUCCESS};
    std::atomic<unsigned> injected{0};
    std::atomic<unsigned> invalidReleases{0};
};

inline ImportFailureInjection& ImportFailures() {
    static ImportFailureInjection failures;
    return failures;
}

inline bool ReleasesUndefinedImportHandle(const void* handle) {
    if (reinterpret_cast<std::uintptr_t>(handle) != UndefinedImportHandle) return false;
    ImportFailures().invalidReleases.fetch_add(1);
    return true;
}

inline bool ImportHostBufferThroughProcs(PFN_vkGetDeviceProcAddr proc, VkDevice device, void* host, std::uint64_t bytes, VkBufferUsageFlags usage, std::uint32_t memoryType, AgcDriver::Metal::MadeBuffer& made, VkResult& result) {
    const auto function = [&]<typename TFunction>(const char* name) { return reinterpret_cast<TFunction>(proc(device, name)); };
    const VkExternalMemoryBufferCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, nullptr, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT};
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &external};
    info.size = bytes;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer buffer = VK_NULL_HANDLE;
    if ((result = function.template operator()<PFN_vkCreateBuffer>("vkCreateBuffer")(device, &info, nullptr, &buffer)) != VK_SUCCESS) return true;
    const VkImportMemoryHostPointerInfoEXT import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT, nullptr, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, host};
    const VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, &import, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0};
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &flags};
    allocation.allocationSize = bytes;
    allocation.memoryTypeIndex = memoryType;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    if ((result = function.template operator()<PFN_vkAllocateMemory>("vkAllocateMemory")(device, &allocation, nullptr, &memory)) != VK_SUCCESS) {
        function.template operator()<PFN_vkDestroyBuffer>("vkDestroyBuffer")(device, buffer, nullptr);
        return true;
    }
    if ((result = function.template operator()<PFN_vkBindBufferMemory>("vkBindBufferMemory")(device, buffer, memory, 0)) != VK_SUCCESS) {
        function.template operator()<PFN_vkDestroyBuffer>("vkDestroyBuffer")(device, buffer, nullptr);
        function.template operator()<PFN_vkFreeMemory>("vkFreeMemory")(device, memory, nullptr);
        return true;
    }
    const VkBufferDeviceAddressInfo address{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, buffer};
    made.buffer = buffer;
    made.memory = memory;
    made.contents = host;
    made.bytes = bytes;
    const auto addressOf = function.template operator()<PFN_vkGetBufferDeviceAddressKHR>("vkGetBufferDeviceAddressKHR");
    made.address = addressOf != nullptr ? addressOf(device, &address) : 0;
    return true;
}

inline bool RoutedCommands(VkCommandBuffer commands) {
    return IsMockHandle(commands) || MockCommandProc().load() != nullptr;
}

template<typename TFunction>
TFunction MockCommand(PFN_vkGetDeviceProcAddr fallback, const char* name) {
    const auto chosen = MockCommandProc().load();
    const auto found = reinterpret_cast<TFunction>((chosen != nullptr ? chosen : fallback)(VK_NULL_HANDLE, name));
    if (found == nullptr) throw std::logic_error(std::string("the mock command proc has no ") + name);
    return found;
}

inline bool& InRoutedCommand() {
    thread_local bool inside = false;
    return inside;
}

struct RoutedCommandGuard {
    RoutedCommandGuard() { InRoutedCommand() = true; }
    ~RoutedCommandGuard() { InRoutedCommand() = false; }
    RoutedCommandGuard(const RoutedCommandGuard&) = delete;
    RoutedCommandGuard& operator=(const RoutedCommandGuard&) = delete;
};

struct ObservedCommands {
    PFN_vkCmdBindPipeline cmdBindPipeline = nullptr;
    PFN_vkCmdSetViewport cmdSetViewport = nullptr;
    PFN_vkCmdSetScissor cmdSetScissor = nullptr;
    PFN_vkCmdSetDepthBounds cmdSetDepthBounds = nullptr;
    PFN_vkCmdSetDepthBias cmdSetDepthBias = nullptr;
    PFN_vkCmdSetCullModeEXT cmdSetCullMode = nullptr;
    PFN_vkCmdSetFrontFaceEXT cmdSetFrontFace = nullptr;
    PFN_vkCmdSetDepthTestEnableEXT cmdSetDepthTestEnable = nullptr;
    PFN_vkCmdSetDepthBiasEnableEXT cmdSetDepthBiasEnable = nullptr;
    PFN_vkCmdSetDepthWriteEnableEXT cmdSetDepthWriteEnable = nullptr;
    PFN_vkCmdSetDepthCompareOpEXT cmdSetDepthCompareOp = nullptr;
    PFN_vkCmdSetDepthBoundsTestEnableEXT cmdSetDepthBoundsTestEnable = nullptr;
    PFN_vkCmdSetStencilTestEnableEXT cmdSetStencilTestEnable = nullptr;
    PFN_vkCmdSetStencilOpEXT cmdSetStencilOp = nullptr;
    PFN_vkCmdSetStencilCompareMask cmdSetStencilCompareMask = nullptr;
    PFN_vkCmdSetStencilWriteMask cmdSetStencilWriteMask = nullptr;
    PFN_vkCmdSetStencilReference cmdSetStencilReference = nullptr;
    PFN_vkCmdBindVertexBuffers cmdBindVertexBuffers = nullptr;
    PFN_vkCmdBindIndexBuffer cmdBindIndexBuffer = nullptr;
    PFN_vkCmdDraw cmdDraw = nullptr;
    PFN_vkCmdDrawIndexed cmdDrawIndexed = nullptr;
    PFN_vkCmdDrawIndirect cmdDrawIndirect = nullptr;
    PFN_vkCmdDrawIndexedIndirect cmdDrawIndexedIndirect = nullptr;
    PFN_vkUpdateDescriptorSets updateDescriptorSets = nullptr;
    PFN_vkAllocateDescriptorSets allocateDescriptorSets = nullptr;
};

inline std::atomic<const ObservedCommands*>& ObservedFunctions() {
    static std::atomic<const ObservedCommands*> functions{nullptr};
    return functions;
}

struct ObservedFunctionsScope {
    explicit ObservedFunctionsScope(const ObservedCommands* functions) { ObservedFunctions().store(functions); }
    ~ObservedFunctionsScope() { ObservedFunctions().store(nullptr); }
    ObservedFunctionsScope(const ObservedFunctionsScope&) = delete;
    ObservedFunctionsScope& operator=(const ObservedFunctionsScope&) = delete;
};

using PassObserver = void (*)(const AgcDriver::Metal::PassTargets& targets);

inline PassObserver& BegunPassObserver() {
    static thread_local PassObserver observer = nullptr;
    return observer;
}

template<typename TFunction, typename... TArguments>
bool RouteUnobservedCommand(PFN_vkGetDeviceProcAddr fallback, const char* name, VkCommandBuffer commands, TArguments... arguments) {
    if (InRoutedCommand() || !RoutedCommands(commands)) return false;
    const auto chosen = MockCommandProc().load();
    const auto proc = chosen != nullptr ? chosen : fallback;
    const auto found = proc == nullptr ? nullptr : reinterpret_cast<TFunction>(proc(VK_NULL_HANDLE, name));
    if (found == nullptr) {
        if (IsMockHandle(commands)) throw std::logic_error(std::string("the mock command proc has no ") + name);
        return false;
    }
    const RoutedCommandGuard routing;
    found(commands, arguments...);
    return true;
}

template<typename TFunction, typename TMember, typename... TArguments>
bool RouteCommand(PFN_vkGetDeviceProcAddr fallback, const char* name, TMember ObservedCommands::*member, VkCommandBuffer commands, TArguments... arguments) {
    if (InRoutedCommand()) return false;
    if (const auto* observed = ObservedFunctions().load(); observed != nullptr) {
        if (const TFunction found = observed->*member; found != nullptr) {
            const RoutedCommandGuard routing;
            found(commands, arguments...);
            return true;
        }
    }
    if (!RoutedCommands(commands)) return false;
    const auto chosen = MockCommandProc().load();
    const auto proc = chosen != nullptr ? chosen : fallback;
    const auto found = proc == nullptr ? nullptr : reinterpret_cast<TFunction>(proc(VK_NULL_HANDLE, name));
    if (found == nullptr) {
        if (IsMockHandle(commands)) throw std::logic_error(std::string("the mock command proc has no ") + name);
        return false;
    }
    const RoutedCommandGuard routing;
    found(commands, arguments...);
    return true;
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

template<typename TFunction>
TFunction CachedMockFunction(PFN_vkGetDeviceProcAddr proc, VkDevice device, const char* name) {
    static std::mutex mutex;
    static std::map<PFN_vkGetDeviceProcAddr, TFunction> found;
    std::lock_guard lock(mutex);
    if (const auto cached = found.find(proc); cached != found.end()) return cached->second;
    return found[proc] = reinterpret_cast<TFunction>(proc(device, name));
}

template<PFN_vkGetDeviceProcAddr Proc, std::uint32_t HostVisibleTypes>
MockBufferDevice MockDeviceOf(VkDevice device) {
    if (MockBufferDevice route; NativeBufferRouted(device, route)) return route;
    MockBufferDevice mock{IsMockHandle(device) ? Proc : nullptr, HostVisibleTypes};
    {
        auto& devices = RegisteredMockBufferDevices();
        std::lock_guard lock(devices.mutex);
        if (const auto found = devices.procs.find(device); found != devices.procs.end()) mock = found->second;
    }
    if (const auto chosen = MockDeviceProc().load(); chosen != nullptr && mock.proc != nullptr) mock.proc = chosen;
    return mock;
}

template<PFN_vkGetDeviceProcAddr Proc, std::uint32_t HostVisibleTypes>
MockBufferDevice ObservedDeviceOf(VkDevice device) {
    if (const auto chosen = MockDeviceProc().load(); chosen != nullptr) return {chosen, HostVisibleTypes};
    return MockDeviceOf<Proc, HostVisibleTypes>(device);
}

inline PFN_vkVoidFunction ObservedDeviceFunction(const char* name) {
    const auto* observed = ObservedFunctions().load();
    if (observed == nullptr) return nullptr;
    const std::string_view wanted(name);
    PFN_vkVoidFunction found = nullptr;
    if (wanted == "vkUpdateDescriptorSets") found = reinterpret_cast<PFN_vkVoidFunction>(observed->updateDescriptorSets);
    else if (wanted == "vkAllocateDescriptorSets") found = reinterpret_cast<PFN_vkVoidFunction>(observed->allocateDescriptorSets);
    if (found == nullptr || found == AgcDriver::Metal::NativeDeviceFunction(name)) return nullptr;
    return found;
}

template<PFN_vkGetDeviceProcAddr Proc, std::uint32_t HostVisibleTypes>
PFN_vkVoidFunction RoutedDeviceFunction(VkDevice device, const char* name) {
    if (const auto observed = ObservedDeviceFunction(name); observed != nullptr) return observed;
    if (const auto chosen = MockNativeProc().load(); chosen != nullptr) return chosen(device, name);
    if (const auto chosen = MockDeviceProc().load(); chosen != nullptr) return chosen(device, name);
    if (const auto chosen = MockCommandProc().load(); chosen != nullptr) return chosen(device, name);
    const auto mock = MockDeviceOf<Proc, HostVisibleTypes>(device);
    if (mock.proc == nullptr) return nullptr;
    const auto found = mock.proc(device, name);
    if (found == nullptr) throw std::logic_error(std::string("the mock device proc has no ") + name);
    return found;
}

template<PFN_vkGetDeviceProcAddr Proc>
PFN_vkVoidFunction RoutedHandleFunction(const void* handle, const char* name) {
    auto chosen = MockNativeProc().load();
    if (chosen == nullptr) chosen = MockCommandProc().load();
    if (chosen == nullptr) chosen = MockDeviceProc().load();
    if (chosen == nullptr && IsMockHandle(handle)) chosen = Proc;
    if (chosen == nullptr) return nullptr;
    const auto found = chosen(VK_NULL_HANDLE, name);
    if (found == nullptr) throw std::logic_error(std::string("the mock command proc has no ") + name);
    return found;
}

template<typename TFunction, PFN_vkGetDeviceProcAddr Proc, std::uint32_t HostVisibleTypes, typename... TArguments>
bool RouteDeviceCall(VkDevice device, const char* name, VkResult* result, TArguments... arguments) {
    const auto found = RoutedDeviceFunction<Proc, HostVisibleTypes>(device, name);
    if (found == nullptr) return false;
    if constexpr (std::is_same_v<decltype(reinterpret_cast<TFunction>(found)(arguments...)), void>) {
        reinterpret_cast<TFunction>(found)(arguments...);
    } else {
        *result = reinterpret_cast<TFunction>(found)(arguments...);
    }
    return true;
}

inline std::atomic<const AgcDriver::Metal::TestHooks*>& SubmitObserver() {
    static std::atomic<const AgcDriver::Metal::TestHooks*> hooks{nullptr};
    return hooks;
}

struct SubmitObserverScope {
    explicit SubmitObserverScope(const AgcDriver::Metal::TestHooks& hooks) : previous(SubmitObserver().exchange(&hooks)) {}
    ~SubmitObserverScope() { SubmitObserver().store(previous); }
    SubmitObserverScope(const SubmitObserverScope&) = delete;
    SubmitObserverScope& operator=(const SubmitObserverScope&) = delete;
    const AgcDriver::Metal::TestHooks* previous;
};

inline bool& InObservedSubmit() {
    thread_local bool inside = false;
    return inside;
}

struct ObservedSubmitGuard {
    ObservedSubmitGuard() : previous(std::exchange(InObservedSubmit(), true)) {}
    ~ObservedSubmitGuard() { InObservedSubmit() = previous; }
    ObservedSubmitGuard(const ObservedSubmitGuard&) = delete;
    ObservedSubmitGuard& operator=(const ObservedSubmitGuard&) = delete;
    bool previous;
};

template<auto Member, typename... TArguments>
bool ObserveSubmit(TArguments&&... arguments) {
    if (InObservedSubmit()) return false;
    const auto* observer = SubmitObserver().load();
    return observer != nullptr && observer->*Member != nullptr && (observer->*Member)(std::forward<TArguments>(arguments)...);
}

struct RoutedList {
    VkDevice device = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
};

struct RoutedSubmission {
    std::uint64_t serial = 0;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    RoutedList list;
};

struct RoutedQueue {
    std::uint64_t submitted = 0;
    std::uint64_t reached = 0;
    bool lost = false;
    std::vector<RoutedSubmission> pending;
    void Reach(std::uint64_t serial) {
        reached = std::max(reached, serial);
        std::erase_if(pending, [&](const RoutedSubmission& submission) { return submission.serial <= reached; });
    }
};

struct RoutedSubmits {
    std::recursive_mutex mutex;
    std::map<VkCommandBuffer, RoutedList> lists;
    std::map<VkQueue, RoutedQueue> queues;
};

inline RoutedSubmits& RoutedSubmitState() {
    static RoutedSubmits state;
    return state;
}

inline void CheckRoutedSubmit(VkResult result, const char* name) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string("mock submit queue: ") + name + ": Vulkan result " + std::to_string(result));
}

template<PFN_vkGetDeviceProcAddr Proc, std::uint32_t HostVisibleTypes>
struct RoutedSubmitCalls {
    template<typename TFunction>
    static TFunction Of(VkDevice device, const char* name) {
        const auto found = reinterpret_cast<TFunction>(RoutedDeviceFunction<Proc, HostVisibleTypes>(device, name));
        if (found == nullptr) throw std::logic_error(std::string("the mock device proc has no ") + name);
        return found;
    }

    static bool Make(VkDevice device, VkCommandBuffer& commands) {
        if (!IsMockDevice(device)) return false;
        VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocation.commandBufferCount = 1;
        VkCommandBuffer made = VK_NULL_HANDLE;
        CheckRoutedSubmit(Of<PFN_vkAllocateCommandBuffers>(device, "vkAllocateCommandBuffers")(device, &allocation, &made), "vkAllocateCommandBuffers");
        RoutedList list{device};
        const VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (const auto result = Of<PFN_vkCreateFence>(device, "vkCreateFence")(device, &fence, nullptr, &list.fence); result != VK_SUCCESS) {
            Of<PFN_vkFreeCommandBuffers>(device, "vkFreeCommandBuffers")(device, VK_NULL_HANDLE, 1, &made);
            CheckRoutedSubmit(result, "vkCreateFence");
        }
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (const auto result = Of<PFN_vkBeginCommandBuffer>(device, "vkBeginCommandBuffer")(made, &begin); result != VK_SUCCESS) {
            Free(made, list);
            CheckRoutedSubmit(result, "vkBeginCommandBuffer");
        }
        auto& state = RoutedSubmitState();
        std::lock_guard lock(state.mutex);
        state.lists.insert_or_assign(made, list);
        commands = made;
        return true;
    }

    static void Free(VkCommandBuffer commands, const RoutedList& list) {
        Of<PFN_vkFreeCommandBuffers>(list.device, "vkFreeCommandBuffers")(list.device, VK_NULL_HANDLE, 1, &commands);
        Of<PFN_vkDestroyFence>(list.device, "vkDestroyFence")(list.device, list.fence, nullptr);
    }

    static bool Destroy(VkCommandBuffer commands) {
        auto& state = RoutedSubmitState();
        std::lock_guard lock(state.mutex);
        const auto found = state.lists.find(commands);
        if (found == state.lists.end()) return false;
        const auto list = found->second;
        state.lists.erase(found);
        for (auto& [queue, routed] : state.queues) std::erase_if(routed.pending, [&](const RoutedSubmission& submission) { return submission.commands == commands; });
        Free(commands, list);
        return true;
    }

    static bool Submit(VkQueue queue, std::span<const VkCommandBuffer> lists, std::span<const AgcDriver::Metal::SubmitPoint> waits, std::span<const AgcDriver::Metal::SubmitPoint> signals, AgcDriver::Metal::QueueSerial& serial) {
        if (!IsMockHandle(queue)) return false;
        if (lists.empty() || !signals.empty()) throw std::logic_error("the mock submit queue takes at least one list and no signals");
        auto& state = RoutedSubmitState();
        std::lock_guard lock(state.mutex);
        const auto list = state.lists.at(lists.back());
        for (const auto commands : lists) CheckRoutedSubmit(Of<PFN_vkEndCommandBuffer>(list.device, "vkEndCommandBuffer")(commands), "vkEndCommandBuffer");
        VkSubmitInfo submission{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submission.commandBufferCount = static_cast<std::uint32_t>(lists.size());
        submission.pCommandBuffers = lists.data();
        std::vector<VkSemaphore> semaphores;
        std::vector<std::uint64_t> values;
        for (const auto& wait : waits) {
            semaphores.push_back(wait.semaphore);
            values.push_back(wait.value);
        }
        const std::vector<VkPipelineStageFlags> stages(waits.size(), VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
        VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
        timeline.waitSemaphoreValueCount = static_cast<std::uint32_t>(values.size());
        timeline.pWaitSemaphoreValues = values.data();
        if (!waits.empty()) {
            submission.pNext = &timeline;
            submission.waitSemaphoreCount = static_cast<std::uint32_t>(semaphores.size());
            submission.pWaitSemaphores = semaphores.data();
            submission.pWaitDstStageMask = stages.data();
        }
        auto& routed = state.queues[queue];
        const auto result = Of<PFN_vkQueueSubmit>(list.device, "vkQueueSubmit")(queue, 1, &submission, list.fence);
        routed.lost = result == VK_ERROR_DEVICE_LOST;
        CheckRoutedSubmit(result, "vkQueueSubmit");
        serial = {++routed.submitted};
        routed.pending.push_back({serial.value, lists.back(), list});
        return true;
    }

    static bool Last(VkQueue queue, AgcDriver::Metal::QueueSerial& serial) {
        if (!IsMockHandle(queue)) return false;
        auto& state = RoutedSubmitState();
        std::lock_guard lock(state.mutex);
        serial = {state.queues[queue].submitted};
        return true;
    }

    static bool Reached(VkQueue queue, AgcDriver::Metal::QueueSerial& serial) {
        if (!IsMockHandle(queue)) return false;
        auto& state = RoutedSubmitState();
        std::lock_guard lock(state.mutex);
        auto& routed = state.queues[queue];
        while (!routed.pending.empty()) {
            const auto first = routed.pending.front();
            if (Of<PFN_vkGetFenceStatus>(first.list.device, "vkGetFenceStatus")(first.list.device, first.list.fence) != VK_SUCCESS) break;
            routed.Reach(first.serial);
        }
        serial = {routed.pending.empty() ? routed.submitted : routed.reached};
        return true;
    }

    static bool Wait(VkQueue queue, AgcDriver::Metal::QueueSerial serial, std::uint64_t timeout, AgcDriver::Metal::QueueWait& outcome) {
        if (!IsMockHandle(queue)) return false;
        auto& state = RoutedSubmitState();
        std::lock_guard lock(state.mutex);
        auto& routed = state.queues[queue];
        outcome = AgcDriver::Metal::QueueWait::Reached;
        const auto found = std::find_if(routed.pending.begin(), routed.pending.end(), [&](const RoutedSubmission& submission) { return submission.serial == serial.value; });
        if (found == routed.pending.end()) return true;
        const auto result = Of<PFN_vkWaitForFences>(found->list.device, "vkWaitForFences")(found->list.device, 1, &found->list.fence, VK_TRUE, timeout);
        if (result == VK_SUCCESS) routed.Reach(serial.value);
        else outcome = result == VK_TIMEOUT ? AgcDriver::Metal::QueueWait::TimedOut : AgcDriver::Metal::QueueWait::Lost;
        return true;
    }

    static bool Idle(VkQueue queue, AgcDriver::Metal::QueueWait& outcome) {
        if (!IsMockHandle(queue)) return false;
        const auto result = reinterpret_cast<PFN_vkQueueWaitIdle>(RoutedHandleFunction<Proc>(queue, "vkQueueWaitIdle"))(queue);
        if (result != VK_ERROR_DEVICE_LOST) CheckRoutedSubmit(result, "vkQueueWaitIdle");
        outcome = result == VK_SUCCESS ? AgcDriver::Metal::QueueWait::Reached : AgcDriver::Metal::QueueWait::Lost;
        auto& state = RoutedSubmitState();
        std::lock_guard lock(state.mutex);
        auto& routed = state.queues[queue];
        if (result == VK_SUCCESS) routed.Reach(routed.submitted);
        return true;
    }
};

template<PFN_vkGetDeviceProcAddr Proc, std::uint32_t HostVisibleTypes = ~0u>
const AgcDriver::Metal::TestHooks* MockBufferHooks() {
    static const AgcDriver::Metal::TestHooks hooks{
        .deviceFunction = &RoutedDeviceFunction<Proc, HostVisibleTypes>,
        .commandFunction = +[](VkCommandBuffer commands, const char* name) { return RoutedHandleFunction<Proc>(commands, name); },
        .queueFunction = +[](VkQueue queue, const char* name) { return RoutedHandleFunction<Proc>(queue, name); },
        .makeBuffer = +[](VkDevice device, std::uint64_t memoryBytes, std::uint64_t bufferBytes, VkBufferUsageFlags usage, std::uint32_t memoryType, AgcDriver::Metal::MadeBuffer& made, VkResult& result) {
            const auto mock = MockDeviceOf<Proc, HostVisibleTypes>(device);
            if (mock.proc == nullptr) return false;
            return MakeBufferThroughProcs(mock.proc, device, memoryBytes, bufferBytes, usage, memoryType, mock.hostVisibleTypes, made, result);
        },
        .importHostBuffer = +[](VkDevice device, void* host, std::uint64_t bytes, VkBufferUsageFlags usage, std::uint32_t memoryType, AgcDriver::Metal::MadeBuffer& made, VkResult& result) {
            if (const auto injected = ImportFailures().next.exchange(VK_SUCCESS); injected != VK_SUCCESS) {
                ImportFailures().injected.fetch_add(1);
                made.buffer = reinterpret_cast<VkBuffer>(UndefinedImportHandle);
                made.memory = reinterpret_cast<VkDeviceMemory>(UndefinedImportHandle);
                result = injected;
                return true;
            }
            const auto mock = ObservedDeviceOf<Proc, HostVisibleTypes>(device);
            if (mock.proc == nullptr) return false;
            return ImportHostBufferThroughProcs(mock.proc, device, host, bytes, usage, memoryType, made, result);
        },
        .bindBuffer = +[](VkDevice device, VkDeviceMemory memory, std::uint64_t offset, std::uint64_t bufferBytes, VkBufferUsageFlags usage, VkBuffer& buffer, VkResult& result) {
            const auto mock = MockDeviceOf<Proc, HostVisibleTypes>(device);
            if (mock.proc == nullptr) return false;
            VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            info.size = bufferBytes;
            info.usage = usage;
            info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            result = CachedMockFunction<PFN_vkCreateBuffer>(mock.proc, device, "vkCreateBuffer")(device, &info, nullptr, &buffer);
            if (result != VK_SUCCESS) return true;
            result = CachedMockFunction<PFN_vkBindBufferMemory>(mock.proc, device, "vkBindBufferMemory")(device, buffer, memory, offset);
            if (result != VK_SUCCESS) CachedMockFunction<PFN_vkDestroyBuffer>(mock.proc, device, "vkDestroyBuffer")(device, buffer, nullptr);
            return true;
        },
        .bufferAddress = +[](VkDevice device, VkBuffer buffer, VkDeviceAddress& address) {
            const auto mock = MockDeviceOf<Proc, HostVisibleTypes>(device);
            if (mock.proc == nullptr) return false;
            const VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, buffer};
            address = CachedMockFunction<PFN_vkGetBufferDeviceAddressKHR>(mock.proc, device, "vkGetBufferDeviceAddressKHR")(device, &info);
            return true;
        },
        .destroyBuffer = +[](VkDevice device, VkBuffer buffer) {
            if (!IsMockHandle(device) && ReleasesUndefinedImportHandle(buffer)) return true;
            const auto mock = ObservedDeviceOf<Proc, HostVisibleTypes>(device);
            if (mock.proc == nullptr) return false;
            CachedMockFunction<PFN_vkDestroyBuffer>(mock.proc, device, "vkDestroyBuffer")(device, buffer, nullptr);
            return true;
        },
        .freeMemory = +[](VkDevice device, VkDeviceMemory memory) {
            if (!IsMockHandle(device) && ReleasesUndefinedImportHandle(memory)) return true;
            const auto mock = ObservedDeviceOf<Proc, HostVisibleTypes>(device);
            if (mock.proc == nullptr) return false;
            CachedMockFunction<PFN_vkFreeMemory>(mock.proc, device, "vkFreeMemory")(device, memory, nullptr);
            return true;
        },
        .makeImage = +[](VkDevice device, const VkImageCreateInfo& info, VkImage& image, VkResult& result) {
            return RouteDeviceCall<PFN_vkCreateImage, Proc, HostVisibleTypes>(device, "vkCreateImage", &result, device, &info, static_cast<const VkAllocationCallbacks*>(nullptr), &image);
        },
        .imageRequirements = +[](VkDevice device, VkImage image, VkMemoryRequirements& requirements) {
            return RouteDeviceCall<PFN_vkGetImageMemoryRequirements, Proc, HostVisibleTypes>(device, "vkGetImageMemoryRequirements", nullptr, device, image, &requirements);
        },
        .bindImage = +[](VkDevice device, VkImage image, VkDeviceMemory memory, std::uint64_t offset, VkResult& result) {
            return RouteDeviceCall<PFN_vkBindImageMemory, Proc, HostVisibleTypes>(device, "vkBindImageMemory", &result, device, image, memory, static_cast<VkDeviceSize>(offset));
        },
        .makeImageView = +[](VkDevice device, const VkImageViewCreateInfo& info, VkImageView& view, VkResult& result) {
            return RouteDeviceCall<PFN_vkCreateImageView, Proc, HostVisibleTypes>(device, "vkCreateImageView", &result, device, &info, static_cast<const VkAllocationCallbacks*>(nullptr), &view);
        },
        .makeSampler = +[](VkDevice device, const VkSamplerCreateInfo& info, VkSampler& sampler, VkResult& result) {
            return RouteDeviceCall<PFN_vkCreateSampler, Proc, HostVisibleTypes>(device, "vkCreateSampler", &result, device, &info, static_cast<const VkAllocationCallbacks*>(nullptr), &sampler);
        },
        .destroyImage = +[](VkDevice device, VkImage image) {
            return RouteDeviceCall<PFN_vkDestroyImage, Proc, HostVisibleTypes>(device, "vkDestroyImage", nullptr, device, image, static_cast<const VkAllocationCallbacks*>(nullptr));
        },
        .destroyImageView = +[](VkDevice device, VkImageView view) {
            return RouteDeviceCall<PFN_vkDestroyImageView, Proc, HostVisibleTypes>(device, "vkDestroyImageView", nullptr, device, view, static_cast<const VkAllocationCallbacks*>(nullptr));
        },
        .destroySampler = +[](VkDevice device, VkSampler sampler) {
            return RouteDeviceCall<PFN_vkDestroySampler, Proc, HostVisibleTypes>(device, "vkDestroySampler", nullptr, device, sampler, static_cast<const VkAllocationCallbacks*>(nullptr));
        },
        .memoryBarrier = +[](VkCommandBuffer commands, VkPipelineStageFlags sourceStages, VkPipelineStageFlags destinationStages, VkAccessFlags sourceAccess, VkAccessFlags destinationAccess) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            const VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, sourceAccess, destinationAccess};
            MockCommand<PFN_vkCmdPipelineBarrier>(Proc, "vkCmdPipelineBarrier")(commands, sourceStages, destinationStages, 0, 1, &barrier, 0, nullptr, 0, nullptr);
            return true;
        },
        .copyBuffer = +[](VkCommandBuffer commands, VkBuffer source, VkBuffer destination, std::span<const VkBufferCopy> copies) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            MockCommand<PFN_vkCmdCopyBuffer>(Proc, "vkCmdCopyBuffer")(commands, source, destination, static_cast<std::uint32_t>(copies.size()), copies.data());
            return true;
        },
        .fillBuffer = +[](VkCommandBuffer commands, VkBuffer destination, std::uint64_t offset, std::uint64_t bytes, std::uint32_t word) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            MockCommand<PFN_vkCmdFillBuffer>(Proc, "vkCmdFillBuffer")(commands, destination, offset, bytes, word);
            return true;
        },
        .pipelineBarrier = +[](VkCommandBuffer commands, VkPipelineStageFlags sourceStages, VkPipelineStageFlags destinationStages, std::span<const VkMemoryBarrier> memory, std::span<const VkBufferMemoryBarrier> buffers, std::span<const VkImageMemoryBarrier> images) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            MockCommand<PFN_vkCmdPipelineBarrier>(Proc, "vkCmdPipelineBarrier")(commands, sourceStages, destinationStages, 0, static_cast<std::uint32_t>(memory.size()), memory.data(), static_cast<std::uint32_t>(buffers.size()), buffers.data(), static_cast<std::uint32_t>(images.size()), images.data());
            return true;
        },
        .copyBufferToImage = +[](VkCommandBuffer commands, VkBuffer source, VkImage destination, std::span<const VkBufferImageCopy> regions) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            MockCommand<PFN_vkCmdCopyBufferToImage>(Proc, "vkCmdCopyBufferToImage")(commands, source, destination, VK_IMAGE_LAYOUT_GENERAL, static_cast<std::uint32_t>(regions.size()), regions.data());
            return true;
        },
        .copyImageToBuffer = +[](VkCommandBuffer commands, VkImage source, VkBuffer destination, std::span<const VkBufferImageCopy> regions) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            MockCommand<PFN_vkCmdCopyImageToBuffer>(Proc, "vkCmdCopyImageToBuffer")(commands, source, VK_IMAGE_LAYOUT_GENERAL, destination, static_cast<std::uint32_t>(regions.size()), regions.data());
            return true;
        },
        .copyImage = +[](VkCommandBuffer commands, VkImage source, VkImage destination, std::span<const VkImageCopy> regions) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            MockCommand<PFN_vkCmdCopyImage>(Proc, "vkCmdCopyImage")(commands, source, VK_IMAGE_LAYOUT_GENERAL, destination, VK_IMAGE_LAYOUT_GENERAL, static_cast<std::uint32_t>(regions.size()), regions.data());
            return true;
        },
        .blitImage = +[](VkCommandBuffer commands, VkImage source, VkImage destination, std::span<const VkImageBlit> regions, VkFilter filter) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            MockCommand<PFN_vkCmdBlitImage>(Proc, "vkCmdBlitImage")(commands, source, VK_IMAGE_LAYOUT_GENERAL, destination, VK_IMAGE_LAYOUT_GENERAL, static_cast<std::uint32_t>(regions.size()), regions.data(), filter);
            return true;
        },
        .resolveImage = +[](VkCommandBuffer commands, VkImage source, VkImage destination, std::span<const VkImageResolve> regions) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            MockCommand<PFN_vkCmdResolveImage>(Proc, "vkCmdResolveImage")(commands, source, VK_IMAGE_LAYOUT_GENERAL, destination, VK_IMAGE_LAYOUT_GENERAL, static_cast<std::uint32_t>(regions.size()), regions.data());
            return true;
        },
        .clearColorImage = +[](VkCommandBuffer commands, VkImage image, const VkClearColorValue& color, std::span<const VkImageSubresourceRange> ranges) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            MockCommand<PFN_vkCmdClearColorImage>(Proc, "vkCmdClearColorImage")(commands, image, VK_IMAGE_LAYOUT_GENERAL, &color, static_cast<std::uint32_t>(ranges.size()), ranges.data());
            return true;
        },
        .clearDepthStencilImage = +[](VkCommandBuffer commands, VkImage image, const VkClearDepthStencilValue& value, std::span<const VkImageSubresourceRange> ranges) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            MockCommand<PFN_vkCmdClearDepthStencilImage>(Proc, "vkCmdClearDepthStencilImage")(commands, image, VK_IMAGE_LAYOUT_GENERAL, &value, static_cast<std::uint32_t>(ranges.size()), ranges.data());
            return true;
        },
        .updateBuffer = +[](VkCommandBuffer commands, VkBuffer destination, std::uint64_t offset, std::span<const std::byte> bytes) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            MockCommand<PFN_vkCmdUpdateBuffer>(Proc, "vkCmdUpdateBuffer")(commands, destination, offset, bytes.size(), bytes.data());
            return true;
        },
        .bindPipeline = +[](VkCommandBuffer commands, VkPipelineBindPoint point, VkPipeline pipeline) {
            return RouteCommand<PFN_vkCmdBindPipeline>(Proc, "vkCmdBindPipeline", &ObservedCommands::cmdBindPipeline, commands, point, pipeline);
        },
        .bindDescriptorSets = +[](VkCommandBuffer commands, VkPipelineBindPoint point, std::uint32_t first, std::span<const VkDescriptorSet> sets) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            MockCommand<PFN_vkCmdBindDescriptorSets>(Proc, "vkCmdBindDescriptorSets")(commands, point, VK_NULL_HANDLE, first, static_cast<std::uint32_t>(sets.size()), sets.data(), 0, nullptr);
            return true;
        },
        .pushDescriptorSet = +[](VkCommandBuffer commands, VkPipelineBindPoint point, VkPipelineLayout layout, std::uint32_t set, std::span<const VkWriteDescriptorSet> writes) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            MockCommand<PFN_vkCmdPushDescriptorSetKHR>(Proc, "vkCmdPushDescriptorSetKHR")(commands, point, layout, set, static_cast<std::uint32_t>(writes.size()), writes.data());
            return true;
        },
        .pushConstants = +[](VkCommandBuffer commands, std::uint32_t offset, std::span<const std::byte> bytes) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            MockCommand<PFN_vkCmdPushConstants>(Proc, "vkCmdPushConstants")(commands, VK_NULL_HANDLE, VK_SHADER_STAGE_ALL, offset, static_cast<std::uint32_t>(bytes.size()), bytes.data());
            return true;
        },
        .dispatch = +[](VkCommandBuffer commands, std::uint32_t baseX, std::uint32_t baseY, std::uint32_t baseZ, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            if (baseX == 0 && baseY == 0 && baseZ == 0) MockCommand<PFN_vkCmdDispatch>(Proc, "vkCmdDispatch")(commands, x, y, z);
            else MockCommand<PFN_vkCmdDispatchBase>(Proc, "vkCmdDispatchBase")(commands, baseX, baseY, baseZ, x, y, z);
            return true;
        },
        .dispatchIndirect = +[](VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const RoutedCommandGuard routing;
            MockCommand<PFN_vkCmdDispatchIndirect>(Proc, "vkCmdDispatchIndirect")(commands, arguments, offset);
            return true;
        },
        .beginPass = +[](VkCommandBuffer commands, const AgcDriver::Metal::PassTargets& targets) {
            if (BegunPassObserver() != nullptr) BegunPassObserver()(targets);
            if (!IsMockHandle(commands)) return false;
            VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            begin.renderArea.extent = {targets.width, targets.height};
            return RouteUnobservedCommand<PFN_vkCmdBeginRenderPass>(Proc, "vkCmdBeginRenderPass", commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
        },
        .endRenderPass = +[](VkCommandBuffer commands) {
            return RouteUnobservedCommand<PFN_vkCmdEndRenderPass>(Proc, "vkCmdEndRenderPass", commands);
        },
        .bindVertexBuffers = +[](VkCommandBuffer commands, std::uint32_t first, std::span<const VkBuffer> buffers, std::span<const VkDeviceSize> offsets) {
            return RouteCommand<PFN_vkCmdBindVertexBuffers>(Proc, "vkCmdBindVertexBuffers", &ObservedCommands::cmdBindVertexBuffers, commands, first, static_cast<std::uint32_t>(buffers.size()), buffers.data(), offsets.data());
        },
        .bindIndexBuffer = +[](VkCommandBuffer commands, VkBuffer indices, std::uint64_t offset, VkIndexType type) {
            return RouteCommand<PFN_vkCmdBindIndexBuffer>(Proc, "vkCmdBindIndexBuffer", &ObservedCommands::cmdBindIndexBuffer, commands, indices, static_cast<VkDeviceSize>(offset), type);
        },
        .draw = +[](VkCommandBuffer commands, std::uint32_t vertices, std::uint32_t instances, std::uint32_t firstVertex, std::uint32_t firstInstance) {
            return RouteCommand<PFN_vkCmdDraw>(Proc, "vkCmdDraw", &ObservedCommands::cmdDraw, commands, vertices, instances, firstVertex, firstInstance);
        },
        .drawIndexed = +[](VkCommandBuffer commands, std::uint32_t indices, std::uint32_t instances, std::uint32_t firstIndex, std::int32_t vertexOffset, std::uint32_t firstInstance) {
            return RouteCommand<PFN_vkCmdDrawIndexed>(Proc, "vkCmdDrawIndexed", &ObservedCommands::cmdDrawIndexed, commands, indices, instances, firstIndex, vertexOffset, firstInstance);
        },
        .drawIndirect = +[](VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, std::uint32_t count, std::uint32_t stride) {
            return RouteCommand<PFN_vkCmdDrawIndirect>(Proc, "vkCmdDrawIndirect", &ObservedCommands::cmdDrawIndirect, commands, arguments, static_cast<VkDeviceSize>(offset), count, stride);
        },
        .drawIndexedIndirect = +[](VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, std::uint32_t count, std::uint32_t stride) {
            return RouteCommand<PFN_vkCmdDrawIndexedIndirect>(Proc, "vkCmdDrawIndexedIndirect", &ObservedCommands::cmdDrawIndexedIndirect, commands, arguments, static_cast<VkDeviceSize>(offset), count, stride);
        },
        .setViewports = +[](VkCommandBuffer commands, std::uint32_t first, std::span<const VkViewport> viewports) {
            return RouteCommand<PFN_vkCmdSetViewport>(Proc, "vkCmdSetViewport", &ObservedCommands::cmdSetViewport, commands, first, static_cast<std::uint32_t>(viewports.size()), viewports.data());
        },
        .setScissors = +[](VkCommandBuffer commands, std::uint32_t first, std::span<const VkRect2D> scissors) {
            return RouteCommand<PFN_vkCmdSetScissor>(Proc, "vkCmdSetScissor", &ObservedCommands::cmdSetScissor, commands, first, static_cast<std::uint32_t>(scissors.size()), scissors.data());
        },
        .setStencilReference = +[](VkCommandBuffer commands, VkStencilFaceFlags faces, std::uint32_t reference) {
            return RouteCommand<PFN_vkCmdSetStencilReference>(Proc, "vkCmdSetStencilReference", &ObservedCommands::cmdSetStencilReference, commands, faces, reference);
        },
        .setStencilCompareMask = +[](VkCommandBuffer commands, VkStencilFaceFlags faces, std::uint32_t mask) {
            return RouteCommand<PFN_vkCmdSetStencilCompareMask>(Proc, "vkCmdSetStencilCompareMask", &ObservedCommands::cmdSetStencilCompareMask, commands, faces, mask);
        },
        .setStencilWriteMask = +[](VkCommandBuffer commands, VkStencilFaceFlags faces, std::uint32_t mask) {
            return RouteCommand<PFN_vkCmdSetStencilWriteMask>(Proc, "vkCmdSetStencilWriteMask", &ObservedCommands::cmdSetStencilWriteMask, commands, faces, mask);
        },
        .setDepthBias = +[](VkCommandBuffer commands, float constant, float clamp, float slope) {
            return RouteCommand<PFN_vkCmdSetDepthBias>(Proc, "vkCmdSetDepthBias", &ObservedCommands::cmdSetDepthBias, commands, constant, clamp, slope);
        },
        .setDepthBounds = +[](VkCommandBuffer commands, float minimum, float maximum) {
            return RouteCommand<PFN_vkCmdSetDepthBounds>(Proc, "vkCmdSetDepthBounds", &ObservedCommands::cmdSetDepthBounds, commands, minimum, maximum);
        },
        .clearAttachments = +[](VkCommandBuffer commands, std::span<const VkClearAttachment> attachments, std::span<const VkClearRect> rects) {
            if (!RoutedCommands(commands) || InRoutedCommand()) return false;
            const auto chosen = MockCommandProc().load();
            const auto proc = chosen != nullptr ? chosen : Proc;
            const auto found = proc == nullptr ? nullptr : reinterpret_cast<PFN_vkCmdClearAttachments>(proc(VK_NULL_HANDLE, "vkCmdClearAttachments"));
            if (found == nullptr) {
                if (IsMockHandle(commands)) throw std::logic_error("the mock command proc has no vkCmdClearAttachments");
                return false;
            }
            const RoutedCommandGuard routing;
            found(commands, static_cast<std::uint32_t>(attachments.size()), attachments.data(), static_cast<std::uint32_t>(rects.size()), rects.data());
            return true;
        },
        .drawMeshTasks = +[](VkCommandBuffer commands, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
            return RouteUnobservedCommand<PFN_vkCmdDrawMeshTasksEXT>(Proc, "vkCmdDrawMeshTasksEXT", commands, x, y, z);
        },
        .drawMeshTasksIndirect = +[](VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, std::uint32_t count, std::uint32_t stride) {
            return RouteUnobservedCommand<PFN_vkCmdDrawMeshTasksIndirectEXT>(Proc, "vkCmdDrawMeshTasksIndirectEXT", commands, arguments, static_cast<VkDeviceSize>(offset), count, stride);
        },
        .drawIndirectCount = +[](VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, VkBuffer counts, std::uint64_t countOffset, std::uint32_t maximum, std::uint32_t stride) {
            return RouteUnobservedCommand<PFN_vkCmdDrawIndirectCountKHR>(Proc, "vkCmdDrawIndirectCountKHR", commands, arguments, static_cast<VkDeviceSize>(offset), counts, static_cast<VkDeviceSize>(countOffset), maximum, stride);
        },
        .drawIndexedIndirectCount = +[](VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, VkBuffer counts, std::uint64_t countOffset, std::uint32_t maximum, std::uint32_t stride) {
            return RouteUnobservedCommand<PFN_vkCmdDrawIndexedIndirectCountKHR>(Proc, "vkCmdDrawIndexedIndirectCountKHR", commands, arguments, static_cast<VkDeviceSize>(offset), counts, static_cast<VkDeviceSize>(countOffset), maximum, stride);
        },
        .setCullMode = +[](VkCommandBuffer commands, VkCullModeFlags mode) {
            return RouteCommand<PFN_vkCmdSetCullModeEXT>(Proc, "vkCmdSetCullModeEXT", &ObservedCommands::cmdSetCullMode, commands, mode);
        },
        .setFrontFace = +[](VkCommandBuffer commands, VkFrontFace face) {
            return RouteCommand<PFN_vkCmdSetFrontFaceEXT>(Proc, "vkCmdSetFrontFaceEXT", &ObservedCommands::cmdSetFrontFace, commands, face);
        },
        .setDepthTestEnable = +[](VkCommandBuffer commands, VkBool32 enable) {
            return RouteCommand<PFN_vkCmdSetDepthTestEnableEXT>(Proc, "vkCmdSetDepthTestEnableEXT", &ObservedCommands::cmdSetDepthTestEnable, commands, enable);
        },
        .setDepthBiasEnable = +[](VkCommandBuffer commands, VkBool32 enable) {
            return RouteCommand<PFN_vkCmdSetDepthBiasEnableEXT>(Proc, "vkCmdSetDepthBiasEnableEXT", &ObservedCommands::cmdSetDepthBiasEnable, commands, enable);
        },
        .setDepthWriteEnable = +[](VkCommandBuffer commands, VkBool32 enable) {
            return RouteCommand<PFN_vkCmdSetDepthWriteEnableEXT>(Proc, "vkCmdSetDepthWriteEnableEXT", &ObservedCommands::cmdSetDepthWriteEnable, commands, enable);
        },
        .setDepthCompareOp = +[](VkCommandBuffer commands, VkCompareOp compare) {
            return RouteCommand<PFN_vkCmdSetDepthCompareOpEXT>(Proc, "vkCmdSetDepthCompareOpEXT", &ObservedCommands::cmdSetDepthCompareOp, commands, compare);
        },
        .setDepthBoundsTestEnable = +[](VkCommandBuffer commands, VkBool32 enable) {
            return RouteCommand<PFN_vkCmdSetDepthBoundsTestEnableEXT>(Proc, "vkCmdSetDepthBoundsTestEnableEXT", &ObservedCommands::cmdSetDepthBoundsTestEnable, commands, enable);
        },
        .setStencilTestEnable = +[](VkCommandBuffer commands, VkBool32 enable) {
            return RouteCommand<PFN_vkCmdSetStencilTestEnableEXT>(Proc, "vkCmdSetStencilTestEnableEXT", &ObservedCommands::cmdSetStencilTestEnable, commands, enable);
        },
        .setStencilOp = +[](VkCommandBuffer commands, VkStencilFaceFlags faces, VkStencilOp failOp, VkStencilOp passOp, VkStencilOp depthFailOp, VkCompareOp compareOp) {
            return RouteCommand<PFN_vkCmdSetStencilOpEXT>(Proc, "vkCmdSetStencilOpEXT", &ObservedCommands::cmdSetStencilOp, commands, faces, failOp, passOp, depthFailOp, compareOp);
        },
        .createFence = +[](VkDevice device, bool signaled, VkFence& fence, VkResult& result) {
            const VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, signaled ? static_cast<VkFenceCreateFlags>(VK_FENCE_CREATE_SIGNALED_BIT) : 0u};
            return RouteDeviceCall<PFN_vkCreateFence, Proc, HostVisibleTypes>(device, "vkCreateFence", &result, device, &info, static_cast<const VkAllocationCallbacks*>(nullptr), &fence);
        },
        .destroyFence = +[](VkDevice device, VkFence fence) {
            return RouteDeviceCall<PFN_vkDestroyFence, Proc, HostVisibleTypes>(device, "vkDestroyFence", nullptr, device, fence, static_cast<const VkAllocationCallbacks*>(nullptr));
        },
        .resetFences = +[](VkDevice device, std::span<const VkFence> fences, VkResult& result) {
            return RouteDeviceCall<PFN_vkResetFences, Proc, HostVisibleTypes>(device, "vkResetFences", &result, device, static_cast<std::uint32_t>(fences.size()), fences.data());
        },
        .fenceStatus = +[](VkDevice device, VkFence fence, VkResult& result) {
            return RouteDeviceCall<PFN_vkGetFenceStatus, Proc, HostVisibleTypes>(device, "vkGetFenceStatus", &result, device, fence);
        },
        .waitForFences = +[](VkDevice device, std::span<const VkFence> fences, bool all, std::uint64_t timeout, VkResult& result) {
            return RouteDeviceCall<PFN_vkWaitForFences, Proc, HostVisibleTypes>(device, "vkWaitForFences", &result, device, static_cast<std::uint32_t>(fences.size()), fences.data(), static_cast<VkBool32>(all ? VK_TRUE : VK_FALSE), timeout);
        },
        .createSemaphore = +[](VkDevice device, bool timeline, std::uint64_t initial, VkSemaphore& semaphore, VkResult& result) {
            const VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, nullptr, timeline ? VK_SEMAPHORE_TYPE_TIMELINE : VK_SEMAPHORE_TYPE_BINARY, initial};
            const VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type, 0};
            return RouteDeviceCall<PFN_vkCreateSemaphore, Proc, HostVisibleTypes>(device, "vkCreateSemaphore", &result, device, &info, static_cast<const VkAllocationCallbacks*>(nullptr), &semaphore);
        },
        .destroySemaphore = +[](VkDevice device, VkSemaphore semaphore) {
            return RouteDeviceCall<PFN_vkDestroySemaphore, Proc, HostVisibleTypes>(device, "vkDestroySemaphore", nullptr, device, semaphore, static_cast<const VkAllocationCallbacks*>(nullptr));
        },
        .semaphoreValue = +[](VkDevice device, VkSemaphore semaphore, std::uint64_t& value, VkResult& result) {
            return RouteDeviceCall<PFN_vkGetSemaphoreCounterValueKHR, Proc, HostVisibleTypes>(device, "vkGetSemaphoreCounterValueKHR", &result, device, semaphore, &value);
        },
        .signalSemaphore = +[](VkDevice device, VkSemaphore semaphore, std::uint64_t value, VkResult& result) {
            const VkSemaphoreSignalInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, semaphore, value};
            return RouteDeviceCall<PFN_vkSignalSemaphoreKHR, Proc, HostVisibleTypes>(device, "vkSignalSemaphoreKHR", &result, device, &info);
        },
        .waitSemaphores = +[](VkDevice device, std::span<const VkSemaphore> semaphores, std::span<const std::uint64_t> values, bool any, std::uint64_t timeout, VkResult& result) {
            const VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, nullptr, any ? static_cast<VkSemaphoreWaitFlags>(VK_SEMAPHORE_WAIT_ANY_BIT) : 0u, static_cast<std::uint32_t>(semaphores.size()), semaphores.data(), values.data()};
            return RouteDeviceCall<PFN_vkWaitSemaphoresKHR, Proc, HostVisibleTypes>(device, "vkWaitSemaphoresKHR", &result, device, &info, timeout);
        },
        .createQueryPool = +[](VkDevice device, VkQueryType type, std::uint32_t count, VkQueryPool& pool, VkResult& result) {
            VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            info.queryType = type;
            info.queryCount = count;
            return RouteDeviceCall<PFN_vkCreateQueryPool, Proc, HostVisibleTypes>(device, "vkCreateQueryPool", &result, device, static_cast<const VkQueryPoolCreateInfo*>(&info), static_cast<const VkAllocationCallbacks*>(nullptr), &pool);
        },
        .destroyQueryPool = +[](VkDevice device, VkQueryPool pool) {
            return RouteDeviceCall<PFN_vkDestroyQueryPool, Proc, HostVisibleTypes>(device, "vkDestroyQueryPool", nullptr, device, pool, static_cast<const VkAllocationCallbacks*>(nullptr));
        },
        .queryPoolResults = +[](VkDevice device, VkQueryPool pool, std::uint32_t first, std::uint32_t count, std::span<std::byte> data, std::uint64_t stride, VkQueryResultFlags flags, VkResult& result) {
            return RouteDeviceCall<PFN_vkGetQueryPoolResults, Proc, HostVisibleTypes>(device, "vkGetQueryPoolResults", &result, device, pool, first, count, data.size(), static_cast<void*>(data.data()), static_cast<VkDeviceSize>(stride), flags);
        },
        .resetQueryPool = +[](VkCommandBuffer commands, VkQueryPool pool, std::uint32_t first, std::uint32_t count) {
            return RouteUnobservedCommand<PFN_vkCmdResetQueryPool>(Proc, "vkCmdResetQueryPool", commands, pool, first, count);
        },
        .beginQuery = +[](VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query, bool precise) {
            return RouteUnobservedCommand<PFN_vkCmdBeginQuery>(Proc, "vkCmdBeginQuery", commands, pool, query, precise ? static_cast<VkQueryControlFlags>(VK_QUERY_CONTROL_PRECISE_BIT) : 0u);
        },
        .endQuery = +[](VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query) {
            return RouteUnobservedCommand<PFN_vkCmdEndQuery>(Proc, "vkCmdEndQuery", commands, pool, query);
        },
        .writeTimestamp = +[](VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query) {
            return RouteUnobservedCommand<PFN_vkCmdWriteTimestamp>(Proc, "vkCmdWriteTimestamp", commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, query);
        },
        .copyQueryPoolResults = +[](VkCommandBuffer commands, VkQueryPool pool, std::uint32_t first, std::uint32_t count, VkBuffer destination, std::uint64_t offset, std::uint64_t stride, VkQueryResultFlags flags) {
            return RouteUnobservedCommand<PFN_vkCmdCopyQueryPoolResults>(Proc, "vkCmdCopyQueryPoolResults", commands, pool, first, count, destination, static_cast<VkDeviceSize>(offset), static_cast<VkDeviceSize>(stride), flags);
        },
        .makeCommandList = +[](VkDevice device, VkCommandBuffer& commands) {
            return ObserveSubmit<&AgcDriver::Metal::TestHooks::makeCommandList>(device, commands) || (!InObservedSubmit() && RoutedSubmitCalls<Proc, HostVisibleTypes>::Make(device, commands));
        },
        .destroyCommandList = +[](VkCommandBuffer commands) {
            return ObserveSubmit<&AgcDriver::Metal::TestHooks::destroyCommandList>(commands) || (!InObservedSubmit() && RoutedSubmitCalls<Proc, HostVisibleTypes>::Destroy(commands));
        },
        .submitLists = +[](VkQueue queue, std::span<const VkCommandBuffer> lists, std::span<const AgcDriver::Metal::SubmitPoint> waits, std::span<const AgcDriver::Metal::SubmitPoint> signals, AgcDriver::Metal::QueueSerial& serial) {
            return ObserveSubmit<&AgcDriver::Metal::TestHooks::submitLists>(queue, lists, waits, signals, serial) || (!InObservedSubmit() && RoutedSubmitCalls<Proc, HostVisibleTypes>::Submit(queue, lists, waits, signals, serial));
        },
        .lastSubmitted = +[](VkQueue queue, AgcDriver::Metal::QueueSerial& serial) {
            return ObserveSubmit<&AgcDriver::Metal::TestHooks::lastSubmitted>(queue, serial) || (!InObservedSubmit() && RoutedSubmitCalls<Proc, HostVisibleTypes>::Last(queue, serial));
        },
        .reachedSerial = +[](VkQueue queue, AgcDriver::Metal::QueueSerial& serial) {
            return ObserveSubmit<&AgcDriver::Metal::TestHooks::reachedSerial>(queue, serial) || (!InObservedSubmit() && RoutedSubmitCalls<Proc, HostVisibleTypes>::Reached(queue, serial));
        },
        .waitForSerial = +[](VkQueue queue, AgcDriver::Metal::QueueSerial serial, std::uint64_t timeout, AgcDriver::Metal::QueueWait& outcome) {
            return ObserveSubmit<&AgcDriver::Metal::TestHooks::waitForSerial>(queue, serial, timeout, outcome) || (!InObservedSubmit() && RoutedSubmitCalls<Proc, HostVisibleTypes>::Wait(queue, serial, timeout, outcome));
        },
        .watchSerial = +[](VkQueue queue, AgcDriver::Metal::QueueSerial serial, std::uint64_t timeout, AgcDriver::Metal::QueueWait& outcome) {
            return ObserveSubmit<&AgcDriver::Metal::TestHooks::watchSerial>(queue, serial, timeout, outcome);
        },
        .waitUntilIdle = +[](VkQueue queue, AgcDriver::Metal::QueueWait& outcome) {
            return ObserveSubmit<&AgcDriver::Metal::TestHooks::waitUntilIdle>(queue, outcome) || (!InObservedSubmit() && RoutedSubmitCalls<Proc, HostVisibleTypes>::Idle(queue, outcome));
        },
        .queueLost = +[](VkQueue queue, bool& lost) {
            if (ObserveSubmit<&AgcDriver::Metal::TestHooks::queueLost>(queue, lost)) return true;
            if (InObservedSubmit() || !IsMockHandle(queue)) return false;
            auto& state = RoutedSubmitState();
            std::lock_guard lock(state.mutex);
            lost = state.queues[queue].lost;
            return true;
        },
    };
    return &hooks;
}

#endif
