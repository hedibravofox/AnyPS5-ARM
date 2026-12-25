#include "prx/libSceAgcDriver/Execution/include/MetalMslModule.hpp"
#include "ArgumentTableAbi.hpp"
#include "ArgumentTablePrograms.hpp"
#include "MslBackend/MslEmitter.hpp"
#include "PipelineSpecialization.hpp"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace ShaderRecompiler;
using namespace ArgumentTablePrograms;

constexpr std::uint32_t Width = 16u;
constexpr NSUInteger PushIndex = 8u;

constexpr char TriangleSource[] = R"(#include <metal_stdlib>
using namespace metal;

vertex float4 triangle(uint corner [[vertex_id]]) {
    return float4(corner == 1u ? 3.0 : -1.0, corner == 2u ? 3.0 : -1.0, 0.0, 1.0);
}
)";

void Expect(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error("metal argument table: " + what);
}

id<MTLFunction> Compile(id<MTLDevice> device, const std::string& source, const std::string& entry) {
    MTLCompileOptions* options = [MTLCompileOptions new];
    options.languageVersion = MTLLanguageVersion3_1;
    options.mathMode = MTLMathModeSafe;
    NSError* error = nil;
    id<MTLLibrary> library = [device newLibraryWithSource:@(source.c_str()) options:options error:&error];
    Expect(library != nil, "a function does not compile: " + std::string(error.localizedDescription.UTF8String ?: ""));
    id<MTLFunction> function = [library newFunctionWithName:@(entry.c_str())];
    Expect(function != nil, "a library has no function " + entry);
    return function;
}

RecompileResult Tabled(RecompileRequest request) {
    request.target.argumentTable = true;
    auto result = Recompile(request);
    Expect(!result.msl.empty(), "a program has no Metal text: " + result.mslRefusal);
    return result;
}

id<MTLFunction> Function(id<MTLDevice> device, const RecompileResult& result, VkShaderStageFlagBits stage) {
    std::vector<std::uint32_t> values;
    std::vector<VkSpecializationMapEntry> entries;
    const auto add = [&](std::uint32_t id, std::uint32_t value) {
        entries.push_back({id, static_cast<std::uint32_t>(values.size() * sizeof(value)), sizeof(value)});
        values.push_back(value);
    };
    for (const auto& constant : result.specialization) add(constant.id, constant.value);
    if (std::ranges::find(entries, PipelineSpecialization::PushDataOffset, &VkSpecializationMapEntry::constantID) == entries.end()) add(PipelineSpecialization::PushDataOffset, 0u);
    const VkSpecializationInfo info{static_cast<std::uint32_t>(entries.size()), entries.data(), values.size() * sizeof(std::uint32_t), values.data()};
    AgcDriver::Metal::ShaderRequest request;
    request.words = result.msl.Words();
    request.entryPoint = "main";
    request.stage = stage;
    request.specialization = &info;
    request.depthAttachment = false;
    request.stencilAttachment = false;
    const auto translation = AgcDriver::Metal::MslModuleTranslation(request);
    return Compile(device, translation.source, translation.entryPoint);
}

id<MTLTexture> Texture(id<MTLDevice> device, MTLPixelFormat format, MTLTextureUsage usage) {
    MTLTextureDescriptor* descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:Width height:Width mipmapped:NO];
    descriptor.usage = usage;
    descriptor.storageMode = MTLStorageModeShared;
    return [device newTextureWithDescriptor:descriptor];
}

class Table {
public:
    Table(id<MTLDevice> device, const RecompileResult& result) : bindings(result.bindings) {
        const auto layout = MslModuleArgumentTable(result.msl.Words());
        Expect(layout.has_value(), "a module does not carry its table");
        buffer = [device newBufferWithLength:layout->bytes options:MTLResourceStorageModeShared];
        std::memset(buffer.contents, 0, buffer.length);
    }

    void Address(DescriptorRole role, id<MTLBuffer> value) {
        const auto& binding = Find(role, false);
        const ArgumentTableAbi::AddressEntry entry{value.gpuAddress, value.length};
        Write(binding.tableOffset, &entry, sizeof(entry));
    }

    void Handle(DescriptorRole role, bool storage, MTLResourceID value) {
        const auto& binding = Find(role, storage);
        Expect(std::popcount(binding.tableElements) == 1, "a binding does not name its one element");
        Write(binding.tableOffset + static_cast<std::uint32_t>(std::countr_zero(binding.tableElements)) * binding.tableStride, &value, sizeof(value));
    }

    [[nodiscard]] id<MTLBuffer> Buffer() const {
        Expect(written == bindings.size(), "the test does not fill every binding of its program");
        return buffer;
    }

private:
    const DescriptorBinding& Find(DescriptorRole role, bool storage) const {
        const auto found = std::ranges::find_if(bindings, [&](const DescriptorBinding& binding) { return binding.role == role && (binding.kind == DescriptorKind::StorageImage) == storage; });
        Expect(found != bindings.end(), "a program lacks a binding the test fills");
        return *found;
    }

    void Write(std::uint32_t offset, const void* value, std::size_t bytes) {
        Expect(offset + bytes <= buffer.length, "a binding lies outside of its table");
        std::memcpy(static_cast<std::byte*>(buffer.contents) + offset, value, bytes);
        ++written;
    }

    const std::vector<DescriptorBinding>& bindings;
    id<MTLBuffer> buffer = nil;
    std::size_t written = 0;
};

void Finish(id<MTLCommandBuffer> commands, const std::string& what) {
    [commands commit];
    [commands waitUntilCompleted];
    Expect(commands.status == MTLCommandBufferStatusCompleted, what + " failed: " + std::string(commands.error.localizedDescription.UTF8String ?: ""));
}

void ComputeReadsItsTable(id<MTLDevice> device, id<MTLCommandQueue> queue) {
    const ImageProgram program;
    const auto result = Tabled(program.Request());
    NSError* error = nil;
    id<MTLComputePipelineState> pipeline = [device newComputePipelineStateWithFunction:Function(device, result, VK_SHADER_STAGE_COMPUTE_BIT) error:&error];
    Expect(pipeline != nil, "the compute pipeline is refused: " + std::string(error.localizedDescription.UTF8String ?: ""));
    id<MTLTexture> sampled = Texture(device, MTLPixelFormatRGBA8Unorm, MTLTextureUsageShaderRead);
    id<MTLTexture> stored = Texture(device, MTLPixelFormatRGBA8Unorm, MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite);
    constexpr std::uint32_t Texel = 0xff996633u;
    constexpr std::uint32_t Untouched = 0x01020304u;
    const std::vector<std::uint32_t> source(Width * Width, Texel);
    const std::vector<std::uint32_t> before(Width * Width, Untouched);
    const auto all = MTLRegionMake2D(0, 0, Width, Width);
    [sampled replaceRegion:all mipmapLevel:0 withBytes:source.data() bytesPerRow:Width * 4u];
    [stored replaceRegion:all mipmapLevel:0 withBytes:before.data() bytesPerRow:Width * 4u];
    MTLSamplerDescriptor* description = [MTLSamplerDescriptor new];
    description.supportArgumentBuffers = YES;
    id<MTLSamplerState> sampler = [device newSamplerStateWithDescriptor:description];
    id<MTLBuffer> data = [device newBufferWithLength:256u options:MTLResourceStorageModeShared];
    std::memset(data.contents, 0, data.length);
    Table table(device, result);
    table.Address(DescriptorRole::GuestBuffers, data);
    table.Handle(DescriptorRole::GuestImages, false, sampled.gpuResourceID);
    table.Handle(DescriptorRole::GuestImages, true, stored.gpuResourceID);
    table.Handle(DescriptorRole::GuestSamplers, false, sampler.gpuResourceID);
    id<MTLCommandBuffer> commands = [queue commandBuffer];
    id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
    [encoder setComputePipelineState:pipeline];
    [encoder setBuffer:table.Buffer() offset:0 atIndex:ArgumentTableAbi::BufferIndex];
    [encoder setBytes:result.pushConstants.data() length:result.pushConstants.size() atIndex:PushIndex];
    [encoder useResource:data usage:MTLResourceUsageRead | MTLResourceUsageWrite];
    [encoder useResource:sampled usage:MTLResourceUsageRead];
    [encoder useResource:stored usage:MTLResourceUsageRead | MTLResourceUsageWrite];
    [encoder dispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
    [encoder endEncoding];
    Finish(commands, "the dispatch");
    const auto red = std::bit_cast<float>(static_cast<const std::uint32_t*>(data.contents)[0]);
    Expect(red > 0.199f && red < 0.201f, "the buffer of the table does not hold the red value of the sampled image: " + std::to_string(red));
    std::vector<std::uint32_t> after(Width * Width);
    [stored getBytes:after.data() bytesPerRow:Width * 4u fromRegion:all mipmapLevel:0];
    for (std::uint32_t at = 0; at < after.size(); ++at) Expect(after[at] == (at < Width ? Texel : Untouched), "texel " + std::to_string(at) + " of the storage image of the table is " + std::to_string(after[at]));
}

void DrawMergesThroughItsTable(id<MTLDevice> device, id<MTLCommandQueue> queue) {
    const auto result = Tabled(MergeRequest());
    MTLRenderPipelineDescriptor* description = [MTLRenderPipelineDescriptor new];
    description.vertexFunction = Compile(device, TriangleSource, "triangle");
    description.fragmentFunction = Function(device, result, VK_SHADER_STAGE_FRAGMENT_BIT);
    description.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Uint;
    description.colorAttachments[0].writeMask = MTLColorWriteMaskNone;
    NSError* error = nil;
    id<MTLRenderPipelineState> pipeline = [device newRenderPipelineStateWithDescriptor:description error:&error];
    Expect(pipeline != nil, "the draw pipeline is refused: " + std::string(error.localizedDescription.UTF8String ?: ""));
    id<MTLTexture> target = Texture(device, MTLPixelFormatRGBA8Uint, MTLTextureUsageRenderTarget);
    id<MTLTexture> merged = Texture(device, MTLPixelFormatR16Uint, MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite);
    const std::vector<std::uint16_t> before(Width * Width, 0xa5a5u);
    const auto all = MTLRegionMake2D(0, 0, Width, Width);
    [merged replaceRegion:all mipmapLevel:0 withBytes:before.data() bytesPerRow:Width * 2u];
    Table table(device, result);
    table.Handle(DescriptorRole::GuestImages, true, merged.gpuResourceID);
    MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = target;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLCommandBuffer> commands = [queue commandBuffer];
    id<MTLRenderCommandEncoder> encoder = [commands renderCommandEncoderWithDescriptor:pass];
    [encoder setRenderPipelineState:pipeline];
    [encoder setFragmentBuffer:table.Buffer() offset:0 atIndex:ArgumentTableAbi::BufferIndex];
    if (!result.pushConstants.empty()) [encoder setFragmentBytes:result.pushConstants.data() length:result.pushConstants.size() atIndex:PushIndex];
    [encoder useResource:merged usage:MTLResourceUsageRead | MTLResourceUsageWrite stages:MTLRenderStageFragment];
    [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [encoder endEncoding];
    Finish(commands, "the draw");
    std::vector<std::uint16_t> after(Width * Width);
    [merged getBytes:after.data() bytesPerRow:Width * 2u fromRegion:all mipmapLevel:0];
    for (std::uint32_t at = 0; at < after.size(); ++at) Expect(after[at] == 0xaf0fu, "pixel " + std::to_string(at) + " of the merged target of the table is " + std::to_string(after[at]));
}

}

int main() {
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (device == nil || !device.rasterOrderGroupsSupported || device.argumentBuffersSupport != MTLArgumentBuffersTier2) {
            std::puts("metal argument table: no device with argument tables");
            return std::getenv("ANYPS5_REQUIRE_METAL") != nullptr ? 1 : 77;
        }
        try {
            id<MTLCommandQueue> queue = [device newCommandQueue];
            ComputeReadsItsTable(device, queue);
            DrawMergesThroughItsTable(device, queue);
        } catch (const std::exception& error) {
            std::fprintf(stderr, "%s\n", error.what());
            return 1;
        }
    }
    std::puts("metal argument table: passed");
    return 0;
}
