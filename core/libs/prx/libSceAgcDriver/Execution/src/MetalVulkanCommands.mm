#include "prx/libSceAgcDriver/Execution/include/MetalBuffers.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalCompute.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalRender.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalDevice.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalArguments.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalTestHooks.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalTessellationSetup.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkanObjects.hpp"
#include "MslBackend/MslEmitter.hpp"

#include <deque>
#include <variant>
#include <pthread.h>
#include <thread>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>
#include <tuple>
#include <span>
#include <stdexcept>
#include <string>
#include <cstddef>

namespace AgcDriver::Metal {

namespace {

constexpr NSUInteger TessellationSetupBytes = 80;
constexpr NSUInteger TessellationSetupStage = 0;
constexpr NSUInteger TessellationSetupVertexGroups = 24;
constexpr NSUInteger TessellationSetupControlGroups = 36;
constexpr NSUInteger TessellationSetupParams = 48;
constexpr NSUInteger TessellationSetupPatches = 64;

constexpr NSUInteger IndirectFanTriangles = 65534;

std::atomic<std::uint64_t> FanDrawsByCount{0};
std::atomic<std::uint64_t> FanDrawsIndexed{0};
std::atomic<std::uint64_t> FanDrawsIndirect{0};
std::atomic<std::uint64_t> TessellatedDrawsRefused{0};

constexpr const char* RectSource = R"(#include <metal_stdlib>
using namespace metal;

struct Draw {
    uint vertexCount;
    uint instanceCount;
    uint firstVertex;
    uint firstInstance;
};

kernel void rectArguments(const device uchar* records [[buffer(0)]], constant uint& stride [[buffer(1)]], device Draw* list [[buffer(2)]], uint record [[thread_position_in_grid]]) {
    Draw draw = *reinterpret_cast<const device Draw*>(records + ulong(record) * stride);
    draw.vertexCount = min(draw.vertexCount / 3u, 0xffffffffu / 6u) * 6u;
    list[record] = draw;
}
)";

struct RectDraw {
    std::uint64_t indices = 0;
    std::uint32_t base = 0;
    std::uint32_t first = 0;
    std::uint32_t limit = 0;
    std::uint32_t bytes = 0;
};
static_assert(sizeof(RectDraw) == 24);

constexpr const char* FanSource = R"(#include <metal_stdlib>
using namespace metal;

struct Draw {
    uint vertexCount;
    uint instanceCount;
    uint firstVertex;
    uint firstInstance;
};

struct IndexedDraw {
    uint indexCount;
    uint instanceCount;
    uint indexStart;
    int baseVertex;
    uint baseInstance;
};

kernel void fan16(const device ushort* fan [[buffer(0)]], device uint* list [[buffer(1)]], uint triangle [[thread_position_in_grid]]) {
    list[triangle * 3] = fan[triangle + 1];
    list[triangle * 3 + 1] = fan[triangle + 2];
    list[triangle * 3 + 2] = fan[0];
}

kernel void fan32(const device uint* fan [[buffer(0)]], device uint* list [[buffer(1)]], uint triangle [[thread_position_in_grid]]) {
    list[triangle * 3] = fan[triangle + 1];
    list[triangle * 3 + 1] = fan[triangle + 2];
    list[triangle * 3 + 2] = fan[0];
}

kernel void fanArguments(const device Draw* draw [[buffer(0)]], constant uint& limit [[buffer(1)]], device IndexedDraw* list [[buffer(2)]]) {
    const uint triangles = draw->vertexCount < 3u ? 0u : min(draw->vertexCount - 2u, limit);
    list->indexCount = triangles * 3u;
    list->instanceCount = draw->instanceCount;
    list->indexStart = 0u;
    list->baseVertex = int(draw->firstVertex);
    list->baseInstance = draw->firstInstance;
}
)";


}

struct Bindings {
    std::array<id<MTLBuffer>, MaxDescriptorSets> sets{};
    std::array<NSUInteger, MaxDescriptorSets> offsets{};
    std::array<std::vector<std::uint64_t>, MaxDescriptorSets> pushed;
    std::array<id<MTLBuffer>, MaxDescriptorSets> pushedSizes{};
    bool dirty = true;
};

struct DepthStencilKey {
    VkPipelineDepthStencilStateCreateInfo state{};
    bool operator==(const DepthStencilKey& other) const { return std::memcmp(&state, &other.state, sizeof(state)) == 0; }
};

struct PassInfo {
    std::array<VkFormat, 8> colors{};
    std::uint32_t colorCount = 0;
    VkFormat depth = VK_FORMAT_UNDEFINED;
    std::uint32_t samples = 1;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

id<MTLCommandBuffer> NewCommands(id<MTLCommandQueue> queue) {
    static MTLCommandBufferDescriptor* const descriptor = [] {
        MTLCommandBufferDescriptor* made = [MTLCommandBufferDescriptor new];
        made.retainedReferences = NO;
        if (std::getenv("APS5_METAL_ENCODER_ERRORS") != nullptr) made.errorOptions = MTLCommandBufferErrorOptionEncoderExecutionStatus;
        return made;
    }();
    return [queue commandBufferWithDescriptor:descriptor];
}

constexpr std::uint64_t ParkedCommandBuffers = 128;

struct Encoding {
    Device* device = nullptr;
    PassInfo pass;
    id<MTLCommandBuffer> commands = nil;
    id<MTLComputeCommandEncoder> compute = nil;
    id<MTLBlitCommandEncoder> blit = nil;
    id<MTLRenderCommandEncoder> render = nil;
    Pipeline* computePipeline = nullptr;
    Pipeline* graphicsPipeline = nullptr;
    Bindings computeBindings;
    Bindings graphicsBindings;
    std::array<std::byte, 4096> push{};
    std::uint32_t pushBytes = 0;
    bool computePushDirty = true;
    bool dispatchBased = false;
    bool graphicsPushDirty = true;
    bool graphicsDirty = true;
    bool stateDirty = true;
    MTLVisibilityResultMode queryMode = MTLVisibilityResultModeDisabled;
    NSUInteger queryOffset = 0;
    std::array<std::pair<id<MTLBuffer>, NSUInteger>, MaxVertexBindings> vertexBuffers{};
    std::uint32_t vertexDirty = 0;
    id<MTLBuffer> indexBuffer = nil;
    NSUInteger indexOffset = 0;
    MTLIndexType indexType = MTLIndexTypeUInt16;
    VkViewport viewport{};
    VkRect2D scissor{};
    std::uint32_t stencilFront = 0;
    std::uint32_t stencilBack = 0;
    std::uint32_t compareFront = 0xff;
    std::uint32_t compareBack = 0xff;
    std::uint32_t writeFront = 0xff;
    std::uint32_t writeBack = 0xff;
    float biasConstant = 0.0f;
    float biasSlope = 0.0f;
    float biasClamp = 0.0f;
    float boundsMin = 0.0f;
    float boundsMax = 1.0f;
    std::array<float, 4> blendConstants{};
    std::uint32_t targetWidth = 0;
    std::uint32_t targetHeight = 0;
    MTLRenderPassDescriptor* passDescriptor = nil;
    std::array<MTLStoreAction, 8> colorStores{};
    MTLStoreAction depthStore = MTLStoreActionDontCare;
    MTLStoreAction stencilStore = MTLStoreActionDontCare;
    std::vector<id<MTLBuffer>> transient;
    HostOrder* host = nullptr;
    std::uint64_t* parked = nullptr;
    std::vector<HostPoint> earlier;
    bool wrote = false;
    bool wroteLabelOnly = false;
    bool awaitedEarlier = false;
    std::vector<id<MTLCommandBuffer>> parts;

    void NoteWrites() {
        wrote = true;
        wroteLabelOnly = false;
    }

    void AwaitEarlier() {
        awaitedEarlier = true;
        for (const HostPoint point : std::exchange(earlier, {})) {
            if (point.Signaled()) continue;
            [commands encodeWaitForEvent:point.event value:point.value];
            [commands addCompletedHandler:^(id<MTLCommandBuffer>) { (void)point; }];
            ++host->awaited;
        }
    }

    void StoreLabel(id<MTLBuffer> upload, id<MTLBuffer> target, NSUInteger offset, NSUInteger size) {
        End();
        AwaitEarlier();
        if (wrote && host->parked.load(std::memory_order_relaxed) < ParkedCommandBuffers) {
            host->parked.fetch_add(1, std::memory_order_relaxed);
            ++*parked;
            const auto value = ++host->syncValue;
            [commands encodeSignalEvent:host->sync value:value];
            parts.push_back(commands);
            commands = NewCommands(device->commands);
            [commands encodeWaitForEvent:host->sync value:value];
            ++host->splits;
            ++host->ordered;
            if (wroteLabelOnly) ++host->orderedAfterLabel;
        } else if (wrote) {
            const auto value = ++host->value;
            [commands encodeSignalEvent:host->event value:value];
            [commands encodeWaitForEvent:host->event value:value];
            ++host->unsplit;
            ++host->ordered;
            if (wroteLabelOnly) ++host->orderedAfterLabel;
        }
        [Blit() copyFromBuffer:upload sourceOffset:0 toBuffer:target destinationOffset:offset size:size];
        wroteLabelOnly = true;
        ++host->labels;
    }

    void Pass(MTLRenderPassDescriptor* pass) {
        End();
        NoteWrites();
        id<MTLRenderCommandEncoder> clear = [commands renderCommandEncoderWithDescriptor:pass];
        [clear waitForFence:device->order beforeStages:MTLRenderStageVertex];
        [clear updateFence:device->order afterStages:MTLRenderStageFragment];
        [clear endEncoding];
    }

    void BeginRender(MTLRenderPassDescriptor* descriptor, const PassInfo& info) {
        End();
        passDescriptor = [descriptor copy];
        for (MTLRenderPassDescriptor* clear : std::exchange(folded, {})) FoldInto(passDescriptor, clear);
        for (NSUInteger i = 0; i < colorStores.size(); ++i) {
            colorStores[i] = passDescriptor.colorAttachments[i].storeAction;
            if (passDescriptor.colorAttachments[i].texture != nil) passDescriptor.colorAttachments[i].storeAction = MTLStoreActionUnknown;
        }
        depthStore = passDescriptor.depthAttachment.storeAction;
        stencilStore = passDescriptor.stencilAttachment.storeAction;
        if (passDescriptor.depthAttachment.texture != nil) passDescriptor.depthAttachment.storeAction = MTLStoreActionUnknown;
        if (passDescriptor.stencilAttachment.texture != nil) passDescriptor.stencilAttachment.storeAction = MTLStoreActionUnknown;
        pass = info;
        OpenRender();
    }

    void OpenRender() {
        NoteWrites();
        render = [commands renderCommandEncoderWithDescriptor:passDescriptor];
        render.label = @"render pass";
        [render waitForFence:device->order beforeStages:MTLRenderStageVertex];
        if (queryMode != MTLVisibilityResultModeDisabled) [render setVisibilityResultMode:queryMode offset:queryOffset];
        targetWidth = pass.width;
        targetHeight = pass.height;
        graphicsDirty = true;
        stateDirty = true;
        graphicsBindings.dirty = true;
        graphicsPushDirty = true;
        vertexDirty = ~0u;
    }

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
        if (render != nil) {
            CloseRender(false);
            passDescriptor = nil;
        }
    }

    void CloseRender(bool suspended) {
        for (NSUInteger i = 0; i < colorStores.size(); ++i) {
            if (passDescriptor.colorAttachments[i].texture != nil) [render setColorStoreAction:suspended ? MTLStoreActionStore : colorStores[i] atIndex:i];
        }
        if (passDescriptor.depthAttachment.texture != nil) [render setDepthStoreAction:suspended ? MTLStoreActionStore : depthStore];
        if (passDescriptor.stencilAttachment.texture != nil) [render setStencilStoreAction:suspended ? MTLStoreActionStore : stencilStore];
        [render updateFence:device->order afterStages:MTLRenderStageFragment];
        [render endEncoding];
        render = nil;
    }

    void SuspendRender() {
        CloseRender(true);
        for (NSUInteger i = 0; i < colorStores.size(); ++i) passDescriptor.colorAttachments[i].loadAction = MTLLoadActionLoad;
        passDescriptor.depthAttachment.loadAction = MTLLoadActionLoad;
        passDescriptor.stencilAttachment.loadAction = MTLLoadActionLoad;
    }

    id<MTLBuffer> Transient(NSUInteger bytes) {
        id<MTLBuffer> buffer = [device->metal newBufferWithLength:std::max<NSUInteger>(bytes, 16) options:MTLResourceStorageModePrivate | MTLResourceHazardTrackingModeUntracked];
        if (buffer == nil) throw std::runtime_error("Metal backend: cannot allocate tessellation scratch memory");
        transient.push_back(buffer);
        return buffer;
    }

    void BindGraphicsSets(id<MTLComputeCommandEncoder> encoder) {
        for (std::uint32_t set = 0; set < MaxDescriptorSets; ++set) {
            if (!graphicsBindings.pushed[set].empty()) {
                if (graphicsBindings.pushedSizes[set] != nil) [encoder useResource:graphicsBindings.pushedSizes[set] usage:MTLResourceUsageRead];
                [encoder setBytes:graphicsBindings.pushed[set].data() length:graphicsBindings.pushed[set].size() * sizeof(std::uint64_t) atIndex:set];
            } else if (graphicsBindings.sets[set] != nil) {
                [encoder setBuffer:graphicsBindings.sets[set] offset:graphicsBindings.offsets[set] atIndex:set];
            }
        }
        if (pushBytes != 0) [encoder setBytes:push.data() length:(pushBytes + 15u) & ~15u atIndex:PushConstantBufferIndex];
    }

    id<MTLDepthStencilState> NoDepthStencil() {
        std::lock_guard lock(device->depthStencilMutex);
        if (device->noDepthStencil != nil) return device->noDepthStencil;
        id<MTLDepthStencilState> state = [device->metal newDepthStencilStateWithDescriptor:[MTLDepthStencilDescriptor new]];
        if (state == nil) throw std::runtime_error("Metal backend: cannot create the depth and stencil state of a pass with no depth or stencil attachment");
        device->noDepthStencil = state;
        return state;
    }

    id<MTLComputePipelineState> TessellationSetup() {
        std::lock_guard lock(device->libraryMutex);
        if (device->tessellationSetup != nil) return device->tessellationSetup;
        NSError* error = nil;
        id<MTLLibrary> library = [device->metal newLibraryWithSource:[NSString stringWithUTF8String:TessellationSetupSource] options:nil error:&error];
        id<MTLFunction> function = library != nil ? [library newFunctionWithName:@"setup"] : nil;
        id<MTLComputePipelineState> state = function != nil ? [device->metal newComputePipelineStateWithFunction:function error:&error] : nil;
        if (state == nil) throw std::runtime_error(std::string("Metal backend: the indirect tessellation setup kernel failed to build: ") + (error != nil ? error.localizedDescription.UTF8String : "unknown error"));
        device->tessellationSetup = state;
        return state;
    }

    id<MTLBuffer> FanPattern(NSUInteger triangles) {
        std::lock_guard lock(device->libraryMutex);
        if (device->fanTriangles >= triangles) return device->fanPattern;
        const NSUInteger capacity = std::max<NSUInteger>({triangles, device->fanTriangles * 2, 1024});
        id<MTLBuffer> pattern = [device->metal newBufferWithLength:capacity * 3 * sizeof(std::uint32_t) options:MTLResourceStorageModeShared];
        if (pattern == nil) throw std::runtime_error("Metal backend: cannot allocate the triangle fan index pattern");
        auto* indices = static_cast<std::uint32_t*>(pattern.contents);
        for (NSUInteger triangle = 0; triangle < capacity; ++triangle) {
            indices[triangle * 3] = static_cast<std::uint32_t>(triangle + 1);
            indices[triangle * 3 + 1] = static_cast<std::uint32_t>(triangle + 2);
            indices[triangle * 3 + 2] = 0;
        }
        device->fanPattern = pattern;
        device->fanTriangles = capacity;
        return pattern;
    }

    id<MTLComputePipelineState> FanKernel(std::size_t which) {
        std::lock_guard lock(device->libraryMutex);
        if (device->fanKernels[which] != nil) return device->fanKernels[which];
        static constexpr std::array<const char*, 3> names{"fan16", "fan32", "fanArguments"};
        NSError* error = nil;
        id<MTLLibrary> library = [device->metal newLibraryWithSource:[NSString stringWithUTF8String:FanSource] options:nil error:&error];
        id<MTLFunction> function = library != nil ? [library newFunctionWithName:[NSString stringWithUTF8String:names[which]]] : nil;
        id<MTLComputePipelineState> state = function != nil ? [device->metal newComputePipelineStateWithFunction:function error:&error] : nil;
        if (state == nil) throw std::runtime_error(std::string("Metal backend: a triangle fan kernel failed to build: ") + (error != nil ? error.localizedDescription.UTF8String : "unknown error"));
        device->fanKernels[which] = state;
        return state;
    }

    void DrawFan(std::uint32_t vertices, std::uint32_t instances, std::uint32_t firstVertex, std::uint32_t firstInstance) {
        FanDrawsByCount.fetch_add(1, std::memory_order_relaxed);
        if (vertices < 3) return;
        id<MTLBuffer> pattern = FanPattern(vertices - 2);
        if (!PrepareDraw()) return;
        [render drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:NSUInteger{vertices - 2} * 3 indexType:MTLIndexTypeUInt32 indexBuffer:pattern indexBufferOffset:0 instanceCount:instances baseVertex:firstVertex baseInstance:firstInstance];
    }

    void DrawFanIndexed(std::uint32_t indices, std::uint32_t instances, std::uint32_t firstIndex, std::int32_t vertexOffset, std::uint32_t firstInstance) {
        FanDrawsIndexed.fetch_add(1, std::memory_order_relaxed);
        if (render == nil) throw std::runtime_error("Metal backend: a draw outside a render pass");
        if (indices < 3) return;
        if (indexBuffer == nil) throw std::runtime_error("Metal backend: an indexed draw has no index buffer bound");
        const NSUInteger triangles = indices - 2;
        const NSUInteger size = indexType == MTLIndexTypeUInt16 ? 2 : 4;
        id<MTLComputePipelineState> kernel = FanKernel(indexType == MTLIndexTypeUInt16 ? 0 : 1);
        id<MTLBuffer> list = Transient(triangles * 3 * sizeof(std::uint32_t));
        SuspendRender();
        auto encoder = Compute();
        [encoder setComputePipelineState:kernel];
        [encoder setBuffer:indexBuffer offset:indexOffset + NSUInteger{firstIndex} * size atIndex:0];
        [encoder setBuffer:list offset:0 atIndex:1];
        [encoder dispatchThreads:MTLSizeMake(triangles, 1, 1) threadsPerThreadgroup:MTLSizeMake(kernel.threadExecutionWidth, 1, 1)];
        End();
        computeBindings.dirty = true;
        computePushDirty = true;
        OpenRender();
        if (!PrepareDraw()) return;
        [render drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:triangles * 3 indexType:MTLIndexTypeUInt32 indexBuffer:list indexBufferOffset:0 instanceCount:instances baseVertex:vertexOffset baseInstance:firstInstance];
    }

    void DrawFanIndirect(id<MTLBuffer> arguments, NSUInteger offset) {
        FanDrawsIndirect.fetch_add(1, std::memory_order_relaxed);
        if (render == nil) throw std::runtime_error("Metal backend: a draw outside a render pass");
        if ((offset & 3u) != 0) throw std::runtime_error("Metal backend: an indirect draw at an unaligned offset");
        id<MTLBuffer> pattern = FanPattern(IndirectFanTriangles);
        id<MTLComputePipelineState> kernel = FanKernel(2);
        id<MTLBuffer> list = Transient(sizeof(MTLDrawIndexedPrimitivesIndirectArguments));
        const std::uint32_t limit = IndirectFanTriangles;
        SuspendRender();
        auto encoder = Compute();
        [encoder setComputePipelineState:kernel];
        [encoder setBuffer:arguments offset:offset atIndex:0];
        [encoder setBytes:&limit length:sizeof(limit) atIndex:1];
        [encoder setBuffer:list offset:0 atIndex:2];
        [encoder dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        End();
        computeBindings.dirty = true;
        computePushDirty = true;
        OpenRender();
        if (!PrepareDraw()) return;
        [render drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexType:MTLIndexTypeUInt32 indexBuffer:pattern indexBufferOffset:0 indirectBuffer:list indirectBufferOffset:0];
    }

    id<MTLComputePipelineState> RectKernel() {
        std::lock_guard lock(device->libraryMutex);
        if (device->rectKernel != nil) return device->rectKernel;
        NSError* error = nil;
        id<MTLLibrary> library = [device->metal newLibraryWithSource:[NSString stringWithUTF8String:RectSource] options:nil error:&error];
        id<MTLFunction> function = library != nil ? [library newFunctionWithName:@"rectArguments"] : nil;
        id<MTLComputePipelineState> state = function != nil ? [device->metal newComputePipelineStateWithFunction:function error:&error] : nil;
        if (state == nil) throw std::runtime_error(std::string("Metal backend: the rect list kernel failed to build: ") + (error != nil ? error.localizedDescription.UTF8String : "unknown error"));
        device->rectKernel = state;
        return state;
    }

    void DrawRects(std::uint32_t vertices, std::uint32_t instances, std::uint32_t firstVertex, std::uint32_t firstInstance) {
        if (!PrepareDraw() || vertices < 3) return;
        const RectDraw rect;
        [render setVertexBytes:&rect length:sizeof(rect) atIndex:RectDrawBufferIndex];
        [render drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:firstVertex vertexCount:NSUInteger{vertices / 3u} * 6u instanceCount:instances baseInstance:firstInstance];
    }

    void DrawRectsIndexed(std::uint32_t indices, std::uint32_t instances, std::uint32_t firstIndex, std::int32_t vertexOffset, std::uint32_t firstInstance) {
        if (!PrepareDraw() || indices < 3) return;
        if (indexBuffer == nil) throw std::runtime_error("Metal backend: an indexed draw has no index buffer bound");
        RectDraw rect;
        rect.indices = indexBuffer.gpuAddress + indexOffset;
        rect.base = static_cast<std::uint32_t>(vertexOffset);
        rect.first = firstIndex;
        rect.bytes = indexType == MTLIndexTypeUInt16 ? 2u : 4u;
        rect.limit = static_cast<std::uint32_t>(std::min<NSUInteger>((indexBuffer.length - indexOffset) / rect.bytes, std::numeric_limits<std::uint32_t>::max()));
        [render useResource:indexBuffer usage:MTLResourceUsageRead stages:MTLRenderStageVertex];
        [render setVertexBytes:&rect length:sizeof(rect) atIndex:RectDrawBufferIndex];
        [render drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:NSUInteger{indices / 3u} * 6u instanceCount:instances baseInstance:firstInstance];
    }

    void DrawRectsIndirect(id<MTLBuffer> arguments, NSUInteger offset, std::uint32_t count, std::uint32_t stride) {
        if (render == nil) throw std::runtime_error("Metal backend: a draw outside a render pass");
        if ((offset & 3u) != 0 || (stride & 3u) != 0) throw std::runtime_error("Metal backend: an indirect draw at an unaligned offset");
        if (count == 0) return;
        id<MTLComputePipelineState> kernel = RectKernel();
        id<MTLBuffer> list = Transient(count * sizeof(MTLDrawPrimitivesIndirectArguments));
        SuspendRender();
        auto encoder = Compute();
        [encoder setComputePipelineState:kernel];
        [encoder setBuffer:arguments offset:offset atIndex:0];
        [encoder setBytes:&stride length:sizeof(stride) atIndex:1];
        [encoder setBuffer:list offset:0 atIndex:2];
        [encoder dispatchThreads:MTLSizeMake(count, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min<NSUInteger>(count, kernel.threadExecutionWidth), 1, 1)];
        End();
        computeBindings.dirty = true;
        computePushDirty = true;
        OpenRender();
        if (!PrepareDraw()) return;
        const RectDraw rect;
        [render setVertexBytes:&rect length:sizeof(rect) atIndex:RectDrawBufferIndex];
        for (std::uint32_t i = 0; i < count; ++i) [render drawPrimitives:MTLPrimitiveTypeTriangle indirectBuffer:list indirectBufferOffset:i * sizeof(MTLDrawPrimitivesIndirectArguments)];
    }

    void DrawTessellatedIndirect(id<MTLBuffer> arguments, NSUInteger offset) {
        if (render == nil) throw std::runtime_error("Metal backend: a draw outside a render pass");
        const auto& pipeline = *graphicsPipeline;
        if (pipeline.inputControlPoints == 0) throw std::runtime_error("Metal backend: a tessellation pipeline with no patch control points");
        if (pipeline.tessellationText) throw MetalUnsupported("Metal backend: indirect tessellated draws with the stages' Metal text are not implemented");
        if ((offset & 3u) != 0) throw std::runtime_error("Metal backend: an indirect draw at an unaligned offset");
        const NSUInteger patches = IndirectTessellationPatches(pipeline.inputControlPoints);
        const NSUInteger records = IndirectTessellationRecordPatches(pipeline.inputControlPoints, pipeline.outputControlPoints, static_cast<std::uint32_t>(pipeline.controlGroup));
        id<MTLBuffer> vertexOutput = Transient(pipeline.vertexStride * IndirectTessellationVertices);
        id<MTLBuffer> controlOutput = Transient(pipeline.controlStride * pipeline.outputControlPoints * records);
        id<MTLBuffer> patchOutput = Transient(pipeline.patchStride * records);
        id<MTLBuffer> factors = Transient(sizeof(MTLQuadTessellationFactorsHalf) * patches);
        id<MTLBuffer> setup = Transient(TessellationSetupBytes);
        const auto limits = IndirectTessellationLimits(pipeline.inputControlPoints, pipeline.outputControlPoints, static_cast<std::uint32_t>(pipeline.vertexKernels[0].threadExecutionWidth), static_cast<std::uint32_t>(pipeline.controlGroup));
        auto setupState = TessellationSetup();
        SuspendRender();
        auto encoder = Compute();
        [encoder setComputePipelineState:setupState];
        [encoder setBuffer:arguments offset:offset atIndex:0];
        [encoder setBytes:limits.data() length:sizeof(limits) atIndex:1];
        [encoder setBuffer:setup offset:0 atIndex:2];
        id<MTLBuffer> refusal = [device->metal newBufferWithLength:TessellationSetupRefusalWords * sizeof(std::uint32_t) options:MTLResourceStorageModeShared];
        if (refusal == nil) throw std::runtime_error("Metal backend: cannot allocate the refusal record of an indirect tessellated draw");
        [encoder setBuffer:refusal offset:0 atIndex:3];
        [encoder dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        End();
        [commands addCompletedHandler:^(id<MTLCommandBuffer>) {
            const auto* words = static_cast<const std::uint32_t*>(refusal.contents);
            if (words[0] == 0u) return;
            const auto refused = TessellatedDrawsRefused.fetch_add(1, std::memory_order_relaxed) + 1;
            if (refused <= 8 || refused % 1024 == 0) std::fprintf(stderr, "[metal] an indirect tessellated draw of %u vertices x %u instances exceeds the scratch limit of %u vertices and was not drawn (%llu so far)\n", words[1], words[2], IndirectTessellationVertices, static_cast<unsigned long long>(refused));
        }];
        encoder = Compute();
        [encoder setComputePipelineState:pipeline.vertexKernels[0]];
        BindGraphicsSets(encoder);
        for (std::uint32_t binding = 0; binding < TessellatedVertexBindings; ++binding) {
            if (vertexBuffers[binding].first != nil) [encoder setBuffer:vertexBuffers[binding].first offset:vertexBuffers[binding].second atIndex:VertexBufferBase + binding];
        }
        [encoder setBuffer:vertexOutput offset:0 atIndex:TessellationOutputBufferIndex];
        [encoder setStageInRegionWithIndirectBuffer:setup indirectBufferOffset:TessellationSetupStage];
        [encoder dispatchThreadgroupsWithIndirectBuffer:setup indirectBufferOffset:TessellationSetupVertexGroups threadsPerThreadgroup:MTLSizeMake(pipeline.vertexKernels[0].threadExecutionWidth, 1, 1)];
        End();
        encoder = Compute();
        [encoder setComputePipelineState:pipeline.controlKernel];
        BindGraphicsSets(encoder);
        [encoder setBuffer:vertexOutput offset:0 atIndex:TessellationInputBufferIndex];
        [encoder setBuffer:controlOutput offset:0 atIndex:TessellationOutputBufferIndex];
        [encoder setBuffer:patchOutput offset:0 atIndex:TessellationPatchOutputBufferIndex];
        [encoder setBuffer:factors offset:0 atIndex:TessellationFactorBufferIndex];
        [encoder setBuffer:setup offset:TessellationSetupParams atIndex:TessellationParamsBufferIndex];
        [encoder dispatchThreadgroupsWithIndirectBuffer:setup indirectBufferOffset:TessellationSetupControlGroups threadsPerThreadgroup:MTLSizeMake(pipeline.controlGroup, 1, 1)];
        End();
        computeBindings.dirty = true;
        computePushDirty = true;
        OpenRender();
        PrepareDraw();
        [render setVertexBuffer:controlOutput offset:0 atIndex:TessellationInputBufferIndex];
        [render setVertexBuffer:patchOutput offset:0 atIndex:TessellationPatchInputBufferIndex];
        vertexDirty |= ~((1u << TessellatedVertexBindings) - 1u);
        [render setVertexBuffer:factors offset:0 atIndex:TessellationFactorBufferIndex];
        [render setVertexBuffer:setup offset:TessellationSetupParams atIndex:TessellationParamsBufferIndex];
        [render setTessellationFactorBuffer:factors offset:0 instanceStride:0];
        [render drawPatches:pipeline.outputControlPoints patchIndexBuffer:nil patchIndexBufferOffset:0 indirectBuffer:setup indirectBufferOffset:TessellationSetupPatches];
    }

    struct TessellationOutputs {
        id<MTLBuffer> vertexOutput = nil;
        id<MTLBuffer> controlOutput = nil;
        id<MTLBuffer> patchOutput = nil;
        id<MTLBuffer> factors = nil;
        NSUInteger patches = 0;
        std::uint32_t instancePatches = 0;
    };

    struct HoistedTessellation {
        const void* record = nullptr;
        TessellationOutputs outputs;
    };

    std::deque<HoistedTessellation> hoisted;
    std::vector<MTLRenderPassDescriptor*> folded;

    struct Texel {
        const void* base = nullptr;
        NSUInteger level = 0;
        NSUInteger slice = 0;
        NSUInteger plane = 0;
        bool operator==(const Texel&) const = default;
    };

    static Texel AttachedTexel(MTLRenderPassAttachmentDescriptor* attachment) {
        id<MTLTexture> texture = attachment.texture;
        Texel texel{nullptr, attachment.level, attachment.slice, attachment.depthPlane};
        while (texture.parentTexture != nil) {
            texel.level += texture.parentRelativeLevel;
            texel.slice += texture.parentRelativeSlice;
            texture = texture.parentTexture;
        }
        texel.base = (__bridge const void*)texture;
        return texel;
    }

    static const void* BaseOf(id<MTLTexture> texture) {
        while (texture.parentTexture != nil) texture = texture.parentTexture;
        return (__bridge const void*)texture;
    }

    static bool SharesTexture(MTLRenderPassDescriptor* a, MTLRenderPassDescriptor* b) {
        std::vector<const void*> bases;
        const auto note = [&](MTLRenderPassAttachmentDescriptor* attachment) { if (attachment.texture != nil) bases.push_back(BaseOf(attachment.texture)); };
        for (NSUInteger index = 0; index < 8; ++index) note(a.colorAttachments[index]);
        note(a.depthAttachment);
        note(a.stencilAttachment);
        const auto shared = [&](MTLRenderPassAttachmentDescriptor* attachment) { return attachment.texture != nil && std::ranges::find(bases, BaseOf(attachment.texture)) != bases.end(); };
        for (NSUInteger index = 0; index < 8; ++index) {
            if (shared(b.colorAttachments[index])) return true;
        }
        return shared(b.depthAttachment) || shared(b.stencilAttachment);
    }

    template <typename Visit>
    static bool EachClearTarget(MTLRenderPassDescriptor* pass, MTLRenderPassDescriptor* clear, Visit visit) {
        const auto same = [](MTLRenderPassAttachmentDescriptor* a, MTLRenderPassAttachmentDescriptor* b) { return a.texture != nil && b.texture != nil && a.texture.pixelFormat == b.texture.pixelFormat && AttachedTexel(a) == AttachedTexel(b); };
        for (NSUInteger index = 0; index < 8; ++index) {
            MTLRenderPassColorAttachmentDescriptor* cleared = clear.colorAttachments[index];
            if (cleared.texture == nil || cleared.loadAction != MTLLoadActionClear) continue;
            bool found = false;
            for (NSUInteger target = 0; target < 8 && !found; ++target) {
                MTLRenderPassColorAttachmentDescriptor* into = pass.colorAttachments[target];
                if (into.texture == nil || !same(into, cleared)) continue;
                if (!visit(into, cleared)) return false;
                found = true;
            }
            if (!found) return false;
        }
        if (clear.depthAttachment.texture != nil && clear.depthAttachment.loadAction == MTLLoadActionClear) {
            if (!same(pass.depthAttachment, clear.depthAttachment) || !visit(pass.depthAttachment, clear.depthAttachment)) return false;
        }
        if (clear.stencilAttachment.texture != nil && clear.stencilAttachment.loadAction == MTLLoadActionClear) {
            if (!same(pass.stencilAttachment, clear.stencilAttachment) || !visit(pass.stencilAttachment, clear.stencilAttachment)) return false;
        }
        return true;
    }

    static bool Foldable(MTLRenderPassDescriptor* pass, MTLRenderPassDescriptor* clear) {
        if (pass.renderTargetWidth != clear.renderTargetWidth || pass.renderTargetHeight != clear.renderTargetHeight || pass.renderTargetArrayLength > 1) return false;
        return EachClearTarget(pass, clear, [](MTLRenderPassAttachmentDescriptor* into, MTLRenderPassAttachmentDescriptor*) { return into.loadAction == MTLLoadActionLoad; });
    }

    static void FoldInto(MTLRenderPassDescriptor* pass, MTLRenderPassDescriptor* clear) {
        if (!Foldable(pass, clear)) throw std::runtime_error("Metal backend: a folded clear no longer matches the pass it was folded into");
        EachClearTarget(pass, clear, [](MTLRenderPassAttachmentDescriptor* into, MTLRenderPassAttachmentDescriptor* cleared) {
            into.loadAction = MTLLoadActionClear;
            if ([cleared isKindOfClass:[MTLRenderPassColorAttachmentDescriptor class]]) static_cast<MTLRenderPassColorAttachmentDescriptor*>(into).clearColor = static_cast<MTLRenderPassColorAttachmentDescriptor*>(cleared).clearColor;
            if ([cleared isKindOfClass:[MTLRenderPassDepthAttachmentDescriptor class]]) static_cast<MTLRenderPassDepthAttachmentDescriptor*>(into).clearDepth = static_cast<MTLRenderPassDepthAttachmentDescriptor*>(cleared).clearDepth;
            if ([cleared isKindOfClass:[MTLRenderPassStencilAttachmentDescriptor class]]) static_cast<MTLRenderPassStencilAttachmentDescriptor*>(into).clearStencil = static_cast<MTLRenderPassStencilAttachmentDescriptor*>(cleared).clearStencil;
            return true;
        });
    }

    struct DrawState {
        Pipeline* computePipeline = nullptr;
        Pipeline* graphicsPipeline = nullptr;
        Bindings computeBindings;
        Bindings graphicsBindings;
        std::array<std::byte, 4096> push{};
        std::uint32_t pushBytes = 0;
        bool computePushDirty = true;
        bool graphicsPushDirty = true;
        bool graphicsDirty = true;
        bool stateDirty = true;
        std::array<std::pair<id<MTLBuffer>, NSUInteger>, MaxVertexBindings> vertexBuffers{};
        std::uint32_t vertexDirty = 0;
        id<MTLBuffer> indexBuffer = nil;
        NSUInteger indexOffset = 0;
        MTLIndexType indexType = MTLIndexTypeUInt16;
        VkViewport viewport{};
        VkRect2D scissor{};
        std::array<std::uint32_t, 6> stencil{};
        std::array<float, 5> bias{};
        std::array<float, 4> blendConstants{};
    };

    DrawState SaveDrawState() const {
        return {computePipeline, graphicsPipeline, computeBindings, graphicsBindings, push, pushBytes, computePushDirty, graphicsPushDirty, graphicsDirty, stateDirty, vertexBuffers, vertexDirty, indexBuffer, indexOffset, indexType, viewport, scissor, {stencilFront, stencilBack, compareFront, compareBack, writeFront, writeBack}, {biasConstant, biasSlope, biasClamp, boundsMin, boundsMax}, blendConstants};
    }

    void RestoreDrawState(DrawState&& state) {
        computePipeline = state.computePipeline;
        graphicsPipeline = state.graphicsPipeline;
        computeBindings = std::move(state.computeBindings);
        graphicsBindings = std::move(state.graphicsBindings);
        push = state.push;
        pushBytes = state.pushBytes;
        computePushDirty = state.computePushDirty;
        graphicsPushDirty = state.graphicsPushDirty;
        graphicsDirty = state.graphicsDirty;
        stateDirty = state.stateDirty;
        vertexBuffers = state.vertexBuffers;
        vertexDirty = state.vertexDirty;
        indexBuffer = state.indexBuffer;
        indexOffset = state.indexOffset;
        indexType = state.indexType;
        viewport = state.viewport;
        scissor = state.scissor;
        stencilFront = state.stencil[0];
        stencilBack = state.stencil[1];
        compareFront = state.stencil[2];
        compareBack = state.stencil[3];
        writeFront = state.stencil[4];
        writeBack = state.stencil[5];
        biasConstant = state.bias[0];
        biasSlope = state.bias[1];
        biasClamp = state.bias[2];
        boundsMin = state.bias[3];
        boundsMax = state.bias[4];
        blendConstants = state.blendConstants;
    }

    static bool TessellationHoistable(const Pipeline& pipeline, std::int64_t first, bool firstDraw) {
        return first >= 0 && pipeline.inputControlPoints != 0 && (firstDraw || !pipeline.tessellationStores);
    }

    TessellationOutputs RunTessellationKernels(std::uint32_t count, std::uint32_t instances, std::int64_t first, std::uint32_t firstInstance, bool indexed, std::uint32_t firstIndex) {
        const auto& pipeline = *graphicsPipeline;
        const auto sizes = DirectTessellation(count, instances, pipeline.inputControlPoints, pipeline.outputControlPoints);
        const NSUInteger patches = sizes.patches;
        const NSUInteger points = sizes.points;
        id<MTLBuffer> vertexOutput = Transient(pipeline.vertexStride * points);
        id<MTLBuffer> controlOutput = Transient(pipeline.controlStride * pipeline.outputControlPoints * patches);
        id<MTLBuffer> patchOutput = Transient(pipeline.patchStride * patches);
        id<MTLBuffer> factors = Transient(sizeof(MTLQuadTessellationFactorsHalf) * patches);
        if (sizes.patches == 0) return {};
        const NSUInteger instancePatches = sizes.instancePatches;
        const std::array<std::uint32_t, 4> instanceParams{pipeline.inputControlPoints, static_cast<std::uint32_t>(instancePatches), static_cast<std::uint32_t>(instancePatches), 0};
        auto encoder = Compute();
        const std::size_t variant = !indexed ? 0 : indexType == MTLIndexTypeUInt16 ? 1 : 2;
        [encoder setComputePipelineState:pipeline.vertexKernels[variant]];
        BindGraphicsSets(encoder);
        for (std::uint32_t binding = 0; binding < TessellatedVertexBindings; ++binding) {
            if (vertexBuffers[binding].first != nil) [encoder setBuffer:vertexBuffers[binding].first offset:vertexBuffers[binding].second atIndex:VertexBufferBase + binding];
        }
        if (indexed) {
            const NSUInteger size = indexType == MTLIndexTypeUInt16 ? 2 : 4;
            [encoder setBuffer:indexBuffer offset:indexOffset + NSUInteger{firstIndex} * size atIndex:TessellationIndexBufferIndex];
        }
        [encoder setBuffer:vertexOutput offset:0 atIndex:TessellationOutputBufferIndex];
        [encoder setStageInRegion:MTLRegionMake2D(static_cast<NSUInteger>(first), firstInstance, count, instances)];
        [encoder dispatchThreads:MTLSizeMake(count, instances, 1) threadsPerThreadgroup:MTLSizeMake(pipeline.vertexKernels[variant].threadExecutionWidth, 1, 1)];
        End();
        encoder = Compute();
        [encoder setComputePipelineState:pipeline.controlKernel];
        BindGraphicsSets(encoder);
        [encoder setBytes:instanceParams.data() length:sizeof(instanceParams) atIndex:TessellationParamsBufferIndex];
        for (NSUInteger instance = 0; instance < instances; ++instance) {
            const NSUInteger firstPatch = instance * instancePatches;
            [encoder setBuffer:vertexOutput offset:pipeline.vertexStride * count * instance atIndex:TessellationInputBufferIndex];
            [encoder setBuffer:controlOutput offset:pipeline.controlStride * pipeline.outputControlPoints * firstPatch atIndex:TessellationOutputBufferIndex];
            [encoder setBuffer:patchOutput offset:pipeline.patchStride * firstPatch atIndex:TessellationPatchOutputBufferIndex];
            [encoder setBuffer:factors offset:pipeline.factorBytes * firstPatch atIndex:TessellationFactorBufferIndex];
            [encoder dispatchThreads:MTLSizeMake(sizes.controlThreads, 1, 1) threadsPerThreadgroup:MTLSizeMake(pipeline.controlGroup, 1, 1)];
        }
        End();
        computeBindings.dirty = true;
        computePushDirty = true;
        return {vertexOutput, controlOutput, patchOutput, factors, patches, static_cast<std::uint32_t>(instancePatches)};
    }

    void DrawTessellated(std::uint32_t count, std::uint32_t instances, std::int64_t first, std::uint32_t firstInstance, bool indexed, std::uint32_t firstIndex, const void* record = nullptr) {
        if (render == nil) throw std::runtime_error("Metal backend: a draw outside a render pass");
        const auto& pipeline = *graphicsPipeline;
        if (first < 0) throw MetalUnsupported("Metal backend: tessellated draws with a negative vertex offset are not implemented");
        if (pipeline.inputControlPoints == 0) throw std::runtime_error("Metal backend: a tessellation pipeline with no patch control points");
        TessellationOutputs outputs;
        if (record != nullptr && !hoisted.empty() && hoisted.front().record == record) {
            outputs = hoisted.front().outputs;
            hoisted.pop_front();
        } else {
            SuspendRender();
            outputs = RunTessellationKernels(count, instances, first, firstInstance, indexed, firstIndex);
            OpenRender();
        }
        id<MTLBuffer> vertexOutput = outputs.vertexOutput;
        id<MTLBuffer> controlOutput = outputs.controlOutput;
        id<MTLBuffer> patchOutput = outputs.patchOutput;
        id<MTLBuffer> factors = outputs.factors;
        const NSUInteger patches = outputs.patches;
        if (patches == 0) return;
        const std::array<std::uint32_t, 4> params{pipeline.inputControlPoints, static_cast<std::uint32_t>(patches), outputs.instancePatches, 0};
        PrepareDraw();
        [render setVertexBuffer:controlOutput offset:0 atIndex:TessellationInputBufferIndex];
        [render setVertexBuffer:patchOutput offset:0 atIndex:TessellationPatchInputBufferIndex];
        vertexDirty |= ~((1u << TessellatedVertexBindings) - 1u);
        [render setVertexBuffer:factors offset:0 atIndex:TessellationFactorBufferIndex];
        [render setVertexBytes:params.data() length:sizeof(params) atIndex:TessellationParamsBufferIndex];
        [render setTessellationFactorBuffer:factors offset:0 instanceStride:0];
        [render drawPatches:pipeline.outputControlPoints patchStart:0 patchCount:patches patchIndexBuffer:nil patchIndexBufferOffset:0 instanceCount:1 baseInstance:0];
    }

    id<MTLComputeCommandEncoder> Compute() {
        NoteWrites();
        if (compute != nil) return compute;
        if (render != nil) throw std::runtime_error("Metal backend: a dispatch inside a render pass");
        End();
        compute = [commands computeCommandEncoderWithDispatchType:MTLDispatchTypeSerial];
        compute.label = @"compute";
        [compute waitForFence:device->order];
        computeBindings.dirty = true;
        computePushDirty = true;
        dispatchBased = false;
        return compute;
    }

    id<MTLBlitCommandEncoder> Blit() {
        NoteWrites();
        if (blit != nil) return blit;
        if (render != nil) throw std::runtime_error("Metal backend: a transfer inside a render pass");
        End();
        blit = [commands blitCommandEncoder];
        blit.label = @"transfer";
        [blit waitForFence:device->order];
        return blit;
    }

    void PrepareDispatch() {
        auto encoder = Compute();
        if (computePipeline == nullptr) throw std::runtime_error("Metal backend: a dispatch has no compute pipeline bound");
        if (computeBindings.dirty) {
            [encoder setComputePipelineState:computePipeline->compute];
            for (std::uint32_t set = 0; set < MaxDescriptorSets; ++set) {
                if (!computeBindings.pushed[set].empty()) {
                    if (computeBindings.pushedSizes[set] != nil) [encoder useResource:computeBindings.pushedSizes[set] usage:MTLResourceUsageRead];
                    [encoder setBytes:computeBindings.pushed[set].data() length:computeBindings.pushed[set].size() * sizeof(std::uint64_t) atIndex:set];
                } else if (computeBindings.sets[set] != nil) {
                    [encoder setBuffer:computeBindings.sets[set] offset:computeBindings.offsets[set] atIndex:set];
                }
            }
            computeBindings.dirty = false;
        }
        if (computePushDirty && pushBytes != 0) [encoder setBytes:push.data() length:(pushBytes + 15u) & ~15u atIndex:PushConstantBufferIndex];
        computePushDirty = false;
    }

    void DispatchBase(std::uint32_t x, std::uint32_t y, std::uint32_t z, std::uint32_t width, std::uint32_t height, std::uint32_t depth) {
        if (x == 0 && y == 0 && z == 0 && !dispatchBased) return;
        [compute setStageInRegion:MTLRegionMake3D(x, y, z, width, height, depth)];
        dispatchBased = x != 0 || y != 0 || z != 0;
    }

    id<MTLDepthStencilState> DepthStencil(const Pipeline& pipeline);
    id<MTLDepthStencilState> SharedDepthStencil(const DepthStencilKey& key);
    DepthStencilKey depthKey;
    id<MTLDepthStencilState> depthState = nil;

    bool PrepareDraw() {
        if (render == nil) throw std::runtime_error("Metal backend: a draw outside a render pass");
        if (graphicsPipeline == nullptr) throw std::runtime_error("Metal backend: a draw has no graphics pipeline bound");
        const auto& pipeline = *graphicsPipeline;
        if (graphicsDirty) {
            [render setRenderPipelineState:pipeline.render];
            [render setCullMode:pipeline.cull];
            [render setFrontFacingWinding:pipeline.winding];
            [render setTriangleFillMode:pipeline.fill];
            [render setDepthClipMode:pipeline.clip];
            if ((pipeline.dynamic & DynamicViewport) == 0 && !pipeline.viewports.empty()) viewport = pipeline.viewports[0];
            if ((pipeline.dynamic & DynamicScissor) == 0 && !pipeline.scissors.empty()) scissor = pipeline.scissors[0];
            if ((pipeline.dynamic & DynamicDepthBias) == 0) {
                biasConstant = pipeline.biasConstant;
                biasSlope = pipeline.biasSlope;
                biasClamp = pipeline.biasClamp;
            }
            if ((pipeline.dynamic & DynamicBlendConstants) == 0) blendConstants = pipeline.blendConstants;
            if ((pipeline.dynamic & DynamicDepthBounds) == 0 && pipeline.hasDepthStencil) {
                boundsMin = pipeline.depthStencil.minDepthBounds;
                boundsMax = pipeline.depthStencil.maxDepthBounds;
            }
            if (pipeline.hasDepthStencil) {
                if ((pipeline.dynamic & DynamicStencilReference) == 0) {
                    stencilFront = pipeline.depthStencil.front.reference;
                    stencilBack = pipeline.depthStencil.back.reference;
                }
                if ((pipeline.dynamic & DynamicStencilCompareMask) == 0) {
                    compareFront = pipeline.depthStencil.front.compareMask;
                    compareBack = pipeline.depthStencil.back.compareMask;
                }
                if ((pipeline.dynamic & DynamicStencilWriteMask) == 0) {
                    writeFront = pipeline.depthStencil.front.writeMask;
                    writeBack = pipeline.depthStencil.back.writeMask;
                }
            }
            graphicsDirty = false;
            stateDirty = true;
        }
        if (stateDirty) {
            [render setViewport:MTLViewport{viewport.x, viewport.y, viewport.width, viewport.height, viewport.minDepth, viewport.maxDepth}];
            const auto x0 = std::clamp<std::int64_t>(scissor.offset.x, 0, targetWidth);
            const auto y0 = std::clamp<std::int64_t>(scissor.offset.y, 0, targetHeight);
            const auto x1 = std::clamp<std::int64_t>(static_cast<std::int64_t>(scissor.offset.x) + scissor.extent.width, 0, targetWidth);
            const auto y1 = std::clamp<std::int64_t>(static_cast<std::int64_t>(scissor.offset.y) + scissor.extent.height, 0, targetHeight);
            [render setScissorRect:MTLScissorRect{static_cast<NSUInteger>(x0), static_cast<NSUInteger>(y0), static_cast<NSUInteger>(std::max<std::int64_t>(x1 - x0, 0)), static_cast<NSUInteger>(std::max<std::int64_t>(y1 - y0, 0))}];
            if (pipeline.depthBias) {
                [render setDepthBias:biasConstant slopeScale:biasSlope clamp:biasClamp];
            } else {
                [render setDepthBias:0 slopeScale:0 clamp:0];
            }
            [render setBlendColorRed:blendConstants[0] green:blendConstants[1] blue:blendConstants[2] alpha:blendConstants[3]];
            if (pipeline.hasDepthStencil) {
                [render setDepthStencilState:DepthStencil(pipeline)];
                [render setStencilFrontReferenceValue:stencilFront backReferenceValue:stencilBack];
            } else {
                [render setDepthStencilState:NoDepthStencil()];
            }
            if (@available(macOS 26.0, *)) {
                const bool bounded = pipeline.hasDepthStencil && pipeline.depthStencil.depthBoundsTestEnable;
                const float low = bounded ? std::clamp(boundsMin, 0.0f, 1.0f) : 0.0f;
                const float high = bounded ? std::clamp(boundsMax, low, 1.0f) : 1.0f;
                [render setDepthTestMinBound:low maxBound:high];
            } else if (pipeline.hasDepthStencil && pipeline.depthStencil.depthBoundsTestEnable) {
                throw MetalUnsupported("Metal backend: the depth bounds test needs macOS 26");
            }
            stateDirty = false;
        }
        if (graphicsBindings.dirty) {
            for (std::uint32_t set = 0; set < MaxDescriptorSets; ++set) {
                if (!graphicsBindings.pushed[set].empty()) {
                    const auto bytes = graphicsBindings.pushed[set].size() * sizeof(std::uint64_t);
                    if (graphicsBindings.pushedSizes[set] != nil) [render useResource:graphicsBindings.pushedSizes[set] usage:MTLResourceUsageRead stages:MTLRenderStageVertex | MTLRenderStageFragment];
                    [render setVertexBytes:graphicsBindings.pushed[set].data() length:bytes atIndex:set];
                    [render setFragmentBytes:graphicsBindings.pushed[set].data() length:bytes atIndex:set];
                } else if (graphicsBindings.sets[set] != nil) {
                    [render setVertexBuffer:graphicsBindings.sets[set] offset:graphicsBindings.offsets[set] atIndex:set];
                    [render setFragmentBuffer:graphicsBindings.sets[set] offset:graphicsBindings.offsets[set] atIndex:set];
                }
            }
            graphicsBindings.dirty = false;
        }
        if (graphicsPushDirty && pushBytes != 0) {
            const auto bytes = (pushBytes + 15u) & ~15u;
            [render setVertexBytes:push.data() length:bytes atIndex:PushConstantBufferIndex];
            [render setFragmentBytes:push.data() length:bytes atIndex:PushConstantBufferIndex];
        }
        graphicsPushDirty = false;
        const std::uint32_t bindings = pipeline.tessellation ? TessellatedVertexBindings : MaxVertexBindings;
        for (std::uint32_t binding = 0; binding < bindings; ++binding) {
            if ((vertexDirty & (1u << binding)) == 0 || vertexBuffers[binding].first == nil) continue;
            [render setVertexBuffer:vertexBuffers[binding].first offset:vertexBuffers[binding].second atIndex:VertexBufferBase + binding];
        }
        vertexDirty &= ~((1u << bindings) - 1u);
        return true;
    }
};

MTLStencilOperation StencilOperationOf(VkStencilOp op) {
    switch (op) {
    case VK_STENCIL_OP_ZERO: return MTLStencilOperationZero;
    case VK_STENCIL_OP_REPLACE: return MTLStencilOperationReplace;
    case VK_STENCIL_OP_INCREMENT_AND_CLAMP: return MTLStencilOperationIncrementClamp;
    case VK_STENCIL_OP_DECREMENT_AND_CLAMP: return MTLStencilOperationDecrementClamp;
    case VK_STENCIL_OP_INVERT: return MTLStencilOperationInvert;
    case VK_STENCIL_OP_INCREMENT_AND_WRAP: return MTLStencilOperationIncrementWrap;
    case VK_STENCIL_OP_DECREMENT_AND_WRAP: return MTLStencilOperationDecrementWrap;
    default: return MTLStencilOperationKeep;
    }
}

MTLCompareFunction CompareFunctionOf(VkCompareOp op) {
    switch (op) {
    case VK_COMPARE_OP_NEVER: return MTLCompareFunctionNever;
    case VK_COMPARE_OP_LESS: return MTLCompareFunctionLess;
    case VK_COMPARE_OP_EQUAL: return MTLCompareFunctionEqual;
    case VK_COMPARE_OP_LESS_OR_EQUAL: return MTLCompareFunctionLessEqual;
    case VK_COMPARE_OP_GREATER: return MTLCompareFunctionGreater;
    case VK_COMPARE_OP_NOT_EQUAL: return MTLCompareFunctionNotEqual;
    case VK_COMPARE_OP_GREATER_OR_EQUAL: return MTLCompareFunctionGreaterEqual;
    default: return MTLCompareFunctionAlways;
    }
}

MTLStencilDescriptor* StencilOf(const VkStencilOpState& face, std::uint32_t compare, std::uint32_t write) {
    MTLStencilDescriptor* stencil = [MTLStencilDescriptor new];
    stencil.stencilCompareFunction = CompareFunctionOf(face.compareOp);
    stencil.stencilFailureOperation = StencilOperationOf(face.failOp);
    stencil.depthFailureOperation = StencilOperationOf(face.depthFailOp);
    stencil.depthStencilPassOperation = StencilOperationOf(face.passOp);
    stencil.readMask = compare;
    stencil.writeMask = write;
    return stencil;
}

id<MTLDepthStencilState> Encoding::DepthStencil(const Pipeline& pipeline) {
    DepthStencilKey key;
    key.state = pipeline.depthStencil;
    key.state.front.compareMask = compareFront;
    key.state.back.compareMask = compareBack;
    key.state.front.writeMask = writeFront;
    key.state.back.writeMask = writeBack;
    key.state.front.reference = 0;
    key.state.back.reference = 0;
    key.state.minDepthBounds = 0.0f;
    key.state.maxDepthBounds = 0.0f;
    if (passDescriptor != nil && passDescriptor.stencilAttachment.texture == nil) {
        key.state.stencilTestEnable = VK_FALSE;
        key.state.front = {};
        key.state.back = {};
    }
    if (depthState != nil && key == depthKey) return depthState;
    depthState = SharedDepthStencil(key);
    depthKey = key;
    return depthState;
}

id<MTLDepthStencilState> Encoding::SharedDepthStencil(const DepthStencilKey& key) {
    const std::string bytes(reinterpret_cast<const char*>(&key.state), sizeof(key.state));
    std::lock_guard lock(device->depthStencilMutex);
    if (const auto found = device->depthStencilStates.find(bytes); found != device->depthStencilStates.end()) return found->second;
    MTLDepthStencilDescriptor* descriptor = [MTLDepthStencilDescriptor new];
    const auto& state = key.state;
    descriptor.depthCompareFunction = state.depthTestEnable ? CompareFunctionOf(state.depthCompareOp) : MTLCompareFunctionAlways;
    descriptor.depthWriteEnabled = state.depthTestEnable && state.depthWriteEnable ? YES : NO;
    if (state.stencilTestEnable) {
        descriptor.frontFaceStencil = StencilOf(state.front, compareFront, writeFront);
        descriptor.backFaceStencil = StencilOf(state.back, compareBack, writeBack);
    }
    id<MTLDepthStencilState> created = [device->metal newDepthStencilStateWithDescriptor:descriptor];
    device->depthStencilStates.emplace(bytes, created);
    return created;
}

struct PipelineRecord {
    Pipeline* pipeline = nullptr;
    VkPipelineBindPoint point = VK_PIPELINE_BIND_POINT_GRAPHICS;
};

constexpr std::uint32_t InlineSets = 2;

struct SetsRecord {
    VkPipelineBindPoint point = VK_PIPELINE_BIND_POINT_GRAPHICS;
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::array<std::pair<id<MTLBuffer>, NSUInteger>, InlineSets> bound{};
};

constexpr std::uint32_t InlineVertexBuffers = 4;

struct VertexBuffersRecord {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::array<std::pair<id<MTLBuffer>, NSUInteger>, InlineVertexBuffers> bound{};
};

struct IndexBufferRecord {
    id<MTLBuffer> buffer = nil;
    NSUInteger offset = 0;
    MTLIndexType type = MTLIndexTypeUInt16;
};

constexpr std::uint32_t InlinePush = 64;

struct PushRecord {
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
    std::array<std::byte, InlinePush> bytes;
};

struct LargePushRecord {
    std::uint32_t offset = 0;
    std::vector<std::byte> bytes;
};

struct DrawRecord {
    std::uint32_t vertices = 0;
    std::uint32_t instances = 0;
    std::uint32_t firstVertex = 0;
    std::uint32_t firstInstance = 0;
};

struct DrawIndexedRecord {
    std::uint32_t indices = 0;
    std::uint32_t instances = 0;
    std::uint32_t firstIndex = 0;
    std::int32_t vertexOffset = 0;
    std::uint32_t firstInstance = 0;
};

struct PassBeginRecord {
    MTLRenderPassDescriptor* descriptor = nil;
    PassInfo info;
};

struct PassEndRecord {};

struct BarrierRecord {};

struct ClearRecord {
    std::vector<MTLRenderPassDescriptor*> passes;
};

struct QueryResetRecord {
    QueryPool* pool = nullptr;
    std::uint32_t first = 0;
    std::uint32_t count = 0;
};

struct QueryBeginRecord {
    std::uint32_t query = 0;
    MTLVisibilityResultMode mode = MTLVisibilityResultModeDisabled;
};

struct QueryEndRecord {
    QueryPool* pool = nullptr;
    std::uint32_t query = 0;
};

struct StencilRecord {
    enum Kind : std::uint8_t { Compare, Write, Reference };
    Kind kind = Compare;
    VkStencilFaceFlags faces = 0;
    std::uint32_t value = 0;
};

struct BlendConstantsRecord {
    std::array<float, 4> values{};
};

struct DepthBoundsRecord {
    float minimum = 0.0f;
    float maximum = 1.0f;
};

struct DepthBiasRecord {
    float constant = 0.0f;
    float clamp = 0.0f;
    float slope = 0.0f;
};

struct ViewportRecord {
    VkViewport viewport{};
};

struct ScissorRecord {
    VkRect2D scissor{};
};

using Command = std::variant<std::function<void(Encoding&)>, PipelineRecord, SetsRecord, VertexBuffersRecord, IndexBufferRecord, PushRecord, LargePushRecord, DrawRecord, DrawIndexedRecord, PassBeginRecord, PassEndRecord, BarrierRecord, ClearRecord, QueryResetRecord, QueryBeginRecord, QueryEndRecord, StencilRecord, BlendConstantsRecord, DepthBoundsRecord, DepthBiasRecord, ViewportRecord, ScissorRecord>;

struct CommandBuffer {
    Device* device = nullptr;
    CommandPool* pool = nullptr;
    std::shared_ptr<std::vector<Command>> commands = std::make_shared<std::vector<Command>>();
    std::vector<QueryPool*> pools;
    std::vector<id<MTLBuffer>> uploads;
    std::vector<id<MTLBuffer>> chunks;
    std::size_t chunk = 0;
    NSUInteger chunkUsed = 0;
    MTLRenderPassDescriptor* openPass = nil;
    bool openPassBare = false;
    std::uint32_t barePassSamples = 0;
    bool continuesPass = false;
    bool continuesBarePass = false;
    const Pipeline* graphicsPipeline = nullptr;
    QueryPool* activeQuery = nullptr;
};

Bindings& BindingsOf(Encoding& encoding, VkPipelineBindPoint point) {
    return point == VK_PIPELINE_BIND_POINT_COMPUTE ? encoding.computeBindings : encoding.graphicsBindings;
}

void Apply(Encoding& encoding, const std::function<void(Encoding&)>& command) {
    command(encoding);
}

void Apply(Encoding& encoding, const PipelineRecord& record) {
    if (record.point == VK_PIPELINE_BIND_POINT_COMPUTE) {
        encoding.computePipeline = record.pipeline;
        encoding.computeBindings.dirty = true;
    } else {
        encoding.graphicsPipeline = record.pipeline;
        encoding.graphicsDirty = true;
    }
}

void Apply(Encoding& encoding, const SetsRecord& record) {
    auto& bindings = BindingsOf(encoding, record.point);
    for (std::uint32_t i = 0; i < record.count; ++i) {
        bindings.sets[record.first + i] = record.bound[i].first;
        bindings.offsets[record.first + i] = record.bound[i].second;
        bindings.pushed[record.first + i].clear();
        bindings.pushedSizes[record.first + i] = nil;
    }
    bindings.dirty = true;
}

void Apply(Encoding& encoding, const VertexBuffersRecord& record) {
    for (std::uint32_t i = 0; i < record.count; ++i) {
        encoding.vertexBuffers[record.first + i] = record.bound[i];
        encoding.vertexDirty |= 1u << (record.first + i);
    }
}

void Apply(Encoding& encoding, const IndexBufferRecord& record) {
    encoding.indexBuffer = record.buffer;
    encoding.indexOffset = record.offset;
    encoding.indexType = record.type;
}

void Apply(Encoding& encoding, const PushRecord& record) {
    std::memcpy(encoding.push.data() + record.offset, record.bytes.data(), record.size);
    encoding.pushBytes = std::max<std::uint32_t>(encoding.pushBytes, record.offset + record.size);
    encoding.computePushDirty = true;
    encoding.graphicsPushDirty = true;
}

void Apply(Encoding& encoding, const LargePushRecord& record) {
    std::memcpy(encoding.push.data() + record.offset, record.bytes.data(), record.bytes.size());
    encoding.pushBytes = std::max<std::uint32_t>(encoding.pushBytes, record.offset + static_cast<std::uint32_t>(record.bytes.size()));
    encoding.computePushDirty = true;
    encoding.graphicsPushDirty = true;
}

void Apply(Encoding& encoding, const DrawRecord& record) {
    if (encoding.graphicsPipeline != nullptr && encoding.graphicsPipeline->tessellation) return encoding.DrawTessellated(record.vertices, record.instances, record.firstVertex, record.firstInstance, false, 0, &record);
    if (encoding.graphicsPipeline != nullptr && encoding.graphicsPipeline->rectList) return encoding.DrawRects(record.vertices, record.instances, record.firstVertex, record.firstInstance);
    if (encoding.graphicsPipeline != nullptr && encoding.graphicsPipeline->fan) return encoding.DrawFan(record.vertices, record.instances, record.firstVertex, record.firstInstance);
    if (!encoding.PrepareDraw()) return;
    [encoding.render drawPrimitives:encoding.graphicsPipeline->primitive vertexStart:record.firstVertex vertexCount:record.vertices instanceCount:record.instances baseInstance:record.firstInstance];
}

void Apply(Encoding& encoding, const DrawIndexedRecord& record) {
    if (encoding.graphicsPipeline != nullptr && encoding.graphicsPipeline->tessellation) return encoding.DrawTessellated(record.indices, record.instances, record.vertexOffset, record.firstInstance, true, record.firstIndex, &record);
    if (encoding.graphicsPipeline != nullptr && encoding.graphicsPipeline->rectList) return encoding.DrawRectsIndexed(record.indices, record.instances, record.firstIndex, record.vertexOffset, record.firstInstance);
    if (encoding.graphicsPipeline != nullptr && encoding.graphicsPipeline->fan) return encoding.DrawFanIndexed(record.indices, record.instances, record.firstIndex, record.vertexOffset, record.firstInstance);
    if (!encoding.PrepareDraw()) return;
    const NSUInteger size = encoding.indexType == MTLIndexTypeUInt16 ? 2 : 4;
    [encoding.render drawIndexedPrimitives:encoding.graphicsPipeline->primitive indexCount:record.indices indexType:encoding.indexType indexBuffer:encoding.indexBuffer indexBufferOffset:encoding.indexOffset + record.firstIndex * size instanceCount:record.instances baseVertex:record.vertexOffset baseInstance:record.firstInstance];
}

void Apply(Encoding& encoding, const ViewportRecord& record) {
    encoding.viewport = record.viewport;
    encoding.stateDirty = true;
}

void Apply(Encoding& encoding, const ScissorRecord& record) {
    encoding.scissor = record.scissor;
    encoding.stateDirty = true;
}

void Apply(Encoding& encoding, const BarrierRecord&) {
    if (encoding.compute != nil) [encoding.compute memoryBarrierWithScope:MTLBarrierScopeBuffers | MTLBarrierScopeTextures];
    if (encoding.render != nil) [encoding.render memoryBarrierWithScope:MTLBarrierScopeBuffers | MTLBarrierScopeTextures | MTLBarrierScopeRenderTargets afterStages:MTLRenderStageVertex | MTLRenderStageFragment beforeStages:MTLRenderStageVertex | MTLRenderStageFragment];
}

void Apply(Encoding& encoding, const ClearRecord& record) {
    for (MTLRenderPassDescriptor* pass : record.passes) encoding.Pass(pass);
}

void Apply(Encoding& encoding, const QueryResetRecord& record) {
    [encoding.Blit() fillBuffer:record.pool->results range:NSMakeRange(record.first * 8ull, record.count * 8ull) value:0];
    std::lock_guard lock(record.pool->mutex);
    for (std::uint32_t i = record.first; i < record.first + record.count; ++i) record.pool->writers[i] = nil;
}

void Apply(Encoding& encoding, const QueryBeginRecord& record) {
    encoding.queryMode = record.mode;
    encoding.queryOffset = record.query * 8ull;
    if (encoding.render != nil) [encoding.render setVisibilityResultMode:record.mode offset:encoding.queryOffset];
}

void Apply(Encoding& encoding, const QueryEndRecord& record) {
    if (encoding.render != nil) [encoding.render setVisibilityResultMode:MTLVisibilityResultModeDisabled offset:0];
    encoding.queryMode = MTLVisibilityResultModeDisabled;
    std::lock_guard lock(record.pool->mutex);
    record.pool->writers[record.query] = encoding.commands;
}

void Apply(Encoding& encoding, const StencilRecord& record) {
    auto& front = record.kind == StencilRecord::Compare ? encoding.compareFront : record.kind == StencilRecord::Write ? encoding.writeFront : encoding.stencilFront;
    auto& back = record.kind == StencilRecord::Compare ? encoding.compareBack : record.kind == StencilRecord::Write ? encoding.writeBack : encoding.stencilBack;
    if ((record.faces & VK_STENCIL_FACE_FRONT_BIT) != 0) front = record.value;
    if ((record.faces & VK_STENCIL_FACE_BACK_BIT) != 0) back = record.value;
    encoding.stateDirty = true;
}

void Apply(Encoding& encoding, const BlendConstantsRecord& record) {
    encoding.blendConstants = record.values;
    encoding.stateDirty = true;
}

void Apply(Encoding& encoding, const DepthBoundsRecord& record) {
    encoding.boundsMin = record.minimum;
    encoding.boundsMax = record.maximum;
    encoding.stateDirty = true;
}

void Apply(Encoding& encoding, const DepthBiasRecord& record) {
    encoding.biasConstant = record.constant;
    encoding.biasClamp = record.clamp;
    encoding.biasSlope = record.slope;
    encoding.stateDirty = true;
}

void Apply(Encoding& encoding, const PassBeginRecord& record) {
    encoding.BeginRender(record.descriptor, record.info);
}

void Apply(Encoding& encoding, const PassEndRecord&) {
    encoding.hoisted.clear();
    encoding.End();
}

bool HoistTessellation() {
    static const bool hoist = std::getenv("APS5_METAL_NO_TESSELLATION_HOIST") == nullptr;
    return hoist;
}

bool HoistDraw(Encoding& encoding, const void* record, bool firstDraw, std::uint32_t count, std::uint32_t instances, std::int64_t first, std::uint32_t firstInstance, bool indexed, std::uint32_t firstIndex) {
    const auto* pipeline = encoding.graphicsPipeline;
    if (pipeline == nullptr) return false;
    if (pipeline->tessellation) {
        if (!Encoding::TessellationHoistable(*pipeline, first, firstDraw)) return false;
        encoding.hoisted.push_back({record, encoding.RunTessellationKernels(count, instances, first, firstInstance, indexed, firstIndex)});
    }
    return !pipeline->drawStores;
}

bool FoldClears() {
    static const bool fold = std::getenv("APS5_METAL_NO_CLEAR_FOLD") == nullptr;
    return fold;
}

bool FoldClear(Encoding& encoding, const std::vector<Command>& commands, std::size_t at, const ClearRecord& clear) {
    if (clear.passes.size() != 1) return false;
    for (std::size_t index = at + 1; index < commands.size(); ++index) {
        const auto& command = commands[index];
        if (const auto* begin = std::get_if<PassBeginRecord>(&command)) {
            if (!Encoding::Foldable(begin->descriptor, clear.passes.front())) return false;
            encoding.folded.push_back(clear.passes.front());
            return true;
        }
        if (const auto* other = std::get_if<ClearRecord>(&command)) {
            if (std::ranges::any_of(other->passes, [&](MTLRenderPassDescriptor* pass) { return Encoding::SharesTexture(pass, clear.passes.front()); })) return false;
            continue;
        }
        const bool state = std::holds_alternative<QueryResetRecord>(command) || std::holds_alternative<BarrierRecord>(command) || std::holds_alternative<PipelineRecord>(command) || std::holds_alternative<SetsRecord>(command) || std::holds_alternative<VertexBuffersRecord>(command) || std::holds_alternative<IndexBufferRecord>(command) || std::holds_alternative<PushRecord>(command) || std::holds_alternative<LargePushRecord>(command) || std::holds_alternative<StencilRecord>(command) || std::holds_alternative<BlendConstantsRecord>(command) || std::holds_alternative<DepthBoundsRecord>(command) || std::holds_alternative<DepthBiasRecord>(command) || std::holds_alternative<ViewportRecord>(command) || std::holds_alternative<ScissorRecord>(command);
        if (!state) return false;
    }
    return false;
}

void HoistPassKernels(Encoding& encoding, const std::vector<Command>& commands, std::size_t begin) {
    if (!encoding.folded.empty()) return;
    const Pipeline* pipeline = encoding.graphicsPipeline;
    bool tessellated = false;
    for (std::size_t index = begin + 1; index < commands.size() && !tessellated; ++index) {
        const auto& command = commands[index];
        if (std::holds_alternative<PassEndRecord>(command) || std::holds_alternative<PassBeginRecord>(command) || std::holds_alternative<std::function<void(Encoding&)>>(command)) break;
        if (const auto* bound = std::get_if<PipelineRecord>(&command); bound != nullptr && bound->point == VK_PIPELINE_BIND_POINT_GRAPHICS) pipeline = bound->pipeline;
        if ((std::holds_alternative<DrawRecord>(command) || std::holds_alternative<DrawIndexedRecord>(command)) && pipeline != nullptr && pipeline->tessellation) tessellated = true;
    }
    if (!tessellated) return;
    auto saved = encoding.SaveDrawState();
    encoding.End();
    std::size_t draws = 0;
    for (std::size_t index = begin + 1; index < commands.size(); ++index) {
        const auto& command = commands[index];
        if (std::holds_alternative<PassEndRecord>(command) || std::holds_alternative<PassBeginRecord>(command) || std::holds_alternative<std::function<void(Encoding&)>>(command)) break;
        if (const auto* draw = std::get_if<DrawRecord>(&command)) {
            if (!HoistDraw(encoding, draw, draws++ == 0, draw->vertices, draw->instances, draw->firstVertex, draw->firstInstance, false, 0)) break;
            continue;
        }
        if (const auto* draw = std::get_if<DrawIndexedRecord>(&command)) {
            if (!HoistDraw(encoding, draw, draws++ == 0, draw->indices, draw->instances, draw->vertexOffset, draw->firstInstance, true, draw->firstIndex)) break;
            continue;
        }
        if (std::holds_alternative<QueryBeginRecord>(command) || std::holds_alternative<QueryEndRecord>(command)) continue;
        std::visit([&](const auto& record) { Apply(encoding, record); }, command);
    }
    encoding.RestoreDrawState(std::move(saved));
    encoding.computeBindings.dirty = true;
    encoding.computePushDirty = true;
}

void EncodeCommands(Encoding& encoding, const std::vector<Command>& commands) {
    for (std::size_t index = 0; index < commands.size(); ++index) {
        const auto& command = commands[index];
        if (const auto* clear = std::get_if<ClearRecord>(&command); clear != nullptr && FoldClears() && FoldClear(encoding, commands, index, *clear)) continue;
        if (std::holds_alternative<PassBeginRecord>(command) && HoistTessellation()) HoistPassKernels(encoding, commands, index);
        std::visit([&](const auto& record) { Apply(encoding, record); }, command);
    }
}

namespace {

void Record(VkCommandBuffer buffer, Command command) {
    As<CommandBuffer>(buffer)->commands->push_back(std::move(command));
}

std::pair<id<MTLBuffer>, NSUInteger> Located(VkBuffer buffer, VkDeviceSize offset) {
    const auto* bound = As<Buffer>(buffer);
    if (bound->memory == nullptr) throw std::runtime_error("Metal backend: a command uses a buffer without memory");
    return {bound->memory->buffer, static_cast<NSUInteger>(bound->offset + offset)};
}

void ResetBuffer(CommandBuffer& buffer) {
    buffer.commands = std::make_shared<std::vector<Command>>();
    buffer.pools.clear();
    buffer.uploads.clear();
    buffer.chunk = 0;
    buffer.chunkUsed = 0;
    buffer.openPass = nil;
    buffer.openPassBare = false;
    buffer.barePassSamples = 0;
    buffer.continuesPass = false;
    buffer.continuesBarePass = false;
    buffer.graphicsPipeline = nullptr;
    buffer.activeQuery = nullptr;
}

std::pair<id<MTLBuffer>, NSUInteger> Scratch(CommandBuffer& buffer, NSUInteger bytes) {
    constexpr NSUInteger ChunkBytes = 65536;
    bytes = (bytes + 15u) & ~NSUInteger{15u};
    if (bytes > ChunkBytes) {
        id<MTLBuffer> large = [buffer.device->metal newBufferWithLength:bytes options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked];
        if (large == nil) throw std::runtime_error("Metal backend: cannot allocate command scratch memory");
        buffer.uploads.push_back(large);
        return {large, 0};
    }
    if (buffer.chunk < buffer.chunks.size() && buffer.chunkUsed + bytes > ChunkBytes) {
        ++buffer.chunk;
        buffer.chunkUsed = 0;
    }
    if (buffer.chunk == buffer.chunks.size()) {
        id<MTLBuffer> created = [buffer.device->metal newBufferWithLength:ChunkBytes options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked];
        if (created == nil) throw std::runtime_error("Metal backend: cannot allocate command scratch memory");
        buffer.chunks.push_back(created);
    }
    const auto offset = buffer.chunkUsed;
    buffer.chunkUsed += bytes;
    return {buffer.chunks[buffer.chunk], offset};
}

void NoteBarePassSamples(CommandBuffer& recording, std::uint32_t samples) {
    if (recording.barePassSamples != 0 && recording.barePassSamples != samples) throw MetalUnsupported("Metal backend: draws of different sample counts in a render pass without attachments are not implemented");
    recording.barePassSamples = samples;
    if (recording.openPass != nil) recording.openPass.defaultRasterSampleCount = samples;
}

void MatchBarePassSamples(VkCommandBuffer buffer) {
    auto& recording = *As<CommandBuffer>(buffer);
    if (recording.graphicsPipeline == nullptr) return;
    if (recording.openPass == nil && recording.continuesBarePass) {
        NoteBarePassSamples(recording, recording.graphicsPipeline->samples);
        return;
    }
    if (recording.openPass == nil || !recording.openPassBare) return;
    const auto samples = recording.graphicsPipeline->samples;
    if (recording.barePassSamples != 0 && recording.barePassSamples != samples) throw MetalUnsupported("Metal backend: draws of different sample counts in a render pass without attachments are not implemented");
    recording.barePassSamples = samples;
    recording.openPass.defaultRasterSampleCount = samples;
}

void AttachVisibility(MTLRenderPassDescriptor* pass, const QueryPool& pool) {
    if (pass.visibilityResultBuffer != nil && pass.visibilityResultBuffer != pool.results) throw MetalUnsupported("Metal backend: occlusion queries from two pools in one render pass are not implemented");
    pass.visibilityResultBuffer = pool.results;
    pass.visibilityResultType = MTLVisibilityResultTypeAccumulate;
}

CommandPool& PoolOf(VkCommandPool pool, const char* call) {
    if (pool == VK_NULL_HANDLE) throw std::invalid_argument(std::string("Metal backend: ") + call + " was given no command pool");
    return *As<CommandPool>(pool);
}

void VKAPI_CALL DestroyCommandPool(VkDevice, VkCommandPool pool, const VkAllocationCallbacks*) {
    if (pool == VK_NULL_HANDLE) return;
    auto* owned = As<CommandPool>(pool);
    for (auto* buffer : owned->buffers) delete buffer;
    delete owned;
}

VkResult VKAPI_CALL ResetCommandPool(VkDevice, VkCommandPool pool, VkCommandPoolResetFlags) {
    for (auto* buffer : PoolOf(pool, "vkResetCommandPool").buffers) ResetBuffer(*buffer);
    return VK_SUCCESS;
}

VkResult VKAPI_CALL AllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo* info, VkCommandBuffer* buffers) {
    auto* pool = &PoolOf(info->commandPool, "vkAllocateCommandBuffers");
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
    auto& owner = PoolOf(pool, "vkFreeCommandBuffers");
    for (std::uint32_t i = 0; i < count; ++i) {
        auto* buffer = As<CommandBuffer>(buffers[i]);
        if (buffer == nullptr) continue;
        owner.buffers.erase(buffer);
        delete buffer;
    }
}

VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer buffer, const VkCommandBufferBeginInfo* info) {
    auto& recording = *As<CommandBuffer>(buffer);
    ResetBuffer(recording);
    if (info == nullptr || (info->flags & VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT) == 0 || info->pInheritanceInfo == nullptr) return VK_SUCCESS;
    recording.continuesPass = true;
    if (info->pInheritanceInfo->renderPass != VK_NULL_HANDLE) {
        const auto& pass = *As<RenderPass>(info->pInheritanceInfo->renderPass);
        recording.continuesBarePass = pass.depth == VK_ATTACHMENT_UNUSED && std::ranges::all_of(pass.colors, [](std::uint32_t index) { return index == VK_ATTACHMENT_UNUSED; });
    } else if (const auto* rendering = FindIn<VkCommandBufferInheritanceRenderingInfoKHR>(info->pInheritanceInfo->pNext, VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO_KHR)) {
        const std::span<const VkFormat> colors(rendering->pColorAttachmentFormats, rendering->colorAttachmentCount);
        recording.continuesBarePass = rendering->depthAttachmentFormat == VK_FORMAT_UNDEFINED && rendering->stencilAttachmentFormat == VK_FORMAT_UNDEFINED && std::ranges::all_of(colors, [](VkFormat format) { return format == VK_FORMAT_UNDEFINED; });
    }
    return VK_SUCCESS;
}

VkResult VKAPI_CALL EndCommandBuffer(VkCommandBuffer) {
    return VK_SUCCESS;
}

VkResult VKAPI_CALL ResetCommandBuffer(VkCommandBuffer buffer, VkCommandBufferResetFlags) {
    ResetBuffer(*As<CommandBuffer>(buffer));
    return VK_SUCCESS;
}

void CheckBindPoint(VkPipelineBindPoint point) {
    if (point != VK_PIPELINE_BIND_POINT_COMPUTE && point != VK_PIPELINE_BIND_POINT_GRAPHICS) throw MetalUnsupported("Metal backend: pipeline bind point " + std::to_string(static_cast<int>(point)) + " is not implemented");
}

void VKAPI_CALL CmdBindPipeline(VkCommandBuffer buffer, VkPipelineBindPoint point, VkPipeline pipeline) {
    BindPipeline(buffer, point, pipeline);
}

void VKAPI_CALL CmdBindDescriptorSets(VkCommandBuffer buffer, VkPipelineBindPoint point, VkPipelineLayout, std::uint32_t first, std::uint32_t count, const VkDescriptorSet* sets, std::uint32_t dynamicCount, const std::uint32_t*) {
    if (dynamicCount != 0) throw MetalUnsupported("Metal backend: dynamic descriptor offsets are not implemented");
    BindDescriptorSets(buffer, point, first, std::span(sets, count));
}

void VKAPI_CALL CmdPushDescriptorSet(VkCommandBuffer buffer, VkPipelineBindPoint point, VkPipelineLayout layout, std::uint32_t set, std::uint32_t count, const VkWriteDescriptorSet* writes) {
    PushDescriptorSet(buffer, point, layout, set, std::span(writes, count));
}

void VKAPI_CALL CmdPushConstants(VkCommandBuffer buffer, VkPipelineLayout, VkShaderStageFlags, std::uint32_t offset, std::uint32_t size, const void* values) {
    PushConstants(buffer, offset, std::span(static_cast<const std::byte*>(values), size));
}

void VKAPI_CALL CmdDispatch(VkCommandBuffer buffer, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
    Dispatch(buffer, 0, 0, 0, x, y, z);
}

void VKAPI_CALL CmdDispatchBase(VkCommandBuffer buffer, std::uint32_t baseX, std::uint32_t baseY, std::uint32_t baseZ, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
    Dispatch(buffer, baseX, baseY, baseZ, x, y, z);
}

void VKAPI_CALL CmdDispatchIndirect(VkCommandBuffer buffer, VkBuffer arguments, VkDeviceSize offset) {
    DispatchIndirect(buffer, arguments, offset);
}

void Barrier(VkCommandBuffer buffer) {
    Record(buffer, BarrierRecord{});
}

void VKAPI_CALL CmdPipelineBarrier(VkCommandBuffer buffer, VkPipelineStageFlags, VkPipelineStageFlags, VkDependencyFlags, std::uint32_t, const VkMemoryBarrier*, std::uint32_t, const VkBufferMemoryBarrier*, std::uint32_t, const VkImageMemoryBarrier*) {
    Barrier(buffer);
}

void VKAPI_CALL CmdCopyBuffer(VkCommandBuffer buffer, VkBuffer source, VkBuffer destination, std::uint32_t count, const VkBufferCopy* regions) {
    CopyBuffer(buffer, source, destination, std::span(regions, count));
}

void VKAPI_CALL CmdFillBuffer(VkCommandBuffer buffer, VkBuffer destination, VkDeviceSize offset, VkDeviceSize size, std::uint32_t data) {
    FillBuffer(buffer, destination, offset, size == VK_WHOLE_SIZE ? ToEnd : size, data);
}

void VKAPI_CALL CmdUpdateBuffer(VkCommandBuffer buffer, VkBuffer destination, VkDeviceSize offset, VkDeviceSize size, const void* data) {
    UpdateBuffer(buffer, destination, offset, std::span(static_cast<const std::byte*>(data), static_cast<std::size_t>(size)));
}

struct Block {
    std::uint32_t bytes = 0;
    std::uint32_t width = 1;
    std::uint32_t height = 1;
};

Block BlockOf(VkFormat format, VkImageAspectFlags aspect) {
    switch (format) {
    case VK_FORMAT_R8_UNORM: case VK_FORMAT_R8_SNORM: case VK_FORMAT_R8_UINT: case VK_FORMAT_R8_SINT: case VK_FORMAT_R8_SRGB: case VK_FORMAT_S8_UINT:
        return {1};
    case VK_FORMAT_R8G8_UNORM: case VK_FORMAT_R8G8_SNORM: case VK_FORMAT_R8G8_UINT: case VK_FORMAT_R8G8_SINT: case VK_FORMAT_R8G8_SRGB:
    case VK_FORMAT_R16_UNORM: case VK_FORMAT_R16_SNORM: case VK_FORMAT_R16_UINT: case VK_FORMAT_R16_SINT: case VK_FORMAT_R16_SFLOAT:
    case VK_FORMAT_R5G6B5_UNORM_PACK16: case VK_FORMAT_A1R5G5B5_UNORM_PACK16: case VK_FORMAT_R5G5B5A1_UNORM_PACK16: case VK_FORMAT_R4G4B4A4_UNORM_PACK16: case VK_FORMAT_B4G4R4A4_UNORM_PACK16: case VK_FORMAT_D16_UNORM:
        return {2};
    case VK_FORMAT_R16G16B16A16_UNORM: case VK_FORMAT_R16G16B16A16_SNORM: case VK_FORMAT_R16G16B16A16_UINT: case VK_FORMAT_R16G16B16A16_SINT: case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R16G16B16A16_USCALED: case VK_FORMAT_R16G16B16A16_SSCALED:
    case VK_FORMAT_R32G32_UINT: case VK_FORMAT_R32G32_SINT: case VK_FORMAT_R32G32_SFLOAT:
        return {8};
    case VK_FORMAT_R32G32B32_UINT: case VK_FORMAT_R32G32B32_SINT: case VK_FORMAT_R32G32B32_SFLOAT:
        return {12};
    case VK_FORMAT_R32G32B32A32_UINT: case VK_FORMAT_R32G32B32A32_SINT: case VK_FORMAT_R32G32B32A32_SFLOAT:
        return {16};
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return {(aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0 ? 1u : 4u};
    case VK_FORMAT_BC1_RGBA_UNORM_BLOCK: case VK_FORMAT_BC1_RGBA_SRGB_BLOCK: case VK_FORMAT_BC4_UNORM_BLOCK: case VK_FORMAT_BC4_SNORM_BLOCK:
        return {8, 4, 4};
    case VK_FORMAT_BC2_UNORM_BLOCK: case VK_FORMAT_BC2_SRGB_BLOCK: case VK_FORMAT_BC3_UNORM_BLOCK: case VK_FORMAT_BC3_SRGB_BLOCK:
    case VK_FORMAT_BC5_UNORM_BLOCK: case VK_FORMAT_BC5_SNORM_BLOCK: case VK_FORMAT_BC6H_UFLOAT_BLOCK: case VK_FORMAT_BC6H_SFLOAT_BLOCK:
    case VK_FORMAT_BC7_UNORM_BLOCK: case VK_FORMAT_BC7_SRGB_BLOCK:
        return {16, 4, 4};
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SNORM: case VK_FORMAT_R8G8B8A8_UINT: case VK_FORMAT_R8G8B8A8_SINT: case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_R8G8B8A8_USCALED: case VK_FORMAT_R8G8B8A8_SSCALED:
    case VK_FORMAT_A8B8G8R8_UNORM_PACK32: case VK_FORMAT_A8B8G8R8_SNORM_PACK32: case VK_FORMAT_A8B8G8R8_UINT_PACK32: case VK_FORMAT_A8B8G8R8_SINT_PACK32: case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
    case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32: case VK_FORMAT_A2B10G10R10_UNORM_PACK32: case VK_FORMAT_A2B10G10R10_UINT_PACK32:
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32: case VK_FORMAT_E5B9G9R9_UFLOAT_PACK32:
    case VK_FORMAT_R16G16_UNORM: case VK_FORMAT_R16G16_SNORM: case VK_FORMAT_R16G16_UINT: case VK_FORMAT_R16G16_SINT: case VK_FORMAT_R16G16_SFLOAT:
    case VK_FORMAT_R32_UINT: case VK_FORMAT_R32_SINT: case VK_FORMAT_R32_SFLOAT: case VK_FORMAT_D32_SFLOAT:
        return {4};
    default:
        throw MetalUnsupported("Metal backend: copies of format " + std::to_string(static_cast<int>(format)) + " are not implemented");
    }
}

MTLBlitOption BlitOptionOf(VkFormat format, VkImageAspectFlags aspect) {
    if (format != VK_FORMAT_D32_SFLOAT_S8_UINT) return MTLBlitOptionNone;
    return (aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0 ? MTLBlitOptionStencilFromDepthStencil : MTLBlitOptionDepthFromDepthStencil;
}

struct TextureCopy {
    id<MTLBuffer> buffer = nil;
    NSUInteger offset = 0;
    NSUInteger rowBytes = 0;
    NSUInteger imageBytes = 0;
    MTLSize size{};
    id<MTLTexture> texture = nil;
    NSUInteger slice = 0;
    NSUInteger level = 0;
    MTLOrigin origin{};
    MTLBlitOption options = MTLBlitOptionNone;
};

std::vector<TextureCopy> BufferImageCopies(VkBuffer buffer, VkImage image, std::uint32_t count, const VkBufferImageCopy* regions) {
    const auto* target = As<Image>(image);
    if (target->texture == nil) throw std::runtime_error("Metal backend: a copy uses an image without memory");
    std::vector<TextureCopy> copies;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& region = regions[i];
        const auto block = BlockOf(target->format, region.imageSubresource.aspectMask);
        const auto rowTexels = region.bufferRowLength != 0 ? region.bufferRowLength : region.imageExtent.width;
        const auto imageRows = region.bufferImageHeight != 0 ? region.bufferImageHeight : region.imageExtent.height;
        const NSUInteger rowBytes = (rowTexels + block.width - 1) / block.width * block.bytes;
        const NSUInteger imageBytes = rowBytes * ((imageRows + block.height - 1) / block.height);
        const auto layers = region.imageSubresource.layerCount == VK_REMAINING_ARRAY_LAYERS ? target->layers - region.imageSubresource.baseArrayLayer : region.imageSubresource.layerCount;
        for (std::uint32_t layer = 0; layer < layers; ++layer) {
            const auto located = Located(buffer, region.bufferOffset + layer * imageBytes * region.imageExtent.depth);
            TextureCopy copy;
            copy.buffer = located.first;
            copy.offset = located.second;
            copy.rowBytes = rowBytes;
            copy.imageBytes = target->type == VK_IMAGE_TYPE_3D ? imageBytes : 0;
            copy.size = MTLSizeMake(region.imageExtent.width, region.imageExtent.height, region.imageExtent.depth);
            copy.texture = target->texture;
            copy.slice = region.imageSubresource.baseArrayLayer + layer;
            copy.level = region.imageSubresource.mipLevel;
            copy.origin = MTLOriginMake(region.imageOffset.x, region.imageOffset.y, region.imageOffset.z);
            copy.options = BlitOptionOf(target->format, region.imageSubresource.aspectMask);
            if (copy.rowBytes == 0) copy.rowBytes = rowBytes;
            copies.push_back(copy);
        }
    }
    return copies;
}

void VKAPI_CALL CmdCopyBufferToImage(VkCommandBuffer buffer, VkBuffer source, VkImage destination, VkImageLayout, std::uint32_t count, const VkBufferImageCopy* regions) {
    Record(buffer, [copies = BufferImageCopies(source, destination, count, regions)](Encoding& encoding) {
        auto blit = encoding.Blit();
        for (const auto& copy : copies) {
            [blit copyFromBuffer:copy.buffer sourceOffset:copy.offset sourceBytesPerRow:copy.rowBytes sourceBytesPerImage:copy.imageBytes sourceSize:copy.size toTexture:copy.texture destinationSlice:copy.slice destinationLevel:copy.level destinationOrigin:copy.origin options:copy.options];
        }
    });
}

void VKAPI_CALL CmdCopyImageToBuffer(VkCommandBuffer buffer, VkImage source, VkImageLayout, VkBuffer destination, std::uint32_t count, const VkBufferImageCopy* regions) {
    Record(buffer, [copies = BufferImageCopies(destination, source, count, regions)](Encoding& encoding) {
        auto blit = encoding.Blit();
        for (const auto& copy : copies) {
            [blit copyFromTexture:copy.texture sourceSlice:copy.slice sourceLevel:copy.level sourceOrigin:copy.origin sourceSize:copy.size toBuffer:copy.buffer destinationOffset:copy.offset destinationBytesPerRow:copy.rowBytes destinationBytesPerImage:copy.imageBytes options:copy.options];
        }
    });
}

void VKAPI_CALL CmdCopyImage(VkCommandBuffer buffer, VkImage source, VkImageLayout, VkImage destination, VkImageLayout, std::uint32_t count, const VkImageCopy* regions) {
    const auto* from = As<Image>(source);
    const auto* to = As<Image>(destination);
    if (from->texture == nil || to->texture == nil) throw std::runtime_error("Metal backend: a copy uses an image without memory");
    id<MTLTexture> sourceTexture = from->texture;
    if (from->descriptor.pixelFormat != to->descriptor.pixelFormat && (DepthOrStencil(from->descriptor.pixelFormat) || DepthOrStencil(to->descriptor.pixelFormat))) {
        auto& recording = *As<CommandBuffer>(buffer);
        std::vector<std::pair<TextureCopy, TextureCopy>> bounces;
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto& region = regions[i];
            const auto readBlock = BlockOf(from->format, region.srcSubresource.aspectMask);
            const auto writeBlock = BlockOf(to->format, region.dstSubresource.aspectMask);
            if (readBlock.bytes != writeBlock.bytes || readBlock.width != 1 || writeBlock.width != 1) throw MetalUnsupported("Metal backend: copies between depth or stencil and color images of different texel sizes are not implemented");
            const auto layers = from->type == VK_IMAGE_TYPE_3D ? 1u : region.srcSubresource.layerCount;
            const NSUInteger rowBytes = NSUInteger{region.extent.width} * readBlock.bytes;
            const NSUInteger imageBytes = rowBytes * region.extent.height;
            for (std::uint32_t layer = 0; layer < layers; ++layer) {
                id<MTLBuffer> staging = [recording.device->metal newBufferWithLength:std::max<NSUInteger>(imageBytes * region.extent.depth, 16) options:MTLResourceStorageModePrivate | MTLResourceHazardTrackingModeUntracked];
                if (staging == nil) throw std::runtime_error("Metal backend: cannot allocate image copy staging memory");
                recording.uploads.push_back(staging);
                TextureCopy read;
                read.buffer = staging;
                read.rowBytes = rowBytes;
                read.imageBytes = imageBytes;
                read.size = MTLSizeMake(region.extent.width, region.extent.height, region.extent.depth);
                read.texture = from->texture;
                read.slice = from->type == VK_IMAGE_TYPE_3D ? 0 : region.srcSubresource.baseArrayLayer + layer;
                read.level = region.srcSubresource.mipLevel;
                read.origin = MTLOriginMake(region.srcOffset.x, region.srcOffset.y, region.srcOffset.z);
                read.options = BlitOptionOf(from->format, region.srcSubresource.aspectMask);
                TextureCopy write = read;
                write.texture = to->texture;
                write.slice = to->type == VK_IMAGE_TYPE_3D ? 0 : region.dstSubresource.baseArrayLayer + layer;
                write.level = region.dstSubresource.mipLevel;
                write.origin = MTLOriginMake(region.dstOffset.x, region.dstOffset.y, region.dstOffset.z);
                write.options = BlitOptionOf(to->format, region.dstSubresource.aspectMask);
                bounces.emplace_back(read, write);
            }
        }
        Record(buffer, [bounces = std::move(bounces)](Encoding& encoding) {
            for (const auto& [read, write] : bounces) {
                auto blit = encoding.Blit();
                [blit copyFromTexture:read.texture sourceSlice:read.slice sourceLevel:read.level sourceOrigin:read.origin sourceSize:read.size toBuffer:read.buffer destinationOffset:0 destinationBytesPerRow:read.rowBytes destinationBytesPerImage:read.imageBytes options:read.options];
                encoding.End();
                blit = encoding.Blit();
                [blit copyFromBuffer:write.buffer sourceOffset:0 sourceBytesPerRow:write.rowBytes sourceBytesPerImage:write.imageBytes sourceSize:write.size toTexture:write.texture destinationSlice:write.slice destinationLevel:write.level destinationOrigin:write.origin options:write.options];
            }
        });
        return;
    }
    if (from->descriptor.pixelFormat != to->descriptor.pixelFormat) {
        if (BlockOf(from->format, VK_IMAGE_ASPECT_COLOR_BIT).bytes != BlockOf(to->format, VK_IMAGE_ASPECT_COLOR_BIT).bytes) throw MetalUnsupported("Metal backend: copies between images of different texel sizes are not implemented");
        sourceTexture = [from->texture newTextureViewWithPixelFormat:to->descriptor.pixelFormat];
        if (sourceTexture == nil) throw MetalUnsupported("Metal backend: this cross-format image copy is not implemented");
    }
    std::vector<VkImageCopy> copies(regions, regions + count);
    const bool volume = from->type == VK_IMAGE_TYPE_3D;
    Record(buffer, [sourceTexture, target = to->texture, copies = std::move(copies), volume](Encoding& encoding) {
        auto blit = encoding.Blit();
        for (const auto& copy : copies) {
            const auto layers = volume ? 1u : copy.srcSubresource.layerCount;
            for (std::uint32_t layer = 0; layer < layers; ++layer) {
                [blit copyFromTexture:sourceTexture sourceSlice:copy.srcSubresource.baseArrayLayer + layer sourceLevel:copy.srcSubresource.mipLevel sourceOrigin:MTLOriginMake(copy.srcOffset.x, copy.srcOffset.y, copy.srcOffset.z) sourceSize:MTLSizeMake(copy.extent.width, copy.extent.height, copy.extent.depth) toTexture:target destinationSlice:copy.dstSubresource.baseArrayLayer + layer destinationLevel:copy.dstSubresource.mipLevel destinationOrigin:MTLOriginMake(copy.dstOffset.x, copy.dstOffset.y, copy.dstOffset.z)];
            }
        }
    });
}

template <typename Configure>
std::vector<MTLRenderPassDescriptor*> ClearPasses(const Image& image, std::uint32_t count, const VkImageSubresourceRange* ranges, Configure configure) {
    if (image.texture == nil) throw std::runtime_error("Metal backend: a clear uses an image without memory");
    std::vector<MTLRenderPassDescriptor*> passes;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& range = ranges[i];
        const auto levels = range.levelCount == VK_REMAINING_MIP_LEVELS ? image.levels - range.baseMipLevel : range.levelCount;
        const auto layers = range.layerCount == VK_REMAINING_ARRAY_LAYERS ? image.layers - range.baseArrayLayer : range.layerCount;
        for (std::uint32_t level = range.baseMipLevel; level < range.baseMipLevel + levels; ++level) {
            const auto slices = image.type == VK_IMAGE_TYPE_3D ? std::max(1u, image.extent.depth >> level) : layers;
            for (std::uint32_t slice = 0; slice < slices; ++slice) {
                MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
                configure(pass, level, image.type == VK_IMAGE_TYPE_3D ? 0 : range.baseArrayLayer + slice, image.type == VK_IMAGE_TYPE_3D ? slice : 0, range.aspectMask);
                pass.renderTargetWidth = std::max(1u, image.extent.width >> level);
                pass.renderTargetHeight = std::max(1u, image.extent.height >> level);
                passes.push_back(pass);
            }
        }
    }
    return passes;
}

void VKAPI_CALL CmdClearColorImage(VkCommandBuffer buffer, VkImage image, VkImageLayout, const VkClearColorValue* color, std::uint32_t count, const VkImageSubresourceRange* ranges) {
    const auto* target = As<Image>(image);
    const auto pixel = target->descriptor.pixelFormat;
    const bool unsignedInteger = pixel == MTLPixelFormatR8Uint || pixel == MTLPixelFormatRG8Uint || pixel == MTLPixelFormatRGBA8Uint || pixel == MTLPixelFormatR16Uint || pixel == MTLPixelFormatRG16Uint || pixel == MTLPixelFormatRGBA16Uint || pixel == MTLPixelFormatR32Uint || pixel == MTLPixelFormatRG32Uint || pixel == MTLPixelFormatRGBA32Uint || pixel == MTLPixelFormatRGB10A2Uint;
    const bool signedInteger = pixel == MTLPixelFormatR8Sint || pixel == MTLPixelFormatRG8Sint || pixel == MTLPixelFormatRGBA8Sint || pixel == MTLPixelFormatR16Sint || pixel == MTLPixelFormatRG16Sint || pixel == MTLPixelFormatRGBA16Sint || pixel == MTLPixelFormatR32Sint || pixel == MTLPixelFormatRG32Sint || pixel == MTLPixelFormatRGBA32Sint;
    MTLClearColor clear;
    if (unsignedInteger) {
        clear = MTLClearColorMake(color->uint32[0], color->uint32[1], color->uint32[2], color->uint32[3]);
    } else if (signedInteger) {
        clear = MTLClearColorMake(color->int32[0], color->int32[1], color->int32[2], color->int32[3]);
    } else {
        clear = MTLClearColorMake(color->float32[0], color->float32[1], color->float32[2], color->float32[3]);
    }
    auto passes = ClearPasses(*target, count, ranges, [&](MTLRenderPassDescriptor* pass, std::uint32_t level, std::uint32_t slice, std::uint32_t depth, VkImageAspectFlags) {
        pass.colorAttachments[0].texture = target->texture;
        pass.colorAttachments[0].level = level;
        pass.colorAttachments[0].slice = slice;
        pass.colorAttachments[0].depthPlane = depth;
        pass.colorAttachments[0].loadAction = MTLLoadActionClear;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        pass.colorAttachments[0].clearColor = clear;
    });
    Record(buffer, ClearRecord{std::move(passes)});
}

void VKAPI_CALL CmdClearDepthStencilImage(VkCommandBuffer buffer, VkImage image, VkImageLayout, const VkClearDepthStencilValue* value, std::uint32_t count, const VkImageSubresourceRange* ranges) {
    const auto* target = As<Image>(image);
    const auto pixel = target->descriptor.pixelFormat;
    const bool hasDepth = pixel != MTLPixelFormatStencil8;
    const bool hasStencil = pixel == MTLPixelFormatStencil8 || pixel == MTLPixelFormatDepth32Float_Stencil8;
    const auto clear = *value;
    auto passes = ClearPasses(*target, count, ranges, [&](MTLRenderPassDescriptor* pass, std::uint32_t level, std::uint32_t slice, std::uint32_t, VkImageAspectFlags aspect) {
        if (hasDepth) {
            pass.depthAttachment.texture = target->texture;
            pass.depthAttachment.level = level;
            pass.depthAttachment.slice = slice;
            pass.depthAttachment.loadAction = (aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0 ? MTLLoadActionClear : MTLLoadActionLoad;
            pass.depthAttachment.storeAction = MTLStoreActionStore;
            pass.depthAttachment.clearDepth = clear.depth;
        }
        if (hasStencil) {
            pass.stencilAttachment.texture = target->texture;
            pass.stencilAttachment.level = level;
            pass.stencilAttachment.slice = slice;
            pass.stencilAttachment.loadAction = (aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0 ? MTLLoadActionClear : MTLLoadActionLoad;
            pass.stencilAttachment.storeAction = MTLStoreActionStore;
            pass.stencilAttachment.clearStencil = clear.stencil;
        }
    });
    Record(buffer, ClearRecord{std::move(passes)});
}

MTLLoadAction LoadOf(VkAttachmentLoadOp op) {
    switch (op) {
    case VK_ATTACHMENT_LOAD_OP_CLEAR: return MTLLoadActionClear;
    case VK_ATTACHMENT_LOAD_OP_DONT_CARE: return MTLLoadActionDontCare;
    default: return MTLLoadActionLoad;
    }
}

MTLStoreAction StoreOf(VkAttachmentStoreOp op) {
    return op == VK_ATTACHMENT_STORE_OP_DONT_CARE ? MTLStoreActionDontCare : MTLStoreActionStore;
}

}

bool IntegerFormat(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R8_UINT: case VK_FORMAT_R8G8_UINT: case VK_FORMAT_R8G8B8A8_UINT: case VK_FORMAT_R16_UINT: case VK_FORMAT_R16G16_UINT: case VK_FORMAT_R16G16B16A16_UINT:
    case VK_FORMAT_R32_UINT: case VK_FORMAT_R32G32_UINT: case VK_FORMAT_R32G32B32A32_UINT: case VK_FORMAT_A2B10G10R10_UINT_PACK32:
    case VK_FORMAT_R8_SINT: case VK_FORMAT_R8G8_SINT: case VK_FORMAT_R8G8B8A8_SINT: case VK_FORMAT_R16_SINT: case VK_FORMAT_R16G16_SINT: case VK_FORMAT_R16G16B16A16_SINT:
    case VK_FORMAT_R32_SINT: case VK_FORMAT_R32G32_SINT: case VK_FORMAT_R32G32B32A32_SINT:
        return true;
    default:
        return false;
    }
}

namespace {

bool SignedFormat(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R8_SINT: case VK_FORMAT_R8G8_SINT: case VK_FORMAT_R8G8B8A8_SINT: case VK_FORMAT_R16_SINT: case VK_FORMAT_R16G16_SINT: case VK_FORMAT_R16G16B16A16_SINT:
    case VK_FORMAT_R32_SINT: case VK_FORMAT_R32G32_SINT: case VK_FORMAT_R32G32B32A32_SINT:
        return true;
    default:
        return false;
    }
}

void VKAPI_CALL CmdBeginRenderPass(VkCommandBuffer buffer, const VkRenderPassBeginInfo* begin, VkSubpassContents contents) {
    BeginRenderPass(buffer, *begin, contents);
}

void VKAPI_CALL CmdEndRenderPass(VkCommandBuffer buffer) {
    EndRenderPass(buffer);
}

VkResult VKAPI_CALL CreateQueryPool(VkDevice device, const VkQueryPoolCreateInfo* info, const VkAllocationCallbacks*, VkQueryPool* result) {
    auto& owner = *As<Device>(device);
    const bool timestamps = info->queryType == VK_QUERY_TYPE_TIMESTAMP && owner.physical->timestamps != nil;
    if (info->queryType != VK_QUERY_TYPE_OCCLUSION && !timestamps) throw MetalUnsupported("Metal backend: query type " + std::to_string(static_cast<int>(info->queryType)) + " is not implemented");
    auto pool = std::make_unique<QueryPool>();
    pool->type = info->queryType;
    pool->count = info->queryCount;
    pool->results = [owner.metal newBufferWithLength:info->queryCount * 8ull + 16 options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked];
    if (pool->results == nil) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    if (timestamps) {
        MTLCounterSampleBufferDescriptor* descriptor = [MTLCounterSampleBufferDescriptor new];
        descriptor.counterSet = owner.physical->timestamps;
        descriptor.storageMode = MTLStorageModeShared;
        descriptor.sampleCount = std::max<NSUInteger>(1, info->queryCount);
        NSError* error = nil;
        pool->samples = [owner.metal newCounterSampleBufferWithDescriptor:descriptor error:&error];
        if (pool->samples == nil) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    std::memset(pool->results.contents, 0, pool->results.length);
    pool->writers.resize(info->queryCount);
    owner.MakeResident(pool->results);
    *result = To<VkQueryPool>(pool.release());
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyQueryPool(VkDevice device, VkQueryPool pool, const VkAllocationCallbacks*) {
    if (pool == VK_NULL_HANDLE) return;
    auto* owned = As<QueryPool>(pool);
    auto* owner = As<Device>(device);
    owner->queue->Enqueue({[owner, owned] {
        owner->Evict(owned->results);
        delete owned;
    }, nullptr});
}

void VKAPI_CALL CmdResetQueryPool(VkCommandBuffer buffer, VkQueryPool pool, std::uint32_t first, std::uint32_t count) {
    auto* owned = As<QueryPool>(pool);
    As<CommandBuffer>(buffer)->pools.push_back(owned);
    if (first + count > owned->count) throw std::runtime_error("Metal backend: a query reset is out of range");
    if (count == 0) return;
    Record(buffer, QueryResetRecord{owned, first, count});
}

void VKAPI_CALL CmdBeginQuery(VkCommandBuffer buffer, VkQueryPool pool, std::uint32_t query, VkQueryControlFlags flags) {
    auto* owned = As<QueryPool>(pool);
    As<CommandBuffer>(buffer)->pools.push_back(owned);
    auto& recording = *As<CommandBuffer>(buffer);
    if (recording.activeQuery != nullptr) throw MetalUnsupported("Metal backend: two active occlusion queries are not implemented");
    if (recording.continuesPass) throw MetalUnsupported("Metal backend: occlusion queries in secondary command buffers are not implemented");
    if (query >= owned->count) throw std::runtime_error("Metal backend: a query index is out of range");
    recording.activeQuery = owned;
    if (recording.openPass != nil) AttachVisibility(recording.openPass, *owned);
    const auto mode = (flags & VK_QUERY_CONTROL_PRECISE_BIT) != 0 ? MTLVisibilityResultModeCounting : MTLVisibilityResultModeBoolean;
    Record(buffer, QueryBeginRecord{query, mode});
}

void VKAPI_CALL CmdEndQuery(VkCommandBuffer buffer, VkQueryPool pool, std::uint32_t query) {
    auto* owned = As<QueryPool>(pool);
    As<CommandBuffer>(buffer)->pools.push_back(owned);
    As<CommandBuffer>(buffer)->activeQuery = nullptr;
    Record(buffer, QueryEndRecord{owned, query});
}

void VKAPI_CALL CmdWriteTimestamp(VkCommandBuffer buffer, VkPipelineStageFlagBits, VkQueryPool pool, std::uint32_t query) {
    auto* owned = As<QueryPool>(pool);
    As<CommandBuffer>(buffer)->pools.push_back(owned);
    auto& recording = *As<CommandBuffer>(buffer);
    if (owned->samples == nil) throw std::runtime_error("Metal backend: a timestamp written to a query pool of another type");
    if (query >= owned->count) throw std::runtime_error("Metal backend: a query index is out of range");
    if (recording.openPass != nil || recording.continuesPass) throw MetalUnsupported("Metal backend: timestamps inside render passes are not implemented");
    Record(buffer, [owned, query](Encoding& encoding) {
        encoding.End();
        MTLBlitPassDescriptor* pass = [MTLBlitPassDescriptor blitPassDescriptor];
        pass.sampleBufferAttachments[0].sampleBuffer = owned->samples;
        pass.sampleBufferAttachments[0].startOfEncoderSampleIndex = MTLCounterDontSample;
        pass.sampleBufferAttachments[0].endOfEncoderSampleIndex = query;
        id<MTLBlitCommandEncoder> sampled = [encoding.commands blitCommandEncoderWithDescriptor:pass];
        [sampled waitForFence:encoding.device->order];
        [sampled fillBuffer:owned->results range:NSMakeRange(owned->count * 8ull, 4) value:0];
        [sampled updateFence:encoding.device->order];
        [sampled endEncoding];
        std::lock_guard lock(owned->mutex);
        owned->writers[query] = encoding.commands;
    });
}

void VKAPI_CALL CmdCopyQueryPoolResults(VkCommandBuffer buffer, VkQueryPool pool, std::uint32_t first, std::uint32_t count, VkBuffer destination, VkDeviceSize offset, VkDeviceSize stride, VkQueryResultFlags flags) {
    auto* owned = As<QueryPool>(pool);
    As<CommandBuffer>(buffer)->pools.push_back(owned);
    if ((flags & (VK_QUERY_RESULT_WITH_AVAILABILITY_BIT | VK_QUERY_RESULT_PARTIAL_BIT)) != 0) throw MetalUnsupported("Metal backend: copying query availability or partial results is not implemented");
    if (first + count > owned->count) throw std::runtime_error("Metal backend: a query copy is out of range");
    if (owned->samples != nil) throw MetalUnsupported("Metal backend: copying timestamp query results on the GPU is not implemented");
    const auto located = Located(destination, offset);
    const NSUInteger size = (flags & VK_QUERY_RESULT_64_BIT) != 0 ? 8 : 4;
    Record(buffer, [owned, first, count, located, stride, size](Encoding& encoding) {
        auto blit = encoding.Blit();
        if (size == 8 && stride == 8) {
            [blit copyFromBuffer:owned->results sourceOffset:first * 8ull toBuffer:located.first destinationOffset:located.second size:count * 8ull];
            return;
        }
        for (std::uint32_t i = 0; i < count; ++i) [blit copyFromBuffer:owned->results sourceOffset:(first + i) * 8ull toBuffer:located.first destinationOffset:located.second + i * stride size:size];
    });
}

VkResult VKAPI_CALL GetQueryPoolResults(VkDevice device, VkQueryPool pool, std::uint32_t first, std::uint32_t count, std::size_t, void* data, VkDeviceSize stride, VkQueryResultFlags flags) {
    const AutoreleaseScope released;
    auto* owned = As<QueryPool>(pool);
    As<Device>(device)->queue->WaitEncoded(owned->queued.load(std::memory_order_acquire));
    if ((flags & VK_QUERY_RESULT_PARTIAL_BIT) != 0) throw MetalUnsupported("Metal backend: partial query results are not implemented");
    if (first + count > owned->count) throw std::runtime_error("Metal backend: a query read is out of range");
    const bool wide = (flags & VK_QUERY_RESULT_64_BIT) != 0;
    const bool availability = (flags & VK_QUERY_RESULT_WITH_AVAILABILITY_BIT) != 0;
    VkResult result = VK_SUCCESS;
    for (std::uint32_t i = 0; i < count; ++i) {
        id<MTLCommandBuffer> writer = nil;
        {
            std::lock_guard lock(owned->mutex);
            writer = owned->writers[first + i];
        }
        if (writer != nil && (flags & VK_QUERY_RESULT_WAIT_BIT) != 0) [writer waitUntilCompleted];
        const bool ready = writer != nil && writer.status >= MTLCommandBufferStatusCompleted;
        if (!ready) result = VK_NOT_READY;
        auto* target = static_cast<std::byte*>(data) + i * stride;
        std::uint64_t value = 0;
        if (owned->samples != nil && ready) {
            NSData* resolved = [owned->samples resolveCounterRange:NSMakeRange(first + i, 1)];
            if (resolved != nil && resolved.length >= sizeof(MTLCounterResultTimestamp)) value = static_cast<const MTLCounterResultTimestamp*>(resolved.bytes)->timestamp;
        } else {
            std::memcpy(&value, static_cast<const std::byte*>(owned->results.contents) + (first + i) * 8ull, sizeof(value));
        }
        if (wide) {
            if (ready) std::memcpy(target, &value, 8);
            if (availability) {
                const std::uint64_t flag = ready ? 1 : 0;
                std::memcpy(target + 8, &flag, 8);
            }
        } else {
            const auto narrow = static_cast<std::uint32_t>(value);
            if (ready) std::memcpy(target, &narrow, 4);
            if (availability) {
                const std::uint32_t flag = ready ? 1 : 0;
                std::memcpy(target + 4, &flag, 4);
            }
        }
    }
    if (result == VK_SUCCESS && As<Device>(device)->loopGuard.Stopped()) return VK_ERROR_DEVICE_LOST;
    return result;
}

void VKAPI_CALL CmdBindVertexBuffers(VkCommandBuffer buffer, std::uint32_t first, std::uint32_t count, const VkBuffer* buffers, const VkDeviceSize* offsets) {
    BindVertexBuffers(buffer, first, std::span(buffers, count), std::span(offsets, count));
}

void VKAPI_CALL CmdBindIndexBuffer(VkCommandBuffer buffer, VkBuffer indices, VkDeviceSize offset, VkIndexType type) {
    BindIndexBuffer(buffer, indices, offset, type);
}

void VKAPI_CALL CmdDraw(VkCommandBuffer buffer, std::uint32_t vertices, std::uint32_t instances, std::uint32_t firstVertex, std::uint32_t firstInstance) {
    Draw(buffer, vertices, instances, firstVertex, firstInstance);
}

void VKAPI_CALL CmdDrawIndexed(VkCommandBuffer buffer, std::uint32_t indices, std::uint32_t instances, std::uint32_t firstIndex, std::int32_t vertexOffset, std::uint32_t firstInstance) {
    DrawIndexed(buffer, indices, instances, firstIndex, vertexOffset, firstInstance);
}

void VKAPI_CALL CmdDrawIndirect(VkCommandBuffer buffer, VkBuffer arguments, VkDeviceSize offset, std::uint32_t count, std::uint32_t stride) {
    DrawIndirect(buffer, arguments, offset, count, stride);
}

void VKAPI_CALL CmdDrawIndexedIndirect(VkCommandBuffer buffer, VkBuffer arguments, VkDeviceSize offset, std::uint32_t count, std::uint32_t stride) {
    DrawIndexedIndirect(buffer, arguments, offset, count, stride);
}

void VKAPI_CALL CmdSetViewport(VkCommandBuffer buffer, std::uint32_t first, std::uint32_t count, const VkViewport* viewports) {
    SetViewports(buffer, first, std::span(viewports, count));
}

void VKAPI_CALL CmdSetScissor(VkCommandBuffer buffer, std::uint32_t first, std::uint32_t count, const VkRect2D* scissors) {
    SetScissors(buffer, first, std::span(scissors, count));
}

void VKAPI_CALL CmdSetStencilReference(VkCommandBuffer buffer, VkStencilFaceFlags faces, std::uint32_t reference) {
    SetStencilReference(buffer, faces, reference);
}

void VKAPI_CALL CmdSetStencilCompareMask(VkCommandBuffer buffer, VkStencilFaceFlags faces, std::uint32_t mask) {
    SetStencilCompareMask(buffer, faces, mask);
}

void VKAPI_CALL CmdSetStencilWriteMask(VkCommandBuffer buffer, VkStencilFaceFlags faces, std::uint32_t mask) {
    SetStencilWriteMask(buffer, faces, mask);
}

void VKAPI_CALL CmdSetDepthBias(VkCommandBuffer buffer, float constant, float clamp, float slope) {
    SetDepthBias(buffer, constant, clamp, slope);
}

void VKAPI_CALL CmdSetDepthBounds(VkCommandBuffer buffer, float minimum, float maximum) {
    SetDepthBounds(buffer, minimum, maximum);
}

void VKAPI_CALL CmdSetBlendConstants(VkCommandBuffer buffer, const float constants[4]) {
    std::array<float, 4> values{constants[0], constants[1], constants[2], constants[3]};
    Record(buffer, BlendConstantsRecord{values});
}

struct ClearRequest {
    std::array<VkClearValue, 8> colors{};
    std::uint32_t colorMask = 0;
    bool depth = false;
    bool stencil = false;
    VkClearDepthStencilValue depthStencil{};
};

const char* ColorTypeOf(VkFormat format) {
    if (!IntegerFormat(format)) return "float4";
    return SignedFormat(format) ? "int4" : "uint4";
}

id<MTLRenderPipelineState> ClearPipeline(Device& device, const PassInfo& pass, const ClearRequest& request) {
    std::string source = "#include <metal_stdlib>\nusing namespace metal;\nstruct ClearVertex { float4 position [[position]]; };\n";
    source += "vertex ClearVertex clear_vertex(uint id [[vertex_id]], constant float4* rect [[buffer(0)]]) {\n";
    source += "    float2 corner = float2((id & 1u) ? rect[0].z : rect[0].x, (id & 2u) ? rect[0].w : rect[0].y);\n";
    source += "    ClearVertex out; out.position = float4(corner, rect[1].x, 1.0); return out;\n}\n";
    source += "struct ClearOutput {\n";
    for (std::uint32_t i = 0; i < pass.colorCount; ++i) {
        if ((request.colorMask & (1u << i)) == 0 || pass.colors[i] == VK_FORMAT_UNDEFINED) continue;
        source += std::string("    ") + ColorTypeOf(pass.colors[i]) + " color" + std::to_string(i) + " [[color(" + std::to_string(i) + ")]];\n";
    }
    if (request.depth) source += "    float depth [[depth(any)]];\n";
    source += "    float unused;\n};\n";
    source += "fragment ClearOutput clear_fragment(constant uint4* values [[buffer(0)]]) {\n    ClearOutput out;\n";
    for (std::uint32_t i = 0; i < pass.colorCount; ++i) {
        if ((request.colorMask & (1u << i)) == 0 || pass.colors[i] == VK_FORMAT_UNDEFINED) continue;
        const std::string type = ColorTypeOf(pass.colors[i]);
        const std::string value = "values[" + std::to_string(i) + "]";
        source += "    out.color" + std::to_string(i) + " = " + (type == "float4" ? "as_type<float4>(" + value + ")" : type + "(" + value + ")") + ";\n";
    }
    if (request.depth) source += "    out.depth = as_type<float>(values[8].x);\n";
    source += "    out.unused = 0.0;\n    return out;\n}\n";
    std::string key = source;
    for (std::uint32_t i = 0; i < pass.colorCount; ++i) key += "," + std::to_string(static_cast<int>(pass.colors[i]));
    key += "," + std::to_string(static_cast<int>(pass.depth)) + "," + std::to_string(pass.samples) + (request.stencil ? ",s" : "");
    {
        std::lock_guard lock(device.libraryMutex);
        if (const auto found = device.clearPipelines.find(key); found != device.clearPipelines.end()) return found->second;
    }
    id<MTLLibrary> library = CompileLibrary(device, source);
    MTLRenderPipelineDescriptor* descriptor = [MTLRenderPipelineDescriptor new];
    descriptor.vertexFunction = [library newFunctionWithName:@"clear_vertex"];
    descriptor.fragmentFunction = [library newFunctionWithName:@"clear_fragment"];
    descriptor.rasterSampleCount = pass.samples;
    for (std::uint32_t i = 0; i < pass.colorCount; ++i) {
        if (pass.colors[i] == VK_FORMAT_UNDEFINED) continue;
        descriptor.colorAttachments[i].pixelFormat = PixelFormatOf(pass.colors[i]);
        descriptor.colorAttachments[i].writeMask = (request.colorMask & (1u << i)) != 0 ? MTLColorWriteMaskAll : MTLColorWriteMaskNone;
    }
    if (pass.depth != VK_FORMAT_UNDEFINED) {
        const auto pixel = PixelFormatOf(pass.depth);
        if (pixel != MTLPixelFormatStencil8) descriptor.depthAttachmentPixelFormat = pixel;
        if (pixel == MTLPixelFormatStencil8 || pixel == MTLPixelFormatDepth32Float_Stencil8) descriptor.stencilAttachmentPixelFormat = pixel;
    }
    NSError* error = nil;
    id<MTLRenderPipelineState> state = [device.metal newRenderPipelineStateWithDescriptor:descriptor error:&error];
    if (state == nil) throw std::runtime_error(std::string("Metal backend: clear pipeline creation failed: ") + (error != nil ? error.localizedDescription.UTF8String : "unknown error"));
    std::lock_guard lock(device.libraryMutex);
    return device.clearPipelines.emplace(key, state).first->second;
}

id<MTLDepthStencilState> ClearDepthStencil(Device& device, bool depth, bool stencil) {
    const std::string key = std::string("clear") + (depth ? "d" : "") + (stencil ? "s" : "");
    std::lock_guard lock(device.depthStencilMutex);
    if (const auto found = device.depthStencilStates.find(key); found != device.depthStencilStates.end()) return found->second;
    MTLDepthStencilDescriptor* descriptor = [MTLDepthStencilDescriptor new];
    descriptor.depthCompareFunction = MTLCompareFunctionAlways;
    descriptor.depthWriteEnabled = depth ? YES : NO;
    if (stencil) {
        MTLStencilDescriptor* face = [MTLStencilDescriptor new];
        face.stencilCompareFunction = MTLCompareFunctionAlways;
        face.depthStencilPassOperation = MTLStencilOperationReplace;
        face.readMask = 0xff;
        face.writeMask = 0xff;
        descriptor.frontFaceStencil = face;
        descriptor.backFaceStencil = face;
    }
    id<MTLDepthStencilState> state = [device.metal newDepthStencilStateWithDescriptor:descriptor];
    return device.depthStencilStates.emplace(key, state).first->second;
}

void VKAPI_CALL CmdClearAttachments(VkCommandBuffer buffer, std::uint32_t count, const VkClearAttachment* attachments, std::uint32_t rectCount, const VkClearRect* rects) {
    ClearAttachments(buffer, std::span(attachments, count), std::span(rects, rectCount));
}

id<MTLRenderPipelineState> BlitPipeline(Device& device, MTLPixelFormat target, bool linear) {
    const std::string key = "blit," + std::to_string(static_cast<int>(target)) + (linear ? ",linear" : ",nearest");
    {
        std::lock_guard lock(device.libraryMutex);
        if (const auto found = device.clearPipelines.find(key); found != device.clearPipelines.end()) return found->second;
    }
    std::string source = "#include <metal_stdlib>\nusing namespace metal;\nstruct BlitVertex { float4 position [[position]]; float2 uv; };\n";
    source += "vertex BlitVertex blit_vertex(uint id [[vertex_id]], constant float4* rect [[buffer(0)]]) {\n";
    source += "    float2 corner = float2(float(id & 1u), float((id >> 1u) & 1u));\n";
    source += "    BlitVertex out; out.position = float4(corner.x * 2.0 - 1.0, 1.0 - corner.y * 2.0, 0.0, 1.0);\n";
    source += "    out.uv = mix(rect[0].xy, rect[0].zw, corner); return out;\n}\n";
    source += std::string("constexpr sampler blitSampler(coord::normalized, address::clamp_to_edge, filter::") + (linear ? "linear" : "nearest") + ");\n";
    source += "fragment float4 blit_fragment(BlitVertex in [[stage_in]], texture2d<float> source [[texture(0)]]) { return source.sample(blitSampler, in.uv, level(0.0)); }\n";
    id<MTLLibrary> library = CompileLibrary(device, source);
    MTLRenderPipelineDescriptor* descriptor = [MTLRenderPipelineDescriptor new];
    descriptor.vertexFunction = [library newFunctionWithName:@"blit_vertex"];
    descriptor.fragmentFunction = [library newFunctionWithName:@"blit_fragment"];
    descriptor.colorAttachments[0].pixelFormat = target;
    NSError* error = nil;
    id<MTLRenderPipelineState> state = [device.metal newRenderPipelineStateWithDescriptor:descriptor error:&error];
    if (state == nil) throw std::runtime_error(std::string("Metal backend: blit pipeline creation failed: ") + (error != nil ? error.localizedDescription.UTF8String : "unknown error"));
    std::lock_guard lock(device.libraryMutex);
    return device.clearPipelines.emplace(key, state).first->second;
}

struct BlitRegion {
    id<MTLTexture> source;
    std::uint32_t level;
    std::uint32_t slice;
    std::array<float, 4> uv;
    MTLViewport viewport;
    std::uint32_t width;
    std::uint32_t height;
};

void VKAPI_CALL CmdBlitImage(VkCommandBuffer buffer, VkImage source, VkImageLayout, VkImage destination, VkImageLayout, std::uint32_t count, const VkImageBlit* regions, VkFilter filter) {
    const auto* from = As<Image>(source);
    const auto* to = As<Image>(destination);
    if (from->texture == nil || to->texture == nil) throw std::runtime_error("Metal backend: a blit uses an image without memory");
    if (from->type == VK_IMAGE_TYPE_3D || to->type == VK_IMAGE_TYPE_3D) throw MetalUnsupported("Metal backend: blits of 3D images are not implemented");
    if (IntegerFormat(from->format) || IntegerFormat(to->format) || DepthOrStencil(from->descriptor.pixelFormat) || DepthOrStencil(to->descriptor.pixelFormat)) throw MetalUnsupported("Metal backend: blits of integer, depth or stencil images are not implemented");
    if (filter != VK_FILTER_NEAREST && filter != VK_FILTER_LINEAR) throw MetalUnsupported("Metal backend: blit filter " + std::to_string(static_cast<int>(filter)) + " is not implemented");
    std::vector<BlitRegion> blits;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& region = regions[i];
        if (region.srcSubresource.layerCount != region.dstSubresource.layerCount) throw std::runtime_error("Metal backend: a blit's layer counts differ");
        const auto sourceWidth = std::max(1u, from->extent.width >> region.srcSubresource.mipLevel);
        const auto sourceHeight = std::max(1u, from->extent.height >> region.srcSubresource.mipLevel);
        const auto width = std::max(1u, to->extent.width >> region.dstSubresource.mipLevel);
        const auto height = std::max(1u, to->extent.height >> region.dstSubresource.mipLevel);
        float u0 = static_cast<float>(region.srcOffsets[0].x) / sourceWidth;
        float u1 = static_cast<float>(region.srcOffsets[1].x) / sourceWidth;
        float v0 = static_cast<float>(region.srcOffsets[0].y) / sourceHeight;
        float v1 = static_cast<float>(region.srcOffsets[1].y) / sourceHeight;
        auto x0 = region.dstOffsets[0].x;
        auto x1 = region.dstOffsets[1].x;
        auto y0 = region.dstOffsets[0].y;
        auto y1 = region.dstOffsets[1].y;
        if (x1 < x0) {
            std::swap(x0, x1);
            std::swap(u0, u1);
        }
        if (y1 < y0) {
            std::swap(y0, y1);
            std::swap(v0, v1);
        }
        if (x1 == x0 || y1 == y0) continue;
        for (std::uint32_t layer = 0; layer < region.srcSubresource.layerCount; ++layer) {
            id<MTLTexture> view = [from->texture newTextureViewWithPixelFormat:from->texture.pixelFormat textureType:MTLTextureType2D levels:NSMakeRange(region.srcSubresource.mipLevel, 1) slices:NSMakeRange(region.srcSubresource.baseArrayLayer + layer, 1)];
            blits.push_back({view, region.dstSubresource.mipLevel, region.dstSubresource.baseArrayLayer + layer, {u0, v0, u1, v1}, MTLViewport{static_cast<double>(x0), static_cast<double>(y0), static_cast<double>(x1 - x0), static_cast<double>(y1 - y0), 0, 1}, width, height});
        }
    }
    Record(buffer, [target = to->texture, blits = std::move(blits), linear = filter == VK_FILTER_LINEAR](Encoding& encoding) {
        if (encoding.render != nil) throw std::runtime_error("Metal backend: a blit inside a render pass");
        encoding.End();
        id<MTLRenderPipelineState> pipeline = BlitPipeline(*encoding.device, target.pixelFormat, linear);
        for (const auto& blit : blits) {
            MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
            pass.colorAttachments[0].texture = target;
            pass.colorAttachments[0].level = blit.level;
            pass.colorAttachments[0].slice = blit.slice;
            pass.colorAttachments[0].loadAction = MTLLoadActionLoad;
            pass.colorAttachments[0].storeAction = MTLStoreActionStore;
            pass.renderTargetWidth = blit.width;
            pass.renderTargetHeight = blit.height;
            encoding.NoteWrites();
            id<MTLRenderCommandEncoder> render = [encoding.commands renderCommandEncoderWithDescriptor:pass];
            [render waitForFence:encoding.device->order beforeStages:MTLRenderStageVertex];
            [render setRenderPipelineState:pipeline];
            [render setViewport:blit.viewport];
            [render setVertexBytes:blit.uv.data() length:sizeof(blit.uv) atIndex:0];
            [render setFragmentTexture:blit.source atIndex:0];
            [render drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
            [render updateFence:encoding.device->order afterStages:MTLRenderStageFragment];
            [render endEncoding];
        }
    });
}

void VKAPI_CALL CmdResolveImage(VkCommandBuffer buffer, VkImage source, VkImageLayout, VkImage destination, VkImageLayout, std::uint32_t count, const VkImageResolve* regions) {
    const auto* from = As<Image>(source);
    const auto* to = As<Image>(destination);
    if (from->texture == nil || to->texture == nil) throw std::runtime_error("Metal backend: a resolve uses an image without memory");
    std::vector<MTLRenderPassDescriptor*> passes;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& region = regions[i];
        const auto width = std::max(1u, to->extent.width >> region.dstSubresource.mipLevel);
        const auto height = std::max(1u, to->extent.height >> region.dstSubresource.mipLevel);
        if (region.srcOffset.x != 0 || region.srcOffset.y != 0 || region.dstOffset.x != 0 || region.dstOffset.y != 0 || region.extent.width < width || region.extent.height < height) throw MetalUnsupported("Metal backend: resolving part of an image is not implemented");
        for (std::uint32_t layer = 0; layer < region.srcSubresource.layerCount; ++layer) {
            MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
            pass.colorAttachments[0].texture = from->texture;
            pass.colorAttachments[0].slice = region.srcSubresource.baseArrayLayer + layer;
            pass.colorAttachments[0].loadAction = MTLLoadActionLoad;
            pass.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
            pass.colorAttachments[0].resolveTexture = to->texture;
            pass.colorAttachments[0].resolveLevel = region.dstSubresource.mipLevel;
            pass.colorAttachments[0].resolveSlice = region.dstSubresource.baseArrayLayer + layer;
            passes.push_back(pass);
        }
    }
    Record(buffer, [passes = std::move(passes)](Encoding& encoding) {
        for (MTLRenderPassDescriptor* pass : passes) encoding.Pass(pass);
    });
}

void VKAPI_CALL CmdExecuteCommands(VkCommandBuffer buffer, std::uint32_t count, const VkCommandBuffer* secondaries) {
    ExecuteCommands(buffer, std::span(secondaries, count));
}

void WaitFor(id<MTLCommandBuffer> commands, const Semaphore& semaphore, std::uint64_t value) {
    [commands encodeWaitForEvent:semaphore.event value:value];
}

const char* EncoderStateName(MTLCommandEncoderErrorState state) {
    switch (state) {
    case MTLCommandEncoderErrorStateCompleted: return "completed";
    case MTLCommandEncoderErrorStateAffected: return "affected";
    case MTLCommandEncoderErrorStatePending: return "pending";
    case MTLCommandEncoderErrorStateFaulted: return "faulted";
    default: return "unknown";
    }
}

void ReportFailure(id<MTLCommandBuffer> commands, std::uint32_t waits) {
    const char* description = commands.error.localizedDescription.UTF8String;
    std::string report = std::string("[metal] a command buffer failed and the device is lost: ") + (description != nullptr ? description : "no description");
    report += "; semaphore waits " + std::to_string(waits) + ", " + (commands.GPUStartTime > 0.0 ? "started on the GPU" : "no GPU start time") + "; encoders";
    NSArray<id<MTLCommandBufferEncoderInfo>>* encoders = commands.error.userInfo[MTLCommandBufferEncoderInfoErrorKey];
    if (encoders.count == 0) report += " not reported";
    std::size_t completed = 0;
    for (id<MTLCommandBufferEncoderInfo> encoder in encoders) {
        if (encoder.errorState == MTLCommandEncoderErrorStateCompleted) {
            ++completed;
            continue;
        }
        const char* label = encoder.label.UTF8String;
        report += std::string(" ") + (label != nullptr && *label != 0 ? label : "unnamed") + "=" + EncoderStateName(encoder.errorState);
    }
    if (completed != 0) report += " completed=" + std::to_string(completed);
    std::fprintf(stderr, "%s\n", report.c_str());
}

struct ParkedParts {
    std::atomic<std::uint64_t>& total;
    std::uint64_t count = 0;

    ~ParkedParts() {
        total.fetch_sub(count, std::memory_order_relaxed);
    }
};

struct SubmitPart {
    std::vector<SemaphorePoint> waits;
    std::vector<SemaphorePoint> signals;
    std::vector<std::shared_ptr<const std::vector<Command>>> lists;
    std::vector<id<MTLBuffer>> uploads;
};

void EncodeSubmission(Queue& owner, const std::vector<SubmitPart>& parts, Fence* signaled) {
    auto& device = *owner.device;
    if (owner.flight->lost.load()) throw std::runtime_error("Metal backend: the device is lost");
    device.CommitResidency();
    std::lock_guard lock(owner.mutex);
    id<MTLCommandBuffer> last = nil;
    std::vector<Submission> pending;
    auto& host = owner.host;
    if (host.event == nil) host.event = [device.metal newSharedEvent];
    if (host.sync == nil) host.sync = [device.metal newEvent];
    if (host.sync == nil || host.event == nil) throw std::runtime_error("Metal backend: cannot create the events that order submissions");
    std::erase_if(host.submitted, [](const HostPoint& point) { return point.Signaled(); });
    auto written = host.submitted;
    ParkedParts parked{host.parked};
    for (const auto& part : parts) {
        id<MTLCommandBuffer> commands = NewCommands(device.commands);
        Submission submission;
        submission.commands = commands;
        for (const auto& wait : part.waits) {
            WaitFor(commands, *wait.semaphore, wait.value);
            submission.waits.push_back(wait);
        }
        Encoding encoding;
        encoding.device = &device;
        encoding.commands = commands;
        encoding.host = &host;
        encoding.parked = &parked.count;
        encoding.earlier = written;
        std::vector<id<MTLBuffer>> uploads = part.uploads;
        for (const auto& list : part.lists) EncodeCommands(encoding, *list);
        encoding.End();
        commands = encoding.commands;
        submission.commands = commands;
        submission.parts = std::move(encoding.parts);
        uploads.insert(uploads.end(), encoding.transient.begin(), encoding.transient.end());
        if (encoding.wrote) {
            const auto end = host.NextEnd(device.metal);
            if (end.event == nil) throw std::runtime_error("Metal backend: cannot create a submission's end event");
            [commands encodeSignalEvent:end.event value:end.value];
            if (encoding.awaitedEarlier) {
                host.covered += written.size();
                written.clear();
            }
            written.push_back(end);
            submission.written = end;
        }
        for (const auto& signal : part.signals) {
            [commands encodeSignalEvent:signal.semaphore->event value:signal.value];
            submission.signals.push_back(signal);
        }
        const auto lists = part.lists;
        [commands addCompletedHandler:^(id<MTLCommandBuffer>) {
            (void)uploads;
            (void)lists;
        }];
        pending.push_back(std::move(submission));
        last = commands;
    }
    if (signaled != nullptr) {
        if (last == nil) {
            last = NewCommands(device.commands);
            [last addCompletedHandler:^(id<MTLCommandBuffer>) { SignalFence(signaled); }];
            pending.push_back({last, {}, {}});
        } else {
            [last addCompletedHandler:^(id<MTLCommandBuffer>) { SignalFence(signaled); }];
        }
    }
    for (auto& submission : pending) {
        const auto parts = submission.parts.size();
        owner.Submit(std::move(submission));
        parked.count -= parts;
        ++host.submissions;
    }
    host.submitted = std::move(written);
    ShaderRecompiler::ReportShaderRoutes();
    if (HostOrder::Counted() && std::chrono::steady_clock::now() - host.reported >= std::chrono::seconds(5)) host.Report();
}

VkResult VKAPI_CALL QueueSubmit(VkQueue queue, std::uint32_t count, const VkSubmitInfo* submits, VkFence fence) {
    const AutoreleaseScope released;
    auto& owner = *As<Queue>(queue);
    owner.RethrowFailure();
    if (owner.flight->lost.load()) return VK_ERROR_DEVICE_LOST;
    auto parts = std::make_shared<std::vector<SubmitPart>>(count);
    std::vector<QueryPool*> pools;
    {
        std::lock_guard lock(owner.resolveMutex);
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto& submit = submits[i];
            auto& part = (*parts)[i];
            const auto* timeline = FindIn<VkTimelineSemaphoreSubmitInfo>(submit.pNext, VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO);
            for (std::uint32_t w = 0; w < submit.waitSemaphoreCount; ++w) {
                auto& semaphore = *As<Semaphore>(submit.pWaitSemaphores[w]);
                part.waits.push_back({&semaphore, semaphore.timeline ? timeline->pWaitSemaphoreValues[w] : semaphore.binaryValue});
            }
            for (std::uint32_t b = 0; b < submit.commandBufferCount; ++b) {
                const auto& buffer = *As<CommandBuffer>(submit.pCommandBuffers[b]);
                part.lists.push_back(buffer.commands);
                pools.insert(pools.end(), buffer.pools.begin(), buffer.pools.end());
                part.uploads.insert(part.uploads.end(), buffer.uploads.begin(), buffer.uploads.end());
            }
            for (std::uint32_t s = 0; s < submit.signalSemaphoreCount; ++s) {
                auto& semaphore = *As<Semaphore>(submit.pSignalSemaphores[s]);
                part.signals.push_back({&semaphore, semaphore.timeline ? timeline->pSignalSemaphoreValues[s] : ++semaphore.binaryValue});
            }
        }
    }
    Fence* signaled = fence != VK_NULL_HANDLE ? As<Fence>(fence) : nullptr;
    if (signaled != nullptr) {
        std::lock_guard fenceLock(signaled->mutex);
        signaled->signaled = false;
        ++signaled->pending;
    }
    const auto order = owner.Enqueue({[&owner, parts, signaled] { EncodeSubmission(owner, *parts, signaled); }, signaled});
    for (auto* pool : pools) pool->queued.store(order, std::memory_order_release);
    return VK_SUCCESS;
}

bool EncodesInline() {
    static const bool inlined = std::getenv("APS5_METAL_ENCODE_INLINE") != nullptr;
    return inlined;
}

constexpr std::size_t QueuedSubmissions = 256;

}

void Queue::RunEncoder() {
    pthread_setname_np("metal encoder");
    for (;;) {
        Job job;
        {
            std::unique_lock lock(jobsMutex);
            jobsWake.wait(lock, [&] { return jobsStop || !jobs.empty(); });
            if (jobs.empty()) return;
            job = std::move(jobs.front());
            jobs.pop_front();
            jobRunning = true;
        }
        jobsSpace.notify_one();
        @autoreleasepool {
            if (failed.load() && job.fence == nullptr) {
                try {
                    job.run();
                } catch (const std::exception&) {
                }
            } else if (failed.load()) {
                SignalFence(job.fence);
            } else {
                try {
                    job.run();
                } catch (const std::exception& error) {
                    std::fprintf(stderr, "[metal] encoding a submission failed and the device is lost: %s\n", error.what());
                    {
                        std::lock_guard lock(jobsMutex);
                        failure = std::current_exception();
                    }
                    failed.store(true);
                    flight->lost.store(true);
                    if (job.fence != nullptr) SignalFence(job.fence);
                    flight->landed.notify_all();
                }
            }
        }
        {
            std::lock_guard lock(jobsMutex);
            jobRunning = false;
            ++encoded;
        }
        jobsIdle.notify_all();
        jobsSpace.notify_all();
    }
}

std::uint64_t Queue::Enqueue(Job job) {
    if (EncodesInline()) {
        job.run();
        return 0;
    }
    std::uint64_t order = 0;
    {
        std::unique_lock lock(jobsMutex);
        if (!encoder.joinable()) encoder = std::thread([this] { RunEncoder(); });
        jobsSpace.wait(lock, [&] { return jobs.size() < QueuedSubmissions || failed.load(); });
        jobs.push_back(std::move(job));
        order = ++enqueued;
    }
    jobsWake.notify_one();
    return order;
}

void Queue::WaitEncoded(std::uint64_t through) {
    if (EncodesInline() || through == 0) return;
    std::unique_lock lock(jobsMutex);
    jobsIdle.wait(lock, [&] { return encoded >= through || failed.load(); });
}

void Queue::Drain() {
    if (EncodesInline()) return;
    std::unique_lock lock(jobsMutex);
    jobsIdle.wait(lock, [&] { return jobs.empty() && !jobRunning; });
}

void Queue::RethrowFailure() {
    if (!failed.load()) return;
    std::exception_ptr stored;
    {
        std::lock_guard lock(jobsMutex);
        stored = failure;
    }
    if (stored) std::rethrow_exception(stored);
}

void Queue::StopEncoder() {
    {
        std::lock_guard lock(jobsMutex);
        jobsStop = true;
    }
    jobsWake.notify_all();
    if (encoder.joinable()) encoder.join();
}

Queue::~Queue() {
    StopEncoder();
}

namespace {

VkResult Settle(Queue& queue) {
    queue.Drain();
    auto& flight = *queue.flight;
    std::unique_lock lock(flight.mutex);
    flight.landed.wait(lock, [&] { return flight.count == 0 || (flight.lost.load() && flight.count == flight.held); });
    return flight.lost.load() ? VK_ERROR_DEVICE_LOST : VK_SUCCESS;
}

VkResult WaitIdle(Queue& queue) {
    queue.RethrowFailure();
    const auto settled = Settle(queue);
    return queue.device->loopGuard.Stopped() ? VK_ERROR_DEVICE_LOST : settled;
}

VkResult VKAPI_CALL QueueWaitIdle(VkQueue queue) {
    return WaitIdle(*As<Queue>(queue));
}

VkResult VKAPI_CALL DeviceWaitIdle(VkDevice device) {
    return WaitIdle(*As<Device>(device)->queue);
}

}
FanDraws VulkanOnMetalFanDraws() {
    return {FanDrawsByCount.load(std::memory_order_relaxed), FanDrawsIndexed.load(std::memory_order_relaxed), FanDrawsIndirect.load(std::memory_order_relaxed)};
}

bool VulkanOnMetalImageShape(VkImage image, ImageShape& shape) {
    if (image == VK_NULL_HANDLE) return false;
    const auto* object = As<Image>(image);
    if (object->texture == nil) return false;
    Block block;
    try {
        block = BlockOf(object->format, VK_IMAGE_ASPECT_COLOR_BIT);
    } catch (const std::exception&) {
        return false;
    }
    if (block.width != 1 || block.height != 1 || block.bytes == 0) return false;
    shape = {object->format, object->type, object->extent, object->levels, object->layers, block.bytes};
    return true;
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
    use("vkCmdCopyBufferToImage", reinterpret_cast<PFN_vkVoidFunction>(&CmdCopyBufferToImage));
    use("vkCmdCopyImageToBuffer", reinterpret_cast<PFN_vkVoidFunction>(&CmdCopyImageToBuffer));
    use("vkCmdCopyImage", reinterpret_cast<PFN_vkVoidFunction>(&CmdCopyImage));
    use("vkCmdClearColorImage", reinterpret_cast<PFN_vkVoidFunction>(&CmdClearColorImage));
    use("vkCmdClearDepthStencilImage", reinterpret_cast<PFN_vkVoidFunction>(&CmdClearDepthStencilImage));
    use("vkCmdBeginRenderPass", reinterpret_cast<PFN_vkVoidFunction>(&CmdBeginRenderPass));
    use("vkCmdEndRenderPass", reinterpret_cast<PFN_vkVoidFunction>(&CmdEndRenderPass));
    use("vkCmdBindVertexBuffers", reinterpret_cast<PFN_vkVoidFunction>(&CmdBindVertexBuffers));
    use("vkCmdBindIndexBuffer", reinterpret_cast<PFN_vkVoidFunction>(&CmdBindIndexBuffer));
    use("vkCmdDraw", reinterpret_cast<PFN_vkVoidFunction>(&CmdDraw));
    use("vkCmdDrawIndexed", reinterpret_cast<PFN_vkVoidFunction>(&CmdDrawIndexed));
    use("vkCmdDrawIndirect", reinterpret_cast<PFN_vkVoidFunction>(&CmdDrawIndirect));
    use("vkCmdDrawIndexedIndirect", reinterpret_cast<PFN_vkVoidFunction>(&CmdDrawIndexedIndirect));
    use("vkCmdSetViewport", reinterpret_cast<PFN_vkVoidFunction>(&CmdSetViewport));
    use("vkCmdSetScissor", reinterpret_cast<PFN_vkVoidFunction>(&CmdSetScissor));
    use("vkCmdSetStencilReference", reinterpret_cast<PFN_vkVoidFunction>(&CmdSetStencilReference));
    use("vkCmdSetStencilCompareMask", reinterpret_cast<PFN_vkVoidFunction>(&CmdSetStencilCompareMask));
    use("vkCmdSetStencilWriteMask", reinterpret_cast<PFN_vkVoidFunction>(&CmdSetStencilWriteMask));
    use("vkCmdSetDepthBias", reinterpret_cast<PFN_vkVoidFunction>(&CmdSetDepthBias));
    use("vkCmdSetDepthBounds", reinterpret_cast<PFN_vkVoidFunction>(&CmdSetDepthBounds));
    use("vkCmdSetBlendConstants", reinterpret_cast<PFN_vkVoidFunction>(&CmdSetBlendConstants));
    use("vkCmdClearAttachments", reinterpret_cast<PFN_vkVoidFunction>(&CmdClearAttachments));
    use("vkCmdDispatchBase", reinterpret_cast<PFN_vkVoidFunction>(&CmdDispatchBase));
    use("vkCreateQueryPool", reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_vkCreateQueryPool>(&CreateQueryPool)));
    use("vkDestroyQueryPool", reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_vkDestroyQueryPool>(&DestroyQueryPool)));
    use("vkCmdResetQueryPool", reinterpret_cast<PFN_vkVoidFunction>(&CmdResetQueryPool));
    use("vkCmdBeginQuery", reinterpret_cast<PFN_vkVoidFunction>(&CmdBeginQuery));
    use("vkCmdEndQuery", reinterpret_cast<PFN_vkVoidFunction>(&CmdEndQuery));
    use("vkCmdWriteTimestamp", reinterpret_cast<PFN_vkVoidFunction>(&CmdWriteTimestamp));
    use("vkCmdCopyQueryPoolResults", reinterpret_cast<PFN_vkVoidFunction>(&CmdCopyQueryPoolResults));
    use("vkGetQueryPoolResults", reinterpret_cast<PFN_vkVoidFunction>(&GetQueryPoolResults));
    use("vkCmdBlitImage", reinterpret_cast<PFN_vkVoidFunction>(&CmdBlitImage));
    use("vkCmdResolveImage", reinterpret_cast<PFN_vkVoidFunction>(&CmdResolveImage));
    use("vkCmdExecuteCommands", reinterpret_cast<PFN_vkVoidFunction>(&CmdExecuteCommands));
    use("vkQueueSubmit", reinterpret_cast<PFN_vkVoidFunction>(&QueueSubmit));
    use("vkQueueWaitIdle", reinterpret_cast<PFN_vkVoidFunction>(&QueueWaitIdle));
    use("vkDeviceWaitIdle", reinterpret_cast<PFN_vkVoidFunction>(&DeviceWaitIdle));
}

bool HostOrder::Counted() {
    static const bool counted = std::getenv("APS5_COUNT_LABEL_ORDER") != nullptr;
    return counted;
}

HostPoint HostOrder::NextEnd(id<MTLDevice> metal) {
    auto end = std::ranges::find_if(ends, &HostPoint::Signaled);
    if (end == ends.end()) {
        id<MTLEvent> created = [metal newEvent];
        if (created == nil) return {};
        end = ends.insert(ends.end(), {created, 0, nullptr});
    }
    ++end->value;
    end->done = std::make_shared<std::atomic<bool>>(false);
    return *end;
}

void HostOrder::Report() {
    reported = std::chrono::steady_clock::now();
    std::fprintf(stderr, "[metal] label order: %llu labels, %llu events before a label (%llu after another label only), %llu waits for an earlier submission (%llu more stood behind a later one), %llu submissions; %llu command buffers split at a label, %llu labels kept in their buffer\n", static_cast<unsigned long long>(labels), static_cast<unsigned long long>(ordered), static_cast<unsigned long long>(orderedAfterLabel), static_cast<unsigned long long>(awaited), static_cast<unsigned long long>(covered), static_cast<unsigned long long>(submissions), static_cast<unsigned long long>(splits), static_cast<unsigned long long>(unsplit));
}

HostOrder::~HostOrder() {
    if (Counted() && submissions != 0) Report();
}

void Queue::Submit(Submission submission) {
    {
        std::lock_guard lock(heldMutex);
        for (const auto& earlier : held) {
            for (const auto& wait : earlier.waits) {
                if (wait.semaphore->committedSignal >= wait.value || wait.semaphore->event.signaledValue >= wait.value) continue;
                const bool signaledHere = std::ranges::any_of(submission.signals, [&](const SemaphorePoint& signal) { return signal.semaphore == wait.semaphore && signal.value >= wait.value; });
                if (signaledHere) throw MetalUnsupported("Metal backend: a submission that waits for a semaphore value a later submission signals is not implemented");
            }
        }
    }
    {
        std::lock_guard lock(flight->mutex);
        ++flight->count;
        ++flight->held;
    }
    const auto tracked = flight;
    const auto waits = static_cast<std::uint32_t>(submission.waits.size());
    const auto written = submission.written;
    std::vector<std::pair<std::shared_ptr<SemaphoreProgress>, std::uint64_t>> reached;
    for (const auto& signal : submission.signals) reached.emplace_back(signal.semaphore->progress, signal.value);
    [submission.commands addCompletedHandler:^(id<MTLCommandBuffer> done) {
        if (done.status == MTLCommandBufferStatusError && !tracked->lost.exchange(true)) ReportFailure(done, waits);
        if (written.done != nullptr) written.done->store(true, std::memory_order_release);
        {
            std::lock_guard lock(tracked->mutex);
            --tracked->count;
        }
        tracked->landed.notify_all();
        if (done.status != MTLCommandBufferStatusError) {
            for (const auto& [progress, value] : reached) progress->Reach(value);
        }
    }];
    {
        std::lock_guard lock(heldMutex);
        held.push_back(std::move(submission));
    }
    CommitReady();
}

void Queue::CommitReady() {
    std::lock_guard lock(heldMutex);
    while (!held.empty()) {
        if (flight->lost.load()) return;
        const bool ready = std::ranges::all_of(held.front().waits, [](const SemaphorePoint& wait) {
            return wait.semaphore->committedSignal >= wait.value || wait.semaphore->event.signaledValue >= wait.value;
        });
        if (!ready) return;
        const auto submission = std::move(held.front());
        held.pop_front();
        for (const auto& signal : submission.signals) signal.semaphore->committedSignal = std::max(signal.semaphore->committedSignal, signal.value);
        {
            std::lock_guard flightLock(flight->mutex);
            --flight->held;
        }
        for (id<MTLCommandBuffer> part : submission.parts) [part commit];
        host.parked.fetch_sub(submission.parts.size(), std::memory_order_relaxed);
        [submission.commands commit];
    }
}

VkResult SettleQueue(Queue& queue) {
    return Settle(queue);
}


void PipelineBarrier(VkCommandBuffer commands, VkPipelineStageFlags sourceStages, VkPipelineStageFlags destinationStages, std::span<const VkMemoryBarrier> memory, std::span<const VkBufferMemoryBarrier> buffers, std::span<const VkImageMemoryBarrier> images) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->pipelineBarrier != nullptr && hooks->pipelineBarrier(commands, sourceStages, destinationStages, memory, buffers, images)) return;
    Barrier(commands);
}

void CopyBufferToImage(VkCommandBuffer commands, VkBuffer source, VkImage destination, std::span<const VkBufferImageCopy> regions) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->copyBufferToImage != nullptr && hooks->copyBufferToImage(commands, source, destination, regions)) return;
    CmdCopyBufferToImage(commands, source, destination, VK_IMAGE_LAYOUT_GENERAL, static_cast<std::uint32_t>(regions.size()), regions.data());
}

void CopyImageToBuffer(VkCommandBuffer commands, VkImage source, VkBuffer destination, std::span<const VkBufferImageCopy> regions) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->copyImageToBuffer != nullptr && hooks->copyImageToBuffer(commands, source, destination, regions)) return;
    CmdCopyImageToBuffer(commands, source, VK_IMAGE_LAYOUT_GENERAL, destination, static_cast<std::uint32_t>(regions.size()), regions.data());
}

void CopyImage(VkCommandBuffer commands, VkImage source, VkImage destination, std::span<const VkImageCopy> regions) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->copyImage != nullptr && hooks->copyImage(commands, source, destination, regions)) return;
    CmdCopyImage(commands, source, VK_IMAGE_LAYOUT_GENERAL, destination, VK_IMAGE_LAYOUT_GENERAL, static_cast<std::uint32_t>(regions.size()), regions.data());
}

void BlitImage(VkCommandBuffer commands, VkImage source, VkImage destination, std::span<const VkImageBlit> regions, VkFilter filter) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->blitImage != nullptr && hooks->blitImage(commands, source, destination, regions, filter)) return;
    CmdBlitImage(commands, source, VK_IMAGE_LAYOUT_GENERAL, destination, VK_IMAGE_LAYOUT_GENERAL, static_cast<std::uint32_t>(regions.size()), regions.data(), filter);
}

void ResolveImage(VkCommandBuffer commands, VkImage source, VkImage destination, std::span<const VkImageResolve> regions) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->resolveImage != nullptr && hooks->resolveImage(commands, source, destination, regions)) return;
    CmdResolveImage(commands, source, VK_IMAGE_LAYOUT_GENERAL, destination, VK_IMAGE_LAYOUT_GENERAL, static_cast<std::uint32_t>(regions.size()), regions.data());
}

void ClearColorImage(VkCommandBuffer commands, VkImage image, const VkClearColorValue& color, std::span<const VkImageSubresourceRange> ranges) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->clearColorImage != nullptr && hooks->clearColorImage(commands, image, color, ranges)) return;
    CmdClearColorImage(commands, image, VK_IMAGE_LAYOUT_GENERAL, &color, static_cast<std::uint32_t>(ranges.size()), ranges.data());
}

void ClearDepthStencilImage(VkCommandBuffer commands, VkImage image, const VkClearDepthStencilValue& value, std::span<const VkImageSubresourceRange> ranges) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->clearDepthStencilImage != nullptr && hooks->clearDepthStencilImage(commands, image, value, ranges)) return;
    CmdClearDepthStencilImage(commands, image, VK_IMAGE_LAYOUT_GENERAL, &value, static_cast<std::uint32_t>(ranges.size()), ranges.data());
}

void BindPipeline(VkCommandBuffer commands, VkPipelineBindPoint point, VkPipeline pipeline) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->bindPipeline != nullptr && hooks->bindPipeline(commands, point, pipeline)) return;
    CheckBindPoint(point);
    auto* bound = As<Pipeline>(pipeline);
    if (point == VK_PIPELINE_BIND_POINT_GRAPHICS) {
        auto& recording = *As<CommandBuffer>(commands);
        recording.graphicsPipeline = bound;
    }
    Record(commands, PipelineRecord{bound, point});
}

void BindDescriptorSets(VkCommandBuffer commands, VkPipelineBindPoint point, std::uint32_t first, std::span<const VkDescriptorSet> sets) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->bindDescriptorSets != nullptr && hooks->bindDescriptorSets(commands, point, first, sets)) return;
    const auto count = static_cast<std::uint32_t>(sets.size());
    CheckBindPoint(point);
    if (first + count > MaxDescriptorSets) throw std::runtime_error("Metal backend: too many descriptor sets bound");
    std::array<std::pair<id<MTLBuffer>, NSUInteger>, MaxDescriptorSets> bound{};
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto* set = As<DescriptorSet>(sets[i]);
        bound[i] = set == nullptr ? std::pair<id<MTLBuffer>, NSUInteger>{nil, 0} : std::pair<id<MTLBuffer>, NSUInteger>{set->pool->storage, set->offset};
    }
    if (count <= InlineSets) {
        SetsRecord record{point, first, count};
        for (std::uint32_t i = 0; i < count; ++i) record.bound[i] = bound[i];
        Record(commands, std::move(record));
        return;
    }
    Record(commands, [point, first, count, bound](Encoding& encoding) {
        auto& bindings = BindingsOf(encoding, point);
        for (std::uint32_t i = 0; i < count; ++i) {
            bindings.sets[first + i] = bound[i].first;
            bindings.offsets[first + i] = bound[i].second;
            bindings.pushed[first + i].clear();
            bindings.pushedSizes[first + i] = nil;
        }
        bindings.dirty = true;
    });
}

void PushDescriptorSet(VkCommandBuffer commands, VkPipelineBindPoint point, VkPipelineLayout layout, std::uint32_t set, std::span<const VkWriteDescriptorSet> writes) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->pushDescriptorSet != nullptr && hooks->pushDescriptorSet(commands, point, layout, set, writes)) return;
    CheckBindPoint(point);
    const auto& setLayout = As<PipelineLayout>(layout)->sets.at(set);
    std::vector<std::uint64_t> slots(std::max<std::uint32_t>(setLayout.slots, 1u));
    setLayout.WriteImmutable(slots.data());
    std::vector<std::uint32_t> sizes(setLayout.buffers ? slots.size() : 0);
    for (const auto& write : writes) WriteDescriptors(setLayout, slots.data(), setLayout.buffers ? sizes.data() : nullptr, write);
    id<MTLBuffer> sizeBuffer = nil;
    if (setLayout.buffers) {
        const auto [scratch, offset] = Scratch(*As<CommandBuffer>(commands), sizes.size() * sizeof(std::uint32_t));
        std::memcpy(static_cast<std::byte*>(scratch.contents) + offset, sizes.data(), sizes.size() * sizeof(std::uint32_t));
        slots[setLayout.sizesSlot] = scratch.gpuAddress + offset;
        sizeBuffer = scratch;
    }
    Record(commands, [point, set, slots = std::move(slots), sizeBuffer](Encoding& encoding) {
        auto& bindings = BindingsOf(encoding, point);
        bindings.pushed[set] = slots;
        bindings.pushedSizes[set] = sizeBuffer;
        bindings.dirty = true;
    });
}

void PushConstants(VkCommandBuffer commands, std::uint32_t offset, std::span<const std::byte> bytes) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->pushConstants != nullptr && hooks->pushConstants(commands, offset, bytes)) return;
    if (offset + bytes.size() > 4096) throw std::runtime_error("Metal backend: push constants exceed 4096 bytes");
    if (bytes.size() <= InlinePush) {
        PushRecord record{offset, static_cast<std::uint32_t>(bytes.size())};
        std::memcpy(record.bytes.data(), bytes.data(), bytes.size());
        Record(commands, std::move(record));
        return;
    }
    Record(commands, LargePushRecord{offset, std::vector<std::byte>(bytes.begin(), bytes.end())});
}

void Dispatch(VkCommandBuffer commands, std::uint32_t baseX, std::uint32_t baseY, std::uint32_t baseZ, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->dispatch != nullptr && hooks->dispatch(commands, baseX, baseY, baseZ, x, y, z)) return;
    if (x == 0 || y == 0 || z == 0) return;
    Record(commands, [=](Encoding& encoding) {
        encoding.PrepareDispatch();
        encoding.DispatchBase(baseX, baseY, baseZ, x, y, z);
        [encoding.compute dispatchThreadgroups:MTLSizeMake(x, y, z) threadsPerThreadgroup:encoding.computePipeline->workgroup];
    });
}

void DispatchIndirect(VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->dispatchIndirect != nullptr && hooks->dispatchIndirect(commands, arguments, offset)) return;
    const auto located = Located(arguments, offset);
    Record(commands, [located](Encoding& encoding) {
        encoding.PrepareDispatch();
        encoding.DispatchBase(0, 0, 0, 1, 1, 1);
        [encoding.compute dispatchThreadgroupsWithIndirectBuffer:located.first indirectBufferOffset:located.second threadsPerThreadgroup:encoding.computePipeline->workgroup];
    });
}

static void Attach(MTLRenderPassAttachmentDescriptor* attachment, const PassTarget& target, VkAttachmentLoadOp load, VkAttachmentStoreOp store) {
    const auto* view = As<ImageView>(target.view);
    attachment.texture = view->attachment != nil ? view->attachment : view->texture;
    attachment.level = 0;
    attachment.slice = 0;
    if (view->image->type == VK_IMAGE_TYPE_3D) attachment.depthPlane = view->range.baseArrayLayer;
    attachment.loadAction = LoadOf(load);
    attachment.storeAction = StoreOf(store);
}

static MTLClearColor ClearColorOf(VkFormat format, const VkClearColorValue& value) {
    if (IntegerFormat(format) && SignedFormat(format)) return MTLClearColorMake(value.int32[0], value.int32[1], value.int32[2], value.int32[3]);
    if (IntegerFormat(format)) return MTLClearColorMake(value.uint32[0], value.uint32[1], value.uint32[2], value.uint32[3]);
    return MTLClearColorMake(value.float32[0], value.float32[1], value.float32[2], value.float32[3]);
}

static void RecordPass(VkCommandBuffer buffer, const PassTargets& targets, VkSubpassContents contents) {
    const AutoreleaseScope released;
    if (contents != VK_SUBPASS_CONTENTS_INLINE && contents != VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS) throw MetalUnsupported("Metal backend: render pass contents " + std::to_string(static_cast<int>(contents)) + " are not implemented");
    PassInfo info;
    if (targets.colors.size() > info.colors.size()) throw MetalUnsupported("Metal backend: a pass with " + std::to_string(targets.colors.size()) + " color targets");
    info.width = targets.width;
    info.height = targets.height;
    info.colorCount = static_cast<std::uint32_t>(targets.colors.size());
    MTLRenderPassDescriptor* descriptor = [MTLRenderPassDescriptor renderPassDescriptor];
    descriptor.renderTargetWidth = targets.width;
    descriptor.renderTargetHeight = targets.height;
    if (targets.layers > 1) descriptor.renderTargetArrayLength = targets.layers;
    descriptor.defaultRasterSampleCount = targets.samples;
    bool bare = true;
    for (std::size_t i = 0; i < targets.colors.size(); ++i) {
        const auto& target = targets.colors[i];
        if (target.view == VK_NULL_HANDLE) continue;
        auto* color = descriptor.colorAttachments[i];
        Attach(color, target, target.load, target.store);
        if (target.resolve != VK_NULL_HANDLE) {
            if (IntegerFormat(target.format)) throw MetalUnsupported("Metal backend: resolving integer color attachments is not implemented");
            const auto* resolve = As<ImageView>(target.resolve);
            color.resolveTexture = resolve->attachment != nil ? resolve->attachment : resolve->texture;
            color.resolveLevel = 0;
            color.resolveSlice = 0;
            color.storeAction = color.storeAction == MTLStoreActionStore ? MTLStoreActionStoreAndMultisampleResolve : MTLStoreActionMultisampleResolve;
        }
        if (target.load == VK_ATTACHMENT_LOAD_OP_CLEAR) color.clearColor = ClearColorOf(target.format, target.clear.color);
        info.colors[i] = target.format;
        info.samples = targets.samples;
        bare = false;
    }
    if (targets.depth.view != VK_NULL_HANDLE) {
        const auto pixel = PixelFormatOf(targets.depth.format);
        if (pixel != MTLPixelFormatStencil8) {
            Attach(descriptor.depthAttachment, targets.depth, targets.depth.load, targets.depth.store);
            if (targets.depth.load == VK_ATTACHMENT_LOAD_OP_CLEAR) descriptor.depthAttachment.clearDepth = targets.depth.clear.depthStencil.depth;
        }
        if (pixel == MTLPixelFormatStencil8 || pixel == MTLPixelFormatDepth32Float_Stencil8) {
            Attach(descriptor.stencilAttachment, targets.depth, targets.stencilLoad, targets.stencilStore);
            if (targets.stencilLoad == VK_ATTACHMENT_LOAD_OP_CLEAR) descriptor.stencilAttachment.clearStencil = targets.depth.clear.depthStencil.stencil;
        }
        info.depth = targets.depth.format;
        info.samples = targets.samples;
        bare = false;
    }
    auto& recording = *As<CommandBuffer>(buffer);
    if (recording.activeQuery != nullptr) AttachVisibility(descriptor, *recording.activeQuery);
    recording.openPass = descriptor;
    recording.openPassBare = bare;
    recording.barePassSamples = 0;
    Record(buffer, PassBeginRecord{descriptor, info});
}

void BeginPass(VkCommandBuffer buffer, const PassTargets& targets, VkSubpassContents contents) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->beginPass != nullptr && hooks->beginPass(buffer, targets, contents)) return;
    RecordPass(buffer, targets, contents);
}

void BeginRenderPass(VkCommandBuffer buffer, const VkRenderPassBeginInfo& begin, VkSubpassContents contents) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->beginRenderPass != nullptr && hooks->beginRenderPass(buffer, begin, contents)) return;
    const auto& pass = *As<RenderPass>(begin.renderPass);
    const auto& framebuffer = *As<Framebuffer>(begin.framebuffer);
    const bool fullArea = begin.renderArea.offset.x == 0 && begin.renderArea.offset.y == 0 && begin.renderArea.extent.width >= framebuffer.width && begin.renderArea.extent.height >= framebuffer.height;
    const auto cleared = [&](VkAttachmentLoadOp load) {
        if (load == VK_ATTACHMENT_LOAD_OP_CLEAR && !fullArea) throw MetalUnsupported("Metal backend: clearing a partial render area is not implemented");
        return load;
    };
    PassTargets targets;
    targets.width = framebuffer.width;
    targets.height = framebuffer.height;
    targets.layers = framebuffer.layers;
    if (!pass.attachments.empty()) targets.samples = pass.attachments.front().samples;
    std::vector<PassTarget> colors(pass.colors.size());
    const auto target = [&](std::uint32_t index) {
        const auto& attachment = pass.attachments.at(index);
        PassTarget made{framebuffer.views.at(index), attachment.format, attachment.loadOp, attachment.storeOp};
        if (begin.pClearValues != nullptr && index < begin.clearValueCount) made.clear = begin.pClearValues[index];
        targets.samples = attachment.samples;
        return made;
    };
    for (std::size_t i = 0; i < pass.colors.size(); ++i) {
        if (pass.colors[i] == VK_ATTACHMENT_UNUSED) continue;
        colors[i] = target(pass.colors[i]);
        cleared(colors[i].load);
        if (pass.resolves[i] == VK_ATTACHMENT_UNUSED) continue;
        if (!fullArea) throw MetalUnsupported("Metal backend: resolving a partial render area is not implemented");
        colors[i].resolve = framebuffer.views.at(pass.resolves[i]);
    }
    targets.colors = colors;
    if (pass.depth != VK_ATTACHMENT_UNUSED) {
        const auto& attachment = pass.attachments[pass.depth];
        const auto pixel = PixelFormatOf(attachment.format);
        targets.depth = target(pass.depth);
        targets.stencilLoad = attachment.stencilLoadOp;
        targets.stencilStore = attachment.stencilStoreOp;
        if (pixel != MTLPixelFormatStencil8) cleared(targets.depth.load);
        if (pixel == MTLPixelFormatStencil8 || pixel == MTLPixelFormatDepth32Float_Stencil8) cleared(targets.stencilLoad);
    }
    RecordPass(buffer, targets, contents);
}

void EndRenderPass(VkCommandBuffer buffer) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->endRenderPass != nullptr && hooks->endRenderPass(buffer)) return;
    As<CommandBuffer>(buffer)->openPass = nil;
    Record(buffer, PassEndRecord{});
}

void BindVertexBuffers(VkCommandBuffer buffer, std::uint32_t first, std::span<const VkBuffer> buffers, std::span<const VkDeviceSize> offsets) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->bindVertexBuffers != nullptr && hooks->bindVertexBuffers(buffer, first, buffers, offsets)) return;
    const auto count = static_cast<std::uint32_t>(buffers.size());
    if (first + count > MaxVertexBindings) throw MetalUnsupported("Metal backend: vertex binding out of range");
    if (count <= InlineVertexBuffers) {
        VertexBuffersRecord record{first, count};
        for (std::uint32_t i = 0; i < count; ++i) record.bound[i] = buffers[i] == VK_NULL_HANDLE ? std::pair<id<MTLBuffer>, NSUInteger>{nil, 0} : Located(buffers[i], offsets[i]);
        Record(buffer, std::move(record));
        return;
    }
    std::vector<std::pair<id<MTLBuffer>, NSUInteger>> bound;
    for (std::uint32_t i = 0; i < count; ++i) bound.push_back(buffers[i] == VK_NULL_HANDLE ? std::pair<id<MTLBuffer>, NSUInteger>{nil, 0} : Located(buffers[i], offsets[i]));
    Record(buffer, [first, bound = std::move(bound)](Encoding& encoding) {
        for (std::size_t i = 0; i < bound.size(); ++i) {
            encoding.vertexBuffers[first + i] = bound[i];
            encoding.vertexDirty |= 1u << (first + i);
        }
    });
}

void BindIndexBuffer(VkCommandBuffer buffer, VkBuffer indices, std::uint64_t offset, VkIndexType type) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->bindIndexBuffer != nullptr && hooks->bindIndexBuffer(buffer, indices, offset, type)) return;
    if (type != VK_INDEX_TYPE_UINT16 && type != VK_INDEX_TYPE_UINT32) throw MetalUnsupported("Metal backend: index type " + std::to_string(static_cast<int>(type)) + " is not implemented");
    const auto located = Located(indices, offset);
    const auto metalType = type == VK_INDEX_TYPE_UINT16 ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32;
    Record(buffer, IndexBufferRecord{located.first, located.second, metalType});
}

void Draw(VkCommandBuffer buffer, std::uint32_t vertices, std::uint32_t instances, std::uint32_t firstVertex, std::uint32_t firstInstance) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->draw != nullptr && hooks->draw(buffer, vertices, instances, firstVertex, firstInstance)) return;
    if (vertices == 0 || instances == 0) return;
    MatchBarePassSamples(buffer);
    Record(buffer, DrawRecord{vertices, instances, firstVertex, firstInstance});
}

void DrawIndexed(VkCommandBuffer buffer, std::uint32_t indices, std::uint32_t instances, std::uint32_t firstIndex, std::int32_t vertexOffset, std::uint32_t firstInstance) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->drawIndexed != nullptr && hooks->drawIndexed(buffer, indices, instances, firstIndex, vertexOffset, firstInstance)) return;
    if (indices == 0 || instances == 0) return;
    MatchBarePassSamples(buffer);
    Record(buffer, DrawIndexedRecord{indices, instances, firstIndex, vertexOffset, firstInstance});
}

void DrawIndirect(VkCommandBuffer buffer, VkBuffer arguments, std::uint64_t offset, std::uint32_t count, std::uint32_t stride) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->drawIndirect != nullptr && hooks->drawIndirect(buffer, arguments, offset, count, stride)) return;
    MatchBarePassSamples(buffer);
    const auto located = Located(arguments, offset);
    Record(buffer, [=](Encoding& encoding) {
        if (encoding.graphicsPipeline != nullptr && encoding.graphicsPipeline->tessellation) {
            for (std::uint32_t i = 0; i < count; ++i) encoding.DrawTessellatedIndirect(located.first, located.second + i * stride);
            return;
        }
        if (encoding.graphicsPipeline != nullptr && encoding.graphicsPipeline->rectList) {
            encoding.DrawRectsIndirect(located.first, located.second, count, stride);
            return;
        }
        if (encoding.graphicsPipeline != nullptr && encoding.graphicsPipeline->fan) {
            for (std::uint32_t i = 0; i < count; ++i) encoding.DrawFanIndirect(located.first, located.second + i * stride);
            return;
        }
        if (!encoding.PrepareDraw()) return;
        for (std::uint32_t i = 0; i < count; ++i) [encoding.render drawPrimitives:encoding.graphicsPipeline->primitive indirectBuffer:located.first indirectBufferOffset:located.second + i * stride];
    });
}

void DrawIndexedIndirect(VkCommandBuffer buffer, VkBuffer arguments, std::uint64_t offset, std::uint32_t count, std::uint32_t stride) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->drawIndexedIndirect != nullptr && hooks->drawIndexedIndirect(buffer, arguments, offset, count, stride)) return;
    MatchBarePassSamples(buffer);
    const auto located = Located(arguments, offset);
    Record(buffer, [=](Encoding& encoding) {
        if (encoding.graphicsPipeline != nullptr && encoding.graphicsPipeline->tessellation) throw MetalUnsupported("Metal backend: indexed indirect tessellated draws are not implemented");
        if (encoding.graphicsPipeline != nullptr && encoding.graphicsPipeline->fan) throw MetalUnsupported("Metal backend: indexed indirect triangle fans are not implemented");
        if (encoding.graphicsPipeline != nullptr && encoding.graphicsPipeline->rectList) throw MetalUnsupported("Metal backend: indexed indirect rect lists are not implemented");
        if (!encoding.PrepareDraw()) return;
        for (std::uint32_t i = 0; i < count; ++i) [encoding.render drawIndexedPrimitives:encoding.graphicsPipeline->primitive indexType:encoding.indexType indexBuffer:encoding.indexBuffer indexBufferOffset:encoding.indexOffset indirectBuffer:located.first indirectBufferOffset:located.second + i * stride];
    });
}

void SetViewports(VkCommandBuffer buffer, std::uint32_t first, std::span<const VkViewport> viewports) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setViewports != nullptr && hooks->setViewports(buffer, first, viewports)) return;
    const auto count = static_cast<std::uint32_t>(viewports.size());
    if (first != 0 || count != 1) throw MetalUnsupported("Metal backend: several viewports are not implemented");
    const auto viewport = viewports[0];
    Record(buffer, ViewportRecord{viewport});
}

void SetScissors(VkCommandBuffer buffer, std::uint32_t first, std::span<const VkRect2D> scissors) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setScissors != nullptr && hooks->setScissors(buffer, first, scissors)) return;
    const auto count = static_cast<std::uint32_t>(scissors.size());
    if (first != 0 || count != 1) throw MetalUnsupported("Metal backend: several scissors are not implemented");
    const auto scissor = scissors[0];
    Record(buffer, ScissorRecord{scissor});
}

void SetStencilReference(VkCommandBuffer buffer, VkStencilFaceFlags faces, std::uint32_t reference) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setStencilReference != nullptr && hooks->setStencilReference(buffer, faces, reference)) return;
    Record(buffer, StencilRecord{StencilRecord::Reference, faces, reference});
}

void SetStencilCompareMask(VkCommandBuffer buffer, VkStencilFaceFlags faces, std::uint32_t mask) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setStencilCompareMask != nullptr && hooks->setStencilCompareMask(buffer, faces, mask)) return;
    Record(buffer, StencilRecord{StencilRecord::Compare, faces, mask});
}

void SetStencilWriteMask(VkCommandBuffer buffer, VkStencilFaceFlags faces, std::uint32_t mask) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setStencilWriteMask != nullptr && hooks->setStencilWriteMask(buffer, faces, mask)) return;
    Record(buffer, StencilRecord{StencilRecord::Write, faces, mask});
}

void SetDepthBias(VkCommandBuffer buffer, float constant, float clamp, float slope) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setDepthBias != nullptr && hooks->setDepthBias(buffer, constant, clamp, slope)) return;
    Record(buffer, DepthBiasRecord{constant, clamp, slope});
}

void SetDepthBounds(VkCommandBuffer buffer, float minimum, float maximum) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setDepthBounds != nullptr && hooks->setDepthBounds(buffer, minimum, maximum)) return;
    Record(buffer, DepthBoundsRecord{minimum, maximum});
}

void ClearAttachments(VkCommandBuffer buffer, std::span<const VkClearAttachment> attachments, std::span<const VkClearRect> rects) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->clearAttachments != nullptr && hooks->clearAttachments(buffer, attachments, rects)) return;
    const auto count = static_cast<std::uint32_t>(attachments.size());
    ClearRequest request;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& attachment = attachments[i];
        if ((attachment.aspectMask & VK_IMAGE_ASPECT_COLOR_BIT) != 0 && attachment.colorAttachment < request.colors.size()) {
            request.colorMask |= 1u << attachment.colorAttachment;
            request.colors[attachment.colorAttachment] = attachment.clearValue;
        }
        if ((attachment.aspectMask & VK_IMAGE_ASPECT_DEPTH_BIT) != 0) {
            request.depth = true;
            request.depthStencil.depth = attachment.clearValue.depthStencil.depth;
        }
        if ((attachment.aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT) != 0) {
            request.stencil = true;
            request.depthStencil.stencil = attachment.clearValue.depthStencil.stencil;
        }
    }
    std::vector<VkClearRect> regions(rects.begin(), rects.end());
    for (const auto& region : regions) {
        if (region.baseArrayLayer != 0 || region.layerCount != 1) throw MetalUnsupported("Metal backend: clearing attachment layers is not implemented");
    }
    Record(buffer, [request, regions = std::move(regions)](Encoding& encoding) {
        if (encoding.render == nil) throw std::runtime_error("Metal backend: vkCmdClearAttachments outside a render pass");
        auto& pass = encoding.pass;
        ClearRequest effective = request;
        if (pass.depth == VK_FORMAT_UNDEFINED) {
            effective.depth = false;
            effective.stencil = false;
        } else {
            const auto pixel = PixelFormatOf(pass.depth);
            if (pixel == MTLPixelFormatStencil8) effective.depth = false;
            if (pixel != MTLPixelFormatStencil8 && pixel != MTLPixelFormatDepth32Float_Stencil8) effective.stencil = false;
        }
        std::array<std::array<std::uint32_t, 4>, 9> values{};
        for (std::uint32_t i = 0; i < 8; ++i) std::memcpy(values[i].data(), &effective.colors[i].color, sizeof(values[i]));
        std::memcpy(values[8].data(), &effective.depthStencil.depth, sizeof(float));
        [encoding.render setRenderPipelineState:ClearPipeline(*encoding.device, pass, effective)];
        [encoding.render setDepthStencilState:ClearDepthStencil(*encoding.device, effective.depth, effective.stencil)];
        [encoding.render setStencilReferenceValue:effective.depthStencil.stencil];
        [encoding.render setCullMode:MTLCullModeNone];
        [encoding.render setTriangleFillMode:MTLTriangleFillModeFill];
        [encoding.render setDepthBias:0 slopeScale:0 clamp:0];
        if (@available(macOS 26.0, *)) [encoding.render setDepthTestMinBound:0.0f maxBound:1.0f];
        [encoding.render setViewport:MTLViewport{0, 0, static_cast<double>(pass.width), static_cast<double>(pass.height), 0, 1}];
        [encoding.render setFragmentBytes:values.data() length:sizeof(values) atIndex:0];
        for (const auto& region : regions) {
            const auto x0 = std::clamp<std::int64_t>(region.rect.offset.x, 0, pass.width);
            const auto y0 = std::clamp<std::int64_t>(region.rect.offset.y, 0, pass.height);
            const auto x1 = std::clamp<std::int64_t>(static_cast<std::int64_t>(region.rect.offset.x) + region.rect.extent.width, 0, pass.width);
            const auto y1 = std::clamp<std::int64_t>(static_cast<std::int64_t>(region.rect.offset.y) + region.rect.extent.height, 0, pass.height);
            if (x1 <= x0 || y1 <= y0) continue;
            [encoding.render setScissorRect:MTLScissorRect{static_cast<NSUInteger>(x0), static_cast<NSUInteger>(y0), static_cast<NSUInteger>(x1 - x0), static_cast<NSUInteger>(y1 - y0)}];
            const std::array<float, 8> rect{-1.0f, -1.0f, 1.0f, 1.0f, effective.depthStencil.depth, 0.0f, 0.0f, 0.0f};
            [encoding.render setVertexBytes:rect.data() length:sizeof(rect) atIndex:0];
            [encoding.render drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
        }
        encoding.graphicsDirty = true;
        encoding.stateDirty = true;
        encoding.graphicsBindings.dirty = true;
        encoding.vertexDirty = ~0u;
    });
}

void ExecuteCommands(VkCommandBuffer buffer, std::span<const VkCommandBuffer> secondaries) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->executeCommands != nullptr && hooks->executeCommands(buffer, secondaries)) return;
    const auto count = static_cast<std::uint32_t>(secondaries.size());
    for (std::uint32_t i = 0; i < count; ++i) {
        auto& primary = *As<CommandBuffer>(buffer);
        const auto& recorded = *As<CommandBuffer>(secondaries[i]);
        if (recorded.continuesPass && primary.openPass == nil) throw std::runtime_error("Metal backend: a secondary command buffer that continues a render pass was executed outside one");
        if (!recorded.continuesPass && primary.openPass != nil) throw std::runtime_error("Metal backend: a secondary command buffer outside a render pass was executed inside one");
        if (recorded.barePassSamples != 0 && primary.openPassBare) NoteBarePassSamples(primary, recorded.barePassSamples);
        primary.pools.insert(primary.pools.end(), recorded.pools.begin(), recorded.pools.end());
        const std::shared_ptr<const std::vector<Command>> secondary = recorded.commands;
        Record(buffer, [secondary](Encoding& encoding) { EncodeCommands(encoding, *secondary); });
    }
}

void BeginRendering(VkCommandBuffer commands, const VkRenderingInfo& rendering) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->beginRendering != nullptr && hooks->beginRendering(commands, rendering)) return;
    throw MetalUnsupported("Metal backend: vkCmdBeginRenderingKHR is not implemented");
}

void EndRendering(VkCommandBuffer commands) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->endRendering != nullptr && hooks->endRendering(commands)) return;
    throw MetalUnsupported("Metal backend: vkCmdEndRenderingKHR is not implemented");
}

void DrawMeshTasks(VkCommandBuffer commands, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->drawMeshTasks != nullptr && hooks->drawMeshTasks(commands, x, y, z)) return;
    throw MetalUnsupported("Metal backend: vkCmdDrawMeshTasksEXT is not implemented");
}

void DrawMeshTasksIndirect(VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, std::uint32_t count, std::uint32_t stride) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->drawMeshTasksIndirect != nullptr && hooks->drawMeshTasksIndirect(commands, arguments, offset, count, stride)) return;
    throw MetalUnsupported("Metal backend: vkCmdDrawMeshTasksIndirectEXT is not implemented");
}

void DrawIndirectCount(VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, VkBuffer counts, std::uint64_t countOffset, std::uint32_t maximum, std::uint32_t stride) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->drawIndirectCount != nullptr && hooks->drawIndirectCount(commands, arguments, offset, counts, countOffset, maximum, stride)) return;
    throw MetalUnsupported("Metal backend: vkCmdDrawIndirectCountKHR is not implemented");
}

void DrawIndexedIndirectCount(VkCommandBuffer commands, VkBuffer arguments, std::uint64_t offset, VkBuffer counts, std::uint64_t countOffset, std::uint32_t maximum, std::uint32_t stride) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->drawIndexedIndirectCount != nullptr && hooks->drawIndexedIndirectCount(commands, arguments, offset, counts, countOffset, maximum, stride)) return;
    throw MetalUnsupported("Metal backend: vkCmdDrawIndexedIndirectCountKHR is not implemented");
}

void SetCullMode(VkCommandBuffer commands, VkCullModeFlags mode) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setCullMode != nullptr && hooks->setCullMode(commands, mode)) return;
    throw MetalUnsupported("Metal backend: vkCmdSetCullModeEXT is not implemented");
}

void SetFrontFace(VkCommandBuffer commands, VkFrontFace face) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setFrontFace != nullptr && hooks->setFrontFace(commands, face)) return;
    throw MetalUnsupported("Metal backend: vkCmdSetFrontFaceEXT is not implemented");
}

void SetDepthTestEnable(VkCommandBuffer commands, VkBool32 enable) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setDepthTestEnable != nullptr && hooks->setDepthTestEnable(commands, enable)) return;
    throw MetalUnsupported("Metal backend: vkCmdSetDepthTestEnableEXT is not implemented");
}

void SetDepthBiasEnable(VkCommandBuffer commands, VkBool32 enable) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setDepthBiasEnable != nullptr && hooks->setDepthBiasEnable(commands, enable)) return;
    throw MetalUnsupported("Metal backend: vkCmdSetDepthBiasEnableEXT is not implemented");
}

void SetDepthWriteEnable(VkCommandBuffer commands, VkBool32 enable) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setDepthWriteEnable != nullptr && hooks->setDepthWriteEnable(commands, enable)) return;
    throw MetalUnsupported("Metal backend: vkCmdSetDepthWriteEnableEXT is not implemented");
}

void SetDepthCompareOp(VkCommandBuffer commands, VkCompareOp compare) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setDepthCompareOp != nullptr && hooks->setDepthCompareOp(commands, compare)) return;
    throw MetalUnsupported("Metal backend: vkCmdSetDepthCompareOpEXT is not implemented");
}

void SetDepthBoundsTestEnable(VkCommandBuffer commands, VkBool32 enable) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setDepthBoundsTestEnable != nullptr && hooks->setDepthBoundsTestEnable(commands, enable)) return;
    throw MetalUnsupported("Metal backend: vkCmdSetDepthBoundsTestEnableEXT is not implemented");
}

void SetStencilTestEnable(VkCommandBuffer commands, VkBool32 enable) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setStencilTestEnable != nullptr && hooks->setStencilTestEnable(commands, enable)) return;
    throw MetalUnsupported("Metal backend: vkCmdSetStencilTestEnableEXT is not implemented");
}

void SetStencilOp(VkCommandBuffer commands, VkStencilFaceFlags faces, VkStencilOp failOp, VkStencilOp passOp, VkStencilOp depthFailOp, VkCompareOp compareOp) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setStencilOp != nullptr && hooks->setStencilOp(commands, faces, failOp, passOp, depthFailOp, compareOp)) return;
    throw MetalUnsupported("Metal backend: vkCmdSetStencilOpEXT is not implemented");
}

void SetColorWriteMasks(VkCommandBuffer commands, std::uint32_t first, std::span<const VkColorComponentFlags> masks) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->setColorWriteMasks != nullptr && hooks->setColorWriteMasks(commands, first, masks)) return;
    throw MetalUnsupported("Metal backend: vkCmdSetColorWriteMaskEXT is not implemented");
}

void MemoryBarrier(VkCommandBuffer commands, VkPipelineStageFlags sourceStages, VkPipelineStageFlags destinationStages, VkAccessFlags sourceAccess, VkAccessFlags destinationAccess) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->memoryBarrier != nullptr && hooks->memoryBarrier(commands, sourceStages, destinationStages, sourceAccess, destinationAccess)) return;
    Barrier(commands);
}

VkResult CreateQueryPool(VkDevice device, VkQueryType type, std::uint32_t count, VkQueryPool& pool) {
    if (VkResult result = VK_SUCCESS; Hooked<&TestHooks::createQueryPool>(device, type, count, pool, result)) return result;
    VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = type;
    info.queryCount = count;
    return CreateQueryPool(device, &info, nullptr, &pool);
}

void DestroyQueryPool(VkDevice device, VkQueryPool pool) {
    if (Hooked<&TestHooks::destroyQueryPool>(device, pool)) return;
    DestroyQueryPool(device, pool, nullptr);
}

VkResult QueryPoolResults(VkDevice device, VkQueryPool pool, std::uint32_t first, std::uint32_t count, std::span<std::byte> data, std::uint64_t stride, VkQueryResultFlags flags) {
    if (VkResult result = VK_SUCCESS; Hooked<&TestHooks::queryPoolResults>(device, pool, first, count, data, stride, flags, result)) return result;
    const std::uint64_t entry = ((flags & VK_QUERY_RESULT_64_BIT) != 0 ? 8u : 4u) * ((flags & VK_QUERY_RESULT_WITH_AVAILABILITY_BIT) != 0 ? 2u : 1u);
    if (count != 0 && (stride < entry || (count - 1) * stride + entry > data.size())) throw std::invalid_argument("Metal backend: query results do not fit the given bytes");
    return GetQueryPoolResults(device, pool, first, count, data.size(), data.data(), stride, flags);
}

void ResetQueryPool(VkCommandBuffer commands, VkQueryPool pool, std::uint32_t first, std::uint32_t count) {
    if (Hooked<&TestHooks::resetQueryPool>(commands, pool, first, count)) return;
    CmdResetQueryPool(commands, pool, first, count);
}

void BeginQuery(VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query, bool precise) {
    if (Hooked<&TestHooks::beginQuery>(commands, pool, query, precise)) return;
    CmdBeginQuery(commands, pool, query, precise ? static_cast<VkQueryControlFlags>(VK_QUERY_CONTROL_PRECISE_BIT) : 0u);
}

void EndQuery(VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query) {
    if (Hooked<&TestHooks::endQuery>(commands, pool, query)) return;
    CmdEndQuery(commands, pool, query);
}

void WriteTimestamp(VkCommandBuffer commands, VkQueryPool pool, std::uint32_t query) {
    if (Hooked<&TestHooks::writeTimestamp>(commands, pool, query)) return;
    CmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, query);
}

void CopyQueryPoolResults(VkCommandBuffer commands, VkQueryPool pool, std::uint32_t first, std::uint32_t count, VkBuffer destination, std::uint64_t offset, std::uint64_t stride, VkQueryResultFlags flags) {
    if (Hooked<&TestHooks::copyQueryPoolResults>(commands, pool, first, count, destination, offset, stride, flags)) return;
    CmdCopyQueryPoolResults(commands, pool, first, count, destination, offset, stride, flags);
}

void CopyBuffer(VkCommandBuffer commands, VkBuffer source, VkBuffer destination, std::span<const VkBufferCopy> copies) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->copyBuffer != nullptr && hooks->copyBuffer(commands, source, destination, copies)) return;
    std::vector<std::tuple<id<MTLBuffer>, NSUInteger, id<MTLBuffer>, NSUInteger, NSUInteger>> located;
    located.reserve(copies.size());
    for (const auto& copy : copies) {
        const auto from = Located(source, copy.srcOffset);
        const auto to = Located(destination, copy.dstOffset);
        located.emplace_back(from.first, from.second, to.first, to.second, static_cast<NSUInteger>(copy.size));
    }
    Record(commands, [located = std::move(located)](Encoding& encoding) {
        auto blit = encoding.Blit();
        for (const auto& [from, fromOffset, to, toOffset, size] : located) [blit copyFromBuffer:from sourceOffset:fromOffset toBuffer:to destinationOffset:toOffset size:size];
    });
}

void CopyBuffer(VkCommandBuffer commands, VkBuffer source, std::uint64_t from, VkBuffer destination, std::uint64_t to, std::uint64_t bytes) {
    const VkBufferCopy copy{from, to, bytes};
    CopyBuffer(commands, source, destination, std::span(&copy, 1));
}

void FillBuffer(VkCommandBuffer commands, VkBuffer destination, std::uint64_t offset, std::uint64_t bytes, std::uint32_t word) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->fillBuffer != nullptr && hooks->fillBuffer(commands, destination, offset, bytes, word)) return;
    const auto* bound = As<Buffer>(destination);
    if (bytes == ToEnd) bytes = (bound->size - offset) & ~std::uint64_t{3};
    const auto located = Located(destination, offset);
    const auto byte = static_cast<std::uint8_t>(word);
    if (word == byte * 0x01010101u) {
        Record(commands, [located, bytes, byte](Encoding& encoding) {
            [encoding.Blit() fillBuffer:located.first range:NSMakeRange(located.second, static_cast<NSUInteger>(bytes)) value:byte];
        });
        return;
    }
    auto* owner = As<CommandBuffer>(commands);
    std::vector<std::uint32_t> words(static_cast<std::size_t>(bytes / 4), word);
    id<MTLBuffer> upload = [owner->device->metal newBufferWithBytes:words.data() length:std::max<NSUInteger>(words.size() * 4, 4) options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked];
    owner->uploads.push_back(upload);
    Record(commands, [located, bytes, upload](Encoding& encoding) {
        [encoding.Blit() copyFromBuffer:upload sourceOffset:0 toBuffer:located.first destinationOffset:located.second size:static_cast<NSUInteger>(bytes)];
    });
}

void UpdateBuffer(VkCommandBuffer commands, VkBuffer destination, std::uint64_t offset, std::span<const std::byte> bytes) {
    if (const auto* hooks = ActiveTestHooks(); hooks != nullptr && hooks->updateBuffer != nullptr && hooks->updateBuffer(commands, destination, offset, bytes)) return;
    auto* owner = As<CommandBuffer>(commands);
    const auto located = Located(destination, offset);
    id<MTLBuffer> upload = [owner->device->metal newBufferWithBytes:bytes.data() length:static_cast<NSUInteger>(bytes.size()) options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked];
    owner->uploads.push_back(upload);
    const bool label = As<Buffer>(destination)->memory->imported;
    const auto size = static_cast<NSUInteger>(bytes.size());
    Record(commands, [located, size, upload, label](Encoding& encoding) {
        if (label) {
            encoding.StoreLabel(upload, located.first, located.second, size);
            return;
        }
        [encoding.Blit() copyFromBuffer:upload sourceOffset:0 toBuffer:located.first destinationOffset:located.second size:size];
    });
}

void BindArguments(VkCommandBuffer commands, VkPipelineBindPoint point, std::uint32_t index, const ArgumentSlice& slice) {
    CheckBindPoint(point);
    if (index >= MaxDescriptorSets) throw std::runtime_error("Metal backend: an argument slice is bound past the last set");
    SetsRecord record{point, index, 1};
    record.bound[0] = slice ? std::pair<id<MTLBuffer>, NSUInteger>{slice.chunk->buffer, slice.offset} : std::pair<id<MTLBuffer>, NSUInteger>{nil, 0};
    Record(commands, std::move(record));
}

}
