#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Pipeline.hpp"
#include "VulkanTestDevice.hpp"
#include "ProvokingVertex_vert_spv.h"
#include "ProvokingVertexFrag_msl.h"
#include "ProvokingVertexVert_msl.h"
#include "prx/libSceAgcDriver/tests/TestShader.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
constexpr std::uint32_t Panel = 64;
constexpr std::uint32_t Width = Panel * 3;
constexpr std::uint32_t Height = Panel;
constexpr std::byte Sentinel{0x40};
alignas(256) std::array<std::byte, Width * Height * 4> Pixels{};
using Color = std::array<unsigned, 4>;
constexpr Color Red{255, 0, 0, 255};
constexpr Color Green{0, 255, 0, 255};
constexpr Color Blue{0, 0, 255, 255};
constexpr Color Yellow{255, 255, 0, 255};
constexpr Color Magenta{255, 0, 255, 255};

ShaderRecompiler::RecompileResult GuestPixel(const ShaderRecompiler::SpirvTarget& target, bool emulateBarycentrics = false, std::uint32_t vertexPush = 0u) {
    alignas(256) static constexpr std::array<std::uint32_t, 7> code{0xc8120002u, 0xc8160102u, 0xc81a0202u, 0xc81e0302u, 0xf800180fu, 0x07060504u, 0xbf810000u};
    ShaderRecompiler::ShaderPixelStageInfo pixel{};
    pixel.interpolatorCount = 1;
    pixel.interpolatorSettings[0] = 0x400u;
    pixel.inputAddr = 2;
    pixel.hasPerspectiveCenterVgpr = true;
    pixel.targetOutputMode[0] = 9;
    pixel.targetExportMapping.fill(0xe4u);
    ShaderRecompiler::RecompileRequest request{};
    request.shader = {ShaderRecompiler::ShaderStage::Fragment, reinterpret_cast<std::uintptr_t>(code.data()), code, 0, {}};
    request.context.waveSize = 64;
    request.context.pixel = pixel;
    request.target = target;
    request.layout = PixelPushLayout(vertexPush, target);
    request.useCache = false;
    if (emulateBarycentrics) {
        ShaderRecompiler::GraphicsCompileContext graphics{};
        graphics.emulateBarycentrics = true;
        request.graphics = graphics;
    }
    auto result = ShaderRecompiler::Recompile(request);
    result.variantId = emulateBarycentrics ? 4 : 3;
    Require(result.barycentricEmulation.active == emulateBarycentrics, "guest P0 shader emulation does not match the request");
    Require(emulateBarycentrics || (result.fragmentParameters.size() == 1 && result.fragmentParameters[0].flat && !result.fragmentParameters[0].perVertex), "guest P0 shader did not produce a flat input");
    return result;
}

ShaderRecompiler::RecompileResult GuestVertex(const ShaderRecompiler::SpirvTarget& target) {
    alignas(256) static constexpr std::array<std::uint32_t, 6> code{0xbe822100u, 0xf80008cfu, 0x0b0a0908u, 0xf800020fu, 0x0f0e0d0cu, 0xbf810000u};
    using Element = std::array<float, 4>;
    alignas(256) static constexpr std::array<Element, 3> positions{{{-0.75f, 0.75f, 0.5f, 1.0f}, {-0.75f, -0.75f, 0.5f, 1.0f}, {0.75f, 0.75f, 0.5f, 1.0f}}};
    alignas(256) static constexpr std::array<Element, 3> colors{{{1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f, 1.0f}}};
    const auto descriptor = [](const std::array<Element, 3>& elements) {
        const auto address = reinterpret_cast<std::uintptr_t>(elements.data());
        return std::array<std::uint32_t, 4>{static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu) | (static_cast<std::uint32_t>(sizeof(Element)) << 16u), static_cast<std::uint32_t>(elements.size()), 0x01000000u | (77u << 12u) | 0xfacu};
    };
    ShaderRecompiler::ShaderVertexStageInfo info{};
    info.resourcesNum = 2;
    info.resources[0].fields = descriptor(positions);
    info.resourcesDst[0] = {8, 4, 0, 0};
    info.resources[1].fields = descriptor(colors);
    info.resourcesDst[1] = {12, 4, 1, 0};
    info.fetchAttribReg = 8;
    info.fetchBufferReg = 10;
    info.fetchEmbedded = true;
    const std::array<std::uint32_t, 12> userData{0x10000000u, 1u};
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(std::span(code))}}};
    ShaderRecompiler::RecompileRequest request{
        {ShaderRecompiler::ShaderStage::Vertex, reinterpret_cast<std::uintptr_t>(code.data()), code, 0, {}},
        {64u, 0, userData, std::nullopt, std::nullopt, info, memory},
        target,
        {0, 0, 0, 64}
    };
    request.useCache = false;
    auto result = ShaderRecompiler::Recompile(request);
    result.variantId = 5;
    Require(result.vertexAttributes.size() == 2u, "the guest vertex program does not fetch a position and a color");
    return result;
}

void CheckPixel(std::uint32_t x, std::uint32_t y, const Color& expected, const std::string& name) {
    for (std::uint32_t channel = 0; channel < expected.size(); ++channel) {
        const auto actual = std::to_integer<unsigned>(Pixels[(y * Width + x) * 4 + channel]);
        Require(actual == expected[channel], name + ": pixel (" + std::to_string(x) + ", " + std::to_string(y) + ") channel " + std::to_string(channel) + " is " + std::to_string(actual) + ", expected " + std::to_string(expected[channel]));
    }
}

AgcDriver::Graphics::State PanelState(VkPrimitiveTopology topology) {
    AgcDriver::Graphics::State state{};
    state.stages.path = AgcDriver::Graphics::ShaderPath::Vertex;
    state.color = {reinterpret_cast<std::uintptr_t>(Pixels.data()), {Width, Height}, VK_FORMAT_R8G8B8A8_UNORM, Pixels.size(), 0xe4u};
    state.colors = {state.color};
    state.hasColorTarget = true;
    state.renderExtent = {Width, Height};
    state.topology = topology;
    state.scissor = {{0, 0}, {Width, Height}};
    state.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    state.blend.colorWriteMask = 15;
    state.blends = {state.blend};
    return state;
}

AgcDriver::Pm4::DrawParameters PanelDraw(VkPrimitiveTopology topology) {
    return {0, topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP ? 4u : 6u, 0, 1, 0, false};
}

void SetPanel(AgcDriver::Graphics::State& state, std::uint32_t panel, bool last) {
    state.viewport = {static_cast<float>(panel * Panel), static_cast<float>(Height), static_cast<float>(Panel), -static_cast<float>(Height), 0, 1};
    state.provokingVertexMode = last ? VK_PROVOKING_VERTEX_MODE_LAST_VERTEX_EXT : VK_PROVOKING_VERTEX_MODE_FIRST_VERTEX_EXT;
}

void CheckPanels(VkPrimitiveTopology topology, bool useLast, std::string_view shaderName) {
    const bool strip = topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    const auto name = std::string(shaderName) + (strip ? " triangle strip" : " triangle list");
    for (std::uint32_t panel = 0; panel < 3; ++panel) {
        const bool last = panel == 1 && useLast;
        const auto firstTriangle = last ? Blue : Red;
        const auto secondTriangle = strip ? (last ? Yellow : Green) : (last ? Magenta : Yellow);
        for (std::uint32_t offset = 0; offset < 4; ++offset) {
            CheckPixel(panel * Panel + 16 + offset, 16, firstTriangle, name);
            CheckPixel(panel * Panel + 48 - offset, 48, secondTriangle, name);
        }
        CheckPixel(panel * Panel, 0, {64, 64, 64, 64}, name + " background");
    }
}

void Run(AgcDriver::VulkanDevice& device, VkPrimitiveTopology topology, std::span<const AgcDriver::Graphics::CompiledShader> shaders, bool useLast = true, std::string_view shaderName = "test shaders") {
    Pixels.fill(Sentinel);
    auto state = PanelState(topology);
    for (std::uint32_t panel = 0; panel < 3; ++panel) {
        SetPanel(state, panel, panel == 1 && useLast);
        device.Draw(state, PanelDraw(topology), shaders);
    }
    device.WaitIdle();
    CheckPanels(topology, useLast, shaderName);
}

void RunPatches(AgcDriver::VulkanDevice& device, VkPrimitiveTopology topology, const ShaderRecompiler::RecompileResult& vertex, const ShaderRecompiler::RecompileResult& pixel) {
    const auto first = ShaderRecompiler::BuildBarycentricTessellationShaders(vertex, pixel, device.Target(), device.MaxFragmentInputComponents(), 0u);
    const auto last = ShaderRecompiler::BuildBarycentricTessellationShaders(vertex, pixel, device.Target(), device.MaxFragmentInputComponents(), 2u);
    Pixels.fill(Sentinel);
    auto state = PanelState(topology);
    for (std::uint32_t panel = 0; panel < 3; ++panel) {
        const auto& patches = panel == 1 ? last : first;
        const std::array<AgcDriver::Graphics::CompiledShader, 4> shaders{{
            {ShaderRecompiler::ShaderStage::Vertex, &vertex, 0},
            {ShaderRecompiler::ShaderStage::TessellationControl, &patches.control, 0},
            {ShaderRecompiler::ShaderStage::TessellationEvaluation, &patches.evaluation, 0},
            {ShaderRecompiler::ShaderStage::Fragment, &pixel, PixelPushOffset(0u, device.Target())}
        }};
        SetPanel(state, panel, panel == 1);
        device.Draw(state, PanelDraw(topology), shaders);
    }
    device.WaitIdle();
    CheckPanels(topology, true, "guest P0 through emulated barycentric patches");
}

void RunRectangle(AgcDriver::VulkanDevice& device) {
    const auto vertex = GuestVertex(device.Target());
    const auto vertexPush = static_cast<std::uint32_t>(vertex.pushConstants.size());
    const auto pixel = GuestPixel(device.Target(), false, vertexPush);
    Pixels.fill(Sentinel);
    AgcDriver::Graphics::State state{};
    state.stages.path = AgcDriver::Graphics::ShaderPath::Vertex;
    state.color = {reinterpret_cast<std::uintptr_t>(Pixels.data()), {Width, Height}, VK_FORMAT_R8G8B8A8_UNORM, Pixels.size(), 0xe4u};
    state.colors = {state.color};
    state.hasColorTarget = true;
    state.renderExtent = {Width, Height};
    state.topology = VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
    state.rectList = true;
    state.cullMode = VK_CULL_MODE_NONE;
    state.scissor = {{0, 0}, {Width, Height}};
    state.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    state.blend.colorWriteMask = 15;
    state.blends = {state.blend};
    const auto refusal = AgcDriver::Graphics::RectListRefusal(state, vertex, pixel, device.Target());
    Require(refusal.empty(), "the guest rect list is not drawn from Metal text: " + std::string(refusal));
    const auto firstVertex = AgcDriver::Graphics::RectListVertex(vertex, pixel, false);
    const auto lastVertex = AgcDriver::Graphics::RectListVertex(vertex, pixel, true);
    const AgcDriver::Pm4::DrawParameters draw{0, 3, 0, 1, 0, false};
    for (std::uint32_t panel = 0; panel < 3; ++panel) {
        const bool last = panel == 1;
        state.viewport = {static_cast<float>(panel * Panel), static_cast<float>(Height), static_cast<float>(Panel), -static_cast<float>(Height), 0, 1};
        state.provokingVertexMode = last ? VK_PROVOKING_VERTEX_MODE_LAST_VERTEX_EXT : VK_PROVOKING_VERTEX_MODE_FIRST_VERTEX_EXT;
        const auto& expanded = last ? lastVertex : firstVertex;
        const std::array<AgcDriver::Graphics::CompiledShader, 2> shaders{{
            {ShaderRecompiler::ShaderStage::Vertex, &expanded, 0},
            {ShaderRecompiler::ShaderStage::Fragment, &pixel, PixelPushOffset(vertexPush, device.Target())}
        }};
        device.Draw(state, draw, shaders);
    }
    device.WaitIdle();
    for (std::uint32_t panel = 0; panel < 3; ++panel) {
        const auto& expected = panel == 1 ? Blue : Red;
        const auto name = std::string("guest P0 rect list, ") + (panel == 1 ? "last" : "first") + " provoking vertex";
        for (const auto x : {16u, 48u}) {
            for (const auto y : {16u, 48u}) CheckPixel(panel * Panel + x, y, expected, name);
        }
        CheckPixel(panel * Panel, 0, {64, 64, 64, 64}, name + " background");
    }
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        const auto vertex = TestShader(PROVOKING_VERTEX_VERT_MSL, 1, TestVertexFacts({}, {0u}));
        const auto fragment = TestShader(PROVOKING_VERTEX_FRAG_MSL, 2, TestFragmentFacts({0u}, true));
        const std::array<AgcDriver::Graphics::CompiledShader, 2> shaders{{
            {ShaderRecompiler::ShaderStage::Vertex, &vertex, 0},
            {ShaderRecompiler::ShaderStage::Fragment, &fragment, 0}
        }};
        for (const auto topology : {VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP}) Run(*device, topology, shaders);
        const auto guestPixel = GuestPixel(device->Target());
        const std::array<AgcDriver::Graphics::CompiledShader, 2> guestShaders{{
            {ShaderRecompiler::ShaderStage::Vertex, &vertex, 0},
            {ShaderRecompiler::ShaderStage::Fragment, &guestPixel, PixelPushOffset(0u, device->Target())}
        }};
        for (const auto topology : {VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP}) Run(*device, topology, guestShaders, true, "guest P0");
        auto exporting = vertex;
        exporting.spirv = std::vector<std::uint32_t>(std::begin(PROVOKING_VERTEX_VERT_SPV), std::end(PROVOKING_VERTEX_VERT_SPV));
        exporting.parameterExports = {0};
        RunRectangle(*device);
        // Without provokingVertexLast the driver takes upstream's barycentric patch stages on a device that
        // has them (tessellation and geometry shaders), and the index rewrite above everywhere else (MoltenVK).
        if (!device->ProvokingVertexLast() && AgcDriver::Graphics::BarycentricPatchStages(device->Target())) {
            const auto emulatedPixel = GuestPixel(device->Target(), true);
            for (const auto topology : {VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP}) RunPatches(*device, topology, exporting, emulatedPixel);
            std::puts("guest P0 through emulated barycentric patches passed, triangle list and strip, first/last/first");
        }
        std::puts(device->ProvokingVertexLast() ? "provoking vertex rendering tests passed: test shaders and guest P0, triangle list and strip, guest P0 rect list, first/last/first" : "provoking vertex rendering tests passed through the last-vertex-first index rewrite: test shaders and guest P0, triangle list and strip, guest P0 rect list, first/last/first");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
