#include "MslText.hpp"
#include "Recompiler.hpp"
#include <spirv/unified1/spirv.hpp>
#include <array>
#include <cstdint>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>

namespace {

using ShaderRecompiler::ShaderStage;

alignas(256) constexpr std::array<std::uint32_t, 29> LocalCode{
    0xd5480004, 0x02090502, 0xd5480005, 0x02090102, 0xd5480006, 0x02110902, 0xd5480007, 0x02111102,
    0x7e080d04, 0x7e0a0d05, 0x7e0c0d06, 0x7e0e0d07, 0x10100cff, 0x3f19999a, 0x061010ff, 0xbf666666,
    0x3e1008ff, 0x3e800000, 0xd54b0009, 0x03c5e105, 0x161406a0, 0xd9340000, 0x0000080a, 0xd8340008,
    0x0000070a, 0xd8340010, 0x0000070a, 0xbf8cc07f, 0xbefd2106,
};

alignas(256) constexpr std::array<std::uint32_t, 54> HullRelativeData{
    0xd7650000, 0x000100c1, 0xd7660000, 0x000200c1, 0xbf8a0000, 0x7da206f9, 0x81060000, 0xd5480014,
    0x02151101, 0x362402ff, 0x000000ff, 0x160028a0, 0xd5430015, 0x040224ff, 0x00000060, 0xdbfc0000,
    0x02000015, 0x162c2890, 0xd5430016, 0x045a24ff, 0x00000030, 0xbf8cc07f, 0xe0781000, 0x02020216,
    0x7da82881, 0xbe94047e, 0xb06a0060, 0x162602f9, 0x0086066a, 0xd8d80008, 0x06000013, 0xd8dc1008,
    0x07000013, 0xbf8cc07f, 0x7e300306, 0x7e320306, 0x7e340306, 0x7e360306, 0x34142484, 0xbefe0414,
    0xe0781000, 0x0403180a, 0x4a162481, 0x161616ff, 0x000000d0, 0x4c1616ff, 0x00008000, 0xe0741000,
    0x0202070b, 0x4a182481, 0x7e180d0c, 0xe0701064, 0x02020c0b, 0xbf810000,
};

alignas(256) constexpr std::array<std::uint32_t, 39> DomainPatchRead{
    0xf8000941, 0x00000000, 0x34020e84, 0x16020283, 0xe0341000, 0x04030a01, 0xe0341010, 0x04030c01,
    0xe0341020, 0x04030e01, 0x4a060e81, 0x160606ff, 0x000000d0, 0x4c0606ff, 0x00008000, 0xe0301064,
    0x04031503, 0xbf8c3f70, 0x08040af2, 0x08040d02, 0x10201505, 0x3e201906, 0x3e201d02, 0x10221705,
    0x3e221b06, 0x3e221f02, 0xd5510012, 0x040a0d05, 0x102424ff, 0x40400000, 0x102a2aff, 0x3e000000,
    0x7e260280, 0x7e2802f2, 0xf80008cf, 0x14131110, 0xf800020f, 0x14151214, 0xbf810000,
};

alignas(256) constexpr std::array<std::uint16_t, 9> Indices{};
constexpr std::array<std::uint32_t, 5> Capabilities{spv::CapabilityTessellation, spv::CapabilityDrawParameters, spv::CapabilityClipDistance, spv::CapabilityInt64, spv::CapabilityStorageImageWriteWithoutFormat};

ShaderRecompiler::RecompileResult Compile(ShaderStage stage, std::span<const std::uint32_t> code, std::uint32_t instances) {
    static const std::array<std::uint32_t, 16> hullData{0x1000u};
    static const std::array<std::uint32_t, 8> domainData{};
    const bool hull = stage == ShaderStage::TessellationControl;
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(code)}}};
    ShaderRecompiler::RecompileRequest request{};
    request.shader = {stage, reinterpret_cast<std::uintptr_t>(code.data()), code, 0, {}};
    request.context.waveSize = 64;
    request.context.userDataBaseRegister = hull ? 0u : 8u;
    if (hull) request.context.userData = hullData;
    if (stage == ShaderStage::TessellationEvaluation) request.context.userData = domainData;
    request.context.vertex = ShaderRecompiler::ShaderVertexStageInfo{};
    request.context.memory = memory;
    request.target.vulkanVersion = 0x00402000u;
    request.target.spirvVersion = 0x00010300u;
    request.target.subgroupSize = 32;
    request.target.supportedCapabilities = Capabilities;
    request.target.tessellation = ShaderRecompiler::TessellationTargetLimits{32u, 128u, 128u, 120u, 4096u, 128u, 128u};
    request.target.mslModules = true;
    request.layout.pushConstantSizeBytes = ShaderRecompiler::TessellationLevelPushOffsetBytes;
    request.graphics = ShaderRecompiler::GraphicsCompileContext{hull ? 0u : 8u, {}, std::nullopt, ShaderRecompiler::TessellationConfiguration{3u, 3u, 1u, 2u, 2u, 4u, 8u}, {reinterpret_cast<std::uintptr_t>(Indices.data()), static_cast<std::uint32_t>(Indices.size()), 2, instances}};
    request.useCache = false;
    return ShaderRecompiler::Recompile(request);
}

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("agc_msl_tessellation: " + message);
}

void RequireModes(const ShaderRecompiler::RecompileResult& result, const std::string& name) {
    const auto modes = ShaderRecompiler::MslModuleTessellationModes(result.msl.Words());
    Require(modes.has_value(), name + " declares no tessellation modes");
    Require(modes->inputControlPoints == 3u && modes->outputControlPoints == 3u, name + " does not declare patches of 3 control points");
    Require(modes->domain == 1u, name + " does not declare a triangle domain");
}

void InstancedPatchIndexTest() {
    const auto single = Compile(ShaderStage::TessellationControl, HullRelativeData, 1u);
    const auto instanced = Compile(ShaderStage::TessellationControl, HullRelativeData, 2u);
    RequireModes(single, "the control program of one instance");
    RequireModes(instanced, "the control program of two instances");
    constexpr std::string_view instance = "aps5_inputs[0].instance";
    Require(CountText(MslMain(MslSource(single, "single"), "single"), instance) == 0u, "the control program of one instance reads the instance");
    Require(CountText(MslMain(MslSource(instanced, "instanced"), "instanced"), instance) != 0u, "the control program of two instances does not read the instance");
    Require(!(single.Identity() == instanced.Identity()), "the control programs of one and two instances have the same identity");
}

void StageTest() {
    const auto local = Compile(ShaderStage::Local, LocalCode, 2u);
    MslSource(local, "local");
    Require(!ShaderRecompiler::MslModuleTessellationModes(local.msl.Words()).has_value(), "a local program declares tessellation modes");
    const auto domain = Compile(ShaderStage::TessellationEvaluation, DomainPatchRead, 2u);
    RequireModes(domain, "the evaluation program");
    Require(CountText(MslSource(domain, "domain"), "[[patch(triangle, 3)]]") == 1u, "the evaluation function does not take patches of 3 control points");
}

void ControlPointLimitTest() {
    ShaderRecompiler::MslProgram program;
    program.entryPoint = "main0";
    for (const auto [input, output, accepted] : {std::tuple{3u, 3u, true}, std::tuple{32u, 32u, true}, std::tuple{3u, 131u, false}, std::tuple{33u, 3u, false}}) {
        program.tessellationModes = ShaderRecompiler::MslModuleTessellationFlag | 1u | output << 8u | input << 16u;
        const auto words = ShaderRecompiler::PackMslModuleWords(program);
        bool read = true;
        try {
            static_cast<void>(ShaderRecompiler::MslModuleTessellationModes(words));
        } catch (const std::runtime_error&) {
            read = false;
        }
        Require(read == accepted, "patches of " + std::to_string(input) + " input and " + std::to_string(output) + " output control points were " + (read ? "accepted" : "refused"));
    }
}

}

int main() {
    try {
        InstancedPatchIndexTest();
        StageTest();
        ControlPointLimitTest();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
