#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include "FlatColorFrag_msl.h"
#include "TriangleFanVert_msl.h"
#include "prx/libSceAgcDriver/tests/TestShader.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <span>
#include <string>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;

constexpr std::uint32_t Width = 128;
constexpr std::uint32_t Height = 96;
constexpr std::array<std::uint8_t, 4> Background{16, 24, 40, 255};
alignas(256) std::array<std::byte, Width * Height * 4> Pixels{};

alignas(4) constexpr std::array<std::uint16_t, 12> ListIndices{1, 2, 0, 2, 3, 0, 3, 4, 0, 4, 5, 0};
alignas(4) constexpr std::array<std::uint16_t, 6> FanIndices16{0, 1, 2, 3, 4, 5};
alignas(4) constexpr std::array<std::uint32_t, 6> FanIndices32{0, 1, 2, 3, 4, 5};
alignas(4) constexpr std::array<std::uint16_t, 8> OffsetFanIndices{9, 9, 0, 1, 2, 3, 4, 5};

AgcDriver::Graphics::State StateOf(VkPrimitiveTopology topology) {
    AgcDriver::Graphics::State state{};
    state.stages.path = AgcDriver::Graphics::ShaderPath::Vertex;
    state.color = {reinterpret_cast<std::uintptr_t>(Pixels.data()), {Width, Height}, VK_FORMAT_R8G8B8A8_UNORM, Pixels.size(), 0xe4u};
    state.colors = {state.color};
    state.hasColorTarget = true;
    state.renderExtent = {Width, Height};
    state.topology = topology;
    state.viewport = {0, static_cast<float>(Height), static_cast<float>(Width), -static_cast<float>(Height), 0, 1};
    state.negativeOneToOne = false;
    state.scissor = {{0, 0}, {Width, Height}};
    state.cullMode = VK_CULL_MODE_BACK_BIT;
    state.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    state.blend.colorWriteMask = 15;
    state.blends = {state.blend};
    state.blendConstants = {};
    return state;
}

std::vector<std::byte> Draw(AgcDriver::VulkanDevice& device, std::span<const AgcDriver::Graphics::CompiledShader> shaders, VkPrimitiveTopology topology, const AgcDriver::Pm4::DrawParameters& draw) {
    for (std::size_t i = 0; i < Pixels.size(); i += 4) {
        for (std::size_t c = 0; c < 4; ++c) Pixels[i + c] = std::byte{Background[c]};
    }
    device.Draw(StateOf(topology), draw, shaders);
    device.WaitIdle();
    return {Pixels.begin(), Pixels.end()};
}

std::array<unsigned, 3> At(const std::vector<std::byte>& image, float x, float y) {
    const auto column = static_cast<std::uint32_t>((x + 1.0f) * 0.5f * Width);
    const auto row = static_cast<std::uint32_t>((1.0f - y) * 0.5f * Height);
    const auto offset = (static_cast<std::size_t>(row) * Width + column) * 4u;
    return {std::to_integer<unsigned>(image[offset]), std::to_integer<unsigned>(image[offset + 1]), std::to_integer<unsigned>(image[offset + 2])};
}

std::size_t Differences(const std::vector<std::byte>& left, const std::vector<std::byte>& right) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < left.size(); i += 4) {
        for (std::size_t c = 0; c < 4; ++c) {
            if (left[i + c] != right[i + c]) {
                ++count;
                break;
            }
        }
    }
    return count;
}

void Run(AgcDriver::VulkanDevice& device) {
    const auto vertex = TestShader(TRIANGLE_FAN_VERT_MSL, 1u, TestVertexFacts({}, {0u}));
    const auto fragment = TestShader(FLAT_COLOR_FRAG_MSL, 2u, TestFragmentFacts({0u}, true));
    const std::array<AgcDriver::Graphics::CompiledShader, 2> shaders{{{ShaderRecompiler::ShaderStage::Vertex, &vertex, 0}, {ShaderRecompiler::ShaderStage::Fragment, &fragment, 0}}};
    const auto list = Draw(device, shaders, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, {reinterpret_cast<std::uintptr_t>(ListIndices.data()), 12, 2, 1, 0});
    Require(At(list, 0.4f, 0.2f) == std::array<unsigned, 3>{255, 0, 0}, "the reference list did not draw its first triangle red");
    Require(At(list, 0.0f, 0.4f) == std::array<unsigned, 3>{0, 255, 0}, "the reference list did not draw its second triangle green");
    Require(At(list, -0.4f, 0.2f) == std::array<unsigned, 3>{0, 0, 255}, "the reference list did not draw its third triangle blue");
    Require(At(list, -0.4f, -0.2f) == std::array<unsigned, 3>{255, 255, 0}, "the reference list did not draw its fourth triangle yellow");
    Require(At(list, 0.4f, -0.3f) == std::array<unsigned, 3>{Background[0], Background[1], Background[2]}, "the reference list drew outside its four triangles");
    struct Case {
        const char* name;
        AgcDriver::Pm4::DrawParameters draw;
    };
    const std::array<Case, 6> cases{{
        {"a fan drawn by vertex count", {0, 6, 0, 1, 0, false}},
        {"a fan drawn by vertex count from vertex 6", {0, 6, 0, 1, 0, false, 6}},
        {"a fan with 16-bit indices", {reinterpret_cast<std::uintptr_t>(FanIndices16.data()), 6, 2, 1, 0}},
        {"a fan with 32-bit indices", {reinterpret_cast<std::uintptr_t>(FanIndices32.data()), 6, 4, 1, 0}},
        {"a fan with 16-bit indices starting at the third index", {reinterpret_cast<std::uintptr_t>(OffsetFanIndices.data() + 2), 6, 2, 1, 0}},
        {"two instances of a fan drawn by vertex count", {0, 6, 0, 2, 0, false}},
    }};
    for (const auto& test : cases) {
        const auto fan = Draw(device, shaders, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN, test.draw);
        const auto differences = Differences(fan, list);
        Require(differences == 0, std::string(test.name) + " differs from the same triangles drawn as a list in " + std::to_string(differences) + " pixels; first triangle " + std::to_string(At(fan, 0.4f, 0.2f)[0]) + "," + std::to_string(At(fan, 0.4f, 0.2f)[1]) + "," + std::to_string(At(fan, 0.4f, 0.2f)[2]));
    }
    alignas(256) static std::array<std::uint32_t, 4> record{6, 1, 0, 0};
    AgcDriver::Pm4::DrawParameters::IndirectDraw indirect{reinterpret_cast<std::uintptr_t>(record.data()), 0x24u, 16u, 16u, 1u, false, 0u, 0x280u, 0x280u, 0x280u, false, 0u};
    indirect.vertexRule = AgcDriver::Pm4::DrawParameters::IndirectDraw::Rule::InPlace;
    indirect.instanceRule = AgcDriver::Pm4::DrawParameters::IndirectDraw::Rule::InPlace;
    AgcDriver::Pm4::DrawParameters indirectDraw{0, 0, 0, 0, 0, false, 0, 0};
    indirectDraw.indirect = indirect;
    const auto fan = Draw(device, shaders, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN, indirectDraw);
    const auto indirectDifferences = Differences(fan, list);
    Require(indirectDifferences == 0, "an indirect fan drawn by vertex count differs from the same triangles drawn as a list in " + std::to_string(indirectDifferences) + " pixels");
    {
        const auto draws = AgcDriver::Metal::VulkanOnMetalFanDraws();
        std::printf("fan draws on the Metal backend: %llu by vertex count, %llu indexed, %llu indirect\n", static_cast<unsigned long long>(draws.byCount), static_cast<unsigned long long>(draws.indexed), static_cast<unsigned long long>(draws.indirect));
        Require(draws.byCount >= 3 && draws.indexed >= 3, "the direct fan draws did not reach the backend as fans");
    }
    const auto short2 = Draw(device, shaders, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN, {0, 2, 0, 1, 0, false});
    Require(At(short2, 0.4f, 0.2f) == std::array<unsigned, 3>{Background[0], Background[1], Background[2]} && At(short2, -0.4f, 0.2f) == std::array<unsigned, 3>{Background[0], Background[1], Background[2]}, "a fan of two vertices drew something");
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        Run(*device);
        std::puts("triangle fan tests passed: 7 fan draws match the triangle list");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
