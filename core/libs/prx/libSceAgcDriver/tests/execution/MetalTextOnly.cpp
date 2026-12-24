#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <span>
#include <string>

namespace {

using AgcDriver::Graphics::Require;
using AgcDriver::VulkanDevice;

constexpr std::uint32_t Threads = 32u;
constexpr std::uint32_t Untouched = 0xdeadbeefu;
alignas(256) std::array<std::uint32_t, Threads> Output{};
alignas(256) constexpr std::array<std::uint32_t, 6> Code{
    0x34020082u, 0x7e0402ffu, 0x12345678u, 0xe0701000u, 0x80000201u, 0xbf810000u
};

constexpr std::uint32_t Width = 64u;
constexpr std::uint32_t Height = 16u;
constexpr std::uint32_t WaveSize = 64u;
constexpr std::uint32_t PixelColor = 0xcc996633u;
alignas(256) std::array<std::uint32_t, Width * Height> Pixels{};
alignas(256) constexpr std::array<std::array<float, 4>, 3> Vertices{{
    {-1.0f, -1.0f, 0.5f, 1.0f}, {3.0f, -1.0f, 0.5f, 1.0f}, {-1.0f, 3.0f, 0.5f, 1.0f}
}};
alignas(256) constexpr std::array<std::uint32_t, 6> VertexCode{
    0xe0382000u, 0x80000005u, 0xbf8c3f70u, 0xf80008cfu, 0x03020100u, 0xbf810000u
};
alignas(256) constexpr std::array<std::uint32_t, 11> PixelCode{
    0x7e0802ffu, 0x3e4ccccdu, 0x7e0a02ffu, 0x3ecccccdu, 0x7e0c02ffu, 0x3f19999au, 0x7e0e02ffu, 0x3f4ccccdu,
    0xf800180fu, 0x07060504u, 0xbf810000u
};

void run(VulkanDevice& device) {
    const auto address = reinterpret_cast<std::uintptr_t>(Output.data());
    const std::array<std::uint32_t, 4> userData{static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu), static_cast<std::uint32_t>(sizeof(Output)), 0x31016facu};
    const std::span<const std::uint32_t> code(Code);
    const auto program = reinterpret_cast<std::uintptr_t>(code.data());
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{program, std::as_bytes(code)}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{Threads, 1u, 1u}, 0u, {false, false, false}, false, 1u};
    ShaderRecompiler::RecompileRequest request{
        {ShaderRecompiler::ShaderStage::Compute, program, code, 0u, {}},
        {32u, 0u, userData, compute, std::nullopt, std::nullopt, memory},
        device.Target(),
        {0u, 0u, 0u, 128u}
    };
    request.useCache = false;
    auto result = ShaderRecompiler::Recompile(request);
    Require(!result.msl.empty(), "the program has no Metal text: " + result.mslRefusal);
    result.spirv = ShaderRecompiler::SharedSpirv{};
    Require(result.HasModule() && result.ModuleWords().size() == result.msl.size(), "a program with only Metal text has no module or another size than its text");

    Require(device.ComputePipelineAhead(result) == VulkanDevice::PipelineAhead::Start, "a program with only Metal text cannot be built ahead");
    device.PrebuildComputePipeline(result, program);
    Require(device.ComputePipelineReady(result), "a program with only Metal text was not built ahead");
    Output.fill(Untouched);
    device.Dispatch(result, 1u, 1u, 1u, {}, program);
    device.WaitIdle();
    for (std::uint32_t thread = 0; thread < Threads; ++thread) Require(Output[thread] == Code[2], "thread " + std::to_string(thread) + " stored " + std::to_string(Output[thread]));

    auto absent = result;
    absent.msl = ShaderRecompiler::SharedSpirv{};
    Require(!absent.HasModule() && device.ComputePipelineAhead(absent) == VulkanDevice::PipelineAhead::Unavailable, "a program without a module was offered for building");
    bool refused = false;
    try {
        device.Dispatch(absent, 1u, 1u, 1u, {}, program);
    } catch (const std::exception&) {
        refused = true;
    }
    Require(refused, "a dispatch of a program without a module was accepted");
}

ShaderRecompiler::RecompileResult MetalTextOf(ShaderRecompiler::RecompileRequest& request, const std::string& name) {
    request.useCache = false;
    auto result = ShaderRecompiler::Recompile(request);
    Require(!result.msl.empty(), "the " + name + " program has no Metal text: " + result.mslRefusal);
    result.spirv = ShaderRecompiler::SharedSpirv{};
    return result;
}

void draw(VulkanDevice& device) {
    const auto target = device.Target();
    const auto address = reinterpret_cast<std::uintptr_t>(Vertices.data());
    const std::array<std::uint32_t, 4> vertexUserData{static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu) | (16u << 16u), static_cast<std::uint32_t>(Vertices.size()), 0x01016facu};
    const std::array<ShaderRecompiler::MemoryRegion, 1> vertexMemory{{{reinterpret_cast<std::uintptr_t>(VertexCode.data()), std::as_bytes(std::span(VertexCode))}}};
    ShaderRecompiler::RecompileRequest vertexRequest{
        {ShaderRecompiler::ShaderStage::Vertex, reinterpret_cast<std::uintptr_t>(VertexCode.data()), VertexCode, 0u, {}},
        {WaveSize, 0u, vertexUserData, std::nullopt, std::nullopt, ShaderRecompiler::ShaderVertexStageInfo{}, vertexMemory},
        target,
        {0u, 0u, 0u, 64u}
    };
    const auto vertex = MetalTextOf(vertexRequest, "vertex");
    const auto vertexPush = static_cast<std::uint32_t>(vertex.pushConstants.size());

    ShaderRecompiler::ShaderPixelStageInfo pixel{};
    pixel.inputAddr = ShaderRecompiler::PixelInputBit(ShaderRecompiler::PixelInput::PositionX) | ShaderRecompiler::PixelInputBit(ShaderRecompiler::PixelInput::PositionY);
    pixel.posX = true;
    pixel.posY = true;
    pixel.targetOutputMode[0] = 9;
    pixel.targetExportMapping.fill(0xe4u);
    const std::array<std::uint32_t, 8> pixelUserData{};
    const std::array<ShaderRecompiler::MemoryRegion, 1> pixelMemory{{{reinterpret_cast<std::uintptr_t>(PixelCode.data()), std::as_bytes(std::span(PixelCode))}}};
    ShaderRecompiler::RecompileRequest pixelRequest{
        {ShaderRecompiler::ShaderStage::Fragment, reinterpret_cast<std::uintptr_t>(PixelCode.data()), PixelCode, 0u, {}},
        {WaveSize, 0u, pixelUserData, std::nullopt, pixel, std::nullopt, pixelMemory},
        target,
        PixelPushLayout(vertexPush, target)
    };
    const auto fragment = MetalTextOf(pixelRequest, "pixel");
    std::array<AgcDriver::Graphics::CompiledShader, 2> shaders{{
        {ShaderRecompiler::ShaderStage::Vertex, &vertex, 0u},
        {ShaderRecompiler::ShaderStage::Fragment, &fragment, PixelPushOffset(vertexPush, target)}
    }};

    AgcDriver::Graphics::State state{};
    state.stages = {AgcDriver::Graphics::ShaderPath::Vertex, 0u, WaveSize, WaveSize, std::nullopt, std::nullopt};
    state.color = {reinterpret_cast<std::uintptr_t>(Pixels.data()), {Width, Height}, VK_FORMAT_R8G8B8A8_UNORM, sizeof(Pixels), 0xe4u};
    state.colors = {state.color};
    state.hasColorTarget = true;
    state.renderExtent = {Width, Height};
    state.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    state.viewport = {0.0f, static_cast<float>(Height), static_cast<float>(Width), -static_cast<float>(Height), 0.0f, 1.0f};
    state.scissor = {{0, 0}, {Width, Height}};
    state.cullMode = VK_CULL_MODE_NONE;
    state.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    state.blend.colorWriteMask = 15;
    state.blends = {state.blend};
    const AgcDriver::Pm4::DrawParameters parameters{0u, static_cast<std::uint32_t>(Vertices.size()), 0, 1u, 0u, false};
    Pixels.fill(Untouched);
    device.Draw(state, parameters, shaders);
    device.WaitIdle();
    for (std::size_t index = 0; index < Pixels.size(); ++index) Require(Pixels[index] == PixelColor, "pixel " + std::to_string(index) + " is " + std::to_string(Pixels[index]));

    auto absent = fragment;
    absent.msl = ShaderRecompiler::SharedSpirv{};
    shaders[1].program = &absent;
    bool refused = false;
    try {
        device.Draw(state, parameters, shaders);
        device.WaitIdle();
    } catch (const std::exception&) {
        refused = true;
    }
    Require(refused, "a draw whose pixel program has no module was accepted");
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        if (!device->Target().mslModules) {
            std::puts("skipped, the device takes no Metal text");
            return VulkanTestSkipped;
        }
        run(*device);
        draw(*device);
        std::puts("a compute program with only Metal text is built ahead and dispatched, and a draw of two such programs fills its target");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
