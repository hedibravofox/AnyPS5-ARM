#include "prx/libSceAgcDriver/Execution/include/MetalVulkanShaders.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalTessellationSetup.hpp"
#include "BufferSizes_tesc_spv.h"
#include "BufferSizes_tese_spv.h"

#import <Metal/Metal.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <exception>
#include <iterator>
#include <span>
#include <stdexcept>
#include <string>

namespace {

constexpr int Skipped = 77;

void Expect(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error("metal tessellation buffer sizes: " + what);
}

void Compile(id<MTLDevice> device, const char* name, std::span<const std::uint32_t> spirv, VkShaderStageFlagBits stage, AgcDriver::Metal::TessellationRole role, const AgcDriver::Metal::TessellationModes& modes) {
    std::uint32_t minor = 1;
    if (@available(macOS 15.0, *)) minor = 2;
    AgcDriver::Metal::ShaderRequest request;
    request.spirv = spirv;
    request.entryPoint = "main";
    request.stage = stage;
    request.bindings.push_back({0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 0, false});
    request.setCount = 1;
    request.sizeSlots = {1};
    request.languageMinor = minor;
    request.tessellation = role;
    request.modes = modes;
    const auto translation = AgcDriver::Metal::TranslateVulkanShader(request);
    Expect(translation.source.find("spvBufferSizeConstants") != std::string::npos, std::string(name) + " does not read a buffer size");
    MTLCompileOptions* options = [MTLCompileOptions new];
    if (@available(macOS 15.0, *)) {
        options.languageVersion = MTLLanguageVersion3_2;
    } else {
        options.languageVersion = MTLLanguageVersion3_1;
    }
    NSError* error = nil;
    id<MTLLibrary> library = [device newLibraryWithSource:[NSString stringWithUTF8String:translation.source.c_str()] options:options error:&error];
    Expect(library != nil, std::string(name) + " did not compile: " + (error != nil ? error.localizedDescription.UTF8String : "unknown error"));
}


struct SetupDraw {
    std::uint32_t count;
    std::uint32_t instances;
    std::uint32_t inputPoints;
    std::uint32_t outputPoints;
    std::uint32_t controlGroup;
    std::uint32_t patches;
    bool refused;
};

void DirectDrawsDispatchOnlyTheirPatches() {
    using namespace AgcDriver::Metal;
    struct Draw { std::uint32_t count; std::uint32_t instances; std::uint32_t inputPoints; std::uint32_t outputPoints; };
    constexpr std::array<Draw, 6> draws{{{1u, IndirectTessellationVertices, 3u, 3u}, {7u, 5u, 3u, 4u}, {IndirectTessellationVertices + 1u, 1u, 3u, 3u}, {4u, 3u, 4u, 1u}, {5u, 2u, 32u, 32u}, {0u, 9u, 3u, 3u}}};
    for (const auto& draw : draws) {
        const auto name = "direct " + std::to_string(draw.count) + " vertices, " + std::to_string(draw.instances) + " instances, " + std::to_string(draw.inputPoints) + " to " + std::to_string(draw.outputPoints) + " points";
        const auto sizes = DirectTessellation(draw.count, draw.instances, draw.inputPoints, draw.outputPoints);
        const std::uint64_t perInstance = std::uint64_t{draw.count} / draw.inputPoints;
        Expect(sizes.instancePatches == perInstance && sizes.patches == perInstance * draw.instances, name + ": " + std::to_string(sizes.patches) + " patches");
        Expect(sizes.points == std::uint64_t{draw.count} * draw.instances, name + ": " + std::to_string(sizes.points) + " vertex records");
        Expect(sizes.controlThreads == sizes.instancePatches * draw.outputPoints, name + ": each instance dispatches " + std::to_string(sizes.controlThreads) + " control threads");
        Expect(sizes.instancePatches * draw.inputPoints <= draw.count && draw.count - sizes.instancePatches * draw.inputPoints < draw.inputPoints, name + ": the patches read past the vertex records of their instance or leave a whole patch out");
    }
}

void SetupKeepsIndirectDrawsInBounds(id<MTLDevice> device) {
    using namespace AgcDriver::Metal;
    NSError* error = nil;
    id<MTLLibrary> library = [device newLibraryWithSource:[NSString stringWithUTF8String:TessellationSetupSource] options:nil error:&error];
    Expect(library != nil, std::string("the setup kernel did not compile: ") + (error != nil ? error.localizedDescription.UTF8String : "unknown error"));
    id<MTLComputePipelineState> setup = [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"setup"] error:&error];
    Expect(setup != nil, "the setup kernel has no pipeline");
    id<MTLCommandQueue> queue = [device newCommandQueue];
    constexpr std::array<SetupDraw, 11> draws{{
        {6u, 2u, 3u, 3u, 96u, 4u, false},
        {7u, 1u, 3u, 3u, 96u, 2u, false},
        {7u, 3u, 3u, 3u, 96u, 6u, false},
        {IndirectTessellationVertices, 1u, 3u, 3u, 96u, 43690u, false},
        {IndirectTessellationVertices - 1u, 1u, 3u, 3u, 96u, 43690u, false},
        {3u, 43690u, 3u, 3u, 96u, 43690u, false},
        {3u, 43691u, 3u, 3u, 96u, 0u, true},
        {1u, IndirectTessellationVertices, 3u, 3u, 96u, 0u, false},
        {2u, 65536u, 3u, 3u, 96u, 0u, false},
        {4u, 32768u, 4u, 4u, 32u, 32768u, false},
        {1u, IndirectTessellationVertices + 1u, 1u, 1u, 32u, 0u, true},
    }};
    for (const auto& draw : draws) {
        const auto name = std::to_string(draw.count) + " vertices, " + std::to_string(draw.instances) + " instances, " + std::to_string(draw.inputPoints) + " to " + std::to_string(draw.outputPoints) + " points, groups of " + std::to_string(draw.controlGroup);
        const std::array<std::uint32_t, 4> arguments{draw.count, draw.instances, 0u, 0u};
        const auto limits = IndirectTessellationLimits(draw.inputPoints, draw.outputPoints, 32u, draw.controlGroup);
        id<MTLBuffer> input = [device newBufferWithBytes:arguments.data() length:sizeof(arguments) options:MTLResourceStorageModeShared];
        id<MTLBuffer> output = [device newBufferWithLength:20 * sizeof(std::uint32_t) options:MTLResourceStorageModeShared];
        id<MTLBuffer> refusal = [device newBufferWithLength:TessellationSetupRefusalWords * sizeof(std::uint32_t) options:MTLResourceStorageModeShared];
        id<MTLCommandBuffer> commands = [queue commandBuffer];
        id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
        [encoder setComputePipelineState:setup];
        [encoder setBuffer:input offset:0 atIndex:0];
        [encoder setBytes:limits.data() length:sizeof(limits) atIndex:1];
        [encoder setBuffer:output offset:0 atIndex:2];
        [encoder setBuffer:refusal offset:0 atIndex:3];
        [encoder dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        [encoder endEncoding];
        [commands commit];
        [commands waitUntilCompleted];
        std::array<std::uint32_t, 20> out{};
        std::memcpy(out.data(), output.contents, sizeof(out));
        std::array<std::uint32_t, TessellationSetupRefusalWords> refused{};
        std::memcpy(refused.data(), refusal.contents, sizeof(refused));
        Expect(refused[0] == (draw.refused ? 1u : 0u) && refused[1] == draw.count && refused[2] == draw.instances, name + ": the refusal record is " + std::to_string(refused[0]) + " for " + std::to_string(refused[1]) + " x " + std::to_string(refused[2]));
        const std::uint64_t patches = out[13];
        Expect(patches == draw.patches && out[16] == draw.patches, name + ": " + std::to_string(patches) + " patches instead of " + std::to_string(draw.patches));
        Expect(std::uint64_t{out[3]} * out[4] <= IndirectTessellationVertices, name + ": the local stage writes " + std::to_string(std::uint64_t{out[3]} * out[4]) + " vertex records");
        Expect(patches <= IndirectTessellationPatches(draw.inputPoints), name + ": the factors of " + std::to_string(patches) + " patches do not fit");
        Expect(out[3] % draw.inputPoints == 0 && patches * draw.inputPoints == std::uint64_t{out[3]} * out[4], name + ": " + std::to_string(patches) + " patches read across the " + std::to_string(out[3]) + " vertex records of an instance");
        const std::uint64_t threads = std::uint64_t{out[9]} * draw.controlGroup;
        const std::uint64_t written = threads == 0 ? 0 : (threads - 1) / draw.outputPoints + 1;
        Expect(written <= IndirectTessellationRecordPatches(draw.inputPoints, draw.outputPoints, draw.controlGroup), name + ": the control groups write records of " + std::to_string(written) + " patches");
    }
}

}

int main() {
    @autoreleasepool {
        try {
            id<MTLDevice> device = MTLCreateSystemDefaultDevice();
            if (device == nil) {
                std::puts("metal tessellation buffer sizes: skipped, no Metal device");
                return Skipped;
            }
            const std::span<const std::uint32_t> control(BUFFER_SIZES_TESC_SPV, std::size(BUFFER_SIZES_TESC_SPV));
            const std::span<const std::uint32_t> evaluation(BUFFER_SIZES_TESE_SPV, std::size(BUFFER_SIZES_TESE_SPV));
            auto modes = AgcDriver::Metal::StageTessellationModes(evaluation, "main", VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT);
            modes.outputVertices = 3;
            Compile(device, "the control shader", control, VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, AgcDriver::Metal::TessellationRole::Control, modes);
            Compile(device, "the evaluation shader", evaluation, VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, AgcDriver::Metal::TessellationRole::Evaluation, modes);
            SetupKeepsIndirectDrawsInBounds(device);
            DirectDrawsDispatchOnlyTheirPatches();
            std::puts("metal tessellation buffer sizes: passed");
            return EXIT_SUCCESS;
        } catch (const std::exception& error) {
            std::fprintf(stderr, "%s\n", error.what());
            return EXIT_FAILURE;
        }
    }
}
