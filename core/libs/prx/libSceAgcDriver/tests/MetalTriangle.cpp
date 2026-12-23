#include "prx/libSceAgcDriver/Execution/include/MetalDevice.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalImages.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"
#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "Triangle_frag_spv.h"
#include "Triangle_vert_spv.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

constexpr int Skipped = 77;
constexpr std::uint32_t Width = 128;
constexpr std::uint32_t Height = 96;
constexpr std::array<std::uint8_t, 4> Background{16, 24, 40, 255};
alignas(256) std::array<std::byte, Width * Height * 4> Pixels{};

void Expect(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error("metal triangle: " + what);
}

ShaderRecompiler::RecompileResult Program(const std::uint32_t* words, std::size_t count) {
    ShaderRecompiler::RecompileResult result;
    result.spirv = std::vector<std::uint32_t>(words, words + count);
    return result;
}

struct Programs {
    ShaderRecompiler::RecompileResult vertex = Program(TRIANGLE_vert_SPV, std::size(TRIANGLE_vert_SPV));
    ShaderRecompiler::RecompileResult fragment = Program(TRIANGLE_frag_SPV, std::size(TRIANGLE_frag_SPV));
    std::array<AgcDriver::Graphics::CompiledShader, 2> Shaders() const {
        return {{{ShaderRecompiler::ShaderStage::Vertex, &vertex, 0}, {ShaderRecompiler::ShaderStage::Fragment, &fragment, 0}}};
    }
};

void Clear() {
    for (std::size_t i = 0; i < Pixels.size(); i += 4) {
        for (std::size_t c = 0; c < 4; ++c) Pixels[i + c] = std::byte{Background[c]};
    }
}

AgcDriver::Graphics::State TriangleState() {
    AgcDriver::Graphics::State state{};
    state.stages.path = AgcDriver::Graphics::ShaderPath::Vertex;
    state.color = {reinterpret_cast<std::uintptr_t>(Pixels.data()), {Width, Height}, VK_FORMAT_R8G8B8A8_UNORM, Pixels.size(), 0xe4u};
    state.colors = {state.color};
    state.hasColorTarget = true;
    state.renderExtent = {Width, Height};
    state.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    state.viewport = {0, static_cast<float>(Height), static_cast<float>(Width), -static_cast<float>(Height), 0, 1};
    state.negativeOneToOne = false;
    state.scissor = {{0, 0}, {Width, Height}};
    state.cullMode = VK_CULL_MODE_NONE;
    state.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    state.blend.colorWriteMask = 15;
    state.blends = {state.blend};
    state.blendConstants = {};
    return state;
}

const std::array<std::uint16_t, 3> Indices{0, 1, 2};

AgcDriver::Pm4::DrawParameters IndexedDraw() {
    return {reinterpret_cast<std::uintptr_t>(Indices.data()), 3, 2, 1, 0};
}

AgcDriver::Pm4::DrawParameters AutoDraw() {
    return {0, 3, 0, 1, 0, false};
}

std::size_t Offset(std::uint32_t x, std::uint32_t y) {
    return (static_cast<std::size_t>(y) * Width + x) * 4u;
}

bool IsBackground(std::size_t offset) {
    for (std::size_t c = 0; c < 4; ++c) {
        if (std::to_integer<std::uint8_t>(Pixels[offset + c]) != Background[c]) return false;
    }
    return true;
}

std::vector<std::byte> DrawOnMetal(AgcDriver::Metal::MetalDevice& device, const Programs& programs, const AgcDriver::Pm4::DrawParameters& draw) {
    Clear();
    const auto shaders = programs.Shaders();
    device.Draw(TriangleState(), draw, shaders);
    device.WaitIdle();
    return {Pixels.begin(), Pixels.end()};
}

void CheckTranslation(const Programs& programs) {
    const auto vertex = AgcDriver::Metal::TranslateShader(programs.vertex.spirv.Words(), ShaderRecompiler::ShaderStage::Vertex);
    const auto fragment = AgcDriver::Metal::TranslateShader(programs.fragment.spirv.Words(), ShaderRecompiler::ShaderStage::Fragment);
    Expect(!vertex.entryPoint.empty() && vertex.source.find(vertex.entryPoint) != std::string::npos, "the vertex MSL lacks its entry point");
    Expect(!fragment.entryPoint.empty() && fragment.source.find(fragment.entryPoint) != std::string::npos, "the fragment MSL lacks its entry point");
    Expect(vertex.source.find("[[vertex_id]]") != std::string::npos, "the vertex MSL does not read the vertex index");
    Expect(!vertex.bindsResources && !fragment.bindsResources, "the triangle shaders were reported as binding resources");
    bool refused = false;
    try {
        AgcDriver::Metal::TranslateShader(programs.vertex.spirv.Words(), ShaderRecompiler::ShaderStage::Geometry);
    } catch (const AgcDriver::Metal::MetalUnsupported&) {
        refused = true;
    }
    Expect(refused, "a geometry stage was not refused");
    refused = false;
    try {
        AgcDriver::Metal::TranslateShader(programs.vertex.spirv.Words(), ShaderRecompiler::ShaderStage::Fragment);
    } catch (const std::runtime_error&) {
        refused = true;
    }
    Expect(refused, "a vertex module was translated as a pixel shader");
}

void CheckRendering(AgcDriver::Metal::MetalDevice& device, const Programs& programs, std::vector<std::byte>& indexed) {
    indexed = DrawOnMetal(device, programs, IndexedDraw());
    const auto center = Offset(Width / 2, Height / 2);
    Expect(std::to_integer<unsigned>(Pixels[center]) > 30 && std::to_integer<unsigned>(Pixels[center + 1]) > 30 && std::to_integer<unsigned>(Pixels[center + 2]) > 30 && std::to_integer<unsigned>(Pixels[center + 3]) == 255, "the triangle center was not rendered");
    Expect(IsBackground(Offset(0, 0)) && IsBackground(Offset(Width - 1, 0)) && IsBackground(Offset(0, Height - 1)) && IsBackground(Offset(Width - 1, Height - 1)), "a corner outside the triangle changed");
    const auto apex = Offset(Width / 2, Height * 3 / 20);
    const auto baseLeft = Offset(Width * 3 / 20, Height * 17 / 20);
    Expect(IsBackground(Offset(Width / 2, Height * 17 / 20 + 4)) && !IsBackground(Offset(Width / 2, Height * 17 / 20 - 2)), "the triangle base is not where the Vulkan viewport puts it");
    Expect(!IsBackground(apex) || !IsBackground(Offset(Width / 2, Height * 3 / 20 + 2)), "the triangle apex is not near the top");
    Expect(std::to_integer<unsigned>(Pixels[baseLeft]) > std::to_integer<unsigned>(Pixels[baseLeft + 2]) || IsBackground(baseLeft), "the red vertex is not at the bottom left");
    const auto libraries = device.LibrariesBuilt();
    const auto pipelines = device.PipelinesBuilt();
    Expect(libraries == 2 && pipelines == 1, "the first draw built " + std::to_string(libraries) + " libraries and " + std::to_string(pipelines) + " pipelines");
    const auto automatic = DrawOnMetal(device, programs, AutoDraw());
    Expect(automatic == indexed, "the auto-index draw differs from the indexed draw");
    Expect(device.LibrariesBuilt() == libraries && device.PipelinesBuilt() == pipelines, "a repeated draw rebuilt its shaders or pipeline");
}

void CheckBatchedDraws(AgcDriver::Metal::MetalDevice& device, const Programs& programs, const std::vector<std::byte>& indexed) {
    Clear();
    const auto shaders = programs.Shaders();
    auto state = TriangleState();
    state.blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
    state.blends = {state.blend};
    device.Draw(state, IndexedDraw(), shaders);
    state.blend.colorWriteMask = VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    state.blends = {state.blend};
    device.Draw(state, AutoDraw(), shaders);
    device.WaitIdle();
    Expect(std::equal(Pixels.begin(), Pixels.end(), indexed.begin()), "two draws into one target before a wait differ from one full draw");
}

void CheckRefusal(AgcDriver::Metal::MetalDevice& device, const Programs& programs) {
    Clear();
    const auto shaders = programs.Shaders();
    auto state = TriangleState();
    state.blend.blendEnable = VK_TRUE;
    state.blends = {state.blend};
    bool refused = false;
    try {
        device.Draw(state, IndexedDraw(), shaders);
    } catch (const AgcDriver::Metal::MetalUnsupported&) {
        refused = true;
    }
    device.WaitIdle();
    Expect(refused, "a blended draw was not refused");
    Expect(std::all_of(Pixels.begin(), Pixels.end(), [index = std::size_t{0}](std::byte value) mutable { return std::to_integer<std::uint8_t>(value) == Background[index++ % 4]; }), "a refused draw changed the target");
}

void CheckVulkanOnMetalInstance(const AgcDriver::Metal::MetalDevice& metal) {
    const auto getInstanceProc = AgcDriver::Metal::VulkanOnMetalInstanceProcAddr();
    const auto function = [&](const char* name) { return getInstanceProc(VK_NULL_HANDLE, name); };
    Expect(function("vkNotAnEntryPoint") == nullptr, "an unknown entry point resolved");
    const auto createInstance = reinterpret_cast<PFN_vkCreateInstance>(function("vkCreateInstance"));
    const auto destroyInstance = reinterpret_cast<PFN_vkDestroyInstance>(function("vkDestroyInstance"));
    const auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(function("vkEnumeratePhysicalDevices"));
    const auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(function("vkGetPhysicalDeviceProperties"));
    const auto families = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(function("vkGetPhysicalDeviceQueueFamilyProperties"));
    Expect(createInstance != nullptr && destroyInstance != nullptr && enumerate != nullptr && properties != nullptr && families != nullptr, "an instance entry point is missing");
    VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    application.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    create.pApplicationInfo = &application;
    const char* unknown = "VK_KHR_display";
    create.enabledExtensionCount = 1;
    create.ppEnabledExtensionNames = &unknown;
    VkInstance instance = VK_NULL_HANDLE;
    Expect(createInstance(&create, nullptr, &instance) == VK_ERROR_EXTENSION_NOT_PRESENT, "an instance with an unsupported extension was created");
    create.enabledExtensionCount = 0;
    create.ppEnabledExtensionNames = nullptr;
    Expect(createInstance(&create, nullptr, &instance) == VK_SUCCESS && instance != VK_NULL_HANDLE, "vkCreateInstance failed");
    std::uint32_t count = 0;
    Expect(enumerate(instance, &count, nullptr) == VK_SUCCESS && count >= 1, "no physical device");
    std::vector<VkPhysicalDevice> devices(count);
    Expect(enumerate(instance, &count, devices.data()) == VK_SUCCESS, "vkEnumeratePhysicalDevices failed");
    bool found = false;
    for (const auto device : devices) {
        VkPhysicalDeviceProperties described{};
        properties(device, &described);
        Expect(described.apiVersion >= VK_API_VERSION_1_1 && described.limits.maxImageDimension2D >= 16384, "a physical device reports less than Vulkan 1.1 limits");
        std::uint32_t familyCount = 0;
        families(device, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> queues(familyCount);
        families(device, &familyCount, queues.data());
        Expect(familyCount == 1 && (queues[0].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) == (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT), "no graphics and compute queue family");
        found = found || metal.DeviceName() == described.deviceName;
    }
    Expect(found, "no physical device is the Metal device");
    const auto setEvent = reinterpret_cast<PFN_vkCmdSetEvent>(function("vkCmdSetEvent"));
    Expect(setEvent != nullptr, "vkCmdSetEvent does not resolve");
    bool refused = false;
    try {
        setEvent(VK_NULL_HANDLE, VK_NULL_HANDLE, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    } catch (const AgcDriver::Metal::MetalUnsupported& error) {
        refused = std::string(error.what()).find("vkCmdSetEvent") != std::string::npos;
    }
    Expect(refused, "an unimplemented entry point did not throw naming itself");
    destroyInstance(instance, nullptr);
}

void CheckDestroyAfterFailedEncode(const AgcDriver::Metal::MetalDevice& metal) {
    const auto getInstanceProc = AgcDriver::Metal::VulkanOnMetalInstanceProcAddr();
    const auto function = [&](const char* name) { return getInstanceProc(VK_NULL_HANDLE, name); };
    const auto createInstance = reinterpret_cast<PFN_vkCreateInstance>(function("vkCreateInstance"));
    const auto destroyInstance = reinterpret_cast<PFN_vkDestroyInstance>(function("vkDestroyInstance"));
    const auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(function("vkEnumeratePhysicalDevices"));
    const auto createDevice = reinterpret_cast<PFN_vkCreateDevice>(function("vkCreateDevice"));
    const auto destroyDevice = reinterpret_cast<PFN_vkDestroyDevice>(function("vkDestroyDevice"));
    const auto getQueue = reinterpret_cast<PFN_vkGetDeviceQueue>(function("vkGetDeviceQueue"));
    const auto createSemaphore = reinterpret_cast<PFN_vkCreateSemaphore>(function("vkCreateSemaphore"));
    const auto destroySemaphore = reinterpret_cast<PFN_vkDestroySemaphore>(function("vkDestroySemaphore"));
    const auto submit = reinterpret_cast<PFN_vkQueueSubmit>(function("vkQueueSubmit"));
    const auto waitIdle = reinterpret_cast<PFN_vkDeviceWaitIdle>(function("vkDeviceWaitIdle"));
    Expect(createInstance != nullptr && destroyInstance != nullptr && enumerate != nullptr && createDevice != nullptr && destroyDevice != nullptr && getQueue != nullptr && createSemaphore != nullptr && destroySemaphore != nullptr && submit != nullptr && waitIdle != nullptr, "a device entry point is missing");
    VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    application.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    create.pApplicationInfo = &application;
    VkInstance instance = VK_NULL_HANDLE;
    Expect(createInstance(&create, nullptr, &instance) == VK_SUCCESS, "vkCreateInstance failed");
    std::uint32_t count = 1;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    Expect(enumerate(instance, &count, &physical) >= VK_SUCCESS && count == 1, "no physical device");
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    VkDevice device = VK_NULL_HANDLE;
    const auto created = createDevice(physical, &deviceInfo, nullptr, &device);
    if (created == VK_ERROR_INITIALIZATION_FAILED && metal.DeviceName().find("Paravirtual") != std::string::npos) {
        std::printf("the check of destroying a device after a failed submission is skipped, %s cannot create the device\n", metal.DeviceName().c_str());
        destroyInstance(instance, nullptr);
        return;
    }
    Expect(created == VK_SUCCESS, "vkCreateDevice failed on " + metal.DeviceName() + " with " + std::to_string(static_cast<int>(created)));
    VkQueue queue = VK_NULL_HANDLE;
    getQueue(device, 0, 0, &queue);
    Expect(queue != VK_NULL_HANDLE, "no queue");
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo semaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    semaphoreInfo.pNext = &type;
    VkSemaphore semaphore = VK_NULL_HANDLE;
    Expect(createSemaphore(device, &semaphoreInfo, nullptr, &semaphore) == VK_SUCCESS, "vkCreateSemaphore failed");
    const std::uint64_t value = 1;
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkTimelineSemaphoreSubmitInfo waitValues{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    waitValues.waitSemaphoreValueCount = 1;
    waitValues.pWaitSemaphoreValues = &value;
    VkSubmitInfo waiting{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    waiting.pNext = &waitValues;
    waiting.waitSemaphoreCount = 1;
    waiting.pWaitSemaphores = &semaphore;
    waiting.pWaitDstStageMask = &stage;
    VkTimelineSemaphoreSubmitInfo signalValues{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    signalValues.signalSemaphoreValueCount = 1;
    signalValues.pSignalSemaphoreValues = &value;
    VkSubmitInfo signaling{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    signaling.pNext = &signalValues;
    signaling.signalSemaphoreCount = 1;
    signaling.pSignalSemaphores = &semaphore;
    std::string thrown;
    try {
        Expect(submit(queue, 1, &waiting, VK_NULL_HANDLE) == VK_SUCCESS, "the waiting submission was not accepted");
        static_cast<void>(submit(queue, 1, &signaling, VK_NULL_HANDLE));
        static_cast<void>(waitIdle(device));
        static_cast<void>(waitIdle(device));
    } catch (const AgcDriver::Metal::MetalUnsupported& error) {
        thrown = error.what();
    }
    Expect(thrown.find("a later submission signals") != std::string::npos, "a submission the backend cannot encode was not refused: " + thrown);
    bool destroyed = false;
    try {
        destroySemaphore(device, semaphore, nullptr);
        destroyDevice(device, nullptr);
        destroyed = true;
    } catch (const std::exception&) {
    }
    Expect(destroyed, "destroying a device after a failed submission threw the failure again");
    destroyInstance(instance, nullptr);
}

void CheckNoCommandPoolRefused() {
    const auto allocate = reinterpret_cast<PFN_vkAllocateCommandBuffers>(AgcDriver::Metal::NativeDeviceFunction("vkAllocateCommandBuffers"));
    const auto release = reinterpret_cast<PFN_vkFreeCommandBuffers>(AgcDriver::Metal::NativeDeviceFunction("vkFreeCommandBuffers"));
    Expect(allocate != nullptr && release != nullptr, "the native command pool functions are missing");
    const auto refused = [](const char* call, const auto& body) {
        try {
            body();
        } catch (const std::invalid_argument& error) {
            Expect(std::string_view(error.what()).find(call) != std::string_view::npos, std::string("the refusal of a missing command pool does not name ") + call + ": " + error.what());
            return;
        }
        throw std::runtime_error(std::string(call) + " accepted a missing command pool");
    };
    VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    info.commandBufferCount = 1;
    VkCommandBuffer buffer = VK_NULL_HANDLE;
    refused("vkAllocateCommandBuffers", [&] { allocate(VK_NULL_HANDLE, &info, &buffer); });
    refused("vkFreeCommandBuffers", [&] { release(VK_NULL_HANDLE, VK_NULL_HANDLE, 1, &buffer); });
}

void CheckFenceDestroyedAfterWait(const AgcDriver::Metal::MetalDevice& metal) {
    constexpr int Rounds = 4000;
    const auto getInstanceProc = AgcDriver::Metal::VulkanOnMetalInstanceProcAddr();
    const auto function = [&](const char* name) { return getInstanceProc(VK_NULL_HANDLE, name); };
    const auto createInstance = reinterpret_cast<PFN_vkCreateInstance>(function("vkCreateInstance"));
    const auto destroyInstance = reinterpret_cast<PFN_vkDestroyInstance>(function("vkDestroyInstance"));
    const auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(function("vkEnumeratePhysicalDevices"));
    const auto createDevice = reinterpret_cast<PFN_vkCreateDevice>(function("vkCreateDevice"));
    const auto destroyDevice = reinterpret_cast<PFN_vkDestroyDevice>(function("vkDestroyDevice"));
    const auto getQueue = reinterpret_cast<PFN_vkGetDeviceQueue>(function("vkGetDeviceQueue"));
    const auto createFence = reinterpret_cast<PFN_vkCreateFence>(function("vkCreateFence"));
    const auto destroyFence = reinterpret_cast<PFN_vkDestroyFence>(function("vkDestroyFence"));
    const auto waitFences = reinterpret_cast<PFN_vkWaitForFences>(function("vkWaitForFences"));
    const auto fenceStatus = reinterpret_cast<PFN_vkGetFenceStatus>(function("vkGetFenceStatus"));
    const auto submit = reinterpret_cast<PFN_vkQueueSubmit>(function("vkQueueSubmit"));
    const auto waitIdle = reinterpret_cast<PFN_vkDeviceWaitIdle>(function("vkDeviceWaitIdle"));
    Expect(createInstance != nullptr && destroyInstance != nullptr && enumerate != nullptr && createDevice != nullptr && destroyDevice != nullptr && getQueue != nullptr && createFence != nullptr && destroyFence != nullptr && waitFences != nullptr && fenceStatus != nullptr && submit != nullptr && waitIdle != nullptr, "the fence functions are missing");
    VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    application.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    create.pApplicationInfo = &application;
    VkInstance instance = VK_NULL_HANDLE;
    Expect(createInstance(&create, nullptr, &instance) == VK_SUCCESS, "vkCreateInstance failed");
    std::uint32_t count = 1;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    Expect(enumerate(instance, &count, &physical) >= VK_SUCCESS && count == 1, "no physical device");
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    VkDevice device = VK_NULL_HANDLE;
    const auto created = createDevice(physical, &deviceInfo, nullptr, &device);
    if (created == VK_ERROR_INITIALIZATION_FAILED && metal.DeviceName().find("Paravirtual") != std::string::npos) {
        std::printf("the check of destroying a fence right after its wait is skipped, %s cannot create the device\n", metal.DeviceName().c_str());
        destroyInstance(instance, nullptr);
        return;
    }
    Expect(created == VK_SUCCESS, "vkCreateDevice failed on " + metal.DeviceName() + " with " + std::to_string(static_cast<int>(created)));
    VkQueue queue = VK_NULL_HANDLE;
    getQueue(device, 0, 0, &queue);
    Expect(queue != VK_NULL_HANDLE, "no queue");
    std::mutex queueMutex;
    std::mutex failureMutex;
    std::string failure;
    std::atomic<bool> failed{false};
    const auto run = [&] {
        try {
            for (int round = 0; round < Rounds && !failed.load(); ++round) {
                VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
                VkFence fence = VK_NULL_HANDLE;
                if (createFence(device, &info, nullptr, &fence) != VK_SUCCESS) throw std::runtime_error("vkCreateFence failed");
                VkResult submitted = VK_SUCCESS;
                {
                    std::lock_guard lock(queueMutex);
                    submitted = submit(queue, 0, nullptr, fence);
                }
                auto waited = submitted;
                if (submitted == VK_SUCCESS && round % 2 == 0) waited = waitFences(device, 1, &fence, VK_TRUE, 5'000'000'000ULL);
                if (submitted == VK_SUCCESS && round % 2 != 0) {
                    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                    do {
                        waited = fenceStatus(device, fence);
                    } while (waited == VK_NOT_READY && std::chrono::steady_clock::now() < until);
                }
                destroyFence(device, fence, nullptr);
                if (waited != VK_SUCCESS) throw std::runtime_error("round " + std::to_string(round) + " ended with " + std::to_string(static_cast<int>(waited)));
            }
        } catch (const std::exception& error) {
            std::lock_guard lock(failureMutex);
            if (failure.empty()) failure = error.what();
            failed.store(true);
        }
    };
    std::thread first(run);
    std::thread second(run);
    first.join();
    second.join();
    static_cast<void>(waitIdle(device));
    destroyDevice(device, nullptr);
    destroyInstance(instance, nullptr);
    Expect(failure.empty(), "submitting, waiting for and destroying fences on two threads failed: " + failure);
}

bool CompareWithVulkan(const Programs& programs, const std::vector<std::byte>& metal) {
    std::unique_ptr<AgcDriver::VulkanDevice> device;
    try {
        device = std::make_unique<AgcDriver::VulkanDevice>();
    } catch (const AgcDriver::VulkanUnavailable& error) {
        if (std::getenv("ANYPS5_REQUIRE_VULKAN") != nullptr) throw;
        std::printf("Vulkan comparison skipped, no usable Vulkan device: %s\n", error.what());
        return false;
    }
    Clear();
    const auto shaders = programs.Shaders();
    device->Draw(TriangleState(), IndexedDraw(), shaders);
    device->WaitIdle();
    std::size_t different = 0;
    for (std::size_t i = 0; i < Pixels.size(); ++i) {
        if (Pixels[i] != metal[i]) ++different;
    }
    Expect(different == 0, std::to_string(different) + " bytes differ from the same draw on Vulkan (" + device->DeviceName() + ")");
    return true;
}

}

std::string DriverOnMetal() {
    std::vector<std::byte> reference;
    {
        AgcDriver::Metal::MetalDevice metal;
        reference = DrawOnMetal(metal, Programs{}, IndexedDraw());
    }
    std::string reached;
    try {
        AgcDriver::VulkanDevice device;
        reached = "the driver's device constructor completed on Metal";
        Clear();
        const Programs programs;
        const auto shaders = programs.Shaders();
        device.Draw(TriangleState(), IndexedDraw(), shaders);
        device.WaitIdle();
        std::size_t different = 0;
        for (std::size_t i = 0; i < Pixels.size(); ++i) {
            if (Pixels[i] != reference[i]) ++different;
        }
        reached += different == 0 ? "; its triangle draw is identical to the direct Metal draw" : "; its triangle draw differs in " + std::to_string(different) + " bytes";
    } catch (const AgcDriver::Metal::MetalUnsupported& error) {
        reached += std::string(reached.empty() ? "the driver's device constructor stopped: " : "; then stopped: ") + error.what();
    }
    return reached;
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--driver-on-metal") {
        try {
            std::printf("%s\n", DriverOnMetal().c_str());
            return 0;
        } catch (const std::exception& error) {
            std::cerr << error.what() << '\n';
            return 1;
        }
    }
    try {
        std::unique_ptr<AgcDriver::Metal::MetalDevice> device;
        try {
            device = std::make_unique<AgcDriver::Metal::MetalDevice>();
        } catch (const AgcDriver::Metal::MetalUnavailable& error) {
            std::printf("skipped, %s\n", error.what());
            return Skipped;
        }
        const Programs programs;
        CheckTranslation(programs);
        std::vector<std::byte> indexed;
        CheckRendering(*device, programs, indexed);
        CheckBatchedDraws(*device, programs, indexed);
        CheckRefusal(*device, programs);
        CheckVulkanOnMetalInstance(*device);
        CheckDestroyAfterFailedEncode(*device);
        CheckFenceDestroyedAfterWait(*device);
        CheckNoCommandPoolRefused();
        const bool compared = CompareWithVulkan(programs, indexed);
        std::printf("metal triangle tests passed on %s%s\n", device->DeviceName().c_str(), compared ? ", identical to Vulkan" : "");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
