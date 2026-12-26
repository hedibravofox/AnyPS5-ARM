#include "prx/libSceAgcDriver/Graphics/include/NativeFunctions.hpp"
#include "prx/libSceAgcDriver/Graphics/include/MemoryAccounting.hpp"
#include "prx/libSceAgcDriver/Graphics/include/DeferredDestruction.hpp"
#include "prx/libSceAgcDriver/Graphics/include/ShaderResources.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalBuffers.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <mutex>

namespace AgcDriver::Graphics {
namespace {

struct DeviceAllocations {
    std::map<VkDeviceMemory, MemoryAccounting::Allocation> allocations;
    std::chrono::steady_clock::time_point reported{};
};

struct Accounting {
    std::mutex mutex;
    std::map<VkDevice, DeviceAllocations> devices;
    std::atomic<bool> complete{true};
};

Accounting& accounting() {
    static Accounting value;
    return value;
}

bool reportDue(VkDevice device) {
    auto& state = accounting();
    std::lock_guard lock(state.mutex);
    auto& last = state.devices[device].reported;
    const auto now = std::chrono::steady_clock::now();
    if (last != std::chrono::steady_clock::time_point{} && now - last < std::chrono::seconds(10)) return false;
    last = now;
    return true;
}

MemoryAccounting::Snapshot reportHeaps(const Context& context, const VkPhysicalDeviceMemoryBudgetPropertiesEXT& reported) {
    const auto snapshot = MemoryAccounting::Read(context.device);
    std::map<std::pair<std::uint32_t, std::string>, std::array<VkDeviceSize, 2>> categories;
    std::array<std::array<VkDeviceSize, 2>, VK_MAX_MEMORY_HEAPS> totals{};
    for (const auto& allocation : snapshot.allocations) {
        auto& category = categories[{allocation.heap, allocation.category}];
        category[0] += allocation.bytes - allocation.retained;
        category[1] += allocation.retained;
        if (allocation.heap >= VK_MAX_MEMORY_HEAPS) continue;
        totals[allocation.heap][0] += allocation.bytes;
        totals[allocation.heap][1] += allocation.retained;
    }
    for (std::uint32_t heap = 0; heap < context.memory.memoryHeapCount && heap < VK_MAX_MEMORY_HEAPS; ++heap) {
        const auto allocated = totals[heap][0];
        const auto retained = totals[heap][1];
        const auto usage = reported.heapUsage[heap];
        std::fprintf(stderr, "[gpu-memory] heap=%u budget=%llu usage=%llu allocated=%llu active=%llu retained=%llu unattributed_usage=%llu tracked_above_usage=%llu complete=%u\n", heap,
            static_cast<unsigned long long>(reported.heapBudget[heap]), static_cast<unsigned long long>(usage), static_cast<unsigned long long>(allocated),
            static_cast<unsigned long long>(allocated - retained), static_cast<unsigned long long>(retained), static_cast<unsigned long long>(usage - std::min(usage, allocated)),
            static_cast<unsigned long long>(allocated - std::min(usage, allocated)), snapshot.complete ? 1u : 0u);
    }
    for (const auto& [key, bytes] : categories) {
        std::fprintf(stderr, "[gpu-memory] heap=%u category=\"%s\" active=%llu retained=%llu\n", key.first, key.second.c_str(), static_cast<unsigned long long>(bytes[0]), static_cast<unsigned long long>(bytes[1]));
    }
    return snapshot;
}

void reportUnavailable() noexcept {
    accounting().complete = false;
    std::fprintf(stderr, "[gpu-memory] allocation report unavailable\n");
}

}

bool MemoryAccounting::Enabled() {
    static const bool enabled = std::getenv("APS5_TRACE_MEMORY_BUDGET") != nullptr;
    return enabled;
}

void MemoryAccounting::Record(VkDevice device, VkDeviceMemory memory, const VkMemoryAllocateInfo& allocation, const VkPhysicalDeviceMemoryProperties& properties, const char* category) noexcept {
    if (!Enabled() || memory == VK_NULL_HANDLE) return;
    auto& state = accounting();
    try {
        const auto heap = allocation.memoryTypeIndex < properties.memoryTypeCount ? properties.memoryTypes[allocation.memoryTypeIndex].heapIndex : VK_MAX_MEMORY_HEAPS;
        std::lock_guard lock(state.mutex);
        auto& allocations = state.devices[device].allocations;
        if (allocations.contains(memory)) state.complete = false;
        allocations.insert_or_assign(memory, Allocation{memory, allocation.allocationSize, 0, heap, category});
    } catch (...) {
        state.complete = false;
    }
}

VkResult MemoryAccounting::Allocate(const Context& context, const VkMemoryAllocateInfo& allocation, const char* category, VkDeviceMemory* memory) {
    const auto result = NativeFunction<PFN_vkAllocateMemory>(context, "vkAllocateMemory")(context.device, &allocation, nullptr, memory);
    if (result == VK_SUCCESS) Record(context.device, *memory, allocation, context.memory, category);
    return result;
}

void MemoryAccounting::Forget(VkDevice device, VkDeviceMemory memory) noexcept {
    if (!Enabled() || memory == VK_NULL_HANDLE) return;
    auto& state = accounting();
    try {
        std::lock_guard lock(state.mutex);
        const auto found = state.devices.find(device);
        if (found != state.devices.end()) found->second.allocations.erase(memory);
    } catch (...) {
        state.complete = false;
    }
}

void MemoryAccounting::Free(PFN_vkFreeMemory freeMemory, VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* allocator) {
    if (!IsDeferredMemoryFree(freeMemory)) Forget(device, memory);
    freeMemory(device, memory, allocator);
}

void MemoryAccounting::Free(const Context& context, VkDeviceMemory memory) {
    Free(NativeFunction<PFN_vkFreeMemory>(context, "vkFreeMemory"), context.device, memory);
}

void MemoryAccounting::Use(VkDevice device, VkDeviceMemory memory, const char* category) noexcept {
    if (!Enabled()) return;
    auto& state = accounting();
    try {
        std::lock_guard lock(state.mutex);
        const auto found = state.devices.find(device);
        if (found == state.devices.end()) return;
        const auto allocation = found->second.allocations.find(memory);
        if (allocation == found->second.allocations.end()) return;
        allocation->second.retained = 0;
        if (category != nullptr) allocation->second.category = category;
    } catch (...) {
        state.complete = false;
    }
}

void MemoryAccounting::Retain(VkDevice device, VkDeviceMemory memory, VkDeviceSize bytes) noexcept {
    if (!Enabled()) return;
    auto& state = accounting();
    try {
        std::lock_guard lock(state.mutex);
        const auto found = state.devices.find(device);
        if (found == state.devices.end()) return;
        const auto allocation = found->second.allocations.find(memory);
        if (allocation == found->second.allocations.end()) return;
        if (bytes > allocation->second.bytes) state.complete = false;
        allocation->second.retained = std::min(bytes, allocation->second.bytes);
    } catch (...) {
        state.complete = false;
    }
}

void MemoryAccounting::ForgetDevice(VkDevice device) noexcept {
    if (!Enabled()) return;
    auto& state = accounting();
    try {
        std::lock_guard lock(state.mutex);
        state.devices.erase(device);
    } catch (...) {
        state.complete = false;
    }
}

void MemoryAccounting::RetainPart(VkDevice device, VkDeviceMemory memory, VkDeviceSize bytes, bool retained) noexcept {
    if (!Enabled()) return;
    auto& state = accounting();
    try {
        std::lock_guard lock(state.mutex);
        const auto found = state.devices.find(device);
        if (found == state.devices.end()) return;
        const auto allocation = found->second.allocations.find(memory);
        if (allocation == found->second.allocations.end()) return;
        auto& value = allocation->second;
        const auto available = retained ? value.bytes - value.retained : value.retained;
        if (bytes > available) state.complete = false;
        const auto change = std::min(bytes, available);
        if (retained) value.retained += change;
        else value.retained -= change;
    } catch (...) {
        state.complete = false;
    }
}

MemoryAccounting::Snapshot MemoryAccounting::Read(VkDevice device) {
    Snapshot result;
    if (!Enabled()) return result;
    auto& state = accounting();
    std::lock_guard lock(state.mutex);
    result.complete = state.complete;
    const auto found = state.devices.find(device);
    if (found == state.devices.end()) return result;
    result.allocations.reserve(found->second.allocations.size());
    for (const auto& [memory, allocation] : found->second.allocations) result.allocations.push_back(allocation);
    return result;
}

void MemoryAccounting::Report(const Context& context, const VkPhysicalDeviceMemoryBudgetPropertiesEXT& reported, const StorageTextureBudgetSnapshot& storage) noexcept {
    if (!Enabled()) return;
    try {
        if (!reportDue(context.device)) return;
        reportHeaps(context, reported);
        if (storage.heap) {
            std::fprintf(stderr, "[gpu-memory] storage heap=%u sampled_live=%llu storage_cached=%llu reserved=%llu available=%llu cap=%llu selected=%llu\n", *storage.heap,
                static_cast<unsigned long long>(storage.sampledBytes), static_cast<unsigned long long>(storage.storageBytes), static_cast<unsigned long long>(storage.reserved),
                static_cast<unsigned long long>(storage.available), static_cast<unsigned long long>(storage.ceiling), static_cast<unsigned long long>(storage.selectedBudget));
        }
    } catch (...) {
        reportUnavailable();
    }
}

void MemoryAccounting::ReportMetal(const Context& context, CacheUse (*readCaches)(const Context&)) noexcept {
    if (!Enabled()) return;
    try {
        if (!reportDue(context.device)) return;
        const auto use = Metal::ReadMemoryUse(context.device);
        const auto caches = readCaches(context);
        VkPhysicalDeviceMemoryBudgetPropertiesEXT reported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
        reported.heapBudget[0] = use.recommended;
        reported.heapUsage[0] = use.allocated;
        const auto snapshot = reportHeaps(context, reported);
        std::fprintf(stderr, "[gpu-memory] caches sampled_live=%llu storage_cached=%llu limit_each=%llu\n", static_cast<unsigned long long>(caches.sampledBytes),
            static_cast<unsigned long long>(caches.storageBytes), static_cast<unsigned long long>(caches.limitEach));
        if (caches.entriesRead) {
            std::fprintf(stderr, "[gpu-memory] sampled-cache entries=%llu host_copies=%llu spare_copies=%llu page_digests=%llu\n", static_cast<unsigned long long>(caches.entries), static_cast<unsigned long long>(caches.copyBytes),
                static_cast<unsigned long long>(caches.spareBytes), static_cast<unsigned long long>(caches.digestBytes));
        } else {
            std::fprintf(stderr, "[gpu-memory] sampled-cache not read, in use\n");
        }
        std::fprintf(stderr, "[gpu-memory] metal-layer argument_buffers=%llu command_scratch=%llu pipelines=%llu libraries=%llu library_sources=%llu\n", static_cast<unsigned long long>(use.argumentBuffers), static_cast<unsigned long long>(use.commandScratch),
            static_cast<unsigned long long>(use.pipelines), static_cast<unsigned long long>(use.libraries), static_cast<unsigned long long>(use.librarySources));
        std::fprintf(stderr, "[gpu-memory] process footprint=%llu compressed=%llu heap_in_use=%llu heap_reserved=%llu\n", static_cast<unsigned long long>(use.footprint), static_cast<unsigned long long>(use.compressed),
            static_cast<unsigned long long>(use.heapInUse), static_cast<unsigned long long>(use.heapReserved));
        const auto deferred = DeferredObjectList(context.device);
        VkDeviceSize bytes = 0;
        std::size_t untracked = 0;
        for (const auto memory : deferred.memory) {
            const auto found = std::lower_bound(snapshot.allocations.begin(), snapshot.allocations.end(), memory, [](const Allocation& allocation, VkDeviceMemory value) { return std::less<>{}(allocation.memory, value); });
            if (found != snapshot.allocations.end() && found->memory == memory) bytes += found->bytes;
            else ++untracked;
        }
        const auto age = deferred.buffers + deferred.images + deferred.views + deferred.samplers + deferred.memory.size() == 0 ? std::chrono::milliseconds{0} : std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - deferred.oldest);
        std::fprintf(stderr, "[gpu-memory] late-free buffers=%zu images=%zu views=%zu samplers=%zu memory=%zu bytes=%llu untracked=%zu oldest_ms=%lld\n", deferred.buffers, deferred.images, deferred.views, deferred.samplers, deferred.memory.size(),
            static_cast<unsigned long long>(bytes), untracked, static_cast<long long>(age.count()));
    } catch (...) {
        reportUnavailable();
    }
}

}
