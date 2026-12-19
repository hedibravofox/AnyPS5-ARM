#include "prx/libSceAgcDriver/Execution/include/MetalDevice.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkanObjects.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace AgcDriver::Metal {

struct Encoding {
    Device* device = nullptr;
    id<MTLCommandBuffer> commands = nil;
    id<MTLComputeCommandEncoder> compute = nil;
    id<MTLBlitCommandEncoder> blit = nil;
    Pipeline* computePipeline = nullptr;
    std::array<id<MTLBuffer>, MaxDescriptorSets> computeSets{};
    std::array<NSUInteger, MaxDescriptorSets> computeOffsets{};
    std::array<std::vector<std::uint64_t>, MaxDescriptorSets> pushedSets;
    std::array<std::byte, 4096> push{};
    std::uint32_t pushBytes = 0;
    bool computeDirty = true;

    void End() {
        if (compute != nil) {
            [compute updateFence:device->order];
            [compute endEncoding];
            compute = nil;
        }
        if (blit != nil) {
            [blit updateFence:device->order];
            [blit endEncoding];
            blit = nil;
        }
    }

    id<MTLComputeCommandEncoder> Compute() {
        if (compute != nil) return compute;
        End();
        compute = [commands computeCommandEncoderWithDispatchType:MTLDispatchTypeSerial];
        [compute waitForFence:device->order];
        computeDirty = true;
        return compute;
    }

    id<MTLBlitCommandEncoder> Blit() {
        if (blit != nil) return blit;
        End();
        blit = [commands blitCommandEncoder];
        [blit waitForFence:device->order];
        return blit;
    }

    void PrepareDispatch() {
        auto encoder = Compute();
        if (computePipeline == nullptr) throw std::runtime_error("Metal backend: a dispatch has no compute pipeline bound");
        if (computeDirty) {
            [encoder setComputePipelineState:computePipeline->compute];
            for (std::uint32_t set = 0; set < MaxDescriptorSets; ++set) {
                if (!pushedSets[set].empty()) {
                    [encoder setBytes:pushedSets[set].data() length:pushedSets[set].size() * sizeof(std::uint64_t) atIndex:set];
                } else if (computeSets[set] != nil) {
                    [encoder setBuffer:computeSets[set] offset:computeOffsets[set] atIndex:set];
                }
            }
            computeDirty = false;
        }
        if (pushBytes != 0) [encoder setBytes:push.data() length:(pushBytes + 15u) & ~15u atIndex:PushConstantBufferIndex];
    }
};

using Command = std::function<void(Encoding&)>;

struct CommandBuffer {
    Device* device = nullptr;
    CommandPool* pool = nullptr;
    std::vector<Command> commands;
    std::vector<id<MTLBuffer>> uploads;
};

void EncodeCommands(Encoding& encoding, const CommandBuffer& buffer) {
    for (const auto& command : buffer.commands) command(encoding);
}

namespace {

void Record(VkCommandBuffer buffer, Command command) {
    As<CommandBuffer>(buffer)->commands.push_back(std::move(command));
}

std::pair<id<MTLBuffer>, NSUInteger> Located(VkBuffer buffer, VkDeviceSize offset) {
    const auto* bound = As<Buffer>(buffer);
    if (bound->memory == nullptr) throw std::runtime_error("Metal backend: a command uses a buffer without memory");
    return {bound->memory->buffer, static_cast<NSUInteger>(bound->offset + offset)};
}

void ResetBuffer(CommandBuffer& buffer) {
    buffer.commands.clear();
    buffer.uploads.clear();
}

void VKAPI_CALL DestroyCommandPool(VkDevice, VkCommandPool pool, const VkAllocationCallbacks*) {
    if (pool == VK_NULL_HANDLE) return;
    auto* owned = As<CommandPool>(pool);
    for (auto* buffer : owned->buffers) delete buffer;
    delete owned;
}

VkResult VKAPI_CALL ResetCommandPool(VkDevice, VkCommandPool pool, VkCommandPoolResetFlags) {
    for (auto* buffer : As<CommandPool>(pool)->buffers) ResetBuffer(*buffer);
    return VK_SUCCESS;
}

VkResult VKAPI_CALL AllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo* info, VkCommandBuffer* buffers) {
    auto* pool = As<CommandPool>(info->commandPool);
    for (std::uint32_t i = 0; i < info->commandBufferCount; ++i) {
        auto* buffer = new CommandBuffer;
        buffer->device = As<Device>(device);
        buffer->pool = pool;
        pool->buffers.insert(buffer);
        buffers[i] = To<VkCommandBuffer>(buffer);
    }
    return VK_SUCCESS;
}

void VKAPI_CALL FreeCommandBuffers(VkDevice, VkCommandPool pool, std::uint32_t count, const VkCommandBuffer* buffers) {
    for (std::uint32_t i = 0; i < count; ++i) {
        auto* buffer = As<CommandBuffer>(buffers[i]);
        if (buffer == nullptr) continue;
        As<CommandPool>(pool)->buffers.erase(buffer);
        delete buffer;
    }
}

VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer buffer, const VkCommandBufferBeginInfo*) {
    ResetBuffer(*As<CommandBuffer>(buffer));
    return VK_SUCCESS;
}

VkResult VKAPI_CALL EndCommandBuffer(VkCommandBuffer) {
    return VK_SUCCESS;
}

VkResult VKAPI_CALL ResetCommandBuffer(VkCommandBuffer buffer, VkCommandBufferResetFlags) {
    ResetBuffer(*As<CommandBuffer>(buffer));
    return VK_SUCCESS;
}

void VKAPI_CALL CmdBindPipeline(VkCommandBuffer buffer, VkPipelineBindPoint point, VkPipeline pipeline) {
    if (point != VK_PIPELINE_BIND_POINT_COMPUTE) throw MetalUnsupported("Metal backend: graphics pipelines are not implemented");
    auto* bound = As<Pipeline>(pipeline);
    Record(buffer, [bound](Encoding& encoding) {
        encoding.computePipeline = bound;
        encoding.computeDirty = true;
    });
}

void VKAPI_CALL CmdBindDescriptorSets(VkCommandBuffer buffer, VkPipelineBindPoint point, VkPipelineLayout, std::uint32_t first, std::uint32_t count, const VkDescriptorSet* sets, std::uint32_t dynamicCount, const VkDescriptorSet*) {
    if (point != VK_PIPELINE_BIND_POINT_COMPUTE) throw MetalUnsupported("Metal backend: graphics descriptor sets are not implemented");
    if (dynamicCount != 0) throw MetalUnsupported("Metal backend: dynamic descriptor offsets are not implemented");
    if (first + count > MaxDescriptorSets) throw std::runtime_error("Metal backend: too many descriptor sets bound");
    std::array<std::pair<id<MTLBuffer>, NSUInteger>, MaxDescriptorSets> bound{};
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto* set = As<DescriptorSet>(sets[i]);
        bound[i] = set == nullptr ? std::pair<id<MTLBuffer>, NSUInteger>{nil, 0} : std::pair<id<MTLBuffer>, NSUInteger>{set->pool->storage, set->offset};
    }
    Record(buffer, [first, count, bound](Encoding& encoding) {
        for (std::uint32_t i = 0; i < count; ++i) {
            encoding.computeSets[first + i] = bound[i].first;
            encoding.computeOffsets[first + i] = bound[i].second;
            encoding.pushedSets[first + i].clear();
        }
        encoding.computeDirty = true;
    });
}

void VKAPI_CALL CmdPushDescriptorSet(VkCommandBuffer buffer, VkPipelineBindPoint point, VkPipelineLayout layout, std::uint32_t set, std::uint32_t count, const VkWriteDescriptorSet* writes) {
    if (point != VK_PIPELINE_BIND_POINT_COMPUTE) throw MetalUnsupported("Metal backend: graphics push descriptors are not implemented");
    const auto& setLayout = As<PipelineLayout>(layout)->sets.at(set);
    std::vector<std::uint64_t> slots(std::max<std::uint32_t>(setLayout.slots, 1u));
    for (std::uint32_t i = 0; i < count; ++i) WriteDescriptors(setLayout, slots.data(), writes[i]);
    Record(buffer, [set, slots = std::move(slots)](Encoding& encoding) {
        encoding.pushedSets[set] = slots;
        encoding.computeDirty = true;
    });
}

void VKAPI_CALL CmdPushConstants(VkCommandBuffer buffer, VkPipelineLayout, VkShaderStageFlags, std::uint32_t offset, std::uint32_t size, const void* values) {
    if (offset + size > 4096) throw std::runtime_error("Metal backend: push constants exceed 4096 bytes");
    std::vector<std::byte> bytes(static_cast<const std::byte*>(values), static_cast<const std::byte*>(values) + size);
    Record(buffer, [offset, bytes = std::move(bytes)](Encoding& encoding) {
        std::memcpy(encoding.push.data() + offset, bytes.data(), bytes.size());
        encoding.pushBytes = std::max<std::uint32_t>(encoding.pushBytes, offset + static_cast<std::uint32_t>(bytes.size()));
    });
}

void VKAPI_CALL CmdDispatch(VkCommandBuffer buffer, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
    if (x == 0 || y == 0 || z == 0) return;
    Record(buffer, [x, y, z](Encoding& encoding) {
        encoding.PrepareDispatch();
        [encoding.compute dispatchThreadgroups:MTLSizeMake(x, y, z) threadsPerThreadgroup:encoding.computePipeline->workgroup];
    });
}

void VKAPI_CALL CmdDispatchIndirect(VkCommandBuffer buffer, VkBuffer arguments, VkDeviceSize offset) {
    const auto located = Located(arguments, offset);
    Record(buffer, [located](Encoding& encoding) {
        encoding.PrepareDispatch();
        [encoding.compute dispatchThreadgroupsWithIndirectBuffer:located.first indirectBufferOffset:located.second threadsPerThreadgroup:encoding.computePipeline->workgroup];
    });
}

void Barrier(VkCommandBuffer buffer) {
    Record(buffer, [](Encoding& encoding) {
        if (encoding.compute != nil) [encoding.compute memoryBarrierWithScope:MTLBarrierScopeBuffers | MTLBarrierScopeTextures];
    });
}

void VKAPI_CALL CmdPipelineBarrier(VkCommandBuffer buffer, VkPipelineStageFlags, VkPipelineStageFlags, VkDependencyFlags, std::uint32_t, const VkMemoryBarrier*, std::uint32_t, const VkBufferMemoryBarrier*, std::uint32_t, const VkImageMemoryBarrier*) {
    Barrier(buffer);
}

void VKAPI_CALL CmdCopyBuffer(VkCommandBuffer buffer, VkBuffer source, VkBuffer destination, std::uint32_t count, const VkBufferCopy* regions) {
    std::vector<std::tuple<id<MTLBuffer>, NSUInteger, id<MTLBuffer>, NSUInteger, NSUInteger>> copies;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto from = Located(source, regions[i].srcOffset);
        const auto to = Located(destination, regions[i].dstOffset);
        copies.emplace_back(from.first, from.second, to.first, to.second, static_cast<NSUInteger>(regions[i].size));
    }
    Record(buffer, [copies = std::move(copies)](Encoding& encoding) {
        auto blit = encoding.Blit();
        for (const auto& [from, fromOffset, to, toOffset, size] : copies) [blit copyFromBuffer:from sourceOffset:fromOffset toBuffer:to destinationOffset:toOffset size:size];
    });
}

void VKAPI_CALL CmdFillBuffer(VkCommandBuffer buffer, VkBuffer destination, VkDeviceSize offset, VkDeviceSize size, std::uint32_t data) {
    const auto* bound = As<Buffer>(destination);
    if (size == VK_WHOLE_SIZE) size = (bound->size - offset) & ~VkDeviceSize{3};
    const auto located = Located(destination, offset);
    const auto byte = static_cast<std::uint8_t>(data);
    if (data == byte * 0x01010101u) {
        Record(buffer, [located, size, byte](Encoding& encoding) {
            [encoding.Blit() fillBuffer:located.first range:NSMakeRange(located.second, static_cast<NSUInteger>(size)) value:byte];
        });
        return;
    }
    auto* owner = As<CommandBuffer>(buffer);
    std::vector<std::uint32_t> words(static_cast<std::size_t>(size / 4), data);
    id<MTLBuffer> upload = [owner->device->metal newBufferWithBytes:words.data() length:std::max<NSUInteger>(words.size() * 4, 4) options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked];
    owner->uploads.push_back(upload);
    Record(buffer, [located, size, upload](Encoding& encoding) {
        [encoding.Blit() copyFromBuffer:upload sourceOffset:0 toBuffer:located.first destinationOffset:located.second size:static_cast<NSUInteger>(size)];
    });
}

void VKAPI_CALL CmdUpdateBuffer(VkCommandBuffer buffer, VkBuffer destination, VkDeviceSize offset, VkDeviceSize size, const void* data) {
    auto* owner = As<CommandBuffer>(buffer);
    const auto located = Located(destination, offset);
    id<MTLBuffer> upload = [owner->device->metal newBufferWithBytes:data length:static_cast<NSUInteger>(size) options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked];
    owner->uploads.push_back(upload);
    Record(buffer, [located, size, upload](Encoding& encoding) {
        [encoding.Blit() copyFromBuffer:upload sourceOffset:0 toBuffer:located.first destinationOffset:located.second size:static_cast<NSUInteger>(size)];
    });
}

void VKAPI_CALL CmdExecuteCommands(VkCommandBuffer buffer, std::uint32_t count, const VkCommandBuffer* secondaries) {
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto* secondary = As<CommandBuffer>(secondaries[i]);
        Record(buffer, [secondary](Encoding& encoding) { EncodeCommands(encoding, *secondary); });
    }
}

void WaitFor(id<MTLCommandBuffer> commands, const Semaphore& semaphore, std::uint64_t value) {
    [commands encodeWaitForEvent:semaphore.event value:value];
}

VkResult VKAPI_CALL QueueSubmit(VkQueue queue, std::uint32_t count, const VkSubmitInfo* submits, VkFence fence) {
    auto& owner = *As<Queue>(queue);
    auto& device = *owner.device;
    device.CommitResidency();
    std::lock_guard lock(owner.mutex);
    id<MTLCommandBuffer> last = nil;
    std::vector<id<MTLCommandBuffer>> pending;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& submit = submits[i];
        const auto* timeline = FindIn<VkTimelineSemaphoreSubmitInfo>(submit.pNext, VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO);
        MTLCommandBufferDescriptor* descriptor = [MTLCommandBufferDescriptor new];
        descriptor.retainedReferences = NO;
        descriptor.errorOptions = MTLCommandBufferErrorOptionEncoderExecutionStatus;
        id<MTLCommandBuffer> commands = [device.commands commandBufferWithDescriptor:descriptor];
        for (std::uint32_t w = 0; w < submit.waitSemaphoreCount; ++w) {
            const auto& semaphore = *As<Semaphore>(submit.pWaitSemaphores[w]);
            const auto value = semaphore.timeline ? timeline->pWaitSemaphoreValues[w] : semaphore.binaryValue;
            WaitFor(commands, semaphore, value);
        }
        Encoding encoding;
        encoding.device = &device;
        encoding.commands = commands;
        std::vector<id<MTLBuffer>> uploads;
        for (std::uint32_t b = 0; b < submit.commandBufferCount; ++b) {
            const auto& buffer = *As<CommandBuffer>(submit.pCommandBuffers[b]);
            EncodeCommands(encoding, buffer);
            uploads.insert(uploads.end(), buffer.uploads.begin(), buffer.uploads.end());
        }
        encoding.End();
        for (std::uint32_t s = 0; s < submit.signalSemaphoreCount; ++s) {
            auto& semaphore = *As<Semaphore>(submit.pSignalSemaphores[s]);
            const auto value = semaphore.timeline ? timeline->pSignalSemaphoreValues[s] : ++semaphore.binaryValue;
            [commands encodeSignalEvent:semaphore.event value:value];
        }
        if (!uploads.empty()) {
            [commands addCompletedHandler:^(id<MTLCommandBuffer>) {
                (void)uploads;
            }];
        }
        pending.push_back(commands);
        last = commands;
    }
    if (fence != VK_NULL_HANDLE) {
        auto* signaled = As<Fence>(fence);
        {
            std::lock_guard fenceLock(signaled->mutex);
            signaled->signaled = false;
            ++signaled->pending;
        }
        if (last == nil) {
            MTLCommandBufferDescriptor* descriptor = [MTLCommandBufferDescriptor new];
            descriptor.retainedReferences = NO;
            last = [device.commands commandBufferWithDescriptor:descriptor];
            [last addCompletedHandler:^(id<MTLCommandBuffer>) { SignalFence(signaled); }];
            pending.push_back(last);
        } else {
            [last addCompletedHandler:^(id<MTLCommandBuffer>) { SignalFence(signaled); }];
        }
    }
    for (id<MTLCommandBuffer> commands : pending) [commands commit];
    if (last != nil) owner.last = last;
    return VK_SUCCESS;
}

VkResult WaitIdle(Queue& queue) {
    id<MTLCommandBuffer> last = nil;
    {
        std::lock_guard lock(queue.mutex);
        last = queue.last;
    }
    if (last == nil) return VK_SUCCESS;
    [last waitUntilCompleted];
    return last.status == MTLCommandBufferStatusError ? VK_ERROR_DEVICE_LOST : VK_SUCCESS;
}

VkResult VKAPI_CALL QueueWaitIdle(VkQueue queue) {
    return WaitIdle(*As<Queue>(queue));
}

VkResult VKAPI_CALL DeviceWaitIdle(VkDevice device) {
    return WaitIdle(*As<Device>(device)->queue);
}

}

void RegisterCommandFunctions(const Register& use) {
    use("vkDestroyCommandPool", reinterpret_cast<PFN_vkVoidFunction>(&DestroyCommandPool));
    use("vkResetCommandPool", reinterpret_cast<PFN_vkVoidFunction>(&ResetCommandPool));
    use("vkAllocateCommandBuffers", reinterpret_cast<PFN_vkVoidFunction>(&AllocateCommandBuffers));
    use("vkFreeCommandBuffers", reinterpret_cast<PFN_vkVoidFunction>(&FreeCommandBuffers));
    use("vkBeginCommandBuffer", reinterpret_cast<PFN_vkVoidFunction>(&BeginCommandBuffer));
    use("vkEndCommandBuffer", reinterpret_cast<PFN_vkVoidFunction>(&EndCommandBuffer));
    use("vkResetCommandBuffer", reinterpret_cast<PFN_vkVoidFunction>(&ResetCommandBuffer));
    use("vkCmdBindPipeline", reinterpret_cast<PFN_vkVoidFunction>(&CmdBindPipeline));
    use("vkCmdBindDescriptorSets", reinterpret_cast<PFN_vkVoidFunction>(&CmdBindDescriptorSets));
    use("vkCmdPushDescriptorSetKHR", reinterpret_cast<PFN_vkVoidFunction>(&CmdPushDescriptorSet));
    use("vkCmdPushConstants", reinterpret_cast<PFN_vkVoidFunction>(&CmdPushConstants));
    use("vkCmdDispatch", reinterpret_cast<PFN_vkVoidFunction>(&CmdDispatch));
    use("vkCmdDispatchIndirect", reinterpret_cast<PFN_vkVoidFunction>(&CmdDispatchIndirect));
    use("vkCmdPipelineBarrier", reinterpret_cast<PFN_vkVoidFunction>(&CmdPipelineBarrier));
    use("vkCmdCopyBuffer", reinterpret_cast<PFN_vkVoidFunction>(&CmdCopyBuffer));
    use("vkCmdFillBuffer", reinterpret_cast<PFN_vkVoidFunction>(&CmdFillBuffer));
    use("vkCmdUpdateBuffer", reinterpret_cast<PFN_vkVoidFunction>(&CmdUpdateBuffer));
    use("vkCmdExecuteCommands", reinterpret_cast<PFN_vkVoidFunction>(&CmdExecuteCommands));
    use("vkQueueSubmit", reinterpret_cast<PFN_vkVoidFunction>(&QueueSubmit));
    use("vkQueueWaitIdle", reinterpret_cast<PFN_vkVoidFunction>(&QueueWaitIdle));
    use("vkDeviceWaitIdle", reinterpret_cast<PFN_vkVoidFunction>(&DeviceWaitIdle));
}

}
