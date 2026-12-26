#include "prx/libSceAgcDriver/Execution/include/MetalArguments.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalBuffers.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalCompute.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkanObjects.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace {

using namespace AgcDriver::Metal;

void Expect(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error("metal command references: " + what);
}

template <typename Function>
Function Entry(const char* name) {
    const auto found = VulkanOnMetalInstanceProcAddr()(VK_NULL_HANDLE, name);
    Expect(found != nullptr, std::string("the backend lacks ") + name);
    return reinterpret_cast<Function>(found);
}

#define ENTRY(name) Entry<PFN_##name>(#name)

struct Bench {
    VkInstance instance = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer commands = VK_NULL_HANDLE;

    Bench() {
        VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        application.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        create.pApplicationInfo = &application;
        Expect(ENTRY(vkCreateInstance)(&create, nullptr, &instance) == VK_SUCCESS, "vkCreateInstance failed");
        std::uint32_t count = 1;
        VkPhysicalDevice physical = VK_NULL_HANDLE;
        Expect(ENTRY(vkEnumeratePhysicalDevices)(instance, &count, &physical) >= VK_SUCCESS && count == 1, "no physical device");
        const float priority = 1.0f;
        VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queueInfo.queueCount = 1;
        queueInfo.pQueuePriorities = &priority;
        VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        deviceInfo.queueCreateInfoCount = 1;
        deviceInfo.pQueueCreateInfos = &queueInfo;
        Expect(ENTRY(vkCreateDevice)(physical, &deviceInfo, nullptr, &device) == VK_SUCCESS, "vkCreateDevice failed");
        ENTRY(vkGetDeviceQueue)(device, 0, 0, &queue);
        const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        layoutInfo.bindingCount = 1;
        layoutInfo.pBindings = &binding;
        Expect(ENTRY(vkCreateDescriptorSetLayout)(device, &layoutInfo, nullptr, &layout) == VK_SUCCESS, "vkCreateDescriptorSetLayout failed");
        const VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        Expect(ENTRY(vkCreateCommandPool)(device, &poolInfo, nullptr, &pool) == VK_SUCCESS, "vkCreateCommandPool failed");
        VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        commandInfo.commandPool = pool;
        commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        commandInfo.commandBufferCount = 1;
        Expect(ENTRY(vkAllocateCommandBuffers)(device, &commandInfo, &commands) == VK_SUCCESS, "vkAllocateCommandBuffers failed");
    }

    ~Bench() {
        ENTRY(vkDestroyCommandPool)(device, pool, nullptr);
        ENTRY(vkDestroyDescriptorSetLayout)(device, layout, nullptr);
        ENTRY(vkDestroyDevice)(device, nullptr);
        ENTRY(vkDestroyInstance)(instance, nullptr);
    }

    void Begin(VkCommandBufferUsageFlags flags) const {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = flags;
        Expect(ENTRY(vkBeginCommandBuffer)(commands, &begin) == VK_SUCCESS, "vkBeginCommandBuffer failed");
    }

    void Submit() const {
        Expect(ENTRY(vkEndCommandBuffer)(commands) == VK_SUCCESS, "vkEndCommandBuffer failed");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &commands;
        Expect(ENTRY(vkQueueSubmit)(queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS, "vkQueueSubmit failed");
        Expect(ENTRY(vkDeviceWaitIdle)(device) == VK_SUCCESS, "vkDeviceWaitIdle failed");
    }
};

struct Watched {
    std::weak_ptr<Pipeline> pipeline;
    std::weak_ptr<ArgumentChunk> chunk;
    long idle = 0;

    explicit Watched(const Bench& bench) {
        const auto handle = PublishPipeline(std::make_unique<Pipeline>());
        pipeline = As<Pipeline>(handle)->self;
        auto slice = CopyArguments(bench.device, bench.layout, VK_NULL_HANDLE, 0);
        chunk = slice.chunk;
        idle = chunk.use_count() - 1;
        BindPipeline(bench.commands, VK_PIPELINE_BIND_POINT_COMPUTE, handle);
        BindArguments(bench.commands, VK_PIPELINE_BIND_POINT_COMPUTE, 0, slice);
        ENTRY(vkDestroyPipeline)(bench.device, handle, nullptr);
    }

    bool Held() const { return !pipeline.expired() && chunk.use_count() == idle + 1; }
    bool Released() const { return pipeline.expired() && chunk.use_count() == idle; }

    bool ReleasedSoon() const {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!Released() && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return Released();
    }
};

void ARecordHoldsWhatItBinds(const Bench& bench) {
    bench.Begin(0);
    const Watched watched(bench);
    Expect(watched.Held(), "a recorded bind does not hold its pipeline and argument chunk");
    bench.Begin(0);
    Expect(watched.Released(), "a command buffer that begins again still holds the old pipeline or argument chunk");
}

void AOneTimeListLeavesItsCommandBuffer(const Bench& bench) {
    bench.Begin(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
    const Watched watched(bench);
    Expect(watched.Held(), "a recorded bind of a one-time list does not hold its pipeline and argument chunk");
    bench.Submit();
    Expect(watched.ReleasedSoon(), "a finished one-time list still holds its pipeline or argument chunk");
}

void AReusableListStays(const Bench& bench) {
    bench.Begin(0);
    const Watched watched(bench);
    bench.Submit();
    bench.Submit();
    Expect(watched.Held(), "a list that may be submitted again lost its pipeline or argument chunk");
    bench.Begin(0);
    Expect(watched.ReleasedSoon(), "a reused command buffer still holds the old pipeline or argument chunk");
}

void FreedCommandBuffersLeaveNoScratch(const Bench& bench, std::uint32_t descriptors, std::uint32_t rounds) {
    const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, descriptors, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = 1;
    setInfo.pBindings = &binding;
    VkDescriptorSetLayout set = VK_NULL_HANDLE;
    Expect(ENTRY(vkCreateDescriptorSetLayout)(bench.device, &setInfo, nullptr, &set) == VK_SUCCESS, "vkCreateDescriptorSetLayout failed");
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &set;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    Expect(ENTRY(vkCreatePipelineLayout)(bench.device, &layoutInfo, nullptr, &layout) == VK_SUCCESS, "vkCreatePipelineLayout failed");
    VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commandInfo.commandPool = bench.pool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1;
    std::uint64_t grown = 0;
    std::exception_ptr failure;
    std::thread recorder([&] {
        try {
            const auto before = ReadMemoryUse(bench.device).allocated;
            for (std::uint32_t round = 0; round < rounds; ++round) {
                VkCommandBuffer commands = VK_NULL_HANDLE;
                Expect(ENTRY(vkAllocateCommandBuffers)(bench.device, &commandInfo, &commands) == VK_SUCCESS, "vkAllocateCommandBuffers failed");
                PushDescriptorSet(commands, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, {});
                ENTRY(vkFreeCommandBuffers)(bench.device, bench.pool, 1, &commands);
            }
            const auto after = ReadMemoryUse(bench.device).allocated;
            grown = after > before ? after - before : 0;
        } catch (...) {
            failure = std::current_exception();
        }
    });
    recorder.join();
    ENTRY(vkDestroyPipelineLayout)(bench.device, layout, nullptr);
    ENTRY(vkDestroyDescriptorSetLayout)(bench.device, set, nullptr);
    if (failure) std::rethrow_exception(failure);
    Expect(grown < 1u << 20u, std::to_string(rounds) + " freed command buffers that pushed " + std::to_string(descriptors) + " buffers left " + std::to_string(grown) + " bytes of Metal memory on their thread");
}

}

int main() {
    try {
        const Bench bench;
        ARecordHoldsWhatItBinds(bench);
        AOneTimeListLeavesItsCommandBuffer(bench);
        AReusableListStays(bench);
        FreedCommandBuffersLeaveNoScratch(bench, 1, 256);
        FreedCommandBuffersLeaveNoScratch(bench, 20000, 64);
        std::puts("metal command references: passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
