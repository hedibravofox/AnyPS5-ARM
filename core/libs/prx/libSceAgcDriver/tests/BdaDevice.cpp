#include "PortabilitySubset.hpp"
#include "BdaShader.hpp"
#include "ColorTransferTests.hpp"
#include "HostImportFailure.hpp"
#include "MetalBufferDouble.hpp"
#include <fstream>
#include "prx/libSceAgcDriver/Execution/include/BdaFeatures.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Recorder.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"
#include "prx/libSceAgcDriver/Graphics/include/BufferHandles.hpp"
#include "prx/libSceAgcDriver/Graphics/include/DeferredDestruction.hpp"
#include "prx/libSceAgcDriver/Graphics/include/NativeFunctions.hpp"
#include "prx/libSceAgcDriver/Graphics/include/BufferCommands.hpp"
#include <unistd.h>
#include <chrono>
#include "execution/FixtureVulkanLoader.hpp"
#include <SDL_loadso.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace AgcDriver::Graphics {
Recorder* Recorder::Active() { return nullptr; }
void Recorder::Submit() { Require(false, "the device tests have no recorder"); }
bool Recorder::Reap() { Require(false, "the device tests have no recorder"); return false; }
}

namespace {

using namespace AgcDriver::Graphics;

std::optional<std::size_t> selectDevice(std::span<const VkPhysicalDeviceProperties> devices, std::string_view request) {
    const auto rankDeviceType = [](VkPhysicalDeviceType type) {
        switch (type) {
            case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return 3;
            case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 2;
            case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 1;
            default: return 0;
        }
    };
    std::optional<std::size_t> selected;
    int selectedRank = -1;
    for (std::size_t index = 0; index < devices.size(); ++index) {
        const auto& candidate = devices[index];
        if (candidate.apiVersion < VK_API_VERSION_1_1) continue;
        const std::string_view name(candidate.deviceName);
        if (!request.empty() && std::search(name.begin(), name.end(), request.begin(), request.end(), [](char left, char right) {
            return std::tolower(static_cast<unsigned char>(left)) == std::tolower(static_cast<unsigned char>(right));
        }) == name.end()) continue;
        const int rank = request.empty() ? rankDeviceType(candidate.deviceType) : 4;
        if (rank <= selectedRank) continue;
        selected = index;
        selectedRank = rank;
    }
    return selected;
}

bool canSkipVulkanFailure(const char* requestedName, const char* requireVulkan) {
    return (requestedName == nullptr || *requestedName == '\0') && requireVulkan == nullptr;
}

void deviceSelectionTests() {
    const auto properties = [](const char* name, VkPhysicalDeviceType type) {
        VkPhysicalDeviceProperties result{};
        result.apiVersion = VK_API_VERSION_1_1;
        result.deviceType = type;
        std::memcpy(result.deviceName, name, std::strlen(name) + 1u);
        return result;
    };
    std::array devices{
        properties("AMD Radeon(TM) Graphics", VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU),
        properties("NVIDIA GeForce RTX 5080", VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU),
    };
    Require(!selectDevice({}, {}).has_value(), "an empty Vulkan device list selected a device");
    Require(selectDevice(devices, {}) == 1u, "default selection did not prefer the discrete GPU");
    Require(selectDevice(devices, "AMD") == 0u, "an AMD request lost to an unrelated discrete GPU");
    Require(selectDevice(devices, "aMd rAdEoN") == 0u, "GPU name matching was not case-insensitive");
    Require(selectDevice(devices, "RTX 5080") == 1u, "partial GPU name matching failed");
    Require(!selectDevice(devices, "missing device").has_value(), "an unmatched GPU request selected another device");
    Require(canSkipVulkanFailure(nullptr, nullptr), "an optional Vulkan test without a device request cannot skip");
    Require(canSkipVulkanFailure("", nullptr), "an empty GPU request prevents an optional Vulkan skip");
    Require(!canSkipVulkanFailure("missing device", nullptr), "an unmatched GPU request can be reported as a skip");
    Require(!canSkipVulkanFailure(nullptr, "1"), "a required Vulkan test can be reported as a skip");
    devices[0].apiVersion = VK_API_VERSION_1_0;
    Require(!selectDevice(devices, "AMD").has_value(), "a GPU without Vulkan 1.1 matched the request");
    std::cout << "BDA device selection CPU tests passed\n";
}

class Device {
public:
    explicit Device(bool importHostMemory = false) {
        instanceProc = LoadFixtureVulkan(library);
        Require(instanceProc != nullptr, "cannot load Vulkan");
        try {
            VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
            application.apiVersion = VK_API_VERSION_1_1;
            VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
            info.pApplicationInfo = &application;
#ifdef __APPLE__
            const char* portability = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
            info.flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
            info.enabledExtensionCount = 1;
            info.ppEnabledExtensionNames = &portability;
#endif
            Check(function<PFN_vkCreateInstance>("vkCreateInstance")(&info, nullptr, &instance), "vkCreateInstance");
            std::uint32_t count = 0;
            const auto enumerate = function<PFN_vkEnumeratePhysicalDevices>("vkEnumeratePhysicalDevices");
            Check(enumerate(instance, &count, nullptr), "vkEnumeratePhysicalDevices");
            Require(count != 0, "no Vulkan device");
            std::vector<VkPhysicalDevice> devices(count);
            Check(enumerate(instance, &count, devices.data()), "vkEnumeratePhysicalDevices");
            devices.resize(count);
            const auto physicalProperties = function<PFN_vkGetPhysicalDeviceProperties>("vkGetPhysicalDeviceProperties");
            std::vector<VkPhysicalDeviceProperties> deviceProperties(count);
            for (std::size_t index = 0; index < devices.size(); ++index) {
                physicalProperties(devices[index], &deviceProperties[index]);
            }
            const char* requestedName = std::getenv("ANYPS5_GPU");
            const std::string_view request = requestedName != nullptr ? requestedName : "";
            const auto selected = selectDevice(deviceProperties, request);
            if (!selected.has_value()) {
                if (!request.empty()) {
                    std::string candidateNames;
                    for (const auto& candidate : deviceProperties) {
                        if (!candidateNames.empty()) candidateNames += ", ";
                        candidateNames += candidate.deviceName;
                    }
                    throw std::runtime_error(std::string("no Vulkan 1.1 device whose name contains ANYPS5_GPU=\"") + std::string(request) + "\"; devices: " + candidateNames);
                }
                throw std::runtime_error("no Vulkan 1.1 device");
            }
            context.physical = devices[*selected];
            cpu = deviceProperties[*selected].deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
            std::cout << "Using \"" << deviceProperties[*selected].deviceName << "\"\n";
            const auto extensions = function<PFN_vkEnumerateDeviceExtensionProperties>("vkEnumerateDeviceExtensionProperties");
            Check(extensions(context.physical, nullptr, &count, nullptr), "vkEnumerateDeviceExtensionProperties");
            std::vector<VkExtensionProperties> available(count);
            Check(extensions(context.physical, nullptr, &count, available.data()), "vkEnumerateDeviceExtensionProperties");
            auto bytes = AgcDriver::QueryBdaByteFeatures(context.physical, function<PFN_vkGetPhysicalDeviceFeatures2>("vkGetPhysicalDeviceFeatures2"), available);
            auto address = AgcDriver::QueryBdaFeatures(context.physical, function<PFN_vkGetPhysicalDeviceFeatures2>("vkGetPhysicalDeviceFeatures2"), available);
            const auto queues = function<PFN_vkGetPhysicalDeviceQueueFamilyProperties>("vkGetPhysicalDeviceQueueFamilyProperties");
            queues(context.physical, &count, nullptr);
            std::vector<VkQueueFamilyProperties> families(count);
            queues(context.physical, &count, families.data());
            std::uint32_t family = 0;
            while (family < count && (families[family].queueFlags & VK_QUEUE_COMPUTE_BIT) == 0) ++family;
            Require(family < count, "no Vulkan compute queue");
            const float priority = 1;
            VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
            queue.queueFamilyIndex = family;
            queue.queueCount = 1;
            queue.pQueuePriorities = &priority;
            VkPhysicalDeviceFeatures enabled{};
            enabled.shaderInt64 = VK_TRUE;
            address.pNext = &bytes;
            std::vector<const char*> extensionsEnabled{VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME, VK_KHR_8BIT_STORAGE_EXTENSION_NAME};
            const bool externalHost = importHostMemory && std::any_of(available.begin(), available.end(), [](const auto& item) { return std::strcmp(item.extensionName, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME) == 0; });
            if (externalHost) extensionsEnabled.push_back(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME);
            VkDeviceCreateInfo device{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &address};
            device.queueCreateInfoCount = 1;
            device.pQueueCreateInfos = &queue;
            AgcDriver::Tests::PortabilitySubset subset;
            subset.Enable(context.physical, function<PFN_vkEnumerateDeviceExtensionProperties>("vkEnumerateDeviceExtensionProperties"),
                function<PFN_vkGetPhysicalDeviceFeatures2>("vkGetPhysicalDeviceFeatures2"), extensionsEnabled, device);
            device.pEnabledFeatures = &enabled;
            Check(function<PFN_vkCreateDevice>("vkCreateDevice")(context.physical, &device, nullptr, &context.device), "vkCreateDevice");
            context.deviceProc = function<PFN_vkGetDeviceProcAddr>("vkGetDeviceProcAddr");
            function<PFN_vkGetPhysicalDeviceMemoryProperties>("vkGetPhysicalDeviceMemoryProperties")(context.physical, &context.memory);
            VkPhysicalDeviceProperties properties{};
            function<PFN_vkGetPhysicalDeviceProperties>("vkGetPhysicalDeviceProperties")(context.physical, &properties);
            context.limits = properties.limits;
            if (externalHost) {
                VkPhysicalDeviceExternalMemoryHostPropertiesEXT host{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
                VkPhysicalDeviceProperties2 extended{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &host};
                function<PFN_vkGetPhysicalDeviceProperties2>("vkGetPhysicalDeviceProperties2")(context.physical, &extended);
                context.hostImportAlignment = host.minImportedHostPointerAlignment;
            }
            if (importHostMemory) std::printf("host import device %s vendor=0x%04x device=0x%04x driver=0x%08x alignment=%llu\n", properties.deviceName, properties.vendorID, properties.deviceID, properties.driverVersion, static_cast<unsigned long long>(context.hostImportAlignment));
            context.bufferDeviceAddress = true;
            context.Function<PFN_vkGetDeviceQueue>("vkGetDeviceQueue")(context.device, family, 0, &context.queue);
            VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            pool.queueFamilyIndex = family;
            Check(context.Function<PFN_vkCreateCommandPool>("vkCreateCommandPool")(context.device, &pool, nullptr, &context.pool), "vkCreateCommandPool");
        } catch (...) {
            release();
            throw;
        }
    }

    ~Device() { release(); }
    const Context& GetContext() const { return context; }
    bool RunsOnCpu() const { return cpu; }

private:
    template<typename TFunction>
    TFunction function(const char* name) const {
        const auto result = reinterpret_cast<TFunction>(instanceProc(instance, name));
        Require(result != nullptr, name);
        return result;
    }

    void release() noexcept {
        if (context.pool != VK_NULL_HANDLE) context.Function<PFN_vkDestroyCommandPool>("vkDestroyCommandPool")(context.device, context.pool, nullptr);
        context.bufferPool.reset();
        if (context.device != VK_NULL_HANDLE) function<PFN_vkDestroyDevice>("vkDestroyDevice")(context.device, nullptr);
        if (instance != VK_NULL_HANDLE) function<PFN_vkDestroyInstance>("vkDestroyInstance")(instance, nullptr);
        if (library != nullptr) SDL_UnloadObject(library);
    }

    void* library = nullptr;
    PFN_vkGetInstanceProcAddr instanceProc = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    Context context{};
    bool cpu = false;
};

}

#ifdef __APPLE__
extern "C" const AgcDriver::Metal::TestHooks* aps5_metal_test_hooks() {
    return MockBufferHooks<nullptr>();
}
#endif

#ifdef __APPLE__
void RunMetalDeferredFreeTests(const AgcDriver::Graphics::Context& context) {
    using namespace AgcDriver::Graphics;
    const auto allocate = [&](VkBuffer& buffer, VkDeviceMemory& memory) {
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = 4096;
        allocation.memoryTypeIndex = 0;
        Require(AllocateBuffer(context, allocation, 4096, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "deferred free test", &buffer, &memory, nullptr) == VK_SUCCESS, "a Metal buffer for the deferred free test was not made");
    };
    Require(DeferDestructionToIdle(context.device, context.deviceProc) != nullptr, "deferred destruction was not set up for the Metal device");
    Require(DeferredObjects(context.device) == 0, "a new deferred destruction registry held objects");
    const auto check = [](VkResult result, const char* what) { Require(result == VK_SUCCESS, std::string("deferred free test: ") + what + " failed with Vulkan result " + std::to_string(result)); };
    VkSemaphoreTypeCreateInfo timelineType{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    timelineType.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo semaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    semaphoreInfo.pNext = &timelineType;
    VkSemaphore gate = VK_NULL_HANDLE;
    check(context.Function<PFN_vkCreateSemaphore>("vkCreateSemaphore")(context.device, &semaphoreInfo, nullptr, &gate), "vkCreateSemaphore");
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence = VK_NULL_HANDLE;
    check(context.Function<PFN_vkCreateFence>("vkCreateFence")(context.device, &fenceInfo, nullptr, &fence), "vkCreateFence");
    VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commandInfo.commandPool = context.pool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    check(context.Function<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers")(context.device, &commandInfo, &commands), "vkAllocateCommandBuffers");

    VkBuffer device = VK_NULL_HANDLE;
    VkDeviceMemory deviceMemory = VK_NULL_HANDLE;
    allocate(device, deviceMemory);
    const auto page = static_cast<std::size_t>(getpagesize());
    std::vector<std::byte> host(page * 2);
    auto* hostPage = reinterpret_cast<std::byte*>((reinterpret_cast<std::uintptr_t>(host.data()) + page - 1) & ~(static_cast<std::uintptr_t>(page) - 1));
    std::uint32_t hostType = context.memory.memoryTypeCount;
    for (std::uint32_t type = 0; type < context.memory.memoryTypeCount; ++type) {
        if ((context.memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0) {
            hostType = type;
            break;
        }
    }
    Require(hostType < context.memory.memoryTypeCount, "the Metal device has no host-visible memory type");
    AgcDriver::Metal::MadeBuffer import;
    check(AgcDriver::Metal::ImportHostBuffer(context.device, hostPage, page, VK_BUFFER_USAGE_TRANSFER_DST_BIT, hostType, import), "Metal::ImportHostBuffer");
    MemoryAccounting::Record(context.device, import.memory, VkMemoryAllocateInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, page, hostType}, context.memory, "deferred free test import");

    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(context.Function<PFN_vkBeginCommandBuffer>("vkBeginCommandBuffer")(commands, &begin), "vkBeginCommandBuffer");
    FillBuffer(context, commands, device, 0, 4096, 0x5a5a5a5au);
    FillBuffer(context, commands, import.buffer, 0, page, 0xc3c3c3c3u);
    check(context.Function<PFN_vkEndCommandBuffer>("vkEndCommandBuffer")(commands), "vkEndCommandBuffer");
    const std::uint64_t gateValue = 1;
    VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    timeline.waitSemaphoreValueCount = 1;
    timeline.pWaitSemaphoreValues = &gateValue;
    const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.pNext = &timeline;
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &gate;
    submit.pWaitDstStageMask = &waitStage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &commands;
    const auto tracked = TrackSubmissionsForDeferredDestruction();
    struct GateOpen {
        const AgcDriver::Graphics::Context& context;
        VkSemaphore gate;
        std::uint64_t value;
        VkFence fence;
        bool open = false;
        void Open() {
            if (open) return;
            open = true;
            VkSemaphoreSignalInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
            signal.semaphore = gate;
            signal.value = value;
            Require(context.Function<PFN_vkSignalSemaphore>("vkSignalSemaphore")(context.device, &signal) == VK_SUCCESS, "deferred free test: vkSignalSemaphore failed");
            Require(context.Function<PFN_vkWaitForFences>("vkWaitForFences")(context.device, 1, &fence, VK_TRUE, 10'000'000'000ull) == VK_SUCCESS, "deferred free test: the gated command buffer did not finish");
        }
        ~GateOpen() {
            try {
                Open();
            } catch (...) {
            }
        }
    } gateOpen{context, gate, gateValue, fence};
    check(reinterpret_cast<PFN_vkQueueSubmit>(tracked(context.device, "vkQueueSubmit"))(context.queue, 1, &submit, fence), "vkQueueSubmit");

    ReleaseBuffer(context.device, nullptr, device);
    ReleaseMemory(context, deviceMemory);
    ReleaseBuffer(context.device, nullptr, import.buffer);
    ReleaseMemory(context.device, nullptr, import.memory);
    Require(DeferredObjects(context.device) == 4, "a Metal buffer, its memory or a host import freed while a command buffer using it was in flight was not deferred");
    const auto fenceStatus = context.Function<PFN_vkGetFenceStatus>("vkGetFenceStatus");
    Require(fenceStatus(context.device, fence) == VK_NOT_READY, "the gated command buffer finished before its semaphore was signaled");
    DestroyDeferredAtIdle(context);
    Require(DeferredObjects(context.device) == 4, "objects used by a command buffer in flight were destroyed before it completed");

    gateOpen.Open();
    DestroyDeferredAtIdle(context);
    Require(DeferredObjects(context.device) == 0, "objects freed while a command buffer was in flight were not destroyed after it completed");
    for (std::size_t index = 0; index < page; ++index) Require(hostPage[index] == std::byte{0xc3}, "the in-flight fill into a released host import did not land");

    VkBuffer first = VK_NULL_HANDLE;
    VkDeviceMemory firstMemory = VK_NULL_HANDLE;
    allocate(first, firstMemory);
    ReleaseBuffer(context.device, nullptr, first);
    ReleaseMemory(context, firstMemory);
    Require(DeferredObjects(context.device) == 2, "a Metal buffer or its memory released through the engine helpers was destroyed before the queue was idle");
    VkBuffer second = VK_NULL_HANDLE;
    VkDeviceMemory secondMemory = VK_NULL_HANDLE;
    allocate(second, secondMemory);
    DestroyBuffer(context, second);
    MemoryAccounting::Free(context, secondMemory);
    Require(DeferredObjects(context.device) == 4, "a Metal buffer or memory freed through the context was destroyed before the queue was idle");
    VkBuffer third = VK_NULL_HANDLE;
    VkDeviceMemory thirdMemory = VK_NULL_HANDLE;
    allocate(third, thirdMemory);
    ReleaseBuffer(context.device, nullptr, third);
    NativeFunction<PFN_vkFreeMemory>(context, "vkFreeMemory")(context.device, thirdMemory, nullptr);
    Require(DeferredObjects(context.device) == 6, "Metal memory freed through the native vkFreeMemory was destroyed before the queue was idle");
    DestroyDeferredAtIdle(context, std::chrono::steady_clock::now() + std::chrono::hours(1));
    Require(DeferredObjects(context.device) == 0, "deferred Metal buffers and memory were not destroyed once the queue was idle");

    reinterpret_cast<PFN_vkDestroyFence>(tracked(context.device, "vkDestroyFence"))(context.device, fence, nullptr);
    context.Function<PFN_vkFreeCommandBuffers>("vkFreeCommandBuffers")(context.device, context.pool, 1, &commands);
    context.Function<PFN_vkDestroySemaphore>("vkDestroySemaphore")(context.device, gate, nullptr);
    DestroyDeferredObjects(context.device);
    std::cout << "Metal deferred frees passed\n";
}
#endif

int main(int argc, char** argv) {
    try {
        deviceSelectionTests();
        if (argc == 2 && std::string_view(argv[1]) == "--device-selection-cpu") return 0;
        RunBdaContractTests();
        const bool importFailures = argc == 2 && std::strcmp(argv[1], "--host-import-failures") == 0;
        const bool deferredFrees = argc == 2 && std::strcmp(argv[1], "--metal-deferred-frees") == 0;
        if (argc == 2 && !importFailures && !deferredFrees) {
            const auto shader = MakeBdaTestShader(0x7fff12340000ULL, 32);
            std::ofstream file(argv[1], std::ios::binary);
            file.write(reinterpret_cast<const char*>(shader.data()), static_cast<std::streamsize>(shader.size() * sizeof(std::uint32_t)));
            Require(static_cast<bool>(file), "cannot save BDA test SPIR-V");
            return 0;
        }
        std::unique_ptr<Device> device;
        try {
            device = std::make_unique<Device>(importFailures);
        } catch (const std::exception& error) {
            if (!canSkipVulkanFailure(std::getenv("ANYPS5_GPU"), std::getenv("ANYPS5_REQUIRE_VULKAN"))) throw;
            std::cout << "skipped, no usable Vulkan device: " << error.what() << '\n';
            return 77;
        }
        if (deferredFrees) {
#ifdef __APPLE__
            RunMetalDeferredFreeTests(device->GetContext());
            return 0;
#else
            std::cout << "skipped, the Metal deferred free test runs on macOS\n";
            return 77;
#endif
        }
        if (importFailures) {
            if (device->GetContext().hostImportAlignment == 0) {
                std::cout << "skipped, no external host memory import support\n";
                return 77;
            }
            AgcDriver::Tests::RunHostImportFailureTests(device->GetContext(), true);
            return 0;
        }
        Buffer buffer(device->GetContext(), 256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
        Require(buffer.DeviceAddress() != 0 && buffer.Bytes().size() == 256, "invalid real BDA buffer");
        buffer.Bytes()[255] = std::byte{0x5a};
        Require(buffer.Bytes()[255] == std::byte{0x5a}, "real BDA buffer mapping failed");
        if (device->RunsOnCpu()) {
            std::cout << "CPU Vulkan device: BDA read and multi-dword write execution not tested\n";
        } else {
            RunBdaExecutionTests(device->GetContext());
        }
        RunBdaStoreExecutionTests(device->GetContext());
        std::cout << "BDA store boundary tests passed\n";
        RunBdaFaultSlotExecutionTests(device->GetContext());
        std::cout << "BDA report-only fault slot tests passed\n";
        RunColorTransferTests(device->GetContext());
        std::cout << "Vulkan BDA allocation and execution tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
