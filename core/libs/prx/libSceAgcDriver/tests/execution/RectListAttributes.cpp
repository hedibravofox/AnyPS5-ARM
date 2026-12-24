#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Pipeline.hpp"
#include "prx/libSceAgcDriver/Graphics/include/VertexInput.hpp"
#include "MslBackend/MslEmitter.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <iostream>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace AgcDriver::Graphics;
using ShaderRecompiler::ShaderStage;

constexpr std::uint32_t Extent = 256;
constexpr std::uint32_t Pixels = Extent * Extent;
constexpr std::uint32_t FirstVertex = 3;
constexpr std::uint32_t Vertices = Pixels * 3u;
constexpr std::uint32_t Records = Vertices + FirstVertex;
constexpr std::uint32_t ShortPixels = 65536u / 3u;
constexpr std::uint32_t FirstInstance = 2;
constexpr std::uint32_t Instances = 3;
constexpr std::uint32_t FloatFormat = 77;
constexpr std::uint32_t Selectors = 0xfacu;
constexpr std::uint32_t Unwritten = 0xdeadbeefu;

using Position = std::array<float, 4>;
using Element = std::array<std::uint32_t, 4>;
using Image = std::array<Element, Pixels>;

alignas(256) std::array<Position, Records> RectanglePositions{};
alignas(256) std::array<Position, Records> TrianglePositions{};
alignas(256) std::array<Element, Records> Elements{};
alignas(256) Image RectangleImage{};
alignas(256) Image TriangleImage{};

alignas(256) constexpr std::array<std::uint32_t, 6> VertexCode{0xbe822100u, 0xf80008cfu, 0x0b0a0908u, 0xf800020fu, 0x0f0e0d0cu, 0xbf810000u};
alignas(256) constexpr std::array<std::uint32_t, 7> PixelCode{0xc8020002u, 0xc8060102u, 0xc80a0202u, 0xc80e0302u, 0xf800180fu, 0x03020100u, 0xbf810000u};

struct Case {
    std::string name;
    std::uint32_t format = FloatFormat;
    std::uint32_t stride = sizeof(Element);
    std::uint32_t fetchIndex = 0;
    std::uint32_t instances = 1;
    std::uint32_t firstInstance = 0;
    bool null = false;
    std::uint32_t boundsRule = 0;
    std::uint32_t indexBytes = 0;

    std::uint32_t Covered() const { return indexBytes == 2u ? ShortPixels : Pixels; }
};

alignas(256) std::array<std::uint16_t, ShortPixels * 3u> ShortIndices{};
alignas(256) std::array<std::uint32_t, Vertices> LongIndices{};

std::uint32_t Scrambled(std::uint32_t value) {
    value = (value ^ (value >> 16u)) * 0x45d9f3bu;
    value = (value ^ (value >> 16u)) * 0x45d9f3bu;
    return value ^ (value >> 16u);
}

void FillInputs() {
    for (std::uint32_t pixel = 0; pixel < Pixels; ++pixel) {
        const auto x = static_cast<float>(pixel % Extent);
        const auto y = static_cast<float>(pixel / Extent);
        const auto at = [](float column, float row) { return Position{column * 2.0f / Extent - 1.0f, 1.0f - row * 2.0f / Extent, 0.5f, 1.0f}; };
        auto* rectangle = &RectanglePositions[FirstVertex + pixel * 3u];
        const std::array<Position, 3> corners{at(x, y), at(x + 1.0f, y), at(x, y + 1.0f)};
        for (std::uint32_t corner = 0; corner < 3u; ++corner) rectangle[corner] = corners[(corner + pixel) % 3u];
        auto* triangle = &TrianglePositions[FirstVertex + pixel * 3u];
        triangle[0] = at(x, y);
        triangle[1] = at(x + 1.5f, y);
        triangle[2] = at(x, y + 1.5f);
    }
    for (std::uint32_t index = 0; index < LongIndices.size(); ++index) LongIndices[index] = (Pixels - 1u - index / 3u) * 3u + index % 3u;
    for (std::uint32_t index = 0; index < ShortIndices.size(); ++index) ShortIndices[index] = static_cast<std::uint16_t>((ShortPixels - 1u - index / 3u) * 3u + index % 3u);
    for (std::uint32_t record = 0; record < Records; ++record) {
        const auto index = record >= FirstVertex ? (record - FirstVertex) / 3u + ((record - FirstVertex) % 3u) * 0x5555u : 0x1234u + record;
        Elements[record] = {(index & 0xffffu) | (Scrambled(index) << 16u), Scrambled(index + 0x10000u), Scrambled(index + 0x20000u), Scrambled(index + 0x30000u)};
    }
}

std::array<std::uint32_t, 4> Descriptor(const void* data, std::uint32_t stride, std::uint32_t format, std::uint32_t boundsRule = 0u) {
    const auto address = reinterpret_cast<std::uintptr_t>(data);
    return {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu) | (stride << 16u), Records, 0x01000000u | (boundsRule << 28u) | (format << 12u) | Selectors};
}

ShaderRecompiler::RecompileResult Vertex(const AgcDriver::VulkanDevice& device, const Case& value, const Position* positions) {
    ShaderRecompiler::ShaderVertexStageInfo info{};
    info.resourcesNum = 2;
    info.resources[0].fields = Descriptor(positions, sizeof(Position), FloatFormat);
    info.resourcesDst[0] = {8, 4, 0, 0};
    if (!value.null) info.resources[1].fields = Descriptor(Elements.data(), value.stride, value.format, value.boundsRule);
    info.resourcesDst[1] = {12, 4, 1, value.fetchIndex};
    info.fetchAttribReg = 8;
    info.fetchBufferReg = 10;
    info.fetchEmbedded = true;
    const std::array<std::uint32_t, 12> userData{0x10000000u, 1u};
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(VertexCode.data()), std::as_bytes(std::span(VertexCode))}}};
    ShaderRecompiler::RecompileRequest request{
        {ShaderStage::Vertex, reinterpret_cast<std::uintptr_t>(VertexCode.data()), VertexCode, 0, {}},
        {64u, 0, userData, std::nullopt, std::nullopt, info, memory},
        device.Target(),
        {0, 0, 0, 64}
    };
    request.useCache = false;
    auto result = ShaderRecompiler::Recompile(request);
    Require(result.vertexAttributes.size() == 2u, value.name + ": the fetches did not become two vertex attributes");
    return result;
}

ShaderRecompiler::RecompileResult Pixel(const AgcDriver::VulkanDevice& device, std::uint32_t vertexPush) {
    ShaderRecompiler::ShaderPixelStageInfo info{};
    info.interpolatorCount = 1;
    info.interpolatorSettings[0] = 0x400u;
    info.inputAddr = ShaderRecompiler::PixelInputBit(ShaderRecompiler::PixelInput::PerspectiveCenter);
    info.hasPerspectiveCenterVgpr = true;
    info.targetOutputMode[0] = 9;
    info.targetExportMapping.fill(0xe4u);
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(PixelCode.data()), std::as_bytes(std::span(PixelCode))}}};
    ShaderRecompiler::RecompileRequest request{
        {ShaderStage::Fragment, reinterpret_cast<std::uintptr_t>(PixelCode.data()), PixelCode, 0, {}},
        {64u, 0, {}, std::nullopt, info, std::nullopt, memory},
        device.Target(),
        PixelPushLayout(vertexPush, device.Target())
    };
    request.useCache = false;
    return ShaderRecompiler::Recompile(request);
}

void Draw(AgcDriver::VulkanDevice& device, const Case& value, bool rectangles, Image& image) {
    image.fill({Unwritten, Unwritten, Unwritten, Unwritten});
    const auto vertex = Vertex(device, value, rectangles ? RectanglePositions.data() : TrianglePositions.data());
    const auto vertexPush = static_cast<std::uint32_t>(vertex.pushConstants.size());
    const auto pixel = Pixel(device, vertexPush);
    State state{};
    state.stages = {ShaderPath::Vertex, 0u, 64u, 64u, std::nullopt, std::nullopt};
    state.color = {reinterpret_cast<std::uintptr_t>(image.data()), {Extent, Extent}, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(image), 0xe4u, ColorTileMode::Linear, 16u};
    state.colors = {state.color};
    state.hasColorTarget = true;
    state.rectList = rectangles;
    state.renderExtent = {Extent, Extent};
    state.topology = rectangles ? VK_PRIMITIVE_TOPOLOGY_PATCH_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    state.viewport = {0.0f, static_cast<float>(Extent), static_cast<float>(Extent), -static_cast<float>(Extent), 0.0f, 1.0f};
    state.scissor = {{0, 0}, {Extent, Extent}};
    state.cullMode = VK_CULL_MODE_NONE;
    state.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    state.blend.colorWriteMask = 15u;
    state.blends = {state.blend};
    AgcDriver::Pm4::DrawParameters draw{0u, Vertices, 0u, value.instances, 0u, false, FirstVertex, value.firstInstance};
    if (value.indexBytes != 0u) {
        draw.indexed = true;
        draw.indexCount = value.Covered() * 3u;
        draw.indexSize = value.indexBytes;
        draw.indexAddress = value.indexBytes == 2u ? reinterpret_cast<std::uintptr_t>(ShortIndices.data()) : reinterpret_cast<std::uintptr_t>(LongIndices.data());
    }
    ShaderRecompiler::RecompileResult expanded;
    if (rectangles) {
        const auto refusal = RectListRefusal(state, vertex, pixel, device.Target());
        Require(refusal.empty(), value.name + ": the rect list is not drawn from Metal text: " + std::string(refusal));
        expanded = RectListVertex(vertex, pixel, false);
        Require(ShaderRecompiler::MslModulePullsVertexAttributes(expanded.msl.Words()) && !ShaderRecompiler::MslModulePullsVertexAttributes(vertex.msl.Words()), value.name + ": the expanded vertex function is not the one that fetches its own attributes");
    }
    const std::array<CompiledShader, 2> shaders{{
        {ShaderStage::Vertex, rectangles ? &expanded : &vertex, 0u},
        {ShaderStage::Fragment, &pixel, PixelPushOffset(vertexPush, device.Target())},
    }};
    device.Draw(state, draw, shaders);
    device.WaitIdle();
}

std::string Text(const Element& element) {
    char text[64];
    std::snprintf(text, sizeof(text), "%08x %08x %08x %08x", element[0], element[1], element[2], element[3]);
    return text;
}

void Compare(const Case& value, std::size_t distinct) {
    std::set<Element> seen;
    std::string listed;
    std::size_t wrong = 0;
    for (std::uint32_t pixel = 0; pixel < Pixels; ++pixel) {
        const auto& rectangle = RectangleImage[pixel];
        const auto& triangle = TriangleImage[pixel];
        Require(pixel >= value.Covered() || triangle != Element{Unwritten, Unwritten, Unwritten, Unwritten}, value.name + ": the triangle of pixel " + std::to_string(pixel) + " was not drawn");
        seen.insert(triangle);
        if (rectangle == triangle || ++wrong > 4u) continue;
        listed += "; pixel " + std::to_string(pixel) + " of record " + Text(Elements[FirstVertex + pixel * 3u]) + " is " + Text(rectangle) + ", and " + Text(triangle) + " from Metal's own fetch";
    }
    Require(wrong == 0u, value.name + ": " + std::to_string(wrong) + " pixels differ" + listed);
    Require(seen.size() >= distinct, value.name + ": the pixels hold only " + std::to_string(seen.size()) + " values, expected at least " + std::to_string(distinct));
}

bool Supported(const AgcDriver::VulkanDevice& device, std::uint32_t format) {
    ShaderRecompiler::VertexAttribute attribute{};
    attribute.components = 4;
    attribute.resource.fields = Descriptor(Elements.data(), sizeof(Element), format);
    for (std::uint32_t components = 1; components <= 4u; ++components) {
        if (device.SupportsVertexBufferFormat(DecodeVertexFormat(attribute, components).format)) return true;
    }
    return false;
}

int Run(AgcDriver::VulkanDevice& device) {
    if (!device.Target().mslModules) {
        std::puts("skipped, the device takes no Metal text");
        return VulkanTestSkipped;
    }
    FillInputs();
    const auto check = [&](const Case& value, std::size_t distinct) {
        Draw(device, value, false, TriangleImage);
        Draw(device, value, true, RectangleImage);
        Compare(value, distinct);
    };
    std::uint32_t formats = 0;
    std::string unsupported;
    std::string refused;
    const auto refusal = [&](const Case& value, bool rectangles) {
        try {
            Draw(device, value, rectangles, rectangles ? RectangleImage : TriangleImage);
        } catch (const std::exception& error) {
            const std::string reason = error.what();
            if (reason.find("vertex format") == std::string::npos || reason.find("is not implemented") == std::string::npos) throw;
            return true;
        }
        return false;
    };
    const auto formatCheck = [&](std::uint32_t format) {
        if (!Supported(device, format)) {
            unsupported += " " + std::to_string(format);
            return;
        }
        const Case value{"vertex format " + std::to_string(format), format};
        const bool triangles = refusal(value, false);
        Require(refusal(value, true) == triangles, value.name + (triangles ? ": refused by Metal's own fetch only" : ": refused by the rect list only"));
        if (triangles) {
            refused += " " + std::to_string(format);
            return;
        }
        Compare(value, format <= 6u ? 128u : 4096u);
        ++formats;
    };
    for (std::uint32_t format = 1; format <= 29u; ++format) formatCheck(format);
    formatCheck(36u);
    for (std::uint32_t format = 50; format <= 77u; ++format) formatCheck(format);
    std::printf("formats: %u fetched as Metal fetches them, refused by both routes:%s, unsupported by the device:%s\n", formats, refused.c_str(), unsupported.c_str());
    check({"an attribute per instance", FloatFormat, sizeof(Element), 1u, Instances, FirstInstance}, 1u);
    Require(RectangleImage[0] == Elements[FirstInstance + Instances - 1u], "an attribute per instance: the last instance's record was not fetched");
    check({"an attribute per vertex in several instances", FloatFormat, sizeof(Element), 0u, Instances, FirstInstance}, 4096u);
    check({"a stride of zero with bounds in bytes", FloatFormat, 0u, 0u, 1u, 0u, false, 3u}, 1u);
    Require(RectangleImage[Pixels - 1u] == Elements[0], "a stride of zero with bounds in bytes: the pixels hold " + Text(RectangleImage[Pixels - 1u]) + " and not the first record " + Text(Elements[0]));
    check({"a stride of zero with bounds in records", FloatFormat, 0u}, 1u);
    Require(RectangleImage[Pixels - 1u] == Element{}, "a stride of zero with bounds in records: the pixels hold " + Text(RectangleImage[Pixels - 1u]) + " and not zeros");
    for (const auto bytes : {2u, 4u}) check({"indices of " + std::to_string(bytes) + " bytes", FloatFormat, sizeof(Element), 0u, 1u, 0u, false, 0u, bytes}, 4096u);
    check({"a null descriptor", FloatFormat, sizeof(Element), 0u, 1u, 0u, true}, 1u);
    std::puts("rates: per instance, per vertex in several instances, a stride of zero, 16- and 32-bit indices and a null descriptor");
    return 0;
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        return Run(*device);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
