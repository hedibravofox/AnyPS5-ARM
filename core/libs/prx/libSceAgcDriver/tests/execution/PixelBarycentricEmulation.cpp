#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <span>
#include <string>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
using ShaderRecompiler::PixelInput;
using ShaderRecompiler::PixelInputBit;
using ShaderRecompiler::ShaderStage;

constexpr std::uint32_t Width = 64;
constexpr std::uint32_t Height = 48;
constexpr float Unwritten = -7.0f;
bool PassThrough = false;
bool NativePerVertex = false;
bool CompileOnly = false;
alignas(256) std::array<float, Width * Height * 4> Pixels{};

alignas(256) constexpr std::array<std::uint32_t, 8> VertexCode{
    0xe0382000, 0x80000005, 0xbf8c3f70, 0xf800020f, 0x03020100, 0xf80008cf, 0x03020100, 0xbf810000,
};

alignas(256) constexpr std::array<std::uint32_t, 3> BarycentricPixelCode{
    0xf800180f, 0x01000100, 0xbf810000,
};

alignas(256) constexpr std::array<std::uint32_t, 4> FirstVertexPixelCode{
    0xc80a0002, 0xf800180f, 0x02020202, 0xbf810000,
};

alignas(256) constexpr std::array<std::uint32_t, 5> FirstVertexXYPixelCode{
    0xc80a0002, 0xc80e0102, 0xf800180f, 0x03020302, 0xbf810000,
};

struct Vertex {
    float x;
    float y;
    float w;
};

constexpr std::array<Vertex, 3> TriangleCorners{{{-0.8f, -0.8f, 1.0f}, {0.9f, -0.6f, 2.5f}, {-0.5f, 0.85f, 0.5f}}};

std::array<std::array<float, 4>, 3> ClipPositions() {
    const auto& corners = TriangleCorners;
    std::array<std::array<float, 4>, 3> positions{};
    for (std::size_t i = 0; i < corners.size(); ++i) positions[i] = {corners[i].x * corners[i].w, corners[i].y * corners[i].w, 0.5f * corners[i].w, corners[i].w};
    return positions;
}

constexpr std::array<Vertex, 4> StripCorners{{{-0.8f, -0.8f, 1.0f}, {0.8f, -0.8f, 1.0f}, {-0.8f, 0.8f, 1.0f}, {0.8f, 0.8f, 1.0f}}};

std::array<std::array<float, 4>, 4> StripPositions() {
    std::array<std::array<float, 4>, 4> positions{};
    for (std::size_t i = 0; i < StripCorners.size(); ++i) positions[i] = {StripCorners[i].x, StripCorners[i].y, 0.5f, 1.0f};
    return positions;
}

std::array<std::uint32_t, 4> BufferDescriptor(const void* data, std::uint32_t stride, std::uint32_t count) {
    const auto address = reinterpret_cast<std::uintptr_t>(data);
    return {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu) | (stride << 16u), count, 0x01016facu};
}

ShaderRecompiler::RecompileResult Draw(AgcDriver::VulkanDevice& device, std::span<const std::uint32_t> pixelCode, std::uint32_t inputs, VkProvokingVertexModeEXT provoking = VK_PROVOKING_VERTEX_MODE_FIRST_VERTEX_EXT, bool strip = false, bool builtins = false) {
    Pixels.fill(Unwritten);
    auto target = device.Target();
    target.fragmentShaderBarycentricEnabled = NativePerVertex;
    target.hostInterpolationFirst = NativePerVertex;
    target.fragmentBarycentricBuiltins = builtins;
    static const auto trianglePositions = ClipPositions();
    static const auto stripPositions = StripPositions();
    const auto positions = strip ? std::span<const std::array<float, 4>>(stripPositions) : std::span<const std::array<float, 4>>(trianglePositions);

    std::vector<std::uint32_t> vertexUserData(4, 0u);
    const auto vertexBuffer = BufferDescriptor(positions.data(), 16u, static_cast<std::uint32_t>(positions.size()));
    std::copy(vertexBuffer.begin(), vertexBuffer.end(), vertexUserData.begin());
    const std::array<ShaderRecompiler::MemoryRegion, 1> vertexMemory{{{reinterpret_cast<std::uintptr_t>(VertexCode.data()), std::as_bytes(std::span(VertexCode))}}};
    ShaderRecompiler::RecompileRequest vertex{
        {ShaderStage::Vertex, reinterpret_cast<std::uintptr_t>(VertexCode.data()), VertexCode, 0, {}},
        {64u, 0, vertexUserData, std::nullopt, std::nullopt, ShaderRecompiler::ShaderVertexStageInfo{}, vertexMemory},
        target,
        {0, 0, 0, 64}
    };
    vertex.useCache = false;
    const auto vertexResult = ShaderRecompiler::Recompile(vertex);
    const auto vertexPush = static_cast<std::uint32_t>(vertexResult.pushConstants.size());

    ShaderRecompiler::ShaderPixelStageInfo pixel{};
    pixel.interpolatorCount = 1;
    if (PassThrough) pixel.interpolatorSettings[0] = 0x420u;
    pixel.inputAddr = inputs;
    pixel.hasPerspectiveCenterVgpr = (inputs & PixelInputBit(PixelInput::PerspectiveCenter)) != 0u;
    pixel.noPerspective = (inputs & PixelInputBit(PixelInput::LinearCenter)) != 0u;
    pixel.executeOnNoop = true;
    pixel.targetOutputMode[0] = 9;
    pixel.targetExportMapping.fill(0xe4u);
    const std::vector<std::uint32_t> pixelUserData;
    const std::array<ShaderRecompiler::MemoryRegion, 1> pixelMemory{{{reinterpret_cast<std::uintptr_t>(pixelCode.data()), std::as_bytes(pixelCode)}}};
    ShaderRecompiler::RecompileRequest fragment{
        {ShaderStage::Fragment, reinterpret_cast<std::uintptr_t>(pixelCode.data()), pixelCode, 0, {}},
        {64u, 0, pixelUserData, std::nullopt, pixel, std::nullopt, pixelMemory},
        target,
        PixelPushLayout(vertexPush, target)
    };
    fragment.useCache = false;
    auto pixelResult = ShaderRecompiler::Recompile(fragment);
    if (CompileOnly) return pixelResult;
    std::vector<AgcDriver::Graphics::CompiledShader> shaders{{ShaderStage::Vertex, &vertexResult, 0}};
    Require(!pixelResult.barycentricEmulation.active, "the pixel program emulates barycentrics, which Metal cannot draw");
    shaders.push_back({ShaderStage::Fragment, &pixelResult, PixelPushOffset(vertexPush, target)});

    AgcDriver::Graphics::State state{};
    state.stages = {AgcDriver::Graphics::ShaderPath::Vertex, 0u, 64u, 64u, std::nullopt, std::nullopt};
    state.color = {reinterpret_cast<std::uintptr_t>(Pixels.data()), {Width, Height}, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(Pixels), 0xe4u, AgcDriver::Graphics::ColorTileMode::Linear, 16u};
    state.colors = {state.color};
    state.hasColorTarget = true;
    state.renderExtent = {Width, Height};
    state.topology = strip ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    state.viewport = {0, static_cast<float>(Height), static_cast<float>(Width), -static_cast<float>(Height), 0, 1};
    state.negativeOneToOne = false;
    state.scissor = {{0, 0}, {Width, Height}};
    state.cullMode = VK_CULL_MODE_NONE;
    state.provokingVertexMode = provoking;
    state.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    state.blend.colorWriteMask = 15;
    state.blends = {state.blend};
    state.blendConstants = {};
    const AgcDriver::Pm4::DrawParameters draw{0, static_cast<std::uint32_t>(positions.size()), 0, 1, 0, false};
    device.Draw(state, draw, shaders);
    device.WaitIdle();
    return pixelResult;
}

struct Expected {
    bool inside;
    std::array<float, 3> linear;
    std::array<float, 3> perspective;
};

Expected Barycentrics(std::uint32_t x, std::uint32_t y, bool snapped) {
    const auto& corners = TriangleCorners;
    std::array<std::array<double, 2>, 3> window{};
    for (std::size_t i = 0; i < corners.size(); ++i) window[i] = {(corners[i].x + 1.0) * Width / 2.0, (1.0 - corners[i].y) * Height / 2.0};
    if (snapped) {
        for (auto& corner : window) {
            for (auto& coordinate : corner) coordinate = std::round(coordinate * 256.0) / 256.0;
        }
    }
    const double px = x + 0.5;
    const double py = y + 0.5;
    const auto edge = [](const std::array<double, 2>& a, const std::array<double, 2>& b, double cx, double cy) { return (b[0] - a[0]) * (cy - a[1]) - (b[1] - a[1]) * (cx - a[0]); };
    const double area = edge(window[0], window[1], window[2][0], window[2][1]);
    const std::array<double, 3> b{edge(window[1], window[2], px, py) / area, edge(window[2], window[0], px, py) / area, edge(window[0], window[1], px, py) / area};
    const bool inside = std::min({b[0], b[1], b[2]}) > 0.02;
    Expected expected{inside, {}, {}};
    double sum = 0.0;
    for (std::size_t i = 0; i < 3; ++i) sum += b[i] / corners[i].w;
    for (std::size_t i = 0; i < 3; ++i) {
        expected.linear[i] = static_cast<float>(b[i]);
        expected.perspective[i] = static_cast<float>(b[i] / corners[i].w / sum);
    }
    return expected;
}

Expected BarycentricsUnsnapped(std::uint32_t x, std::uint32_t y) {
    return Barycentrics(x, y, false);
}

Expected BarycentricsSnapped(std::uint32_t x, std::uint32_t y) {
    return Barycentrics(x, y, true);
}

bool MatchesEither(float value, float unsnapped, float snapped) {
    return std::fabs(value - unsnapped) <= 1e-4f || std::fabs(value - snapped) <= 1e-4f;
}

float Pixel(std::uint32_t x, std::uint32_t y, std::uint32_t channel) {
    return Pixels[(y * Width + x) * 4u + channel];
}

std::uint32_t CheckBarycentrics(const std::string& what, bool perspective) {
    std::uint32_t checked = 0;
    for (std::uint32_t y = 0; y < Height; ++y) {
        for (std::uint32_t x = 0; x < Width; ++x) {
            const auto expected = BarycentricsUnsnapped(x, y);
            if (!expected.inside) continue;
            const auto snapped = BarycentricsSnapped(x, y);
            const auto& weights = perspective ? expected.perspective : expected.linear;
            const auto& snappedWeights = perspective ? snapped.perspective : snapped.linear;
            for (std::uint32_t channel = 0; channel < 4; ++channel) {
                const auto value = Pixel(x, y, channel);
                const auto reference = weights[1u + (channel & 1u)];
                const auto snappedReference = snappedWeights[1u + (channel & 1u)];
                Require(MatchesEither(value, reference, snappedReference), what + ": pixel (" + std::to_string(x) + ", " + std::to_string(y) + ") channel " + std::to_string(channel) + " is " + std::to_string(value) + ", expected " + std::to_string(reference) + " or " + std::to_string(snappedReference));
            }
            ++checked;
        }
    }
    Require(checked > 200u, what + ": too few interior pixels were checked");
    return checked;
}

bool Drawn() {
    return std::any_of(Pixels.begin(), Pixels.end(), [](float value) { return value != Unwritten; });
}

struct StripPixel {
    bool inside;
    std::array<std::size_t, 3> order;
    std::array<double, 3> weights;
};

StripPixel StripBarycentrics(std::uint32_t x, std::uint32_t y, bool snapped) {
    std::array<std::array<double, 2>, 4> window{};
    for (std::size_t i = 0; i < StripCorners.size(); ++i) {
        window[i] = {(StripCorners[i].x + 1.0) * Width / 2.0, (1.0 - StripCorners[i].y) * Height / 2.0};
        if (snapped) {
            for (auto& coordinate : window[i]) coordinate = std::round(coordinate * 256.0) / 256.0;
        }
    }
    const double px = x + 0.5;
    const double py = y + 0.5;
    const auto edge = [](const std::array<double, 2>& a, const std::array<double, 2>& b, double cx, double cy) { return (b[0] - a[0]) * (cy - a[1]) - (b[1] - a[1]) * (cx - a[0]); };
    for (const std::array<std::size_t, 3> order : {std::array<std::size_t, 3>{0, 1, 2}, std::array<std::size_t, 3>{1, 3, 2}}) {
        const auto& a = window[order[0]];
        const auto& b = window[order[1]];
        const auto& c = window[order[2]];
        const double area = edge(a, b, c[0], c[1]);
        const std::array<double, 3> weights{edge(b, c, px, py) / area, edge(c, a, px, py) / area, edge(a, b, px, py) / area};
        if (std::min({weights[0], weights[1], weights[2]}) > 0.02) return {true, order, weights};
    }
    return {false, {}, {}};
}

void CheckFirstVertex(AgcDriver::VulkanDevice& device) {
    const auto perspective = PixelInputBit(PixelInput::PerspectiveCenter);
    PassThrough = true;
    const auto result = Draw(device, FirstVertexPixelCode, perspective);
    Require(!result.barycentricEmulation.active, "a pass-through input read only at P0 needed generated stages");
    Require(result.fragmentParameters.size() == 1 && result.fragmentParameters[0].flat && result.fragmentParameters[0].custom && !result.fragmentParameters[0].perVertex,
        "a pass-through input read only at P0 was not passed as a flat input");
    const auto positions = ClipPositions();
    Require(positions[0][0] != positions[1][0] && positions[0][0] != positions[2][0], "the vertices do not differ in the read value");
    std::uint32_t checked = 0;
    for (std::uint32_t y = 0; y < Height; ++y) {
        for (std::uint32_t x = 0; x < Width; ++x) {
            if (!BarycentricsUnsnapped(x, y).inside) continue;
            for (std::uint32_t channel = 0; channel < 4; ++channel) {
                Require(Pixel(x, y, channel) == positions[0][0], "pass-through P0: pixel (" + std::to_string(x) + ", " + std::to_string(y) + ") channel " + std::to_string(channel) + " is " + std::to_string(Pixel(x, y, channel)) + ", not the first vertex's " + std::to_string(positions[0][0]));
            }
            ++checked;
        }
    }
    Require(checked > 200u, "pass-through P0: too few interior pixels were checked");
    bool refused = false;
    try {
        Draw(device, FirstVertexPixelCode, perspective, VK_PROVOKING_VERTEX_MODE_LAST_VERTEX_EXT);
    } catch (const std::exception& error) {
        const std::string message = error.what();
        refused = message.find("pass-through input read only at P0") != std::string::npos || message.find("last provoking vertex requires VK_EXT_provoking_vertex") != std::string::npos;
    }
    Require(refused, "a pass-through input read only at P0 was drawn with the last provoking vertex");
    Draw(device, FirstVertexXYPixelCode, perspective, VK_PROVOKING_VERTEX_MODE_FIRST_VERTEX_EXT, true);
    const auto strip = StripPositions();
    std::array<std::uint32_t, 2> stripChecked{};
    for (std::uint32_t y = 0; y < Height; ++y) {
        for (std::uint32_t x = 0; x < Width; ++x) {
            const auto expected = StripBarycentrics(x, y, false);
            if (!expected.inside) continue;
            const auto first = expected.order[0];
            for (std::uint32_t channel = 0; channel < 4; ++channel) {
                Require(Pixel(x, y, channel) == strip[first][channel & 1u], "pass-through P0 strip: pixel (" + std::to_string(x) + ", " + std::to_string(y) + ") channel " + std::to_string(channel) + " is " + std::to_string(Pixel(x, y, channel)) + ", not vertex " + std::to_string(first) + "'s " + std::to_string(strip[first][channel & 1u]));
            }
            ++stripChecked[first];
        }
    }
    Require(stripChecked[0] > 200u && stripChecked[1] > 200u, "pass-through P0 strip: too few pixels of each triangle were checked");
    NativePerVertex = true;
    CompileOnly = true;
    const auto native = Draw(device, FirstVertexPixelCode, perspective);
    NativePerVertex = false;
    CompileOnly = false;
    Require(!native.barycentricEmulation.active && native.fragmentParameters.size() == 1 && native.fragmentParameters[0].perVertex && !native.fragmentParameters[0].flat,
        "with native per-vertex inputs preferred after host interpolation, a pass-through input read only at P0 stopped being read per vertex");
    PassThrough = false;
    std::printf("a pass-through input read only at P0 is a flat input of the first vertex: %u pixels, %u and %u of a strip's even and odd triangle\n", checked, stripChecked[0], stripChecked[1]);
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        if (device->Target().fragmentBarycentricBuiltins) {
            const auto perspective = PixelInputBit(PixelInput::PerspectiveCenter);
            const auto linear = PixelInputBit(PixelInput::LinearCenter);
            auto builtin = Draw(*device, BarycentricPixelCode, perspective, VK_PROVOKING_VERTEX_MODE_FIRST_VERTEX_EXT, false, true);
            Require(!builtin.barycentricEmulation.active, "reading PERSP_CENTER I/J with barycentric built-ins needed generated stages");
            const auto builtinSmooth = CheckBarycentrics("PERSP_CENTER I/J from BaryCoordKHR", true);
            builtin = Draw(*device, BarycentricPixelCode, linear, VK_PROVOKING_VERTEX_MODE_FIRST_VERTEX_EXT, false, true);
            Require(!builtin.barycentricEmulation.active, "reading LINEAR_CENTER I/J with barycentric built-ins needed generated stages");
            const auto builtinLinear = CheckBarycentrics("LINEAR_CENTER I/J from BaryCoordNoPerspKHR", false);
            std::printf("barycentric built-in tests passed: %u perspective and %u linear I/J pixels\n", builtinSmooth, builtinLinear);
        }
        CheckFirstVertex(*device);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
