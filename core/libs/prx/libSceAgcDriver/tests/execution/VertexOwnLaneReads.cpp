#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
using ShaderRecompiler::ShaderStage;

constexpr std::uint32_t Width = 32;
constexpr std::uint32_t Height = 32;
constexpr std::uint32_t MaxVertices = 129;
constexpr std::uint32_t Untouched = 0xdeadbeefu;
alignas(256) std::array<float, Width * Height * 4> Pixels{};
alignas(256) std::array<std::uint32_t, MaxVertices + 1u> Result{};
alignas(256) std::array<std::array<float, 4>, MaxVertices> Positions{};

struct Program {
    const char* name;
    std::vector<std::uint32_t> read;
};

const Program StraightProgram{"v_readlane_b32 of the s_ff1 of EXEC", {0xbe80037eu, 0xbe821300u, 0xd7600003u, 0x00000506u, 0x7e020203u}};

const Program WaterfallProgram{"v_readlane_b32 in a waterfall over EXEC", {0xbe80047eu, 0xbe821400u, 0xd7600003u, 0x00000506u, 0xbe801c02u, 0xbf138000u, 0xbf85fffau, 0x7e020203u}};

std::vector<std::uint32_t> VertexCode(const Program& program) {
    std::vector<std::uint32_t> code{0x4a0c0affu, 0x00001000u};
    code.insert(code.end(), program.read.begin(), program.read.end());
    code.insert(code.end(), {0xe0702000u, 0x80020105u, 0xe00c2000u, 0x80030005u, 0xbf8c3f70u, 0xf80008cfu, 0x03020100u, 0xbf810000u});
    return code;
}

alignas(256) constexpr std::array<std::uint32_t, 4> PixelCode{
    0x7e0002f2, 0xf800180f, 0x00000000, 0xbf810000,
};

std::array<std::uint32_t, 4> BufferDescriptor(const void* data, std::uint32_t stride, std::uint32_t count) {
    const auto address = reinterpret_cast<std::uintptr_t>(data);
    return {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu) | (stride << 16u), count, 0x01016facu};
}

void FillPositions() {
    for (std::uint32_t vertex = 0; vertex < MaxVertices; ++vertex) {
        const auto triangle = vertex / 3u;
        const auto corner = vertex % 3u;
        const auto x = -0.9f + 0.04f * static_cast<float>(triangle % 40u);
        const auto y = -0.9f + 0.4f * static_cast<float>(triangle / 40u);
        Positions[vertex] = {x + (corner == 1u ? 0.03f : 0.0f), y + (corner == 2u ? 0.03f : 0.0f), 0.5f, 1.0f};
    }
}

void Draw(AgcDriver::VulkanDevice& device, std::span<const std::uint32_t> vertexCode, std::uint32_t vertices) {
    Pixels.fill(0.0f);
    const auto target = device.Target();
    std::vector<std::uint32_t> vertexUserData(16, 0u);
    const auto result = BufferDescriptor(Result.data(), 4u, static_cast<std::uint32_t>(Result.size()));
    const auto positions = BufferDescriptor(Positions.data(), 16u, vertices);
    std::copy(result.begin(), result.end(), vertexUserData.begin() + 8);
    std::copy(positions.begin(), positions.end(), vertexUserData.begin() + 12);
    const std::array<ShaderRecompiler::MemoryRegion, 1> vertexMemory{{{reinterpret_cast<std::uintptr_t>(vertexCode.data()), std::as_bytes(vertexCode)}}};
    ShaderRecompiler::RecompileRequest vertex{
        {ShaderStage::Vertex, reinterpret_cast<std::uintptr_t>(vertexCode.data()), vertexCode, 0, {}},
        {64u, 0, vertexUserData, std::nullopt, std::nullopt, ShaderRecompiler::ShaderVertexStageInfo{}, vertexMemory},
        target,
        {0, 0, 0, 64}
    };
    vertex.useCache = false;
    const auto vertexResult = ShaderRecompiler::Recompile(vertex);
    const auto vertexPush = static_cast<std::uint32_t>(vertexResult.pushConstants.size());

    ShaderRecompiler::ShaderPixelStageInfo pixel{};
    pixel.executeOnNoop = true;
    pixel.targetOutputMode[0] = 9;
    pixel.targetExportMapping.fill(0xe4u);
    const std::vector<std::uint32_t> pixelUserData;
    const std::array<ShaderRecompiler::MemoryRegion, 1> pixelMemory{{{reinterpret_cast<std::uintptr_t>(PixelCode.data()), std::as_bytes(std::span(PixelCode))}}};
    ShaderRecompiler::RecompileRequest fragment{
        {ShaderStage::Fragment, reinterpret_cast<std::uintptr_t>(PixelCode.data()), PixelCode, 0, {}},
        {64u, 0, pixelUserData, std::nullopt, pixel, std::nullopt, pixelMemory},
        target,
        PixelPushLayout(vertexPush, target)
    };
    fragment.useCache = false;
    const auto pixelResult = ShaderRecompiler::Recompile(fragment);
    const std::vector<AgcDriver::Graphics::CompiledShader> shaders{{ShaderStage::Vertex, &vertexResult, 0}, {ShaderStage::Fragment, &pixelResult, PixelPushOffset(vertexPush, target)}};

    AgcDriver::Graphics::State state{};
    state.stages = {AgcDriver::Graphics::ShaderPath::Vertex, 0u, 64u, 64u, std::nullopt, std::nullopt};
    state.color = {reinterpret_cast<std::uintptr_t>(Pixels.data()), {Width, Height}, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(Pixels), 0xe4u, AgcDriver::Graphics::ColorTileMode::Linear, 16u};
    state.colors = {state.color};
    state.hasColorTarget = true;
    state.renderExtent = {Width, Height};
    state.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    state.viewport = {0, static_cast<float>(Height), static_cast<float>(Width), -static_cast<float>(Height), 0, 1};
    state.negativeOneToOne = false;
    state.scissor = {{0, 0}, {Width, Height}};
    state.cullMode = VK_CULL_MODE_NONE;
    state.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    state.blend.colorWriteMask = 15;
    state.blends = {state.blend};
    state.blendConstants = {};
    device.Draw(state, AgcDriver::Pm4::DrawParameters{0, vertices, 0, 1, 0, false}, shaders);
    device.WaitIdle();
}

}

int main(int argc, char** argv) {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        if (device->Target().vertexSubgroups) {
            std::puts("skipped, the device runs vertex programs in subgroups");
            return VulkanTestSkipped;
        }
        FillPositions();
        const bool waterfall = argc > 1 && std::string_view(argv[1]) == "--waterfall";
        const auto& program = waterfall ? WaterfallProgram : StraightProgram;
        alignas(256) std::array<std::uint32_t, 64> code{};
        const auto words = VertexCode(program);
        std::ranges::copy(words, code.begin());
        for (const auto vertices : {3u, 33u, 129u}) {
            Result.fill(Untouched);
            Draw(*device, std::span(code).first(words.size()), vertices);
            for (std::uint32_t vertex = 0; vertex < Result.size(); ++vertex) {
                const auto expected = vertex < vertices ? 0x1000u + vertex : Untouched;
                Require(Result[vertex] == expected, std::string(program.name) + ": vertex " + std::to_string(vertex) + " of " + std::to_string(vertices) + " stored " + std::to_string(Result[vertex]) + ", expected " + std::to_string(expected));
            }
        }
        std::puts("vertex own-lane read tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
