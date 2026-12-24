#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
using ShaderRecompiler::ShaderStage;

constexpr std::uint32_t Sentinel = 0xdeadbeefu;
constexpr std::uint32_t Width = 64;
constexpr std::uint32_t Height = 32;
constexpr std::uint32_t Results = 16;
alignas(256) std::array<std::byte, Width * Height * 4> Pixels{};
alignas(256) std::array<std::uint32_t, Width * Height * Results> Outputs{};

alignas(256) constexpr std::array<std::uint32_t, 6> VertexCode{
    0xe0382000, 0x80000005, 0xbf8c3f70, 0xf80008cf, 0x03020100, 0xbf810000,
};

alignas(256) constexpr std::array<std::uint32_t, 76> PixelCode{
    0x7e080f00, 0x7e0a0f01, 0xd5430006, 0x04118105, 0xbefc03ff, 0x0000ffff, 0x7e140280, 0x7e160d06,
    0x7e1802ff, 0x447a0000, 0x7e1a02ff, 0x43fa0000, 0x7e1c02c5, 0xd8340000, 0x00000b0a, 0xd8c80000,
    0x14000c0a, 0xd8cc0000, 0x15000d0a, 0xd8b40000, 0x1600060a, 0xd8940000, 0x17000e0a, 0xd8a00000,
    0x1800060a, 0xd8840000, 0x1900060a, 0xd8880000, 0x1a00060a, 0xd8d80000, 0x1b00000a, 0x7e1e02c1,
    0x7e200306, 0x7e220281, 0xd9340008, 0x00000f0a, 0xd9800008, 0x1c00100a, 0x4a240cc1, 0x4a260c82,
    0x7e220306, 0xd9c00008, 0x1e10120a, 0xd9d80008, 0x2000000a, 0x7e0e02ff, 0x00000f0f, 0x7e1002ff,
    0x00001000, 0xd8340004, 0x0000060a, 0xd8240004, 0x0000070a, 0xd8280004, 0x0000080a, 0xd82c0004,
    0x0000060a, 0xd8d80004, 0x2200000a, 0xd8340010, 0x00000c0a, 0xd8f40010, 0x23000000, 0xbf8c0000,
    0xe0782000, 0x80011406, 0xe0782010, 0x80011806, 0xe0782020, 0x80011c06, 0xe0782030, 0x80012006,
    0x7e0e02f2, 0xf800180f, 0x07070707, 0xbf810000,
};

std::array<std::uint32_t, Results> Expected(std::uint32_t pixel) {
    const auto bits = [](float value) { return std::bit_cast<std::uint32_t>(value); };
    const auto value = static_cast<float>(pixel);
    const auto smaller = std::min(value, 1000.0f);
    constexpr std::uint32_t minusFive = 0xfffffffbu;
    const std::uint64_t first = (std::uint64_t{pixel} << 32u) | 0xffffffffu;
    const std::uint64_t added = first + ((std::uint64_t{1} << 32u) | pixel);
    const std::uint64_t comparator = (std::uint64_t{pixel + 2u} << 32u) | (pixel - 1u);
    const std::uint64_t swapped = added == comparator ? (std::uint64_t{pixel} << 32u) | pixel : added;
    const auto low = [](std::uint64_t wide) { return static_cast<std::uint32_t>(wide); };
    const auto high = [](std::uint64_t wide) { return static_cast<std::uint32_t>(wide >> 32u); };
    return {
        bits(value), bits(smaller), bits(std::max(smaller, 500.0f)), pixel,
        minusFive, minusFive, minusFive - pixel, pixel - (minusFive - pixel),
        low(first), high(first), low(added), high(added),
        low(swapped), high(swapped), ((pixel & 0xf0fu) | 0x1000u) ^ pixel, bits(1000.0f),
    };
}

std::array<std::uint32_t, 4> BufferDescriptor(const void* data, std::uint32_t stride, std::uint32_t count) {
    const auto address = reinterpret_cast<std::uintptr_t>(data);
    return {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu) | (stride << 16u), count, 0x01016facu};
}

constexpr std::array<std::array<float, 4>, 3> Triangles{{
    {-1.0f, -1.0f, 0.5f, 1.0f}, {3.0f, -1.0f, 0.5f, 1.0f}, {-1.0f, 3.0f, 0.5f, 1.0f}
}};

void Draw(AgcDriver::VulkanDevice& device, std::uint32_t waveSize) {
    const auto& triangles = Triangles;
    Pixels.fill(std::byte{0});
    Outputs.fill(Sentinel);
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
    std::vector<std::uint32_t> pixelUserData(8, 0u);
    const auto results = BufferDescriptor(Outputs.data(), Results * 4u, Width * Height);
    std::copy(results.begin(), results.end(), pixelUserData.begin() + 4);
    const std::array<ShaderRecompiler::MemoryRegion, 1> pixelMemory{{{reinterpret_cast<std::uintptr_t>(PixelCode.data()), std::as_bytes(std::span(PixelCode))}}};
    ShaderRecompiler::RecompileRequest fragment{
        {ShaderStage::Fragment, reinterpret_cast<std::uintptr_t>(PixelCode.data()), PixelCode, 0, {}},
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

void Check(std::uint32_t waveSize) {
    static constexpr std::array<const char*, Results> names{"ds_min_rtn_f32", "ds_max_rtn_f32", "ds_wrxchg_rtn_b32", "ds_min_rtn_i32", "ds_max_rtn_u32", "ds_sub_rtn_u32", "ds_rsub_rtn_u32", "32-bit atomics dword", "ds_add_rtn_u64 low", "ds_add_rtn_u64 high", "ds_cmpst_rtn_b64 low", "ds_cmpst_rtn_b64 high", "64-bit atomics low", "64-bit atomics high", "ds_and_b32, ds_or_b32 and ds_xor_b32 dword", "ds_consume"};
    const auto what = "pixel LDS atomics wave" + std::to_string(waveSize);
    for (std::uint32_t pixel = 0; pixel < Width * Height; ++pixel) {
        for (std::uint32_t channel = 0; channel < 4; ++channel) {
            Require(Pixels[pixel * 4u + channel] == std::byte{255}, what + ": missing color at pixel " + std::to_string(pixel));
        }
        const auto expected = Expected(pixel);
        for (std::uint32_t slot = 0; slot < Results; ++slot) {
            const auto actual = Outputs[pixel * Results + slot];
            Require(actual == expected[slot], what + ": pixel " + std::to_string(pixel) + " " + names[slot] + " expected " + std::to_string(expected[slot]) + " got " + std::to_string(actual));
        }
    }
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        for (const auto waveSize : {64u, 32u}) {
            std::fprintf(stderr, "pixel LDS atomics wave%u\n", waveSize);
            for (std::uint32_t pass = 0; pass < 2; ++pass) {
                Draw(*device, waveSize);
                Check(waveSize);
            }
        }
        std::puts("pixel LDS atomics tests passed: 4 draws, 8192 pixels, 131072 results");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
