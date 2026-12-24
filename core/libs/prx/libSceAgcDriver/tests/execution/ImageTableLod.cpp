#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <span>
#include <string>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
using ShaderRecompiler::ShaderStage;

constexpr std::uint32_t Sentinel = 0xdeadbeefu;
constexpr std::uint32_t Width = 64;
constexpr std::uint32_t Height = 64;
constexpr std::uint32_t Results = 2;
constexpr std::uint32_t Format32UInt = 20;
constexpr std::uint32_t Format32Float = 22;
constexpr std::uint32_t Type2D = 9;
constexpr std::uint32_t MaxSize = 512;
alignas(256) std::array<std::byte, Width * Height * 4> Pixels{};
alignas(256) std::array<std::uint32_t, Width * Height * Results> Outputs{};
alignas(256) std::array<std::uint32_t, MaxSize * MaxSize> Texels{};
constexpr std::array<std::uint32_t, 4> Sampler{0u, (4u * 256u) << 12u, 1u << 24u, 0u};

struct Entry {
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t format;
    float lod;
};

constexpr std::array<Entry, 5> Entries{{
    {64u, 64u, Format32Float, 0.0f},
    {256u, 256u, Format32Float, 2.0f},
    {128u, 64u, Format32UInt, 1.0f},
    {64u, 512u, Format32Float, 3.0f},
    {512u, 512u, Format32UInt, 3.0f},
}};
alignas(256) std::array<std::uint32_t, Entries.size() * 4> Table{};

alignas(256) constexpr std::array<std::uint32_t, 6> VertexCode{
    0xe0382000, 0x80000005, 0xbf8c3f70, 0xf80008cf, 0x03020100, 0xbf810000,
};

alignas(256) constexpr std::array<std::uint32_t, 24> PixelCodeWave64{
    0xbe94047e, 0xbefe0a7e, 0x8f058404, 0xf4280300, 0x0a000000, 0x7e080f00, 0x7e0a0f01, 0xd5430006,
    0x04118105, 0x100400ff, 0x3c800000, 0x100602ff, 0x3c800000, 0xbf8c0000, 0xf1808308, 0x00831002,
    0xbf8c0000, 0xbefe0414, 0xe0742000, 0x80021006, 0x7e0e02f2, 0xf800180f, 0x07070707, 0xbf810000,
};

alignas(256) constexpr std::array<std::uint32_t, 24> PixelCodeWave32{
    0xbe94037e, 0xbefe097e, 0x8f058404, 0xf4280300, 0x0a000000, 0x7e080f00, 0x7e0a0f01, 0xd5430006,
    0x04118105, 0x100400ff, 0x3c800000, 0x100602ff, 0x3c800000, 0xbf8c0000, 0xf1808308, 0x00831002,
    0xbf8c0000, 0xbefe0314, 0xe0742000, 0x80021006, 0x7e0e02f2, 0xf800180f, 0x07070707, 0xbf810000,
};

std::array<std::uint32_t, 4> BufferDescriptor(const void* data, std::uint32_t stride, std::uint32_t count) {
    const auto address = reinterpret_cast<std::uintptr_t>(data);
    return {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu) | (stride << 16u), count, stride == 0u ? 0x31016facu : 0x01016facu};
}

std::array<std::uint32_t, 4> ImageDescriptor(const Entry& entry) {
    const auto address = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(Texels.data()));
    return {
        static_cast<std::uint32_t>(address >> 8u),
        static_cast<std::uint32_t>((address >> 40u) & 0xffu) | (entry.format << 20u) | (((entry.width - 1u) & 3u) << 30u),
        ((entry.width - 1u) >> 2u) | ((entry.height - 1u) << 14u) | (1u << 31u),
        0xfacu | (Type2D << 28u),
    };
}

constexpr std::array<std::array<float, 4>, 3> Triangles{{
    {-1.0f, -1.0f, 0.5f, 1.0f}, {3.0f, -1.0f, 0.5f, 1.0f}, {-1.0f, 3.0f, 0.5f, 1.0f}
}};

void Draw(AgcDriver::VulkanDevice& device, std::uint32_t waveSize, std::uint32_t entry) {
    const auto& triangles = Triangles;
    Pixels.fill(std::byte{0});
    Outputs.fill(Sentinel);
    const auto& pixelCode = waveSize == 64u ? PixelCodeWave64 : PixelCodeWave32;
    const auto target = device.Target();

    std::vector<std::uint32_t> vertexUserData(4, 0u);
    const auto vertexBuffer = BufferDescriptor(triangles.data(), 16u, static_cast<std::uint32_t>(triangles.size()));
    std::copy(vertexBuffer.begin(), vertexBuffer.end(), vertexUserData.begin());
    const std::array<ShaderRecompiler::MemoryRegion, 1> vertexMemory{{{reinterpret_cast<std::uintptr_t>(VertexCode.data()), std::as_bytes(std::span(VertexCode))}}};
    ShaderRecompiler::RecompileRequest vertex{
        {ShaderStage::Vertex, reinterpret_cast<std::uintptr_t>(VertexCode.data()), VertexCode, 0, {}},
        {waveSize, 0, vertexUserData, std::nullopt, std::nullopt, ShaderRecompiler::ShaderVertexStageInfo{}, vertexMemory},
        target,
        {0, 0, 0, 64}
    };
    vertex.useCache = false;
    const auto vertexResult = ShaderRecompiler::Recompile(vertex);
    const auto vertexPush = static_cast<std::uint32_t>(vertexResult.pushConstants.size());

    ShaderRecompiler::ShaderPixelStageInfo pixel{};
    pixel.wave32 = waveSize == 32u;
    pixel.inputAddr = ShaderRecompiler::PixelInputBit(ShaderRecompiler::PixelInput::PositionX) | ShaderRecompiler::PixelInputBit(ShaderRecompiler::PixelInput::PositionY);
    pixel.posX = true;
    pixel.posY = true;
    pixel.targetOutputMode[0] = 9;
    pixel.targetExportMapping.fill(0xe4u);
    std::vector<std::uint32_t> pixelUserData(20, 0u);
    const auto table = BufferDescriptor(Table.data(), 0u, static_cast<std::uint32_t>(sizeof(Table)));
    const auto results = BufferDescriptor(Outputs.data(), Results * 4u, Width * Height);
    std::copy(table.begin(), table.end(), pixelUserData.begin());
    pixelUserData[4] = entry;
    std::copy(results.begin(), results.end(), pixelUserData.begin() + 8);
    std::copy(Sampler.begin(), Sampler.end(), pixelUserData.begin() + 16);
    const std::array<ShaderRecompiler::MemoryRegion, 2> pixelMemory{{
        {reinterpret_cast<std::uintptr_t>(pixelCode.data()), std::as_bytes(std::span(pixelCode))},
        {reinterpret_cast<std::uintptr_t>(Table.data()), std::as_bytes(std::span(Table))}
    }};
    ShaderRecompiler::RecompileRequest fragment{
        {ShaderStage::Fragment, reinterpret_cast<std::uintptr_t>(pixelCode.data()), pixelCode, 0, {}},
        {waveSize, 0, pixelUserData, std::nullopt, pixel, std::nullopt, pixelMemory},
        target,
        PixelPushLayout(vertexPush, target)
    };
    fragment.useCache = false;
    const auto pixelResult = ShaderRecompiler::Recompile(fragment);
    const std::array<AgcDriver::Graphics::CompiledShader, 2> shaders{{
        {ShaderStage::Vertex, &vertexResult, 0},
        {ShaderStage::Fragment, &pixelResult, PixelPushOffset(vertexPush, target)}
    }};

    AgcDriver::Graphics::State state{};
    state.stages = {AgcDriver::Graphics::ShaderPath::Vertex, 0u, waveSize, waveSize, std::nullopt, std::nullopt};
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
    const AgcDriver::Pm4::DrawParameters draw{0, static_cast<std::uint32_t>(triangles.size()), 0, 1, 0, false};
    device.Draw(state, draw, shaders);
    device.WaitIdle();
}

void Check(std::uint32_t waveSize, std::uint32_t entry) {
    const auto expected = Entries[entry].lod;
    const auto what = "image table LOD query wave" + std::to_string(waveSize) + " entry " + std::to_string(entry);
    for (std::uint32_t pixel = 0; pixel < Width * Height; ++pixel) {
        const auto clamped = std::bit_cast<float>(Outputs[pixel * Results]);
        const auto unclamped = std::bit_cast<float>(Outputs[pixel * Results + 1u]);
        const auto where = what + " pixel " + std::to_string(pixel);
        Require(Pixels[pixel * 4u] == std::byte{255}, where + ": missing color");
        Require(clamped == 0.0f, where + ": the clamped LOD of an image with one level is " + std::to_string(clamped));
        Require(std::abs(unclamped - expected) < 0.05f, where + ": the LOD is " + std::to_string(unclamped) + ", expected " + std::to_string(expected));
    }
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        for (std::size_t entry = 0; entry < Entries.size(); ++entry) std::ranges::copy(ImageDescriptor(Entries[entry]), Table.begin() + static_cast<std::ptrdiff_t>(entry * 4u));
        for (const auto waveSize : {64u, 32u}) {
            for (std::uint32_t entry = 0; entry < Entries.size(); ++entry) {
                Draw(*device, waveSize, entry);
                Check(waveSize, entry);
            }
        }
        std::puts("image table LOD query tests passed: 10 draws, 40960 pixels");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
