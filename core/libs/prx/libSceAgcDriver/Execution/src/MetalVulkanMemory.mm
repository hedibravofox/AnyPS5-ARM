#include "prx/libSceAgcDriver/Execution/include/MetalBuffers.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalTestHooks.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkanObjects.hpp"

#include <mach/mach.h>
#include <malloc/malloc.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <span>
#include <stdexcept>

namespace AgcDriver::Metal {

VkDeviceSize HostPageSize() {
    return static_cast<VkDeviceSize>(getpagesize());
}

void Device::MakeResident(id<MTLAllocation> allocation) {
    std::lock_guard lock(residencyMutex);
    [residency addAllocation:allocation];
    residencyDirty = true;
}

void Device::Evict(id<MTLAllocation> allocation) {
    std::lock_guard lock(residencyMutex);
    [residency removeAllocation:allocation];
    residencyDirty = true;
}

void Device::CommitResidency() {
    std::lock_guard lock(residencyMutex);
    if (!residencyDirty) return;
    [residency commit];
    residencyDirty = false;
}

void SignalFence(Fence* fence) {
    std::lock_guard lock(fence->mutex);
    if (fence->pending != 0) --fence->pending;
    if (fence->pending == 0) fence->signaled = true;
    fence->changed.notify_all();
}

namespace {

VkResult VKAPI_CALL AllocateMemory(VkDevice device, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks*, VkDeviceMemory* result) {
    auto* owner = As<Device>(device);
    if (info->memoryTypeIndex >= owner->physical->memory.memoryTypeCount) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    if (info->allocationSize == 0 || info->allocationSize > owner->metal.maxBufferLength) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    auto memory = std::make_unique<DeviceMemory>();
    memory->size = info->allocationSize;
    memory->type = info->memoryTypeIndex;
    if (const auto* import = FindIn<VkImportMemoryHostPointerInfoEXT>(info->pNext, VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT)) {
        const auto page = HostPageSize();
        const auto pointer = reinterpret_cast<std::uintptr_t>(import->pHostPointer);
        if (import->handleType != VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT || info->memoryTypeIndex != 1 || pointer % page != 0 || info->allocationSize % page != 0) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
        memory->buffer = [owner->metal newBufferWithBytesNoCopy:import->pHostPointer length:info->allocationSize options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked deallocator:nil];
        if (memory->buffer == nil) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
        memory->imported = true;
    } else if (info->memoryTypeIndex == 0) {
        MTLHeapDescriptor* heap = [MTLHeapDescriptor new];
        heap.type = MTLHeapTypePlacement;
        heap.storageMode = MTLStorageModePrivate;
        heap.hazardTrackingMode = MTLHazardTrackingModeUntracked;
        heap.size = (info->allocationSize + 16383u) & ~VkDeviceSize{16383u};
        memory->heap = [owner->metal newHeapWithDescriptor:heap];
        if (memory->heap == nil) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        memory->buffer = [memory->heap newBufferWithLength:info->allocationSize options:MTLResourceStorageModePrivate | MTLResourceHazardTrackingModeUntracked offset:0];
    } else {
        memory->buffer = [owner->metal newBufferWithLength:info->allocationSize options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked];
    }
    if (memory->buffer == nil) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    memory->address = memory->buffer.gpuAddress;
    memory->contents = memory->heap != nil ? nullptr : static_cast<std::byte*>(memory->buffer.contents);
    if (memory->heap != nil) {
        owner->MakeResident(memory->heap);
    } else {
        owner->MakeResident(memory->buffer);
    }
    *result = To<VkDeviceMemory>(memory.release());
    return VK_SUCCESS;
}

VkResult VKAPI_CALL GetMemoryHostPointerProperties(VkDevice, VkExternalMemoryHandleTypeFlagBits type, const void* pointer, VkMemoryHostPointerPropertiesEXT* properties) {
    if (type != VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT || reinterpret_cast<std::uintptr_t>(pointer) % HostPageSize() != 0) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    properties->memoryTypeBits = 1u << 1u;
    return VK_SUCCESS;
}

void VKAPI_CALL FreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks*) {
    if (memory == VK_NULL_HANDLE) return;
    auto* owned = As<DeviceMemory>(memory);
    if (owned->heap != nil) {
        As<Device>(device)->Evict(owned->heap);
    } else {
        As<Device>(device)->Evict(owned->buffer);
    }
    delete owned;
}

VkResult VKAPI_CALL MapMemory(VkDevice, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize, VkMemoryMapFlags, void** data) {
    auto* owned = As<DeviceMemory>(memory);
    if (owned->type == 0) return VK_ERROR_MEMORY_MAP_FAILED;
    *data = owned->contents + offset;
    return VK_SUCCESS;
}

void VKAPI_CALL UnmapMemory(VkDevice, VkDeviceMemory) {}

VkResult VKAPI_CALL InvalidateMappedMemoryRanges(VkDevice, std::uint32_t, const VkMappedMemoryRange*) {
    return VK_SUCCESS;
}

VkResult VKAPI_CALL CreateBuffer(VkDevice, const VkBufferCreateInfo* info, const VkAllocationCallbacks*, VkBuffer* result) {
    if ((info->flags & VK_BUFFER_CREATE_SPARSE_BINDING_BIT) != 0) return VK_ERROR_FEATURE_NOT_PRESENT;
    auto buffer = std::make_unique<Buffer>();
    buffer->size = info->size;
    buffer->usage = info->usage;
    if (const auto* flags = FindIn<VkBufferUsageFlags2CreateInfo>(info->pNext, VK_STRUCTURE_TYPE_BUFFER_USAGE_FLAGS_2_CREATE_INFO)) buffer->usage = static_cast<VkBufferUsageFlags>(flags->usage);
    *result = To<VkBuffer>(buffer.release());
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyBuffer(VkDevice, VkBuffer buffer, const VkAllocationCallbacks*) {
    delete As<Buffer>(buffer);
}

void VKAPI_CALL GetBufferMemoryRequirements(VkDevice device, VkBuffer buffer, VkMemoryRequirements* requirements) {
    const auto size = As<Buffer>(buffer)->size;
    requirements->size = (size + ResourceAlignment - 1) / ResourceAlignment * ResourceAlignment;
    requirements->alignment = ResourceAlignment;
    requirements->memoryTypeBits = (1u << As<Device>(device)->physical->memory.memoryTypeCount) - 1u;
}

VkResult VKAPI_CALL BindBufferMemory(VkDevice, VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize offset) {
    auto* bound = As<Buffer>(buffer);
    auto* owned = As<DeviceMemory>(memory);
    if (offset + bound->size > owned->size) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    bound->memory = owned;
    bound->offset = offset;
    return VK_SUCCESS;
}

VkDeviceAddress VKAPI_CALL GetBufferDeviceAddress(VkDevice, const VkBufferDeviceAddressInfo* info) {
    const auto* buffer = As<Buffer>(info->buffer);
    return buffer->memory == nullptr ? 0 : buffer->memory->address + buffer->offset;
}

VkResult VKAPI_CALL CreateFence(VkDevice, const VkFenceCreateInfo* info, const VkAllocationCallbacks*, VkFence* result) {
    auto fence = std::make_unique<Fence>();
    fence->signaled = (info->flags & VK_FENCE_CREATE_SIGNALED_BIT) != 0;
    *result = To<VkFence>(fence.release());
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyFence(VkDevice device, VkFence fence, const VkAllocationCallbacks*) {
    if (fence == VK_NULL_HANDLE) return;
    auto* owned = As<Fence>(fence);
    As<Device>(device)->queue->Enqueue({[owned] { delete owned; }, nullptr});
}

VkResult VKAPI_CALL ResetFences(VkDevice, std::uint32_t count, const VkFence* fences) {
    for (std::uint32_t i = 0; i < count; ++i) {
        auto* fence = As<Fence>(fences[i]);
        std::lock_guard lock(fence->mutex);
        fence->signaled = false;
    }
    return VK_SUCCESS;
}

VkResult Finished(VkDevice device) {
    return As<Device>(device)->loopGuard.Stopped() ? VK_ERROR_DEVICE_LOST : VK_SUCCESS;
}

VkResult VKAPI_CALL GetFenceStatus(VkDevice device, VkFence fence) {
    As<Device>(device)->queue->RethrowFailure();
    auto* waited = As<Fence>(fence);
    {
        std::lock_guard lock(waited->mutex);
        if (!waited->signaled) return VK_NOT_READY;
    }
    return Finished(device);
}

VkResult VKAPI_CALL WaitForFences(VkDevice device, std::uint32_t count, const VkFence* fences, VkBool32 all, std::uint64_t timeout) {
    const auto deadline = timeout >= static_cast<std::uint64_t>(std::chrono::nanoseconds::max().count()) ? std::chrono::steady_clock::time_point::max() : std::chrono::steady_clock::now() + std::chrono::nanoseconds(timeout);
    for (;;) {
        As<Device>(device)->queue->RethrowFailure();
        std::uint32_t signaled = 0;
        for (std::uint32_t i = 0; i < count; ++i) {
            auto* fence = As<Fence>(fences[i]);
            std::lock_guard lock(fence->mutex);
            signaled += fence->signaled ? 1u : 0u;
        }
        if (signaled == count || (!all && signaled != 0)) return Finished(device);
        if (std::chrono::steady_clock::now() >= deadline) return VK_TIMEOUT;
        auto* first = As<Fence>(fences[0]);
        for (std::uint32_t i = 0; i < count; ++i) {
            auto* fence = As<Fence>(fences[i]);
            std::lock_guard lock(fence->mutex);
            if (!fence->signaled) {
                first = fence;
                break;
            }
        }
        std::unique_lock lock(first->mutex);
        if (deadline == std::chrono::steady_clock::time_point::max()) {
            first->changed.wait(lock, [&] { return first->signaled; });
        } else {
            first->changed.wait_until(lock, deadline, [&] { return first->signaled; });
        }
    }
}

VkResult VKAPI_CALL CreateSemaphore(VkDevice device, const VkSemaphoreCreateInfo* info, const VkAllocationCallbacks*, VkSemaphore* result) {
    auto semaphore = std::make_unique<Semaphore>();
    semaphore->event = [As<Device>(device)->metal newSharedEvent];
    if (semaphore->event == nil) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    if (const auto* type = FindIn<VkSemaphoreTypeCreateInfo>(info->pNext, VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO)) {
        semaphore->timeline = type->semaphoreType == VK_SEMAPHORE_TYPE_TIMELINE;
        semaphore->event.signaledValue = type->initialValue;
        semaphore->progress->Reach(type->initialValue);
    }
    *result = To<VkSemaphore>(semaphore.release());
    return VK_SUCCESS;
}

void VKAPI_CALL DestroySemaphore(VkDevice device, VkSemaphore semaphore, const VkAllocationCallbacks*) {
    if (semaphore == VK_NULL_HANDLE) return;
    auto* owned = As<Semaphore>(semaphore);
    As<Device>(device)->queue->Enqueue({[owned] { delete owned; }, nullptr});
}

VkResult VKAPI_CALL GetSemaphoreCounterValue(VkDevice device, VkSemaphore semaphore, std::uint64_t* value) {
    *value = As<Semaphore>(semaphore)->progress->Completed();
    return Finished(device);
}

VkResult VKAPI_CALL SignalSemaphore(VkDevice device, const VkSemaphoreSignalInfo* info) {
    auto* semaphore = As<Semaphore>(info->semaphore);
    if (!semaphore->timeline) throw std::runtime_error("Metal backend: vkSignalSemaphore on a binary semaphore");
    semaphore->event.signaledValue = info->value;
    semaphore->progress->Reach(info->value);
    As<Device>(device)->queue->CommitReady();
    return VK_SUCCESS;
}

VkResult AwaitSemaphores(VkDevice device, const VkSemaphoreWaitInfo* info, std::uint64_t timeout) {
    const auto& lost = As<Device>(device)->queue->flight->lost;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::nanoseconds(std::min<std::uint64_t>(timeout, 1ull << 62u));
    const bool any = (info->flags & VK_SEMAPHORE_WAIT_ANY_BIT) != 0;
    for (;;) {
        As<Device>(device)->queue->RethrowFailure();
        std::uint32_t reached = 0;
        for (std::uint32_t i = 0; i < info->semaphoreCount; ++i) {
            reached += As<Semaphore>(info->pSemaphores[i])->progress->Completed() >= info->pValues[i] ? 1u : 0u;
        }
        if (reached == info->semaphoreCount || (any && reached != 0)) return VK_SUCCESS;
        if (lost.load()) return VK_ERROR_DEVICE_LOST;
        if (timeout == 0 || std::chrono::steady_clock::now() >= deadline) return VK_TIMEOUT;
        for (std::uint32_t i = 0; i < info->semaphoreCount; ++i) {
            auto& progress = *As<Semaphore>(info->pSemaphores[i])->progress;
            if (progress.Completed() >= info->pValues[i]) continue;
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
            std::unique_lock lock(progress.mutex);
            progress.changed.wait_for(lock, std::chrono::milliseconds(std::max<long long>(1, std::min<long long>(left, 100))), [&] { return progress.completed >= info->pValues[i] || lost.load(); });
            break;
        }
    }
}

VkResult VKAPI_CALL WaitSemaphores(VkDevice device, const VkSemaphoreWaitInfo* info, std::uint64_t timeout) {
    const auto result = AwaitSemaphores(device, info, timeout);
    return result == VK_SUCCESS ? Finished(device) : result;
}

VkResult VKAPI_CALL CreateCommandPool(VkDevice, const VkCommandPoolCreateInfo* info, const VkAllocationCallbacks*, VkCommandPool* result) {
    if (info->queueFamilyIndex != QueueFamily) return VK_ERROR_INITIALIZATION_FAILED;
    *result = To<VkCommandPool>(new CommandPool);
    return VK_SUCCESS;
}

}

void SemaphoreProgress::Reach(std::uint64_t value) {
    {
        std::lock_guard lock(mutex);
        completed = std::max(completed, value);
    }
    changed.notify_all();
}

std::uint64_t SemaphoreProgress::Completed() {
    std::lock_guard lock(mutex);
    return completed;
}

VkResult MakeBuffer(VkDevice device, std::uint64_t memoryBytes, std::uint64_t bufferBytes, VkBufferUsageFlags usage, std::uint32_t memoryType, MadeBuffer& made) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->makeBuffer != nullptr) {
        VkResult result = VK_SUCCESS;
        if (hooks->makeBuffer(device, memoryBytes, bufferBytes, usage, memoryType, made, result)) return result;
    }
    auto* owner = As<Device>(device);
    const auto rounded = (std::max(memoryBytes, bufferBytes) + ResourceAlignment - 1) / ResourceAlignment * ResourceAlignment;
    if (bufferBytes == 0 || rounded > owner->metal.maxBufferLength || memoryType >= owner->physical->memory.memoryTypeCount) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    const bool shared = (owner->physical->memory.memoryTypes[memoryType].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0;
    auto memory = std::make_unique<DeviceMemory>();
    memory->size = rounded;
    memory->type = memoryType;
    const MTLResourceOptions storage = shared ? MTLResourceStorageModeShared : MTLResourceStorageModePrivate;
    memory->buffer = [owner->metal newBufferWithLength:rounded options:storage | MTLResourceHazardTrackingModeUntracked];
    if (memory->buffer == nil) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    memory->address = memory->buffer.gpuAddress;
    memory->contents = shared ? static_cast<std::byte*>(memory->buffer.contents) : nullptr;
    owner->MakeResident(memory->buffer);
    auto buffer = std::make_unique<Buffer>();
    buffer->size = bufferBytes;
    buffer->usage = usage;
    buffer->memory = memory.get();
    made.contents = memory->contents;
    made.address = memory->address;
    made.bytes = rounded;
    made.memory = To<VkDeviceMemory>(memory.release());
    made.buffer = To<VkBuffer>(buffer.release());
    return VK_SUCCESS;
}

VkResult ImportHostBuffer(VkDevice device, void* host, std::uint64_t bytes, VkBufferUsageFlags usage, std::uint32_t memoryType, MadeBuffer& made) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->importHostBuffer != nullptr) {
        VkResult result = VK_SUCCESS;
        if (hooks->importHostBuffer(device, host, bytes, usage, memoryType, made, result)) return result;
    }
    auto* owner = As<Device>(device);
    const auto page = HostPageSize();
    const auto pointer = reinterpret_cast<std::uintptr_t>(host);
    if (memoryType >= owner->physical->memory.memoryTypeCount || (owner->physical->memory.memoryTypes[memoryType].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) == 0) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (bytes == 0 || pointer % page != 0 || bytes % page != 0) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (bytes > owner->metal.maxBufferLength) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    auto memory = std::make_unique<DeviceMemory>();
    memory->size = bytes;
    memory->type = memoryType;
    memory->buffer = [owner->metal newBufferWithBytesNoCopy:host length:bytes options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked deallocator:nil];
    if (memory->buffer == nil) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    memory->imported = true;
    memory->address = memory->buffer.gpuAddress;
    memory->contents = static_cast<std::byte*>(memory->buffer.contents);
    owner->MakeResident(memory->buffer);
    auto buffer = std::make_unique<Buffer>();
    buffer->size = bytes;
    buffer->usage = usage;
    buffer->memory = memory.get();
    made.contents = memory->contents;
    made.address = memory->address;
    made.bytes = bytes;
    made.memory = To<VkDeviceMemory>(memory.release());
    made.buffer = To<VkBuffer>(buffer.release());
    return VK_SUCCESS;
}

VkDeviceAddress BufferAddress(VkDevice device, VkBuffer buffer) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->bufferAddress != nullptr) {
        VkDeviceAddress address = 0;
        if (hooks->bufferAddress(device, buffer, address)) return address;
    }
    const auto* owned = As<Buffer>(buffer);
    return owned->memory == nullptr ? 0 : owned->memory->address + owned->offset;
}

VkResult BindBuffer(VkDevice device, VkDeviceMemory memory, std::uint64_t offset, std::uint64_t bufferBytes, VkBufferUsageFlags usage, VkBuffer& buffer) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->bindBuffer != nullptr) {
        VkResult result = VK_SUCCESS;
        if (hooks->bindBuffer(device, memory, offset, bufferBytes, usage, buffer, result)) return result;
    }
    auto* owned = As<DeviceMemory>(memory);
    if (bufferBytes == 0 || offset % ResourceAlignment != 0 || offset + bufferBytes > owned->size) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    auto bound = std::make_unique<Buffer>();
    bound->size = bufferBytes;
    bound->usage = usage;
    bound->memory = owned;
    bound->offset = offset;
    buffer = To<VkBuffer>(bound.release());
    return VK_SUCCESS;
}

void DestroyBuffer(VkDevice device, VkBuffer buffer) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->destroyBuffer != nullptr && hooks->destroyBuffer(device, buffer)) return;
    delete As<Buffer>(buffer);
}

void FreeMemory(VkDevice device, VkDeviceMemory memory) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->freeMemory != nullptr && hooks->freeMemory(device, memory)) return;
    FreeMemory(device, memory, nullptr);
}

MemoryUse ReadMemoryUse(VkDevice device) {
    if (MemoryUse use; Hooked<&TestHooks::readMemoryUse>(device, use)) return use;
    auto& owner = *As<Device>(device);
    MemoryUse use;
    use.allocated = owner.metal.currentAllocatedSize;
    use.recommended = owner.metal.recommendedMaxWorkingSetSize;
    {
        std::lock_guard lock(owner.arguments->mutex);
        use.argumentBuffers = owner.arguments->bytes;
    }
    use.libraries = owner.sourceLibraries.load(std::memory_order_relaxed);
    use.librarySources = owner.librarySourceBytes.load(std::memory_order_relaxed);
    use.commandScratch = owner.commandScratch->load(std::memory_order_relaxed);
    use.pipelines = owner.livePipelines->load(std::memory_order_relaxed);
    task_vm_info_data_t task{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&task), &count) == KERN_SUCCESS) {
        use.footprint = task.phys_footprint;
        use.compressed = task.compressed;
    }
    malloc_statistics_t heap{};
    malloc_zone_statistics(nullptr, &heap);
    use.heapInUse = heap.size_in_use;
    use.heapReserved = heap.size_allocated;
    return use;
}

VkResult CreateFence(VkDevice device, bool signaled, VkFence& fence) {
    if (VkResult result = VK_SUCCESS; Hooked<&TestHooks::createFence>(device, signaled, fence, result)) return result;
    const VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, signaled ? static_cast<VkFenceCreateFlags>(VK_FENCE_CREATE_SIGNALED_BIT) : 0u};
    return CreateFence(device, &info, nullptr, &fence);
}

void DestroyFence(VkDevice device, VkFence fence) {
    if (Hooked<&TestHooks::destroyFence>(device, fence)) return;
    DestroyFence(device, fence, nullptr);
}

VkResult ResetFences(VkDevice device, std::span<const VkFence> fences) {
    if (VkResult result = VK_SUCCESS; Hooked<&TestHooks::resetFences>(device, fences, result)) return result;
    return ResetFences(device, static_cast<std::uint32_t>(fences.size()), fences.data());
}

VkResult FenceStatus(VkDevice device, VkFence fence) {
    if (VkResult result = VK_SUCCESS; Hooked<&TestHooks::fenceStatus>(device, fence, result)) return result;
    return GetFenceStatus(device, fence);
}

VkResult WaitForFences(VkDevice device, std::span<const VkFence> fences, bool all, std::uint64_t timeout) {
    if (VkResult result = VK_SUCCESS; Hooked<&TestHooks::waitForFences>(device, fences, all, timeout, result)) return result;
    if (fences.empty()) return VK_SUCCESS;
    return WaitForFences(device, static_cast<std::uint32_t>(fences.size()), fences.data(), all ? VK_TRUE : VK_FALSE, timeout);
}

VkResult CreateSemaphore(VkDevice device, bool timeline, std::uint64_t initial, VkSemaphore& semaphore) {
    if (VkResult result = VK_SUCCESS; Hooked<&TestHooks::createSemaphore>(device, timeline, initial, semaphore, result)) return result;
    const VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, nullptr, timeline ? VK_SEMAPHORE_TYPE_TIMELINE : VK_SEMAPHORE_TYPE_BINARY, initial};
    const VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type, 0};
    return CreateSemaphore(device, &info, nullptr, &semaphore);
}

void DestroySemaphore(VkDevice device, VkSemaphore semaphore) {
    if (Hooked<&TestHooks::destroySemaphore>(device, semaphore)) return;
    DestroySemaphore(device, semaphore, nullptr);
}

VkResult SemaphoreValue(VkDevice device, VkSemaphore semaphore, std::uint64_t& value) {
    if (VkResult result = VK_SUCCESS; Hooked<&TestHooks::semaphoreValue>(device, semaphore, value, result)) return result;
    return GetSemaphoreCounterValue(device, semaphore, &value);
}

VkResult SignalSemaphore(VkDevice device, VkSemaphore semaphore, std::uint64_t value) {
    if (VkResult result = VK_SUCCESS; Hooked<&TestHooks::signalSemaphore>(device, semaphore, value, result)) return result;
    const VkSemaphoreSignalInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, semaphore, value};
    return SignalSemaphore(device, &info);
}

VkResult WaitSemaphores(VkDevice device, std::span<const VkSemaphore> semaphores, std::span<const std::uint64_t> values, bool any, std::uint64_t timeout) {
    if (semaphores.size() != values.size()) throw std::invalid_argument("Metal backend: a semaphore wait needs one value per semaphore");
    if (VkResult result = VK_SUCCESS; Hooked<&TestHooks::waitSemaphores>(device, semaphores, values, any, timeout, result)) return result;
    const VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, nullptr, any ? static_cast<VkSemaphoreWaitFlags>(VK_SEMAPHORE_WAIT_ANY_BIT) : 0u, static_cast<std::uint32_t>(semaphores.size()), semaphores.data(), values.data()};
    return WaitSemaphores(device, &info, timeout);
}

VkResult WatchSemaphore(VkDevice device, VkSemaphore semaphore, std::uint64_t value, std::uint64_t timeout, std::uint64_t& reached) {
    if (VkResult result = VK_SUCCESS; Hooked<&TestHooks::waitSemaphores>(device, std::span<const VkSemaphore>(&semaphore, 1), std::span<const std::uint64_t>(&value, 1), false, timeout, result)) {
        if (result != VK_SUCCESS) return result;
    } else {
        const VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, nullptr, 0u, 1u, &semaphore, &value};
        if (const auto waited = AwaitSemaphores(device, &info, timeout); waited != VK_SUCCESS) return waited;
    }
    if (VkResult result = VK_SUCCESS; Hooked<&TestHooks::semaphoreValue>(device, semaphore, reached, result)) {
        if (result != VK_SUCCESS) reached = value;
        return VK_SUCCESS;
    }
    reached = As<Semaphore>(semaphore)->progress->Completed();
    return VK_SUCCESS;
}

void RegisterMemoryFunctions(const Register& use) {
    use("vkAllocateMemory", reinterpret_cast<PFN_vkVoidFunction>(&AllocateMemory));
    use("vkGetMemoryHostPointerPropertiesEXT", reinterpret_cast<PFN_vkVoidFunction>(&GetMemoryHostPointerProperties));
    use("vkFreeMemory", reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_vkFreeMemory>(&FreeMemory)));
    use("vkMapMemory", reinterpret_cast<PFN_vkVoidFunction>(&MapMemory));
    use("vkUnmapMemory", reinterpret_cast<PFN_vkVoidFunction>(&UnmapMemory));
    use("vkInvalidateMappedMemoryRanges", reinterpret_cast<PFN_vkVoidFunction>(&InvalidateMappedMemoryRanges));
    use("vkCreateBuffer", reinterpret_cast<PFN_vkVoidFunction>(&CreateBuffer));
    use("vkDestroyBuffer", reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_vkDestroyBuffer>(&DestroyBuffer)));
    use("vkGetBufferMemoryRequirements", reinterpret_cast<PFN_vkVoidFunction>(&GetBufferMemoryRequirements));
    use("vkBindBufferMemory", reinterpret_cast<PFN_vkVoidFunction>(&BindBufferMemory));
    use("vkGetBufferDeviceAddressKHR", reinterpret_cast<PFN_vkVoidFunction>(&GetBufferDeviceAddress));
    use("vkCreateFence", reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_vkCreateFence>(&CreateFence)));
    use("vkDestroyFence", reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_vkDestroyFence>(&DestroyFence)));
    use("vkResetFences", reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_vkResetFences>(&ResetFences)));
    use("vkGetFenceStatus", reinterpret_cast<PFN_vkVoidFunction>(&GetFenceStatus));
    use("vkWaitForFences", reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_vkWaitForFences>(&WaitForFences)));
    use("vkCreateSemaphore", reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_vkCreateSemaphore>(&CreateSemaphore)));
    use("vkDestroySemaphore", reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_vkDestroySemaphore>(&DestroySemaphore)));
    use("vkGetSemaphoreCounterValueKHR", reinterpret_cast<PFN_vkVoidFunction>(&GetSemaphoreCounterValue));
    use("vkWaitSemaphoresKHR", reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_vkWaitSemaphores>(&WaitSemaphores)));
    use("vkWaitSemaphores", reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_vkWaitSemaphores>(&WaitSemaphores)));
    use("vkGetSemaphoreCounterValue", reinterpret_cast<PFN_vkVoidFunction>(&GetSemaphoreCounterValue));
    use("vkSignalSemaphoreKHR", reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_vkSignalSemaphore>(&SignalSemaphore)));
    use("vkSignalSemaphore", reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_vkSignalSemaphore>(&SignalSemaphore)));
    use("vkCreateCommandPool", reinterpret_cast<PFN_vkVoidFunction>(&CreateCommandPool));
}

}
