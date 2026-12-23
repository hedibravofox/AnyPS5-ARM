#include "prx/libSceAgcDriver/Graphics/include/NativeFunctions.hpp"
#include "prx/libSceAgcDriver/Graphics/include/ImageCommands.hpp"
#include "prx/libSceAgcDriver/Graphics/include/MemoryAccounting.hpp"
#include "prx/libSceAgcDriver/Graphics/include/BufferHandles.hpp"
#include "prx/libSceAgcDriver/Graphics/include/BufferCommands.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureDetiler.hpp"
#include "prx/libSceAgcDriver/Graphics/include/BufferPool.hpp"
#include "prx/libSceAgcDriver/Graphics/include/DeferredDestruction.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Recorder.hpp"
#include "prx/libSceAgcDriver/Graphics/include/GuestWorkMark.hpp"
#include "prx/libSceAgcDriver/Execution/include/PerformanceTimer.hpp"
#include "prx/libSceAgcDriver/Execution/include/PerformanceTrace.hpp"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libc/include/RunReport.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <exception>
#ifdef __APPLE__
#include <cstring>
#endif

namespace AgcDriver::Graphics {
void WriteCheckpointSentinel(const Context& context, VkCommandBuffer commands);

namespace {

std::atomic<std::uint64_t> stalledWaits{0};
std::atomic<std::uint64_t> stalledSlices{0};

#ifdef __APPLE__
void ClearPooledTail(void* mapping, std::size_t size, VkDeviceSize mappedBytes, VkMemoryPropertyFlags properties) {
    if (mapping == nullptr || (properties & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) == 0 || mappedBytes <= size) return;
    std::memset(static_cast<std::byte*>(mapping) + size, 0, static_cast<std::size_t>(mappedBytes - size));
}

#endif
VkDeviceSize ClassAllocationBytes(const VkMemoryRequirements& requirements, std::size_t capacity) {
    const auto alignment = std::max<VkDeviceSize>(requirements.alignment, 1);
    return std::max<VkDeviceSize>(requirements.size, (static_cast<VkDeviceSize>(capacity) + alignment - 1) / alignment * alignment);
}

VkBuffer BindExactBuffer(const Context& context, std::size_t size, VkBufferUsageFlags usage, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize availableBytes) {
#ifdef __APPLE__
    Require((size + Metal::BufferAlignment - 1) / Metal::BufferAlignment * Metal::BufferAlignment <= availableBytes, "pooled buffer memory is smaller than the requested buffer");
    Require(offset % Metal::BufferAlignment == 0, "pooled buffer offset breaks the requested buffer's alignment");
    VkBuffer buffer = VK_NULL_HANDLE;
    Check(Metal::BindBuffer(context.device, memory, offset, size, usage, buffer), "vkBindBufferMemory pooled");
    return buffer;
#else
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer buffer = VK_NULL_HANDLE;
    Check(context.Resolved(&DeviceFunctions::createBuffer, "vkCreateBuffer")(context.device, &info, nullptr, &buffer), "vkCreateBuffer pooled");
    try {
        VkMemoryRequirements requirements{};
        context.Resolved(&DeviceFunctions::getBufferMemoryRequirements, "vkGetBufferMemoryRequirements")(context.device, buffer, &requirements);
        Require(requirements.size <= availableBytes, "pooled buffer memory is smaller than the requested buffer");
        Require(requirements.alignment == 0 || offset % requirements.alignment == 0, "pooled buffer offset breaks the requested buffer's alignment");
        Check(context.Resolved(&DeviceFunctions::bindBufferMemory, "vkBindBufferMemory")(context.device, buffer, memory, offset), "vkBindBufferMemory pooled");
    } catch (...) {
        DestroyBuffer(context, buffer);
        throw;
    }
    return buffer;
#endif
}

}

Buffer::Buffer(const Context& context, std::size_t size, VkBufferUsageFlags usage, VkMemoryPropertyFlags properties, bool classSized) : Buffer(context, size, usage, properties, classSized, false) {}

std::shared_ptr<Buffer> Buffer::WithinDeviceLocalHeadroom(const Context& context, std::size_t size, VkBufferUsageFlags usage) {
    std::shared_ptr<Buffer> buffer(new Buffer(context, size, usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false, true));
    return buffer->ready ? buffer : nullptr;
}

Buffer::Buffer(const Context& context, std::size_t size, VkBufferUsageFlags usage, VkMemoryPropertyFlags properties, bool classSized, bool headroom) : context(context), size(size), capacity(BufferPool::Capacity(size)), bufferBytes(size), usage(BufferPool::Usage(usage, properties)), properties(properties) {
    constexpr std::size_t ClassSizedMinimum = 256;
    Require(size != 0, "zero-sized GPU buffer");
    const bool addressable = (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) != 0;
    Require(!addressable || context.bufferDeviceAddress, "buffer device address is not enabled");
    cache = GetBufferPool(context);
    if (const auto allocation = cache->Take(size, this->usage, properties, "vkAllocateMemory buffer")) {
        buffer = allocation->buffer;
        memory = allocation->memory;
        mapping = allocation->mapping;
        deviceAddress = allocation->address;
        allocationBytes = allocation->allocationBytes;
        capacity = allocation->bytes;
        offset = allocation->offset;
        slab = allocation->slab;
#ifdef __APPLE__
        ClearPooledTail(mapping, size, std::min<VkDeviceSize>(capacity, allocationBytes), properties);
#endif
        const std::size_t wanted = classSized && capacity >= ClassSizedMinimum && capacity <= allocationBytes ? capacity : size;
        bufferBytes = allocation->bufferBytes;
        if (allocation->bufferBytes != wanted && (!classSized || allocation->bufferBytes < size || wanted == size)) {
            DestroyBuffer(context, buffer);
            buffer = VK_NULL_HANDLE;
            deviceAddress = 0;
            bufferBytes = wanted;
            try {
                buffer = BindExactBuffer(context, wanted, this->usage, memory, offset, allocationBytes);
                initializeAddress(usage);
            } catch (...) {
                release();
                throw;
            }
        }
        ready = true;
        return;
    }
#ifdef __APPLE__
    try {
        bufferBytes = classSized && capacity >= ClassSizedMinimum ? capacity : size;
        const VkMemoryRequirements requirements{(bufferBytes + Metal::BufferAlignment - 1) / Metal::BufferAlignment * Metal::BufferAlignment, Metal::BufferAlignment, (1u << context.memory.memoryTypeCount) - 1u};
        allocationBytes = ClassAllocationBytes(requirements, capacity);
        const bool useSlab = (properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0 && BufferPool::SlabEligible(capacity, requirements.alignment, requirements.size, context.limits.nonCoherentAtomSize);
        const auto memoryType = context.BufferMemoryType(requirements.memoryTypeBits, properties, useSlab ? BufferPool::SlabBlockBytes(capacity) : allocationBytes);
        if (headroom && !context.DeviceLocalHeadroom(memoryType, useSlab ? BufferPool::SlabBlockBytes(capacity) : allocationBytes)) return;
        if (useSlab) {
            const auto slot = cache->TakeSlot(context, memoryType, capacity, addressable);
            memory = slot.memory;
            offset = slot.offset;
            slab = true;
            allocationBytes = capacity;
            mapping = slot.mapping;
            buffer = BindExactBuffer(context, bufferBytes, this->usage, memory, offset, allocationBytes);
            initializeAddress(usage);
            ClearPooledTail(mapping, size, capacity, properties);
            ready = true;
            return;
        }
        const auto made = cache->MakeBuffer(allocationBytes, bufferBytes, this->usage, memoryType, "vkAllocateMemory buffer");
        buffer = made.buffer;
        memory = made.memory;
        mapping = (properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0 ? made.contents : nullptr;
        allocationBytes = made.bytes;
        if (addressable) deviceAddress = made.address;
        PerformanceTrace::Allocated(AllocationPool::BufferPool, allocationBytes);
        Require((properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) == 0 || mapping != nullptr, "a host-visible Metal buffer has no contents");
        ready = true;
    } catch (...) {
        release();
        throw;
    }
#else
    try {
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bufferBytes = classSized && capacity >= ClassSizedMinimum ? capacity : size;
        info.size = bufferBytes;
        info.usage = this->usage;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        Check(context.Resolved(&DeviceFunctions::createBuffer, "vkCreateBuffer")(context.device, &info, nullptr, &buffer), "vkCreateBuffer");
        VkMemoryRequirements requirements{};
        context.Resolved(&DeviceFunctions::getBufferMemoryRequirements, "vkGetBufferMemoryRequirements")(context.device, buffer, &requirements);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        const VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, nullptr, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0};
        if (addressable) allocation.pNext = &flags;
        allocation.allocationSize = ClassAllocationBytes(requirements, capacity);
        allocationBytes = allocation.allocationSize;
        // The CPU reads most of these buffers back (write-back, diffs), which is very slow from
        // write-combined memory, so the default host properties prefer cached host memory.
        const bool useSlab = (properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0 && BufferPool::SlabEligible(capacity, requirements.alignment, requirements.size, context.limits.nonCoherentAtomSize);
        allocation.memoryTypeIndex = context.BufferMemoryType(requirements.memoryTypeBits, properties, useSlab ? BufferPool::SlabBlockBytes(capacity) : allocation.allocationSize);
        if (headroom && !context.DeviceLocalHeadroom(allocation.memoryTypeIndex, useSlab ? BufferPool::SlabBlockBytes(capacity) : allocation.allocationSize)) {
            DestroyBuffer(context, buffer);
            buffer = VK_NULL_HANDLE;
            return;
        }
        if (useSlab) {
            const auto slot = cache->TakeSlot(context, allocation.memoryTypeIndex, capacity, addressable);
            memory = slot.memory;
            offset = slot.offset;
            slab = true;
            allocationBytes = capacity;
            Check(context.Resolved(&DeviceFunctions::bindBufferMemory, "vkBindBufferMemory")(context.device, buffer, memory, offset), "vkBindBufferMemory slab");
            initializeAddress(usage);
            mapping = slot.mapping;
#ifdef __APPLE__
            ClearPooledTail(mapping, size, capacity, properties);
#endif
            ready = true;
            return;
        }
        memory = cache->AllocateMemory(allocation, "vkAllocateMemory buffer");
        PerformanceTrace::Allocated(AllocationPool::BufferPool, allocationBytes);
        Check(context.Resolved(&DeviceFunctions::bindBufferMemory, "vkBindBufferMemory")(context.device, buffer, memory, 0), "vkBindBufferMemory");
        initializeAddress(usage);
        if ((properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0) Check(NativeResolved(context, &DeviceFunctions::mapMemory, "vkMapMemory")(context.device, memory, 0, VK_WHOLE_SIZE, 0, &mapping), "vkMapMemory");
        ready = true;
    } catch (...) {
        release();
        throw;
    }
#endif
}

Buffer::~Buffer() {
    release();
}

void Buffer::release() noexcept {
    if (ready && cache) {
        cache->Put({buffer, memory, mapping, deviceAddress, allocationBytes, capacity, usage, properties, offset, slab, bufferBytes});
        return;
    }
    if (slab) {
        if (buffer) DestroyBuffer(context, buffer);
        cache->PutSlot(memory, offset);
        return;
    }
    if (mapping) NativeResolved(context, &DeviceFunctions::unmapMemory, "vkUnmapMemory")(context.device, memory);
    if (buffer) DestroyBuffer(context, buffer);
    if (memory) {
        MemoryAccounting::Free(context, memory);
        PerformanceTrace::Freed(AllocationPool::BufferPool, allocationBytes);
    }
}

VkBuffer Buffer::Handle() const {
    return buffer;
}

std::span<std::byte> Buffer::Bytes() {
    Require(mapping != nullptr, "device-local buffer has no host mapping");
    return {static_cast<std::byte*>(mapping), size};
}

void Buffer::Invalidate() {
    Require(mapping != nullptr, "cannot invalidate an unmapped GPU buffer");
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = memory;
    range.offset = offset;
    range.size = slab ? static_cast<VkDeviceSize>(capacity) : VK_WHOLE_SIZE;
    Check(NativeFunction<PFN_vkInvalidateMappedMemoryRanges>(context, "vkInvalidateMappedMemoryRanges")(context.device, 1, &range), "vkInvalidateMappedMemoryRanges");
}

DeviceBuffer::DeviceBuffer(const Context& context, std::size_t size, VkBufferUsageFlags usage) : context(context), size(size), capacity(BufferPool::Capacity(size)), usage(BufferPool::Usage(usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
    Require(size != 0, "zero-sized device buffer");
    cache = GetBufferPool(context);
    auto pooled = cache->Take(size, this->usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, "vkAllocateMemory device buffer");
    if (!pooled) {
        pooled = cache->Take(size, this->usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, "vkAllocateMemory device buffer", true);
        if (pooled && context.DeviceLocalFits(~0u, capacity)) {
            cache->Put(*pooled);
            pooled.reset();
        }
    }
    if (pooled) {
        hostPlaced = pooled->hostPlaced;
        buffer = pooled->buffer;
        memory = pooled->memory;
        allocationBytes = pooled->allocationBytes;
        capacity = pooled->bytes;
        if (pooled->bufferBytes == size) {
            ready = true;
            return;
        }
        DestroyBuffer(context, buffer);
        buffer = VK_NULL_HANDLE;
        try {
            buffer = BindExactBuffer(context, size, this->usage, memory, 0, allocationBytes);
        } catch (...) {
            release();
            throw;
        }
        ready = true;
        return;
    }
#ifdef __APPLE__
    try {
        const VkMemoryRequirements requirements{(size + Metal::BufferAlignment - 1) / Metal::BufferAlignment * Metal::BufferAlignment, Metal::BufferAlignment, (1u << context.memory.memoryTypeCount) - 1u};
        allocationBytes = ClassAllocationBytes(requirements, capacity);
        const auto memoryType = context.DeviceMemoryType(requirements.memoryTypeBits, allocationBytes, "device buffer");
        const auto deviceType = context.MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        std::uint32_t allocatedType = memoryType;
        const auto made = cache->MakeBuffer(allocationBytes, size, this->usage, memoryType, "vkAllocateMemory device buffer", context.RefusedDeviceMemoryFallback(requirements.memoryTypeBits, memoryType), &allocatedType);
        buffer = made.buffer;
        memory = made.memory;
        PerformanceTrace::Allocated(AllocationPool::BufferPool, allocationBytes);
        hostPlaced = allocatedType != deviceType;
        ready = true;
    } catch (...) {
        release();
        throw;
    }
#else
    try {
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = size;
        info.usage = this->usage;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        Check(context.Resolved(&DeviceFunctions::createBuffer, "vkCreateBuffer")(context.device, &info, nullptr, &buffer), "vkCreateBuffer device");
        VkMemoryRequirements requirements{};
        context.Resolved(&DeviceFunctions::getBufferMemoryRequirements, "vkGetBufferMemoryRequirements")(context.device, buffer, &requirements);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = ClassAllocationBytes(requirements, capacity);
        allocationBytes = allocation.allocationSize;
        allocation.memoryTypeIndex = context.DeviceMemoryType(requirements.memoryTypeBits, allocation.allocationSize, "device buffer");
        const auto deviceType = context.MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        std::uint32_t allocatedType = allocation.memoryTypeIndex;
        memory = cache->AllocateMemory(allocation, "vkAllocateMemory device buffer", context.RefusedDeviceMemoryFallback(requirements.memoryTypeBits, allocation.memoryTypeIndex), &allocatedType);
        PerformanceTrace::Allocated(AllocationPool::BufferPool, allocationBytes);
        hostPlaced = allocatedType != deviceType;
        Check(context.Resolved(&DeviceFunctions::bindBufferMemory, "vkBindBufferMemory")(context.device, buffer, memory, 0), "vkBindBufferMemory device");
        ready = true;
    } catch (...) {
        release();
        throw;
    }
#endif
}

DeviceBuffer::~DeviceBuffer() {
    release();
}

void DeviceBuffer::release() noexcept {
    if (ready && buffer && memory && cache) {
        BufferAllocation allocation{buffer, memory, nullptr, 0, allocationBytes, capacity, usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, false, size};
        allocation.hostPlaced = hostPlaced;
        cache->Put(allocation);
        return;
    }
    if (buffer) DestroyBuffer(context, buffer);
    if (memory) {
        MemoryAccounting::Free(context, memory);
        PerformanceTrace::Freed(AllocationPool::BufferPool, allocationBytes);
    }
}

VkBuffer DeviceBuffer::Handle() const {
    return buffer;
}

std::size_t DeviceBuffer::Size() const {
    return size;
}

void CopyBuffer(const Context& context, VkCommandBuffer commands, VkBuffer source, VkDeviceSize sourceOffset, VkBuffer destination, VkDeviceSize destinationOffset, VkDeviceSize bytes) {
    PerformanceTrace::Amount("Graphics.Copy", 1);
    PerformanceTrace::Amount("Graphics.Copy.bytes", bytes);
    const VkBufferCopy region{sourceOffset, destinationOffset, bytes};
    CopyBuffer(context, commands, source, destination, 1, &region);
}

void RecordMemoryBarrier(const Context& context, VkCommandBuffer commands, VkPipelineStageFlags sourceStage, VkPipelineStageFlags destinationStage, VkAccessFlags sourceAccess, VkAccessFlags destinationAccess) {
#ifdef __APPLE__
    static_cast<void>(context);
    Metal::MemoryBarrier(commands, sourceStage, destinationStage, sourceAccess, destinationAccess);
#else
    const VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, sourceAccess, destinationAccess};
    PipelineBarrierFunction(context, false)(commands, sourceStage, destinationStage, 0, 1, &barrier, 0, nullptr, 0, nullptr);
#endif
}

void FillDeviceFunctions(const Context& context, DeviceFunctions& functions) {
    functions.cmdPipelineBarrier = context.Function<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier");
    functions.cmdCopyBuffer = context.Function<PFN_vkCmdCopyBuffer>("vkCmdCopyBuffer");
    functions.cmdUpdateBuffer = context.Function<PFN_vkCmdUpdateBuffer>("vkCmdUpdateBuffer");
    functions.cmdFillBuffer = context.Function<PFN_vkCmdFillBuffer>("vkCmdFillBuffer");
    functions.cmdBindPipeline = context.lookup<PFN_vkCmdBindPipeline>("vkCmdBindPipeline");
    functions.cmdExecuteCommands = context.lookup<PFN_vkCmdExecuteCommands>("vkCmdExecuteCommands");
    functions.cmdBindDescriptorSets = context.Function<PFN_vkCmdBindDescriptorSets>("vkCmdBindDescriptorSets");
    functions.cmdPushConstants = context.Function<PFN_vkCmdPushConstants>("vkCmdPushConstants");
    if (context.pushDescriptor) functions.cmdPushDescriptorSet = context.Function<PFN_vkCmdPushDescriptorSetKHR>("vkCmdPushDescriptorSetKHR");
    functions.cmdDispatch = context.Function<PFN_vkCmdDispatch>("vkCmdDispatch");
    functions.cmdDispatchIndirect = context.Function<PFN_vkCmdDispatchIndirect>("vkCmdDispatchIndirect");
    functions.cmdBeginRenderPass = context.Function<PFN_vkCmdBeginRenderPass>("vkCmdBeginRenderPass");
    functions.cmdEndRenderPass = context.Function<PFN_vkCmdEndRenderPass>("vkCmdEndRenderPass");
    functions.cmdSetViewport = context.lookup<PFN_vkCmdSetViewport>("vkCmdSetViewport");
    functions.cmdSetScissor = context.lookup<PFN_vkCmdSetScissor>("vkCmdSetScissor");
    if (context.dynamicColorWriteMask) functions.cmdSetColorWriteMask = context.lookup<PFN_vkCmdSetColorWriteMaskEXT>("vkCmdSetColorWriteMaskEXT");
    if (context.dynamicDepthBiasEnable) functions.cmdSetDepthBiasEnable = context.lookup<PFN_vkCmdSetDepthBiasEnableEXT>("vkCmdSetDepthBiasEnableEXT");
    functions.cmdSetDepthBounds = context.lookup<PFN_vkCmdSetDepthBounds>("vkCmdSetDepthBounds");
    functions.cmdSetDepthBias = context.lookup<PFN_vkCmdSetDepthBias>("vkCmdSetDepthBias");
    if (context.graphicsPipelineLibrary) {
        functions.cmdBeginRendering = context.Function<PFN_vkCmdBeginRenderingKHR>("vkCmdBeginRenderingKHR");
        functions.cmdEndRendering = context.Function<PFN_vkCmdEndRenderingKHR>("vkCmdEndRenderingKHR");
        functions.cmdSetCullMode = context.lookup<PFN_vkCmdSetCullModeEXT>("vkCmdSetCullModeEXT");
        functions.cmdSetFrontFace = context.lookup<PFN_vkCmdSetFrontFaceEXT>("vkCmdSetFrontFaceEXT");
        functions.cmdSetDepthTestEnable = context.lookup<PFN_vkCmdSetDepthTestEnableEXT>("vkCmdSetDepthTestEnableEXT");
        functions.cmdSetDepthWriteEnable = context.lookup<PFN_vkCmdSetDepthWriteEnableEXT>("vkCmdSetDepthWriteEnableEXT");
        functions.cmdSetDepthCompareOp = context.lookup<PFN_vkCmdSetDepthCompareOpEXT>("vkCmdSetDepthCompareOpEXT");
        functions.cmdSetDepthBoundsTestEnable = context.lookup<PFN_vkCmdSetDepthBoundsTestEnableEXT>("vkCmdSetDepthBoundsTestEnableEXT");
        functions.cmdSetStencilTestEnable = context.lookup<PFN_vkCmdSetStencilTestEnableEXT>("vkCmdSetStencilTestEnableEXT");
        functions.cmdSetStencilOp = context.lookup<PFN_vkCmdSetStencilOpEXT>("vkCmdSetStencilOpEXT");
        functions.cmdSetStencilCompareMask = context.lookup<PFN_vkCmdSetStencilCompareMask>("vkCmdSetStencilCompareMask");
        functions.cmdSetStencilWriteMask = context.lookup<PFN_vkCmdSetStencilWriteMask>("vkCmdSetStencilWriteMask");
        functions.cmdSetStencilReference = context.lookup<PFN_vkCmdSetStencilReference>("vkCmdSetStencilReference");
    }
    functions.cmdBindVertexBuffers = context.Function<PFN_vkCmdBindVertexBuffers>("vkCmdBindVertexBuffers");
    functions.cmdBindIndexBuffer = context.Function<PFN_vkCmdBindIndexBuffer>("vkCmdBindIndexBuffer");
    functions.cmdDraw = context.Function<PFN_vkCmdDraw>("vkCmdDraw");
    functions.cmdDrawIndexed = context.Function<PFN_vkCmdDrawIndexed>("vkCmdDrawIndexed");
    functions.cmdDrawIndirect = context.Function<PFN_vkCmdDrawIndirect>("vkCmdDrawIndirect");
    functions.cmdDrawIndexedIndirect = context.Function<PFN_vkCmdDrawIndexedIndirect>("vkCmdDrawIndexedIndirect");
    functions.cmdCopyBufferToImage = context.Function<PFN_vkCmdCopyBufferToImage>("vkCmdCopyBufferToImage");
    functions.cmdCopyImageToBuffer = context.Function<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer");
    functions.cmdClearColorImage = context.Function<PFN_vkCmdClearColorImage>("vkCmdClearColorImage");
    functions.updateDescriptorSets = NativeFunction<PFN_vkUpdateDescriptorSets>(context, "vkUpdateDescriptorSets");
    functions.allocateDescriptorSets = NativeFunction<PFN_vkAllocateDescriptorSets>(context, "vkAllocateDescriptorSets");
    functions.getFenceStatus = context.Function<PFN_vkGetFenceStatus>("vkGetFenceStatus");
    functions.createBuffer = context.Function<PFN_vkCreateBuffer>("vkCreateBuffer");
    functions.destroyBuffer = context.Function<PFN_vkDestroyBuffer>("vkDestroyBuffer");
    functions.getBufferMemoryRequirements = context.Function<PFN_vkGetBufferMemoryRequirements>("vkGetBufferMemoryRequirements");
    functions.bindBufferMemory = context.Function<PFN_vkBindBufferMemory>("vkBindBufferMemory");
    functions.allocateMemory = context.Function<PFN_vkAllocateMemory>("vkAllocateMemory");
    functions.freeMemory = context.Function<PFN_vkFreeMemory>("vkFreeMemory");
    functions.mapMemory = context.Function<PFN_vkMapMemory>("vkMapMemory");
    functions.unmapMemory = context.Function<PFN_vkUnmapMemory>("vkUnmapMemory");
}

RenderTarget::RenderTarget(const Context& context, const ColorTarget& target, bool blending) : context(context) {
    VkFormatProperties properties{};
    context.formatProperties(context.physical, target.format, &properties);
    const VkFormatFeatureFlags required = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT | (blending ? VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT : 0u);
    Require((properties.optimalTilingFeatures & required) == required, "render-target format does not support required operations");
    constexpr auto usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkImageFormatProperties supported{};
    Check(context.imageFormatProperties(context.physical, target.format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, 0, &supported), "vkGetPhysicalDeviceImageFormatProperties");
    Require(target.extent.width <= supported.maxExtent.width && target.extent.height <= supported.maxExtent.height && (supported.sampleCounts & VK_SAMPLE_COUNT_1_BIT) != 0 && target.bytes <= supported.maxResourceSize, "render target exceeds device image limits");
    Require(target.extent.width <= context.limits.maxFramebufferWidth && target.extent.height <= context.limits.maxFramebufferHeight, "render target exceeds framebuffer limits");
    try {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = target.format;
        info.extent = {target.extent.width, target.extent.height, 1};
        info.mipLevels = 1;
        info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = usage;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        Check(NativeFunction<PFN_vkCreateImage>(context, "vkCreateImage")(context.device, &info, nullptr, &image), "vkCreateImage");
        VkMemoryRequirements requirements{};
        NativeFunction<PFN_vkGetImageMemoryRequirements>(context, "vkGetImageMemoryRequirements")(context.device, image, &requirements);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = context.MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        memory = AllocateImageMemory(context, allocation, requirements.memoryTypeBits, "vkAllocateMemory render target", &memoryType);
        memoryBytes = allocation.allocationSize;
        Check(NativeFunction<PFN_vkBindImageMemory>(context, "vkBindImageMemory")(context.device, image, memory, 0), "vkBindImageMemory");
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = image;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = target.format;
        viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        Check(NativeFunction<PFN_vkCreateImageView>(context, "vkCreateImageView")(context.device, &viewInfo, nullptr, &view), "vkCreateImageView");
    } catch (...) {
        release();
        throw;
    }
}

RenderTarget::~RenderTarget() {
    release();
}

void RenderTarget::release() noexcept {
    if (view) NativeFunction<PFN_vkDestroyImageView>(context, "vkDestroyImageView")(context.device, view, nullptr);
    if (image) NativeFunction<PFN_vkDestroyImage>(context, "vkDestroyImage")(context.device, image, nullptr);
    ReleaseImageMemory(context, memory, memoryBytes, memoryType);
}

VkImage RenderTarget::Image() const {
    return image;
}

VkImageView RenderTarget::View() const {
    return view;
}

void NoteGuestWorkOnCommandBuffer(VkCommandBuffer commands) {
    GuestWorkMark::Note(commands);
}

CommandBatch::CommandBatch(const Context& context) : context(context) {
    // Records into the device's one command pool and submits to its queue: device-lock work only.
    GuestMemory::AssertGpuLockHeld("CommandBatch");
    try {
        VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocation.commandPool = context.pool;
        allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocation.commandBufferCount = 1;
        Check(NativeFunction<PFN_vkAllocateCommandBuffers>(context, "vkAllocateCommandBuffers")(context.device, &allocation, &commands), "vkAllocateCommandBuffers");
        VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkFence created = VK_NULL_HANDLE;
        Check(NativeFunction<PFN_vkCreateFence>(context, "vkCreateFence")(context.device, &info, nullptr, &created), "vkCreateFence");
        fence = created;
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        Check(NativeFunction<PFN_vkBeginCommandBuffer>(context, "vkBeginCommandBuffer")(commands, &begin), "vkBeginCommandBuffer");
        WriteCheckpointSentinel(context, commands);
        // Work recorded so far goes first in queue order, so this batch sees its results.
        if (auto* recorder = Recorder::Active(); recorder != nullptr && recorder->Recording()) recorder->Submit();
        if (context.detiler != nullptr) {
            detiler = context.detiler;
            detiler->BeginStandaloneBatch();
        }
    } catch (...) {
        release();
        throw;
    }
}

CommandBatch::~CommandBatch() {
    release();
}

void CommandBatch::release() noexcept {
    GuestWorkMark::Forget(commands);
    if (pending) {
        auto result = NativeResolved(context, &DeviceFunctions::getFenceStatus, "vkGetFenceStatus")(context.device, fence);
        if (result == VK_NOT_READY) result = NativeFunction<PFN_vkQueueWaitIdle>(context, "vkQueueWaitIdle")(context.queue);
        if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST) std::terminate();
    }
    if (commands) NativeFunction<PFN_vkFreeCommandBuffers>(context, "vkFreeCommandBuffers")(context.device, context.pool, 1, &commands);
    if (fence) NativeFunction<PFN_vkDestroyFence>(context, "vkDestroyFence")(context.device, fence, nullptr);
    ReleaseStandalone();
}

VkCommandBuffer CommandBatch::Handle() const {
    return commands;
}

void CommandBatch::SubmitAndWait() {
    Submit();
    Wait();
}

void CommandBatch::OnValidated(Validation validation) {
    validations.push_back(std::move(validation));
}

void CommandBatch::Keep(std::shared_ptr<void> object) {
    kept.push_back(std::move(object));
}

void CommandBatch::ReleaseStandalone() noexcept {
    if (detiler != nullptr) {
        detiler->EndStandaloneBatch();
        detiler = nullptr;
    }
}

void CommandBatch::Submit() {
    PerformanceTimer timing("Graphics.Submit");
    Require(!submitted, "command batch has already been submitted");
    Check(NativeFunction<PFN_vkEndCommandBuffer>(context, "vkEndCommandBuffer")(commands), "vkEndCommandBuffer");
    VkSubmitInfo submission{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submission.commandBufferCount = 1;
    submission.pCommandBuffers = &commands;
    timing.Mark("command_end");
    DestroyDeferredAtIdle(context);
    Check(NativeFunction<PFN_vkQueueSubmit>(context, "vkQueueSubmit")(context.queue, 1, &submission, fence), "vkQueueSubmit graphics");
    pending = true;
    submitted = true;
    timing.Mark("queue_submit");
    if (GuestWorkMark::Take(commands)) LibcRunReportMilestone_nid_no_patch(2);
}

void CommandBatch::Wait() {
    Require(submitted, "command batch has not been submitted");
    if (!pending) {
        if (validationFailure) std::rethrow_exception(validationFailure);
        return;
    }
    PerformanceTimer timing("Graphics.Wait");
    const auto waitFences = NativeFunction<PFN_vkWaitForFences>(context, "vkWaitForFences");
    auto result = waitFences(context.device, 1, &fence, VK_TRUE, 5'000'000'000ULL);
    if (result == VK_TIMEOUT) stalledWaits.fetch_add(1, std::memory_order_relaxed);
    for (int waited = 5; result == VK_TIMEOUT; waited += 5) {
        stalledSlices.fetch_add(1, std::memory_order_relaxed);
        std::fprintf(stderr, "[gpu] command batch still running on the GPU after %d s\n", waited);
        result = waitFences(context.device, 1, &fence, VK_TRUE, 5'000'000'000ULL);
    }
    timing.Mark("fence_wait");
    if (result == VK_SUCCESS || result == VK_ERROR_DEVICE_LOST) pending = false;
    Check(result, "vkWaitForFences graphics");
    ReleaseStandalone();
    if (!validationChecked) {
        validationChecked = true;
        for (auto& validation : validations) {
            try {
                validation();
            } catch (...) {
                validationFailure = std::current_exception();
                break;
            }
        }
        validations.clear();
    }
    // Recorded batches preceded this one, so their completions (write-backs) can run now.
    if (auto* recorder = Recorder::Active()) recorder->Reap();
    if (validationFailure) std::rethrow_exception(validationFailure);
}

CommandBatchStalls CommandBatchWaitStalls() {
    return {stalledWaits.load(std::memory_order_relaxed), stalledSlices.load(std::memory_order_relaxed)};
}

}
