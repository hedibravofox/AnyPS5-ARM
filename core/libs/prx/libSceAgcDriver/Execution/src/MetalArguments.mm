#include "prx/libSceAgcDriver/Execution/include/MetalArguments.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalDevice.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkanObjects.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace AgcDriver::Metal {

ArgumentSlices ArgumentSliceMode() {
    static const ArgumentSlices mode = [] {
        const char* value = std::getenv("APS5_METAL_ARGUMENT_SLICES");
        if (value == nullptr) return ArgumentSlices::On;
        const std::string_view text(value);
        if (text == "verify") return ArgumentSlices::Verify;
        return text == "0" || text == "off" ? ArgumentSlices::Off : ArgumentSlices::On;
    }();
    return mode;
}

namespace {

std::array<std::atomic<VkDevice>, 16>& Devices() {
    static std::array<std::atomic<VkDevice>, 16> devices{};
    return devices;
}

}

void NoteDevice(VkDevice device, bool alive) {
    for (auto& slot : Devices()) {
        auto expected = alive ? VK_NULL_HANDLE : device;
        if (slot.compare_exchange_strong(expected, alive ? device : VK_NULL_HANDLE)) return;
    }
    if (alive) throw std::runtime_error("Metal backend: more than 16 Vulkan devices are alive at once");
}

bool OwnsDevice(VkDevice device) {
    if (device == VK_NULL_HANDLE) return false;
    for (const auto& slot : Devices()) {
        if (slot.load(std::memory_order_acquire) == device) return true;
    }
    return false;
}

namespace {

ArgumentSlice Allocate(Device& device, NSUInteger bytes) {
    const NSUInteger rounded = (std::max<NSUInteger>(bytes, sizeof(std::uint64_t)) + ResourceAlignment - 1) / ResourceAlignment * ResourceAlignment;
    auto& arena = device.arguments;
    std::shared_ptr<ArgumentChunk> retired;
    ArgumentSlice slice;
    std::lock_guard lock(arena->mutex);
    if (arena->current == nullptr || arena->current->used + rounded > arena->current->buffer.length) {
        retired = std::move(arena->current);
        const NSUInteger wanted = std::max(rounded, ArgumentArena::ChunkBytes);
        id<MTLBuffer> buffer = nil;
        const auto found = std::find_if(arena->free.begin(), arena->free.end(), [&](id<MTLBuffer> held) { return held.length >= wanted; });
        if (found != arena->free.end()) {
            buffer = *found;
            arena->free.erase(found);
        } else {
            buffer = [device.metal newBufferWithLength:wanted options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined | MTLResourceHazardTrackingModeUntracked];
            if (buffer == nil) throw std::runtime_error("Metal backend: cannot allocate " + std::to_string(wanted) + " bytes of argument buffers");
            arena->bytes += buffer.length;
            device.MakeResident(buffer);
        }
        auto chunk = std::make_shared<ArgumentChunk>();
        chunk->arena = arena;
        chunk->buffer = buffer;
        chunk->contents = static_cast<std::byte*>(buffer.contents);
        arena->current = std::move(chunk);
    }
    slice.chunk = arena->current;
    slice.offset = arena->current->used;
    slice.slots = reinterpret_cast<std::uint64_t*>(arena->current->contents + slice.offset);
    arena->current->used += rounded;
    return slice;
}

}

ArgumentSlice CopyArguments(VkDevice device, VkDescriptorSetLayout layout, VkDescriptorSet source, std::uint32_t variableCount) {
    const auto& setLayout = *As<SetLayoutHandle>(layout)->layout;
    const auto* set = As<DescriptorSet>(source);
    if (set != nullptr && set->layout.get() != &setLayout) throw std::runtime_error("Metal backend: an argument slice copies a set of another layout");
    std::uint32_t count = setLayout.slots;
    if (set != nullptr) {
        count = set->count;
    } else if (setLayout.variable && variableCount != 0 && !setLayout.bindings.empty() && setLayout.bindings.back().type != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {
        const auto& last = setLayout.bindings.back();
        count = last.slot + DescriptorSlots(last.type, variableCount);
    }
    const NSUInteger slotBytes = std::max<NSUInteger>(NSUInteger{count} * sizeof(std::uint64_t), sizeof(std::uint64_t));
    auto slice = Allocate(*As<Device>(device), slotBytes + (setLayout.buffers ? NSUInteger{count} * sizeof(std::uint32_t) : 0));
    slice.count = count;
    slice.layout = &setLayout;
    if (setLayout.buffers) slice.sizes = reinterpret_cast<std::uint32_t*>(slice.slots + count);
    if (set != nullptr) {
        std::memcpy(slice.slots, set->slots, slotBytes);
        if (slice.sizes != nullptr) std::memcpy(slice.sizes, set->sizes, NSUInteger{count} * sizeof(std::uint32_t));
    } else {
        std::memset(slice.slots, 0, slotBytes);
        if (slice.sizes != nullptr) std::memset(slice.sizes, 0, NSUInteger{count} * sizeof(std::uint32_t));
        setLayout.WriteImmutable(slice.slots);
    }
    if (slice.sizes != nullptr) slice.slots[setLayout.sizesSlot] = slice.chunk->buffer.gpuAddress + slice.offset + NSUInteger{count} * sizeof(std::uint64_t);
    return slice;
}

void WriteArguments(ArgumentSlice& slice, const VkWriteDescriptorSet& write) {
    WriteDescriptors(*static_cast<const SetLayout*>(slice.layout), slice.slots, slice.sizes, write);
}

namespace {

std::string SlotDifference(const ArgumentSlice& slice, const char* name, const void* layout, std::uint32_t count, const std::uint64_t* slots, const std::uint32_t* sizes) {
    if (layout != slice.layout) return std::string("the ") + name + " has another layout";
    if (count != slice.count) return std::string("slot counts differ: ") + name + " " + std::to_string(count) + ", slice " + std::to_string(slice.count);
    const auto& setLayout = *static_cast<const SetLayout*>(slice.layout);
    for (std::uint32_t slot = 0; slot < slice.count; ++slot) {
        if (slice.sizes != nullptr && slot == setLayout.sizesSlot) continue;
        if (slots[slot] != slice.slots[slot]) return "slot " + std::to_string(slot) + ": " + name + " " + std::to_string(slots[slot]) + ", slice " + std::to_string(slice.slots[slot]);
        if (slice.sizes != nullptr && sizes[slot] != slice.sizes[slot]) return "size of slot " + std::to_string(slot) + ": " + name + " " + std::to_string(sizes[slot]) + ", slice " + std::to_string(slice.sizes[slot]);
    }
    return {};
}

}

std::string ArgumentDifference(const ArgumentSlice& slice, VkDescriptorSet source) {
    const auto* set = As<DescriptorSet>(source);
    if (set == nullptr) return "the old path made no set";
    return SlotDifference(slice, "set", set->layout.get(), set->count, set->slots, set->sizes);
}

std::string ArgumentDifference(const ArgumentSlice& slice, const ArgumentSlice& other) {
    if (!other) return "the other slice is empty";
    return SlotDifference(slice, "other slice", other.layout, other.count, other.slots, other.sizes);
}

}
