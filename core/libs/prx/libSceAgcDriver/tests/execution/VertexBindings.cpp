#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include "FlatColorFrag_msl.h"
#include "VertexBindingsVert_msl.h"
#include "prx/libSceAgcDriver/tests/TestShader.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;

constexpr std::uint32_t Width = 64;
constexpr std::uint32_t Height = 48;
constexpr std::uint32_t Buffers = 22;
constexpr std::uint32_t Pattern = 0x2da5c3;
constexpr std::array<std::uint8_t, 4> Background{16, 24, 40, 255};
alignas(256) std::array<std::byte, Width * Height * 4> Pixels{};
alignas(256) std::array<std::array<std::array<float, 4>, 3>, Buffers> Vertices{};

AgcDriver::Graphics::State StateOf() {
    AgcDriver::Graphics::State state{};
    state.stages.path = AgcDriver::Graphics::ShaderPath::Vertex;
    state.color = {reinterpret_cast<std::uintptr_t>(Pixels.data()), {Width, Height}, VK_FORMAT_R8G8B8A8_UNORM, Pixels.size(), 0xe4u};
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
    return state;
}

std::string Draw(AgcDriver::VulkanDevice& device, std::uint32_t buffers) {
    std::vector<std::uint32_t> locations(buffers);
    std::iota(locations.begin(), locations.end(), 0u);
    auto vertex = TestShader("#define VERTEX_BUFFERS " + std::to_string(buffers) + "\n" + VERTEX_BINDINGS_VERT_MSL, buffers, TestVertexFacts(locations, {0u}));
    for (std::uint32_t buffer = 0; buffer < buffers; ++buffer) {
        const float bit = ((Pattern >> buffer) & 1u) != 0 ? 1.0f : 0.0f;
        Vertices[buffer].fill({bit, 0.0f, 0.0f, 0.5f});
        const auto address = reinterpret_cast<std::uintptr_t>(Vertices[buffer].data());
        vertex.vertexAttributes.push_back({buffer, 4, {{static_cast<std::uint32_t>(address), static_cast<std::uint32_t>(address >> 32u) | (16u << 16u), 3u, 77u << 12u}}, 0});
    }
    const auto fragment = TestShader(FLAT_COLOR_FRAG_MSL, Buffers + 1u, TestFragmentFacts({0u}, true));
    const std::array<AgcDriver::Graphics::CompiledShader, 2> shaders{{{ShaderRecompiler::ShaderStage::Vertex, &vertex, 0}, {ShaderRecompiler::ShaderStage::Fragment, &fragment, 0}}};
    for (std::size_t i = 0; i < Pixels.size(); i += 4) {
        for (std::size_t c = 0; c < 4; ++c) Pixels[i + c] = std::byte{Background[c]};
    }
    try {
        device.Draw(StateOf(), {0, 3, 0, 1, 0, false}, shaders);
        device.WaitIdle();
    } catch (const std::exception& error) {
        return error.what();
    }
    const auto pattern = Pattern & ((1u << buffers) - 1u);
    const std::array<unsigned, 3> expected{pattern & 0xffu, (pattern >> 8u) & 0xffu, pattern >> 16u};
    for (std::size_t pixel = 0; pixel < Width * Height; ++pixel) {
        const std::array<unsigned, 3> actual{std::to_integer<unsigned>(Pixels[pixel * 4]), std::to_integer<unsigned>(Pixels[pixel * 4 + 1]), std::to_integer<unsigned>(Pixels[pixel * 4 + 2])};
        Require(actual == expected, "a draw with " + std::to_string(buffers) + " vertex buffers wrote " + std::to_string(actual[0]) + "," + std::to_string(actual[1]) + "," + std::to_string(actual[2]) + " at pixel " + std::to_string(pixel) + ", expected " + std::to_string(expected[0]) + "," + std::to_string(expected[1]) + "," + std::to_string(expected[2]));
    }
    return {};
}

void Run(AgcDriver::VulkanDevice& device) {
    for (const std::uint32_t buffers : {1u, 14u, 15u, 21u}) {
        const auto refusal = Draw(device, buffers);
        Require(refusal.empty(), "a draw with " + std::to_string(buffers) + " vertex buffers was refused: " + refusal);
    }
    const auto refusal = Draw(device, 22);
    if (!refusal.empty()) {
        Require(refusal.find("vertex input count exceeds device limits") != std::string::npos, "a draw with 22 vertex buffers was refused without naming the device limit: " + refusal);
        std::printf("22 vertex buffers: refused, %s\n", refusal.c_str());
    }
    Require(!refusal.empty(), "the Metal backend drew with 22 vertex buffers, one more than the limit it reports");
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        Run(*device);
        std::puts("vertex bindings tests passed: 1, 14, 15 and 21 vertex buffers each reached their own input");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
