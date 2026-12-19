#include "prx/libSceAgcDriver/Execution/include/MetalDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/ColorTargetLayout.hpp"

#import <Metal/Metal.h>
#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace AgcDriver::Metal {

namespace {

[[noreturn]] void Unsupported(const std::string& what) {
    throw MetalUnsupported("Metal backend: " + what + " is not implemented");
}

void Expect(bool condition, const std::string& what) {
    if (!condition) Unsupported(what);
}

struct FunctionKey {
    ShaderRecompiler::ShaderStage stage;
    std::vector<std::uint32_t> words;
    bool operator==(const FunctionKey&) const = default;
};

struct FunctionKeyHash {
    std::size_t operator()(const FunctionKey& key) const {
        std::uint64_t hash = 0xcbf29ce484222325ull ^ static_cast<std::uint64_t>(key.stage);
        for (const auto word : key.words) hash = (hash ^ word) * 0x100000001b3ull;
        return static_cast<std::size_t>(hash);
    }
};

MTLPixelFormat PixelFormatOf(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM:
        return MTLPixelFormatRGBA8Unorm;
    case VK_FORMAT_R8G8B8A8_SRGB:
        return MTLPixelFormatRGBA8Unorm_sRGB;
    case VK_FORMAT_B8G8R8A8_UNORM:
        return MTLPixelFormatBGRA8Unorm;
    case VK_FORMAT_B8G8R8A8_SRGB:
        return MTLPixelFormatBGRA8Unorm_sRGB;
    default:
        Unsupported("color target format " + std::to_string(static_cast<int>(format)));
    }
}

MTLColorWriteMask WriteMaskOf(VkColorComponentFlags mask) {
    MTLColorWriteMask result = MTLColorWriteMaskNone;
    if ((mask & VK_COLOR_COMPONENT_R_BIT) != 0) result |= MTLColorWriteMaskRed;
    if ((mask & VK_COLOR_COMPONENT_G_BIT) != 0) result |= MTLColorWriteMaskGreen;
    if ((mask & VK_COLOR_COMPONENT_B_BIT) != 0) result |= MTLColorWriteMaskBlue;
    if ((mask & VK_COLOR_COMPONENT_A_BIT) != 0) result |= MTLColorWriteMaskAlpha;
    return result;
}

struct PendingTarget {
    std::uint64_t address;
    std::size_t bytes;
    std::size_t rowBytes;
    VkFormat format;
    VkExtent2D extent;
    id<MTLTexture> texture;
};

bool Overlaps(const PendingTarget& target, std::uint64_t address, std::size_t bytes) {
    return address < target.address + target.bytes && target.address < address + bytes;
}

}

struct MetalDevice::Objects {
    id<MTLDevice> device = nil;
    id<MTLCommandQueue> queue = nil;
    std::mutex lock;
    std::unordered_map<FunctionKey, id<MTLFunction>, FunctionKeyHash> functions;
    std::map<std::tuple<void*, void*, MTLPixelFormat, MTLColorWriteMask>, id<MTLRenderPipelineState>> pipelines;
    std::vector<PendingTarget> pending;
    id<MTLCommandBuffer> last = nil;
    std::uint64_t librariesBuilt = 0;
    std::uint64_t pipelinesBuilt = 0;

    id<MTLFunction> function(const Graphics::CompiledShader& shader) {
        Expect(shader.program != nullptr && !shader.program->spirv.empty(), "a shader stage without SPIR-V");
        FunctionKey key{shader.stage, shader.program->spirv.Copy()};
        if (const auto found = functions.find(key); found != functions.end()) return found->second;
        const auto msl = TranslateShader(key.words, shader.stage);
        Expect(!msl.bindsResources, "a shader that binds descriptors, push constants or vertex attributes");
        NSError* error = nil;
        MTLCompileOptions* options = [MTLCompileOptions new];
        options.languageVersion = MTLLanguageVersion3_0;
        id<MTLLibrary> library = [device newLibraryWithSource:[NSString stringWithUTF8String:msl.source.c_str()] options:options error:&error];
        if (library == nil) throw std::runtime_error(std::string("Metal backend: MSL compile failed: ") + (error != nil ? error.localizedDescription.UTF8String : "unknown error"));
        id<MTLFunction> result = [library newFunctionWithName:[NSString stringWithUTF8String:msl.entryPoint.c_str()]];
        if (result == nil) throw std::runtime_error("Metal backend: the compiled MSL has no function " + msl.entryPoint);
        ++librariesBuilt;
        functions.emplace(std::move(key), result);
        return result;
    }

    id<MTLRenderPipelineState> pipeline(id<MTLFunction> vertex, id<MTLFunction> fragment, MTLPixelFormat format, MTLColorWriteMask mask) {
        const auto key = std::make_tuple((__bridge void*)vertex, (__bridge void*)fragment, format, mask);
        if (const auto found = pipelines.find(key); found != pipelines.end()) return found->second;
        MTLRenderPipelineDescriptor* descriptor = [MTLRenderPipelineDescriptor new];
        descriptor.vertexFunction = vertex;
        descriptor.fragmentFunction = fragment;
        descriptor.colorAttachments[0].pixelFormat = format;
        descriptor.colorAttachments[0].writeMask = mask;
        descriptor.colorAttachments[0].blendingEnabled = NO;
        NSError* error = nil;
        id<MTLRenderPipelineState> state = [device newRenderPipelineStateWithDescriptor:descriptor error:&error];
        if (state == nil) throw std::runtime_error(std::string("Metal backend: render pipeline creation failed: ") + (error != nil ? error.localizedDescription.UTF8String : "unknown error"));
        ++pipelinesBuilt;
        pipelines.emplace(key, state);
        return state;
    }

    void finish() {
        if (last != nil) {
            [last waitUntilCompleted];
            if (last.status == MTLCommandBufferStatusError) {
                const std::string reason = last.error != nil ? last.error.localizedDescription.UTF8String : "unknown error";
                last = nil;
                pending.clear();
                throw std::runtime_error("Metal backend: command buffer failed: " + reason);
            }
            last = nil;
        }
        for (const auto& target : pending) {
            [target.texture getBytes:reinterpret_cast<void*>(target.address) bytesPerRow:target.rowBytes fromRegion:MTLRegionMake2D(0, 0, target.extent.width, target.extent.height) mipmapLevel:0];
        }
        pending.clear();
    }

    id<MTLTexture> target(const Graphics::ColorTarget& color) {
        Expect(color.tileMode == Graphics::ColorTileMode::Linear, "a tiled color target");
        Expect(color.elementBytes == 4, "a color target whose elements are not 4 bytes");
        Expect(color.componentMapping == 0xe4u, "a swizzled color target");
        Expect(color.packing == ShaderRecompiler::ColorExportPacking::None, "a packed color export");
        Expect(color.dccAddress == 0 && color.chainDccAddress == 0, "a DCC-compressed color target");
        Expect(color.cmaskAddress == 0 && !color.fmaskCompression && color.eqaaFragments == 0, "a CMASK, FMASK or EQAA color target");
        Expect(color.mip == 0 && color.mipCount == 1 && !color.mipTail, "a mipmapped color target");
        Expect(color.surfaceExtent.width == 0 || (color.surfaceExtent.width == color.extent.width && color.surfaceExtent.height == color.extent.height), "a color target inside a larger surface");
        const auto format = PixelFormatOf(color.format);
        const Graphics::ColorTargetLayout layout(color.extent.width, color.extent.height, color.tileMode, color.elementBytes);
        const std::size_t rowBytes = static_cast<std::size_t>(layout.BlocksPerRow()) * color.elementBytes;
        const std::size_t bytes = rowBytes * (color.extent.height - 1u) + static_cast<std::size_t>(color.extent.width) * color.elementBytes;
        Expect(color.bytes >= bytes, "a color target smaller than its extent");
        for (const auto& existing : pending) {
            if (existing.address == color.address && existing.rowBytes == rowBytes && existing.format == color.format && existing.extent.width == color.extent.width && existing.extent.height == color.extent.height) return existing.texture;
        }
        if (std::any_of(pending.begin(), pending.end(), [&](const PendingTarget& existing) { return Overlaps(existing, color.address, bytes); })) finish();
        MTLTextureDescriptor* descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:color.extent.width height:color.extent.height mipmapped:NO];
        descriptor.usage = MTLTextureUsageRenderTarget;
        descriptor.storageMode = MTLStorageModeShared;
        id<MTLTexture> texture = [device newTextureWithDescriptor:descriptor];
        if (texture == nil) throw std::runtime_error("Metal backend: color target texture allocation failed");
        [texture replaceRegion:MTLRegionMake2D(0, 0, color.extent.width, color.extent.height) mipmapLevel:0 withBytes:reinterpret_cast<const void*>(color.address) bytesPerRow:rowBytes];
        pending.push_back({color.address, bytes, rowBytes, color.format, color.extent, texture});
        return texture;
    }
};

MetalDevice::MetalDevice() : objects(std::make_unique<Objects>()) {
    @autoreleasepool {
        objects->device = MTLCreateSystemDefaultDevice();
        if (objects->device == nil) throw MetalUnavailable("Metal backend: no Metal device");
        objects->queue = [objects->device newCommandQueue];
        if (objects->queue == nil) throw MetalUnavailable("Metal backend: no Metal command queue");
    }
}

MetalDevice::~MetalDevice() {
    try {
        WaitIdle();
    } catch (...) {
    }
}

std::string MetalDevice::DeviceName() const {
    return objects->device.name.UTF8String;
}

std::uint64_t MetalDevice::LibrariesBuilt() const {
    std::lock_guard guard(objects->lock);
    return objects->librariesBuilt;
}

std::uint64_t MetalDevice::PipelinesBuilt() const {
    std::lock_guard guard(objects->lock);
    return objects->pipelinesBuilt;
}

void MetalDevice::WaitIdle() {
    std::lock_guard guard(objects->lock);
    @autoreleasepool {
        objects->finish();
    }
}

void MetalDevice::Draw(const Graphics::State& state, const Pm4::DrawParameters& draw, std::span<const Graphics::CompiledShader> shaders) {
    Expect(state.stages.path == Graphics::ShaderPath::Vertex && !state.stages.mesh && !state.stages.tessellation, "a shader path other than vertex and pixel");
    const Graphics::CompiledShader* vertexShader = nullptr;
    const Graphics::CompiledShader* fragmentShader = nullptr;
    for (const auto& shader : shaders) {
        if (shader.stage == ShaderRecompiler::ShaderStage::Vertex && vertexShader == nullptr) vertexShader = &shader;
        else if (shader.stage == ShaderRecompiler::ShaderStage::Fragment && fragmentShader == nullptr) fragmentShader = &shader;
        else Unsupported("a draw whose stages are not one vertex and one pixel shader");
    }
    Expect(vertexShader != nullptr && fragmentShader != nullptr, "a draw without both a vertex and a pixel shader");
    Expect(state.hasColorTarget && state.colors.size() == 1, "a draw without exactly one color target");
    Expect(!state.depth && !state.depthTest && !state.depthWrite && !state.stencilTest && !state.depthBoundsTest && !state.depthBias, "depth and stencil");
    Expect(state.topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST && !state.rectList && !state.quadList, "a primitive type other than triangle lists");
    Expect(state.samples == 1 && !state.alphaToCoverage && !state.perSampleShading && !state.customSampleLocations, "multisampling");
    Expect(!state.rasterizerDiscard && state.polygonMode == VK_POLYGON_MODE_FILL && state.conservativeRasterization == VK_CONSERVATIVE_RASTERIZATION_MODE_DISABLED_EXT, "rasterizer discard, polygon modes and conservative rasterization");
    Expect(state.extraViewports.empty() && state.viewportScissors.empty() && state.renderLayers == 1 && state.layerExports == 0 && state.viewportExports == 0, "several viewports or layers");
    Expect(!state.dualSourceBlend && state.reversedBlend == 0 && state.colorRop == Graphics::CopyRop, "dual-source blending and logic operations");
    Expect(state.blends.size() <= 1, "several blend states");
    const auto& blend = state.blends.empty() ? state.blend : state.blends.front();
    Expect(blend.blendEnable == VK_FALSE, "blending");
    Expect(state.depthRemap.mode == 0 && !state.negativeOneToOne, "depth remapping and [-1, 1] clip depth");
    Expect(!draw.indirect, "indirect draws");
    Expect(!draw.indexed || draw.indexSize == 2 || draw.indexSize == 4, "an index size other than 2 or 4 bytes");
    Expect(!state.primitiveRestart, "primitive restart");
    if (draw.instanceCount == 0 || draw.indexCount == 0 || state.cullMode == VK_CULL_MODE_FRONT_AND_BACK) return;
    std::lock_guard guard(objects->lock);
    @autoreleasepool {
        auto* metal = objects.get();
        id<MTLFunction> vertex = metal->function(*vertexShader);
        id<MTLFunction> fragment = metal->function(*fragmentShader);
        const auto& color = state.colors.front();
        id<MTLRenderPipelineState> pipeline = metal->pipeline(vertex, fragment, PixelFormatOf(color.format), WriteMaskOf(blend.colorWriteMask));
        id<MTLTexture> texture = metal->target(color);
        id<MTLBuffer> indices = nil;
        if (draw.indexed) {
            const std::size_t bytes = static_cast<std::size_t>(draw.indexCount) * draw.indexSize;
            indices = [metal->device newBufferWithBytes:reinterpret_cast<const void*>(draw.indexAddress) length:bytes options:MTLResourceStorageModeShared];
            if (indices == nil) throw std::runtime_error("Metal backend: index buffer allocation failed");
        }
        MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture = texture;
        pass.colorAttachments[0].loadAction = MTLLoadActionLoad;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLCommandBuffer> commands = [metal->queue commandBuffer];
        id<MTLRenderCommandEncoder> encoder = [commands renderCommandEncoderWithDescriptor:pass];
        [encoder setRenderPipelineState:pipeline];
        [encoder setViewport:MTLViewport{state.viewport.x, state.viewport.y, state.viewport.width, state.viewport.height, state.viewport.minDepth, state.viewport.maxDepth}];
        const auto scissorX = std::min<std::int64_t>(std::max<std::int32_t>(state.scissor.offset.x, 0), color.extent.width);
        const auto scissorY = std::min<std::int64_t>(std::max<std::int32_t>(state.scissor.offset.y, 0), color.extent.height);
        const auto scissorRight = std::min<std::int64_t>(static_cast<std::int64_t>(state.scissor.offset.x) + state.scissor.extent.width, color.extent.width);
        const auto scissorBottom = std::min<std::int64_t>(static_cast<std::int64_t>(state.scissor.offset.y) + state.scissor.extent.height, color.extent.height);
        if (scissorRight <= scissorX || scissorBottom <= scissorY) {
            [encoder endEncoding];
            [commands commit];
            metal->last = commands;
            return;
        }
        [encoder setScissorRect:MTLScissorRect{static_cast<NSUInteger>(scissorX), static_cast<NSUInteger>(scissorY), static_cast<NSUInteger>(scissorRight - scissorX), static_cast<NSUInteger>(scissorBottom - scissorY)}];
        [encoder setFrontFacingWinding:state.frontFace == VK_FRONT_FACE_COUNTER_CLOCKWISE ? MTLWindingCounterClockwise : MTLWindingClockwise];
        [encoder setCullMode:state.cullMode == VK_CULL_MODE_FRONT_BIT ? MTLCullModeFront : state.cullMode == VK_CULL_MODE_BACK_BIT ? MTLCullModeBack : MTLCullModeNone];
        if (draw.indexed) {
            [encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:draw.indexCount indexType:draw.indexSize == 2 ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32 indexBuffer:indices indexBufferOffset:0 instanceCount:draw.instanceCount baseVertex:static_cast<NSInteger>(draw.firstVertex) baseInstance:draw.firstInstance];
        } else {
            [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:draw.firstVertex vertexCount:draw.indexCount instanceCount:draw.instanceCount baseInstance:draw.firstInstance];
        }
        [encoder endEncoding];
        [commands commit];
        metal->last = commands;
    }
}

}
