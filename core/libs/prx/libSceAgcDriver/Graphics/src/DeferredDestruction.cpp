#include "prx/libSceAgcDriver/Graphics/include/NativeFunctions.hpp"
#include "prx/libSceAgcDriver/Graphics/include/DeferredDestruction.hpp"
#include "prx/libSceAgcDriver/Graphics/include/MemoryAccounting.hpp"
#include "prx/libSceAgcDriver/Graphics/include/SyncObjects.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalImages.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalTestHooks.hpp"
#include <cstring>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace AgcDriver::Graphics {

namespace {

constexpr std::size_t DrainObjects = 4096;
constexpr auto DrainAge = std::chrono::seconds(1);

struct Submitted {
    VkFence fence = VK_NULL_HANDLE;
    std::optional<Metal::QueueSerial> serial;
    bool known = false;
};

struct Deferred {
    PFN_vkDestroyBuffer destroyBuffer = nullptr;
    PFN_vkFreeMemory freeMemory = nullptr;
    std::vector<VkBuffer> buffers;
    std::vector<VkImageView> views;
    std::vector<VkSampler> samplers;
    std::vector<VkImage> images;
    std::vector<VkDeviceMemory> memory;
    std::chrono::steady_clock::time_point oldest{};
    std::size_t Objects() const noexcept { return buffers.size() + views.size() + samplers.size() + images.size() + memory.size(); }
};

struct Registry {
    std::mutex mutex;
    std::unordered_map<VkDevice, Deferred> devices;
    std::unordered_map<VkDevice, PFN_vkGetDeviceProcAddr> resolvers;
    PFN_vkGetDeviceProcAddr latest = nullptr;
    PFN_vkQueueSubmit queueSubmit = nullptr;
    PFN_vkDestroyFence destroyFence = nullptr;
    std::unordered_map<VkQueue, Submitted> queues;
    std::size_t submitting = 0;
    bool untracked = false;
};

Registry& registry() {
    static auto& state = *new Registry();
    return state;
}

PFN_vkGetDeviceProcAddr resolverFor(VkDevice device) {
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    const auto found = state.resolvers.find(device);
    return found == state.resolvers.end() ? state.latest : found->second;
}

void destroyAll(VkDevice device, const Deferred& deferred) noexcept {
    for (const auto buffer : deferred.buffers) deferred.destroyBuffer(device, buffer, nullptr);
    for (const auto view : deferred.views) Metal::DestroyImageView(device, view);
    for (const auto sampler : deferred.samplers) Metal::DestroySampler(device, sampler);
    for (const auto image : deferred.images) Metal::DestroyImage(device, image);
    for (const auto memory : deferred.memory) MemoryAccounting::Free(deferred.freeMemory, device, memory);
}

template<typename THandle>
bool defer(VkDevice device, THandle handle, std::vector<THandle> Deferred::*list) noexcept {
    try {
        auto& state = registry();
        std::lock_guard lock(state.mutex);
        const auto found = state.devices.find(device);
        if (found == state.devices.end()) return false;
        auto& deferred = found->second;
        if (deferred.Objects() == 0) deferred.oldest = std::chrono::steady_clock::now();
        (deferred.*list).push_back(handle);
        return true;
    } catch (...) {
        return false;
    }
}

VKAPI_ATTR void VKAPI_CALL deferredDestroyBuffer(VkDevice device, VkBuffer buffer, const VkAllocationCallbacks* allocator) {
    if (buffer == VK_NULL_HANDLE || defer(device, buffer, &Deferred::buffers)) return;
    reinterpret_cast<PFN_vkDestroyBuffer>(resolverFor(device)(device, "vkDestroyBuffer"))(device, buffer, allocator);
}

VKAPI_ATTR void VKAPI_CALL deferredFreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* allocator) {
    if (memory == VK_NULL_HANDLE || defer(device, memory, &Deferred::memory)) return;
    MemoryAccounting::Free(reinterpret_cast<PFN_vkFreeMemory>(resolverFor(device)(device, "vkFreeMemory")), device, memory, allocator);
}

VKAPI_ATTR void VKAPI_CALL deferringNativeFreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* allocator) {
    if (memory == VK_NULL_HANDLE) return;
    if (const auto* hooks = Metal::ActiveTestHooks(); hooks != nullptr && hooks->deviceFunction != nullptr) {
        if (const auto routed = reinterpret_cast<PFN_vkFreeMemory>(hooks->deviceFunction(device, "vkFreeMemory"))) {
            MemoryAccounting::Free(routed, device, memory, allocator);
            return;
        }
    }
    if (defer(device, memory, &Deferred::memory)) return;
    static const auto free = reinterpret_cast<PFN_vkFreeMemory>(Metal::NativeDeviceFunction("vkFreeMemory"));
    MemoryAccounting::Free(free, device, memory, allocator);
}

template<typename TSubmit>
void trackSubmission(VkQueue queue, const TSubmit& submit) {
    auto& state = registry();
    Submitted* entry = nullptr;
    {
        std::lock_guard lock(state.mutex);
        ++state.submitting;
        try {
            entry = &state.queues[queue];
        } catch (...) {
            state.untracked = true;
        }
    }
    const auto finish = [&](const Submitted& submitted) {
        std::lock_guard lock(state.mutex);
        --state.submitting;
        if (entry != nullptr) *entry = submitted;
    };
    Submitted submitted;
    try {
        submitted = submit();
    } catch (...) {
        finish({});
        throw;
    }
    finish(submitted);
}

VkResult trackSubmit(PFN_vkQueueSubmit submit, VkQueue queue, std::uint32_t count, const VkSubmitInfo* submits, VkFence fence) {
    auto result = VK_SUCCESS;
    trackSubmission(queue, [&] {
        result = submit(queue, count, submits, fence);
        return result == VK_SUCCESS ? Submitted{fence, std::nullopt, fence != VK_NULL_HANDLE} : Submitted{};
    });
    return result;
}

void forgetFence(VkFence fence) {
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    for (auto& [queue, submitted] : state.queues) {
        if (fence != VK_NULL_HANDLE && submitted.fence == fence) submitted = {};
    }
}

VKAPI_ATTR VkResult VKAPI_CALL trackedQueueSubmit(VkQueue queue, std::uint32_t count, const VkSubmitInfo* submits, VkFence fence) {
    PFN_vkQueueSubmit submit = nullptr;
    {
        auto& state = registry();
        std::lock_guard lock(state.mutex);
        submit = state.queueSubmit;
    }
    return trackSubmit(submit, queue, count, submits, fence);
}

VKAPI_ATTR void VKAPI_CALL trackedDestroyFence(VkDevice device, VkFence fence, const VkAllocationCallbacks* allocator) {
    PFN_vkDestroyFence destroy = nullptr;
    {
        auto& state = registry();
        std::lock_guard lock(state.mutex);
        destroy = state.destroyFence;
    }
    forgetFence(fence);
    destroy(device, fence, allocator);
}

bool deferring() {
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    return !state.devices.empty();
}

VKAPI_ATTR VkResult VKAPI_CALL trackedNativeQueueSubmit(VkQueue queue, std::uint32_t count, const VkSubmitInfo* submits, VkFence fence) {
    static const auto submit = reinterpret_cast<PFN_vkQueueSubmit>(Metal::NativeDeviceFunction("vkQueueSubmit"));
    if (!deferring()) return submit(queue, count, submits, fence);
    return trackSubmit(submit, queue, count, submits, fence);
}

PFN_vkVoidFunction trackedSubmissionProc(VkDevice device, const char* name) {
    const bool submit = std::strcmp(name, "vkQueueSubmit") == 0;
    if (!submit && std::strcmp(name, "vkDestroyFence") != 0) return nullptr;
    const auto real = resolverFor(device)(device, name);
    if (real == nullptr) return nullptr;
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    if (submit) {
        const auto function = reinterpret_cast<PFN_vkQueueSubmit>(real);
        if (state.queueSubmit != nullptr && state.queueSubmit != function) return real;
        state.queueSubmit = function;
        return reinterpret_cast<PFN_vkVoidFunction>(&trackedQueueSubmit);
    }
    const auto function = reinterpret_cast<PFN_vkDestroyFence>(real);
    if (state.destroyFence != nullptr && state.destroyFence != function) return real;
    state.destroyFence = function;
    return reinterpret_cast<PFN_vkVoidFunction>(&trackedDestroyFence);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL submissionTrackingProc(VkDevice device, const char* name) {
    if (const auto tracked = trackedSubmissionProc(device, name)) return tracked;
    return resolverFor(device)(device, name);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL deferringDeviceProc(VkDevice device, const char* name) {
    if (std::strcmp(name, "vkDestroyBuffer") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&deferredDestroyBuffer);
    if (std::strcmp(name, "vkFreeMemory") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&deferredFreeMemory);
    return submissionTrackingProc(device, name);
}

bool queuesIdle(const Context& context, const Registry& state) {
    if (state.submitting != 0 || state.untracked || state.devices.size() != 1) return false;
    for (const auto& [queue, submitted] : state.queues) {
        if (!submitted.known) return false;
        if (submitted.serial ? Metal::ReachedSerial(queue) < *submitted.serial : FenceStatus(context, submitted.fence) != VK_SUCCESS) return false;
    }
    return true;
}

}

PFN_vkGetDeviceProcAddr DeferDestructionToIdle(VkDevice device, PFN_vkGetDeviceProcAddr resolver) {
    if (device == VK_NULL_HANDLE || resolver == nullptr) throw std::invalid_argument("AGC graphics: deferred destruction needs a device and its resolver");
    Deferred deferred;
    deferred.destroyBuffer = reinterpret_cast<PFN_vkDestroyBuffer>(resolver(device, "vkDestroyBuffer"));
    deferred.freeMemory = reinterpret_cast<PFN_vkFreeMemory>(resolver(device, "vkFreeMemory"));
    if (deferred.destroyBuffer == nullptr || deferred.freeMemory == nullptr) throw std::runtime_error("AGC graphics: missing Vulkan function: vkDestroyBuffer or vkFreeMemory");
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    if (!state.devices.empty() && state.latest != resolver) throw std::runtime_error("AGC graphics: deferred destruction found two different device resolvers");
    if (!state.devices.emplace(device, std::move(deferred)).second) throw std::runtime_error("AGC graphics: deferred destruction was set up twice for one device");
    state.resolvers.insert_or_assign(device, resolver);
    state.latest = resolver;
    return &deferringDeviceProc;
}

void DestroyDeferredAtIdle(const Context& context, std::chrono::steady_clock::time_point now) {
    auto& state = registry();
    {
        std::lock_guard lock(state.mutex);
        const auto found = state.devices.find(context.device);
        if (found == state.devices.end() || found->second.Objects() == 0) return;
    }
    const auto waitIdle = NativeFunction<PFN_vkQueueWaitIdle>(context, "vkQueueWaitIdle");
    const auto take = [&](Deferred& deferred) {
        Deferred taken;
        taken.destroyBuffer = deferred.destroyBuffer;
        taken.freeMemory = deferred.freeMemory;
        taken.buffers.swap(deferred.buffers);
        taken.views.swap(deferred.views);
        taken.samplers.swap(deferred.samplers);
        taken.images.swap(deferred.images);
        taken.memory.swap(deferred.memory);
        destroyAll(context.device, taken);
    };
    {
        std::lock_guard lock(state.mutex);
        const auto found = state.devices.find(context.device);
        if (found == state.devices.end()) return;
        auto& deferred = found->second;
        const auto objects = deferred.Objects();
        if (objects == 0) return;
        if (queuesIdle(context, state)) {
            take(deferred);
            return;
        }
        if (objects < DrainObjects && now - deferred.oldest < DrainAge) return;
    }
    const auto idle = waitIdle(context.queue);
    if (idle != VK_SUCCESS && idle != VK_ERROR_DEVICE_LOST) throw std::runtime_error("AGC graphics: vkQueueWaitIdle before destroying deferred objects: Vulkan result " + std::to_string(idle));
    std::lock_guard lock(state.mutex);
    const auto found = state.devices.find(context.device);
    if (found != state.devices.end()) take(found->second);
}

void DestroyDeferredObjects(VkDevice device) noexcept {
    Deferred taken;
    {
        auto& state = registry();
        std::lock_guard lock(state.mutex);
        const auto found = state.devices.find(device);
        if (found == state.devices.end()) return;
        taken = std::move(found->second);
        state.devices.erase(found);
    }
    destroyAll(device, taken);
}

PFN_vkGetDeviceProcAddr TrackSubmissionsForDeferredDestruction() {
    return &submissionTrackingProc;
}

bool IsDeferredMemoryFree(PFN_vkFreeMemory freeMemory) {
    if (freeMemory == &deferringNativeFreeMemory) return true;
    return freeMemory == &deferredFreeMemory;
}

bool DeferBufferDestruction(VkDevice device, VkBuffer buffer) {
    return buffer != VK_NULL_HANDLE && defer(device, buffer, &Deferred::buffers);
}

bool DeferMemoryFree(VkDevice device, VkDeviceMemory memory) {
    return memory != VK_NULL_HANDLE && defer(device, memory, &Deferred::memory);
}

bool DeferImageDestruction(VkDevice device, VkImage image) {
    return image != VK_NULL_HANDLE && defer(device, image, &Deferred::images);
}

bool DeferImageViewDestruction(VkDevice device, VkImageView view) {
    return view != VK_NULL_HANDLE && defer(device, view, &Deferred::views);
}

bool DeferSamplerDestruction(VkDevice device, VkSampler sampler) {
    return sampler != VK_NULL_HANDLE && defer(device, sampler, &Deferred::samplers);
}

PFN_vkFreeMemory DeferringNativeFreeMemory() {
    return &deferringNativeFreeMemory;
}

PFN_vkQueueSubmit TrackedNativeQueueSubmit() {
    return &trackedNativeQueueSubmit;
}

Metal::QueueSerial SubmitTracked(VkQueue queue, std::span<const VkCommandBuffer> lists, std::span<const Metal::SubmitPoint> waits, std::span<const Metal::SubmitPoint> signals) {
    if (!deferring()) return Metal::SubmitLists(queue, lists, waits, signals);
    Metal::QueueSerial serial;
    trackSubmission(queue, [&] {
        serial = Metal::SubmitLists(queue, lists, waits, signals);
        return Submitted{VK_NULL_HANDLE, serial, true};
    });
    return serial;
}

void ForgetSubmittedFence(VkFence fence) {
    forgetFence(fence);
}

void ForgetQueue(VkQueue queue) noexcept {
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    state.queues.erase(queue);
}

std::size_t DeferredObjects(VkDevice device) {
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    const auto found = state.devices.find(device);
    return found == state.devices.end() ? 0 : found->second.Objects();
}

DeferredList DeferredObjectList(VkDevice device) {
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    const auto found = state.devices.find(device);
    if (found == state.devices.end()) return {};
    const auto& deferred = found->second;
    return {deferred.buffers.size(), deferred.images.size(), deferred.views.size(), deferred.samplers.size(), deferred.memory, deferred.oldest};
}

}
