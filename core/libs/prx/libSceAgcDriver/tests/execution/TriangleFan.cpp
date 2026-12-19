#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#ifdef __APPLE__
#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"
#endif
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

constexpr std::array<std::uint32_t, 386> VertexWords{
    0x07230203, 0x00010300, 0x0008000b, 0x00000042, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0008000f, 0x00000000, 0x00000004, 0x6e69616d, 0x00000000, 0x0000002a, 0x0000002e, 0x0000003c,
    0x00030003, 0x00000002, 0x000001c2, 0x00040005, 0x00000004, 0x6e69616d, 0x00000000, 0x00050005,
    0x0000000c, 0x69736f70, 0x6e6f6974, 0x00000073, 0x00040005, 0x0000001e, 0x6f6c6f63, 0x00007372,
    0x00060005, 0x00000028, 0x505f6c67, 0x65567265, 0x78657472, 0x00000000, 0x00060006, 0x00000028,
    0x00000000, 0x505f6c67, 0x7469736f, 0x006e6f69, 0x00030005, 0x0000002a, 0x00000000, 0x00060005,
    0x0000002e, 0x565f6c67, 0x65747265, 0x646e4978, 0x00007865, 0x00040005, 0x0000003c, 0x6f6c6f63,
    0x00000072, 0x00030047, 0x00000028, 0x00000002, 0x00050048, 0x00000028, 0x00000000, 0x0000000b,
    0x00000000, 0x00040047, 0x0000002e, 0x0000000b, 0x0000002a, 0x00030047, 0x0000003c, 0x0000000e,
    0x00040047, 0x0000003c, 0x0000001e, 0x00000000, 0x00020013, 0x00000002, 0x00030021, 0x00000003,
    0x00000002, 0x00030016, 0x00000006, 0x00000020, 0x00040017, 0x00000007, 0x00000006, 0x00000002,
    0x00040015, 0x00000008, 0x00000020, 0x00000000, 0x0004002b, 0x00000008, 0x00000009, 0x00000006,
    0x0004001c, 0x0000000a, 0x00000007, 0x00000009, 0x00040020, 0x0000000b, 0x00000007, 0x0000000a,
    0x0004002b, 0x00000006, 0x0000000d, 0x00000000, 0x0005002c, 0x00000007, 0x0000000e, 0x0000000d,
    0x0000000d, 0x0004002b, 0x00000006, 0x0000000f, 0x3f4ccccd, 0x0005002c, 0x00000007, 0x00000010,
    0x0000000f, 0x0000000d, 0x0004002b, 0x00000006, 0x00000011, 0x3ecccccd, 0x0004002b, 0x00000006,
    0x00000012, 0x3f333333, 0x0005002c, 0x00000007, 0x00000013, 0x00000011, 0x00000012, 0x0004002b,
    0x00000006, 0x00000014, 0xbecccccd, 0x0005002c, 0x00000007, 0x00000015, 0x00000014, 0x00000012,
    0x0004002b, 0x00000006, 0x00000016, 0xbf4ccccd, 0x0005002c, 0x00000007, 0x00000017, 0x00000016,
    0x0000000d, 0x0004002b, 0x00000006, 0x00000018, 0xbf333333, 0x0005002c, 0x00000007, 0x00000019,
    0x00000014, 0x00000018, 0x0009002c, 0x0000000a, 0x0000001a, 0x0000000e, 0x00000010, 0x00000013,
    0x00000015, 0x00000017, 0x00000019, 0x00040017, 0x0000001b, 0x00000006, 0x00000003, 0x0004001c,
    0x0000001c, 0x0000001b, 0x00000009, 0x00040020, 0x0000001d, 0x00000007, 0x0000001c, 0x0004002b,
    0x00000006, 0x0000001f, 0x3f800000, 0x0006002c, 0x0000001b, 0x00000020, 0x0000001f, 0x0000001f,
    0x0000001f, 0x0006002c, 0x0000001b, 0x00000021, 0x0000001f, 0x0000000d, 0x0000000d, 0x0006002c,
    0x0000001b, 0x00000022, 0x0000000d, 0x0000001f, 0x0000000d, 0x0006002c, 0x0000001b, 0x00000023,
    0x0000000d, 0x0000000d, 0x0000001f, 0x0006002c, 0x0000001b, 0x00000024, 0x0000001f, 0x0000001f,
    0x0000000d, 0x0006002c, 0x0000001b, 0x00000025, 0x0000000d, 0x0000001f, 0x0000001f, 0x0009002c,
    0x0000001c, 0x00000026, 0x00000020, 0x00000021, 0x00000022, 0x00000023, 0x00000024, 0x00000025,
    0x00040017, 0x00000027, 0x00000006, 0x00000004, 0x0003001e, 0x00000028, 0x00000027, 0x00040020,
    0x00000029, 0x00000003, 0x00000028, 0x0004003b, 0x00000029, 0x0000002a, 0x00000003, 0x00040015,
    0x0000002b, 0x00000020, 0x00000001, 0x0004002b, 0x0000002b, 0x0000002c, 0x00000000, 0x00040020,
    0x0000002d, 0x00000001, 0x0000002b, 0x0004003b, 0x0000002d, 0x0000002e, 0x00000001, 0x0004002b,
    0x0000002b, 0x00000030, 0x00000006, 0x00040020, 0x00000032, 0x00000007, 0x00000007, 0x0004002b,
    0x00000006, 0x00000035, 0x3f000000, 0x00040020, 0x00000039, 0x00000003, 0x00000027, 0x00040020,
    0x0000003b, 0x00000003, 0x0000001b, 0x0004003b, 0x0000003b, 0x0000003c, 0x00000003, 0x00040020,
    0x0000003f, 0x00000007, 0x0000001b, 0x00050036, 0x00000002, 0x00000004, 0x00000000, 0x00000003,
    0x000200f8, 0x00000005, 0x0004003b, 0x0000000b, 0x0000000c, 0x00000007, 0x0004003b, 0x0000001d,
    0x0000001e, 0x00000007, 0x0003003e, 0x0000000c, 0x0000001a, 0x0003003e, 0x0000001e, 0x00000026,
    0x0004003d, 0x0000002b, 0x0000002f, 0x0000002e, 0x0005008b, 0x0000002b, 0x00000031, 0x0000002f,
    0x00000030, 0x00050041, 0x00000032, 0x00000033, 0x0000000c, 0x00000031, 0x0004003d, 0x00000007,
    0x00000034, 0x00000033, 0x00050051, 0x00000006, 0x00000036, 0x00000034, 0x00000000, 0x00050051,
    0x00000006, 0x00000037, 0x00000034, 0x00000001, 0x00070050, 0x00000027, 0x00000038, 0x00000036,
    0x00000037, 0x00000035, 0x0000001f, 0x00050041, 0x00000039, 0x0000003a, 0x0000002a, 0x0000002c,
    0x0003003e, 0x0000003a, 0x00000038, 0x0004003d, 0x0000002b, 0x0000003d, 0x0000002e, 0x0005008b,
    0x0000002b, 0x0000003e, 0x0000003d, 0x00000030, 0x00050041, 0x0000003f, 0x00000040, 0x0000001e,
    0x0000003e, 0x0004003d, 0x0000001b, 0x00000041, 0x00000040, 0x0003003e, 0x0000003c, 0x00000041,
    0x000100fd, 0x00010038,
};

constexpr std::array<std::uint32_t, 127> FragmentWords{
    0x07230203, 0x00010300, 0x0008000b, 0x00000013, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0007000f, 0x00000004, 0x00000004, 0x6e69616d, 0x00000000, 0x00000009, 0x0000000c, 0x00030010,
    0x00000004, 0x00000007, 0x00030003, 0x00000002, 0x000001c2, 0x00040005, 0x00000004, 0x6e69616d,
    0x00000000, 0x00050005, 0x00000009, 0x7074756f, 0x6f437475, 0x00726f6c, 0x00040005, 0x0000000c,
    0x6f6c6f63, 0x00000072, 0x00040047, 0x00000009, 0x0000001e, 0x00000000, 0x00030047, 0x0000000c,
    0x0000000e, 0x00040047, 0x0000000c, 0x0000001e, 0x00000000, 0x00020013, 0x00000002, 0x00030021,
    0x00000003, 0x00000002, 0x00030016, 0x00000006, 0x00000020, 0x00040017, 0x00000007, 0x00000006,
    0x00000004, 0x00040020, 0x00000008, 0x00000003, 0x00000007, 0x0004003b, 0x00000008, 0x00000009,
    0x00000003, 0x00040017, 0x0000000a, 0x00000006, 0x00000003, 0x00040020, 0x0000000b, 0x00000001,
    0x0000000a, 0x0004003b, 0x0000000b, 0x0000000c, 0x00000001, 0x0004002b, 0x00000006, 0x0000000e,
    0x3f800000, 0x00050036, 0x00000002, 0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005,
    0x0004003d, 0x0000000a, 0x0000000d, 0x0000000c, 0x00050051, 0x00000006, 0x0000000f, 0x0000000d,
    0x00000000, 0x00050051, 0x00000006, 0x00000010, 0x0000000d, 0x00000001, 0x00050051, 0x00000006,
    0x00000011, 0x0000000d, 0x00000002, 0x00070050, 0x00000007, 0x00000012, 0x0000000f, 0x00000010,
    0x00000011, 0x0000000e, 0x0003003e, 0x00000009, 0x00000012, 0x000100fd, 0x00010038,
};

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
    ShaderRecompiler::RecompileResult vertex;
    vertex.spirv = std::vector<std::uint32_t>(VertexWords.begin(), VertexWords.end());
    ShaderRecompiler::RecompileResult fragment;
    fragment.spirv = std::vector<std::uint32_t>(FragmentWords.begin(), FragmentWords.end());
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
#ifdef __APPLE__
    if (AgcDriver::Metal::VulkanOnMetalSelected()) {
        const auto draws = AgcDriver::Metal::VulkanOnMetalFanDraws();
        std::printf("fan draws on the Metal backend: %llu by vertex count, %llu indexed, %llu indirect\n", static_cast<unsigned long long>(draws.byCount), static_cast<unsigned long long>(draws.indexed), static_cast<unsigned long long>(draws.indirect));
        Require(draws.byCount >= 3 && draws.indexed >= 3, "the direct fan draws did not reach the backend as fans");
    }
#endif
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
