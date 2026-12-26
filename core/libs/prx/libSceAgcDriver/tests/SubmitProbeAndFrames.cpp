#include "prx/libSceAgcDriver/Execution/include/FrameGeneration.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalTestHooks.hpp"
#include "prx/libSceAgcDriver/Graphics/include/BufferPool.hpp"
#include "prx/libSceAgcDriver/Graphics/include/GuestBufferMemory.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace AgcDriver;
using Metal::QueueSerial;
using Metal::QueueWait;

namespace {

void Expect(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

struct Recorded {
    std::vector<std::function<void()>> commands;
    std::size_t copies = 0;
    std::size_t fills = 0;
    bool submitted = false;
};

struct Submission {
    std::uint64_t serial = 0;
    std::size_t copies = 0;
    std::size_t fills = 0;
    std::vector<VkSemaphore> signals;
};

struct FakeGpu {
    std::uintptr_t next = 0x1000;
    std::map<VkCommandBuffer, Recorded> lists;
    std::map<VkBuffer, std::byte*> bytes;
    std::map<VkBuffer, std::vector<std::byte>> owned;
    std::set<std::uintptr_t> objects;
    std::vector<Submission> submissions;
    std::vector<std::uint64_t> waits;
    std::vector<std::string> events;
    std::size_t made = 0;
    QueueWait outcome = QueueWait::Reached;
    bool refuses = false;
    bool runs = true;
};

FakeGpu gpu;

template<typename THandle>
THandle NewObject() {
    const auto value = gpu.next++;
    gpu.objects.insert(value);
    return reinterpret_cast<THandle>(value);
}

template<typename THandle>
bool Forget(THandle handle) {
    if (handle != VK_NULL_HANDLE && gpu.objects.erase(reinterpret_cast<std::uintptr_t>(handle)) == 0) throw std::logic_error("an object is destroyed twice");
    return true;
}

VKAPI_ATTR VkResult VKAPI_CALL AllocateMemory(VkDevice, const VkMemoryAllocateInfo*, const VkAllocationCallbacks*, VkDeviceMemory* memory) {
    *memory = NewObject<VkDeviceMemory>();
    return VK_SUCCESS;
}

template<typename TInfo, typename THandle>
VKAPI_ATTR VkResult VKAPI_CALL Create(VkDevice, const TInfo*, const VkAllocationCallbacks*, THandle* made) {
    *made = NewObject<THandle>();
    return VK_SUCCESS;
}

template<typename THandle>
VKAPI_ATTR void VKAPI_CALL Destroy(VkDevice, THandle handle, const VkAllocationCallbacks*) {
    Forget(handle);
}

VKAPI_ATTR VkResult VKAPI_CALL CreatePipelines(VkDevice, VkPipelineCache, std::uint32_t count, const VkComputePipelineCreateInfo*, const VkAllocationCallbacks*, VkPipeline* pipelines) {
    for (std::uint32_t i = 0; i < count; ++i) pipelines[i] = NewObject<VkPipeline>();
    return VK_SUCCESS;
}

template<typename TFunction>
PFN_vkVoidFunction Entry(TFunction function) {
    return reinterpret_cast<PFN_vkVoidFunction>(function);
}

VKAPI_ATTR void VKAPI_CALL Unexpected() {
    std::fputs("a device function outside this test is called\n", stderr);
    std::abort();
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL DeviceFunction(VkDevice, const char* name) {
    static const std::map<std::string_view, PFN_vkVoidFunction> functions{
        {"vkAllocateMemory", Entry(&AllocateMemory)},
        {"vkCreateDescriptorSetLayout", Entry(&Create<VkDescriptorSetLayoutCreateInfo, VkDescriptorSetLayout>)},
        {"vkCreatePipelineLayout", Entry(&Create<VkPipelineLayoutCreateInfo, VkPipelineLayout>)},
        {"vkCreateShaderModule", Entry(&Create<VkShaderModuleCreateInfo, VkShaderModule>)},
        {"vkCreateComputePipelines", Entry(&CreatePipelines)},
        {"vkDestroyDescriptorSetLayout", Entry(&Destroy<VkDescriptorSetLayout>)},
        {"vkDestroyPipelineLayout", Entry(&Destroy<VkPipelineLayout>)},
        {"vkDestroyShaderModule", Entry(&Destroy<VkShaderModule>)},
        {"vkDestroyPipeline", Entry(&Destroy<VkPipeline>)},
        {"vkFreeMemory", Entry(&Destroy<VkDeviceMemory>)}};
    const auto found = functions.find(name);
    return found != functions.end() ? found->second : Entry(&Unexpected);
}

Recorded& ListOf(VkCommandBuffer commands) {
    auto& list = gpu.lists.at(commands);
    if (list.submitted) throw std::logic_error("a submitted list is recorded");
    return list;
}

const Metal::TestHooks& Hooks() {
    static const Metal::TestHooks hooks = [] {
        Metal::TestHooks made;
        made.deviceFunction = &DeviceFunction;
        made.makeBuffer = +[](VkDevice, std::uint64_t, std::uint64_t bytes, VkBufferUsageFlags, std::uint32_t, Metal::MadeBuffer& buffer, VkResult& result) {
            buffer.buffer = NewObject<VkBuffer>();
            buffer.memory = NewObject<VkDeviceMemory>();
            auto& contents = gpu.owned[buffer.buffer];
            contents.assign(bytes, std::byte{0});
            gpu.bytes[buffer.buffer] = contents.data();
            buffer.contents = contents.data();
            result = VK_SUCCESS;
            return true;
        };
        made.importHostBuffer = +[](VkDevice, void* host, std::uint64_t, VkBufferUsageFlags, std::uint32_t, Metal::MadeBuffer& buffer, VkResult& result) {
            buffer.buffer = NewObject<VkBuffer>();
            buffer.memory = NewObject<VkDeviceMemory>();
            buffer.address = 0x500000000ull;
            gpu.bytes[buffer.buffer] = static_cast<std::byte*>(host);
            result = VK_SUCCESS;
            return true;
        };
        made.destroyBuffer = +[](VkDevice, VkBuffer buffer) {
            gpu.events.emplace_back("destroy buffer");
            gpu.bytes.erase(buffer);
            gpu.owned.erase(buffer);
            return Forget(buffer);
        };
        made.freeMemory = +[](VkDevice, VkDeviceMemory memory) { return Forget(memory); };
        made.makeImage = +[](VkDevice, const VkImageCreateInfo&, VkImage& image, VkResult& result) {
            image = NewObject<VkImage>();
            result = VK_SUCCESS;
            return true;
        };
        made.imageRequirements = +[](VkDevice, VkImage, VkMemoryRequirements& requirements) {
            requirements = {65536, 65536, 1};
            return true;
        };
        made.bindImage = +[](VkDevice, VkImage, VkDeviceMemory, std::uint64_t, VkResult& result) {
            result = VK_SUCCESS;
            return true;
        };
        made.makeImageView = +[](VkDevice, const VkImageViewCreateInfo&, VkImageView& view, VkResult& result) {
            view = NewObject<VkImageView>();
            result = VK_SUCCESS;
            return true;
        };
        made.makeSampler = +[](VkDevice, const VkSamplerCreateInfo&, VkSampler& sampler, VkResult& result) {
            sampler = NewObject<VkSampler>();
            result = VK_SUCCESS;
            return true;
        };
        made.destroyImage = +[](VkDevice, VkImage image) {
            gpu.events.emplace_back("destroy image");
            return Forget(image);
        };
        made.destroyImageView = +[](VkDevice, VkImageView view) { return Forget(view); };
        made.destroySampler = +[](VkDevice, VkSampler sampler) { return Forget(sampler); };
        made.pipelineBarrier = +[](VkCommandBuffer commands, VkPipelineStageFlags, VkPipelineStageFlags, std::span<const VkMemoryBarrier>, std::span<const VkBufferMemoryBarrier>, std::span<const VkImageMemoryBarrier>) {
            ListOf(commands);
            return true;
        };
        made.clearColorImage = +[](VkCommandBuffer commands, VkImage, const VkClearColorValue&, std::span<const VkImageSubresourceRange>) {
            ++ListOf(commands).fills;
            return true;
        };
        made.copyBuffer = +[](VkCommandBuffer commands, VkBuffer source, VkBuffer destination, std::span<const VkBufferCopy> copies) {
            auto& list = ListOf(commands);
            ++list.copies;
            const auto copy = copies.front();
            list.commands.emplace_back([=] { std::memcpy(gpu.bytes.at(destination) + copy.dstOffset, gpu.bytes.at(source) + copy.srcOffset, copy.size); });
            return true;
        };
        made.fillBuffer = +[](VkCommandBuffer commands, VkBuffer destination, std::uint64_t offset, std::uint64_t bytes, std::uint32_t word) {
            auto& list = ListOf(commands);
            ++list.fills;
            list.commands.emplace_back([=] {
                for (std::uint64_t at = 0; at < bytes; at += sizeof(word)) std::memcpy(gpu.bytes.at(destination) + offset + at, &word, sizeof(word));
            });
            return true;
        };
        made.makeCommandList = +[](VkDevice, VkCommandBuffer& commands) {
            commands = NewObject<VkCommandBuffer>();
            gpu.lists[commands] = {};
            ++gpu.made;
            return true;
        };
        made.destroyCommandList = +[](VkCommandBuffer commands) {
            gpu.lists.erase(commands);
            return Forget(commands);
        };
        made.submitLists = +[](VkQueue, std::span<const VkCommandBuffer> lists, std::span<const Metal::SubmitPoint> waits, std::span<const Metal::SubmitPoint> signals, QueueSerial& serial) {
            if (gpu.refuses) throw std::runtime_error("the fake queue is lost");
            Expect(lists.size() == 1 && waits.empty(), "a submission does not have exactly one list, or it waits");
            auto& list = ListOf(lists.front());
            list.submitted = true;
            serial = {gpu.submissions.size() + 1};
            auto& submission = gpu.submissions.emplace_back(Submission{serial.value, list.copies, list.fills, {}});
            for (const auto& signal : signals) submission.signals.push_back(signal.semaphore);
            gpu.events.emplace_back("submit");
            if (gpu.runs) {
                for (const auto& command : list.commands) command();
            }
            return true;
        };
        made.lastSubmitted = +[](VkQueue, QueueSerial& serial) {
            serial = {gpu.submissions.size()};
            return true;
        };
        made.reachedSerial = made.lastSubmitted;
        made.waitForSerial = +[](VkQueue, QueueSerial serial, std::uint64_t, QueueWait& outcome) {
            Expect(serial.value != 0 && serial.value <= gpu.submissions.size(), "a wait for a serial that was not submitted");
            gpu.waits.push_back(serial.value);
            gpu.events.emplace_back("wait");
            outcome = gpu.outcome;
            return true;
        };
        made.waitUntilIdle = +[](VkQueue, QueueWait& outcome) {
            gpu.events.emplace_back("idle");
            outcome = gpu.outcome == QueueWait::Lost ? QueueWait::Lost : QueueWait::Reached;
            return true;
        };
        made.queueLost = +[](VkQueue, bool& lost) {
            lost = gpu.outcome == QueueWait::Lost;
            return true;
        };
        return made;
    }();
    return hooks;
}

VKAPI_ATTR void VKAPI_CALL FormatProperties(VkPhysicalDevice, VkFormat, VkFormatProperties* properties) {
    *properties = {~0u, ~0u, ~0u};
}

VKAPI_ATTR VkResult VKAPI_CALL ImageFormatProperties(VkPhysicalDevice, VkFormat, VkImageType, VkImageTiling, VkImageUsageFlags, VkImageCreateFlags, VkImageFormatProperties* properties) {
    *properties = {{16384, 16384, 1}, 15, 2048, VK_SAMPLE_COUNT_1_BIT, std::uint64_t{1} << 32u};
    return VK_SUCCESS;
}

Graphics::Context MakeContext() {
    Graphics::Context context{};
    context.device = reinterpret_cast<VkDevice>(std::uintptr_t{0x10});
    context.queue = reinterpret_cast<VkQueue>(std::uintptr_t{0x20});
    context.deviceProc = &DeviceFunction;
    context.formatProperties = &FormatProperties;
    context.imageFormatProperties = &ImageFormatProperties;
    context.hostPointerImport = true;
    context.hostImportAlignment = 4096;
    context.memory.memoryTypeCount = 1;
    context.memory.memoryTypes[0] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 0};
    context.memory.memoryHeapCount = 1;
    context.memory.memoryHeaps[0] = {std::uint64_t{1} << 34u, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT};
    context.limits.maxPushConstantsSize = 256;
    return context;
}

std::size_t EventAt(const std::string& name) {
    return static_cast<std::size_t>(std::ranges::find(gpu.events, name) - gpu.events.begin());
}

void ProbeEncodesTheRepeatedCopyTwice() {
    gpu = {};
    const auto context = MakeContext();
    const auto probe = Graphics::ProbeImportWriteProtection(context);
    Expect(probe.failure == nullptr, std::string("the probe failed at ") + (probe.failure != nullptr ? probe.failure : ""));
    Expect(gpu.submissions.size() == 4 && gpu.made == 4, "the probe does not submit four lists of its own");
    Expect(gpu.submissions[0].copies == 1 && gpu.submissions[1].copies == 1, "the repeated copy is not encoded twice");
    Expect(gpu.submissions[2].fills == 1 && gpu.submissions[3].fills == 1, "the fills are missing");
    Expect(gpu.waits == std::vector<std::uint64_t>{1, 2, 3, 4}, "a submission is not waited for before the next step");
    Expect(probe.staleAfterFill == 0, "the last fill does not hold the last fill's value");
    Expect(EventAt("idle") == gpu.events.size(), "a finished probe waits for the idle queue");
    Expect(gpu.lists.empty() && gpu.objects.empty(), "the probe leaves objects behind");
}

void ProbeSeesAFillThatNeverArrives() {
    gpu = {};
    gpu.runs = false;
    const auto probe = Graphics::ProbeImportWriteProtection(MakeContext());
    Expect(probe.failure == nullptr && probe.staleAfterFill == probe.pages, "a fill that never arrives is not seen as stale");
}

void ProbeSettlesTheQueueAfterAFailedWait(QueueWait outcome, VkResult result) {
    gpu = {};
    gpu.outcome = outcome;
    const auto probe = Graphics::ProbeImportWriteProtection(MakeContext());
    Expect(probe.failure != nullptr && probe.result == result, "a failed wait is not reported");
    Expect(gpu.submissions.size() == 1, "the probe goes on after a failed wait");
    Expect(EventAt("idle") < EventAt("destroy buffer") && EventAt("destroy buffer") < gpu.events.size(), "the probe frees its buffers before the queue is idle");
    Expect(gpu.lists.empty() && gpu.objects.empty(), "a failed probe leaves objects behind");
}

void ProbeReportsARefusedSubmission() {
    gpu = {};
    gpu.refuses = true;
    const auto probe = Graphics::ProbeImportWriteProtection(MakeContext());
    Expect(probe.failure != nullptr && probe.result == VK_ERROR_DEVICE_LOST, "a refused submission is not reported");
    Expect(gpu.waits.empty() && gpu.lists.empty() && gpu.objects.empty(), "a refused submission is waited for or leaves objects behind");
}

void FramesKeepThreeSubmissionsAtMost() {
    gpu = {};
    const auto context = MakeContext();
    const auto target = reinterpret_cast<VkImage>(std::uintptr_t{0x30});
    const auto done = reinterpret_cast<VkSemaphore>(std::uintptr_t{0x40});
    {
        FrameGenerator generator(context, VK_FORMAT_B8G8R8A8_UNORM, {256, 128});
        for (int frame = 0; frame < 3; ++frame) generator.SubmitNewest(context.queue, target, done);
        Expect(gpu.waits.empty(), "one of the first three frames waits");
        generator.SubmitNewest(context.queue, target, done);
        generator.SubmitNewest(context.queue, target, done);
        Expect(gpu.waits == std::vector<std::uint64_t>{1, 2}, "a frame does not wait for the one three before it");
        for (const auto& submission : gpu.submissions) Expect(submission.signals == std::vector{done} && submission.fills == 1, "a frame does not signal its semaphore or has no picture");
        Expect(gpu.lists.empty(), "a submitted list is kept");
        gpu.waits.clear();
        gpu.events.clear();
    }
    std::ranges::sort(gpu.waits);
    Expect(gpu.waits == std::vector<std::uint64_t>{3, 4, 5}, "the generator does not wait for its last three frames");
    Expect(EventAt("destroy image") < gpu.events.size() && std::find(gpu.events.begin() + static_cast<std::ptrdiff_t>(EventAt("destroy image")), gpu.events.end(), "wait") == gpu.events.end(), "the generator frees its images before its frames are done");
}

void ALostQueueStopsAFrame() {
    gpu = {};
    const auto context = MakeContext();
    const auto target = reinterpret_cast<VkImage>(std::uintptr_t{0x30});
    const auto done = reinterpret_cast<VkSemaphore>(std::uintptr_t{0x40});
    FrameGenerator generator(context, VK_FORMAT_B8G8R8A8_UNORM, {256, 128});
    for (int frame = 0; frame < 3; ++frame) generator.SubmitNewest(context.queue, target, done);
    gpu.outcome = QueueWait::Lost;
    bool refused = false;
    try {
        generator.SubmitNewest(context.queue, target, done);
    } catch (const std::runtime_error&) {
        refused = true;
    }
    Expect(refused && gpu.submissions.size() == 3, "a frame is submitted to a lost queue");
}

}

extern "C" const Metal::TestHooks* aps5_metal_test_hooks() {
    return &Hooks();
}

int main() {
    try {
        ProbeEncodesTheRepeatedCopyTwice();
        ProbeSeesAFillThatNeverArrives();
        ProbeSettlesTheQueueAfterAFailedWait(QueueWait::TimedOut, VK_TIMEOUT);
        ProbeSettlesTheQueueAfterAFailedWait(QueueWait::Lost, VK_ERROR_DEVICE_LOST);
        ProbeReportsARefusedSubmission();
        FramesKeepThreeSubmissionsAtMost();
        ALostQueueStopsAFrame();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    std::puts("import probe and frame submission tests passed");
    return 0;
}
