#include "prx/libSceAgcDriver/Execution/include/MetalVulkanShaders.hpp"
#include "BufferSizes_tesc_spv.h"
#include "BufferSizes_tese_spv.h"

#import <Metal/Metal.h>

#include <cstdio>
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
            std::puts("metal tessellation buffer sizes: passed");
            return EXIT_SUCCESS;
        } catch (const std::exception& error) {
            std::fprintf(stderr, "%s\n", error.what());
            return EXIT_FAILURE;
        }
    }
}
