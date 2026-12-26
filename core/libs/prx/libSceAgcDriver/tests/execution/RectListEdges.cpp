#include "prx/libSceAgcDriver/Execution/include/Driver/Driver.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Pipeline.hpp"
#include "prx/libSceAgcDriver/Submit/include/Dcb.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;

constexpr std::byte Kept{0x40};
constexpr std::uint32_t Width = 64;
constexpr std::uint32_t Height = 4;
constexpr std::uint32_t BlendAddOneOne = 0x61010101u;
constexpr std::uint32_t FirstVertex = 3;
constexpr std::uint32_t RasterMode = 0x240;
constexpr std::uint32_t ProvokingVertexLast = 1u << 19u;
constexpr std::uint32_t FlatShade = 0x400;
constexpr std::uint8_t FlatOfFirstVertex = 0x40;
constexpr std::uint8_t FlatOfLastVertex = 0xbf;
constexpr std::uint32_t WeightDraws = 7;
constexpr std::uint32_t ExpandedDraws = 8 + WeightDraws;
constexpr float FirstShift = -0.625f;
constexpr float SecondShift = 0.375f;
constexpr std::uint32_t FirstShiftLeft = 8;
constexpr std::uint32_t SecondShiftLeft = 40;
constexpr std::uint32_t ShiftWidth = 8;
constexpr std::string_view InvalidRectangleMessage = "rect-list requires finite nondegenerate axis-aligned positions with equal positive W";

using Pixel = std::array<std::uint8_t, 4>;
using Target = std::array<std::byte, Width * Height * 4>;

alignas(256) constexpr std::array<std::uint32_t, 20> CornerVertexCode{
    0x7e000d05u, 0x080200f4u, 0x10020300u, 0x100202f4u, 0x060202f3u, 0x060400f3u, 0x10040500u, 0x060404f3u,
    0x7e060208u, 0x7e0802f2u, 0x7e0a02ffu, 0x44800000u, 0xf80000d1u, 0x00000005u, 0xf80008cfu, 0x04030201u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u,
};
alignas(256) constexpr std::array<std::uint32_t, 36> SlotVertexCode{
    0x7e000d05u, 0x100c00ffu, 0x3eaaaaabu, 0x7e0c4906u, 0x100e0cffu, 0x40400000u, 0x08000f00u,
    0x080200f4u, 0x10020300u, 0x100202f4u, 0x060202f3u, 0x060400f3u, 0x10040500u, 0x060404f3u,
    0x7e120d08u, 0x101212f4u, 0x060c0d09u, 0x100c0cf0u, 0x100202ffu, 0x3e000000u, 0x06020306u, 0x060202ffu, 0xbf600000u,
    0x7e060208u, 0x7e0802f2u, 0x7e0a02ffu, 0x44800000u, 0xf80000d1u, 0x00000005u, 0xf80008cfu, 0x04030201u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u,
};
alignas(256) constexpr std::array<std::uint32_t, 16> PointVertexCode{
    0x7e0202f0u, 0x7e0402f0u, 0x7e060208u, 0x7e0802f2u, 0x7e0a02ffu, 0x44800000u, 0xf80000d1u, 0x00000005u,
    0xf80008cfu, 0x04030201u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u,
};
alignas(256) constexpr std::array<std::uint32_t, 20> LineVertexCode{
    0x7e000d05u, 0x100200f0u, 0x060202f1u, 0x7e040301u, 0x7e060208u, 0x7e0802f2u, 0x7e0a02ffu, 0x44800000u,
    0xf80000d1u, 0x00000005u, 0xf80008cfu, 0x04030201u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u,
};
alignas(256) constexpr std::array<std::uint32_t, 24> SlantedVertexCode{
    0x7e000d05u, 0x100200ffu, 0xbfc00000u, 0x060202ffu, 0x40600000u, 0x10020300u, 0x060202f3u, 0x060400f3u,
    0x10040500u, 0x060404f3u, 0x7e060208u, 0x7e0802f2u, 0x7e0a02ffu, 0x44800000u, 0xf80000d1u, 0x00000005u,
    0xf80008cfu, 0x04030201u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u,
};
alignas(256) constexpr std::array<std::uint32_t, 24> ShiftedVertexCode{
    0x7e000d05u, 0x080200f4u, 0x10020300u, 0x100202f4u, 0x060202f3u, 0x100202ffu, 0x3e000000u, 0x06020208u,
    0x060400f3u, 0x10040500u, 0x060404f3u, 0x7e060280u, 0x7e0802f2u, 0x7e0a02ffu, 0x44800000u, 0xf80000d1u,
    0x00000005u, 0xf80008cfu, 0x04030201u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u,
};
alignas(256) constexpr std::array<std::uint32_t, 36> ParameterVertexCode{
    0x7e000b05u, 0x060200f3u, 0x10020101u, 0x060202f3u, 0x1e0400f2u, 0x100404f5u, 0x060404f2u, 0x7e060280u,
    0x7e0802f2u, 0x7e0a02ffu, 0x44800000u, 0x100c02ffu, 0x3e800000u, 0x100e04ffu, 0x3e000000u, 0x060c0f06u,
    0x060c0cf0u, 0x101000ffu, 0x3e800000u, 0x061010ffu, 0x3e800000u, 0xf80000d1u, 0x00000005u, 0xf80008cfu,
    0x04030201u, 0xf800020fu, 0x04030306u, 0xf800021fu, 0x04030308u, 0xbf810000u, 0xbf810000u, 0xbf810000u,
    0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u,
};
alignas(256) constexpr std::array<std::uint32_t, 16> ParameterPixelCode{
    0xbefc0301u, 0xc8080000u, 0xc8090001u, 0xc80e0402u, 0x7e080280u, 0x7e0a02f2u, 0xf800180fu, 0x05040302u,
    0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u,
};
alignas(256) constexpr std::array<std::uint32_t, 16> WeightPixelCode{
    0x100400ffu, 0x3e800000u, 0x060404f0u, 0x100602ffu, 0x3e800000u, 0x060606f0u, 0x7e080280u, 0x7e0a02f2u,
    0xf800180fu, 0x05040302u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u,
};
alignas(256) constexpr std::array<std::uint32_t, 8> PixelCode{0x7e000200u, 0x7e020280u, 0xf800180fu, 0x00010100u, 0xbf810000u, 0xbf810000u, 0xbf810000u, 0xbf810000u};
alignas(256) Target ZeroAreaMemory{};
alignas(256) Target DiagonalMemory{};
alignas(256) Target FirstVertexMemory{};
alignas(256) Target InvalidMemory{};
alignas(256) Target UserDataMemory{};
alignas(256) Target FirstProvokingMemory{};
alignas(256) Target LastProvokingMemory{};
alignas(256) std::array<Target, WeightDraws> WeightMemory{};

struct Header {
    Shader shader{};
    ShaderUserData userData{};
};

alignas(8) Header CornerVertexHeader{};
alignas(8) Header SlotVertexHeader{};
alignas(8) Header PointVertexHeader{};
alignas(8) Header LineVertexHeader{};
alignas(8) Header SlantedVertexHeader{};
alignas(8) Header ShiftedVertexHeader{};
alignas(8) Header ParameterVertexHeader{};
alignas(8) Header PixelHeader{};
alignas(8) Header ParameterPixelHeader{};
alignas(8) Header WeightPixelHeader{};

struct WeightDraw {
    std::string_view name;
    std::uint32_t input;
    bool lastVertex;
    bool cornerFirst;
};

constexpr std::array<WeightDraw, WeightDraws> WeightCases{{
    {"perspective center", 1u << 1u, false, false},
    {"perspective center, last provoking vertex", 1u << 1u, true, false},
    {"perspective center, right angle at vertex 0", 1u << 1u, false, true},
    {"linear center", 1u << 5u, false, false},
    {"linear center, right angle at vertex 0", 1u << 5u, false, true},
    {"perspective centroid", 1u << 2u, false, false},
    {"linear centroid", 1u << 6u, false, true},
}};

void Registered(Header& header, const std::uint32_t* code, std::size_t bytes, std::uint8_t type) {
    header.shader.file_header = 0x34333231u;
    header.shader.version = 0x18u;
    header.shader.header_size = sizeof(Header);
    header.shader.shader_size = static_cast<std::uint32_t>(bytes);
    header.shader.code = code;
    header.shader.type = type;
    header.shader.user_data = &header.userData;
    AgcDriverRegisterShader_nid_postfix(&header.shader);
}

void Append(std::vector<std::uint32_t>& commands, std::uint32_t opcode, std::initializer_list<std::uint32_t> payload) {
    commands.push_back(0xc0000000u | (static_cast<std::uint32_t>(payload.size() - 1) << 16u) | (opcode << 8u));
    commands.insert(commands.end(), payload);
}

void Context(std::vector<std::uint32_t>& commands, std::uint32_t offset, std::uint32_t value) {
    Append(commands, 0x69, {offset, value});
}

void Sh(std::vector<std::uint32_t>& commands, std::uint32_t offset, std::uint32_t value) {
    Append(commands, 0x76, {offset, value});
}

void VertexProgram(std::vector<std::uint32_t>& commands, const std::uint32_t* code) {
    const auto address = reinterpret_cast<std::uintptr_t>(code);
    Sh(commands, 0xc8, static_cast<std::uint32_t>(address >> 8u));
    Sh(commands, 0xc9, static_cast<std::uint32_t>(address >> 40u));
}

void PixelProgram(std::vector<std::uint32_t>& commands, const std::uint32_t* code) {
    const auto address = reinterpret_cast<std::uintptr_t>(code);
    Sh(commands, 0x008, static_cast<std::uint32_t>(address >> 8u));
    Sh(commands, 0x009, static_cast<std::uint32_t>(address >> 40u));
}

void ColorTarget(std::vector<std::uint32_t>& commands, Target& memory) {
    const auto color = reinterpret_cast<std::uintptr_t>(memory.data());
    Context(commands, 0x318, static_cast<std::uint32_t>(color >> 8u));
    Context(commands, 0x390, static_cast<std::uint32_t>(color >> 40u));
}

void Viewport(std::vector<std::uint32_t>& commands, float scale, float offset) {
    Context(commands, 0x10f, std::bit_cast<std::uint32_t>(scale));
    Context(commands, 0x110, std::bit_cast<std::uint32_t>(offset));
}

void Red(std::vector<std::uint32_t>& commands, float red) {
    Sh(commands, 0x00c, std::bit_cast<std::uint32_t>(red));
}

void VertexUserData(std::vector<std::uint32_t>& commands, float value) {
    Sh(commands, 0x08c, std::bit_cast<std::uint32_t>(value));
}

void DrawAuto(std::vector<std::uint32_t>& commands, std::uint32_t vertices) {
    Append(commands, 0x2d, {vertices, 2});
}

std::vector<std::uint32_t> Setup() {
    const std::vector<std::pair<std::uint32_t, std::uint32_t>> context{
        {0x2d5, 0x2000},
        {0x1b6, 0}, {0x207, 0x01200000}, {0x200, 0}, {0x203, 0x800},
        {0x2dc, 0xaa00}, {0x2f8, 0}, {0x292, 2}, {0x293, 0},
        {0x80, 0}, {0x8d, 0}, {0x83, 0xffff}, {0x8c, 0xa},
        {0x2f9, 0x2d}, {0x313, 0x6000}, {0x30e, 0xffffffff}, {0x30f, 0xffffffff},
        {0x206, 0x43f}, {0x204, 0x80000}, {0x205, RasterMode},
        {0x8e, 0xf}, {0x8f, 0xf}, {0x202, 0xcc0010},
        {0x1c4, 0}, {0x1c5, 9}, {0x1c3, 4}, {0x31c, 0x28028},
        {0x31b, 0}, {0x31d, 0}, {0x3b0, (63u << 14u) | 3u},
        {0x3b8, 0x9000000}, {0x1e0, 0},
        {0xc, 0}, {0xd, 0x40040},
        {0x81, 0x80000000}, {0x82, 0x40040},
        {0x90, 0x80000000}, {0x91, 0x40040},
        {0x94, 0x80000000}, {0x95, 0x40040},
        {0x10f, std::bit_cast<std::uint32_t>(32.0f)}, {0x110, std::bit_cast<std::uint32_t>(32.0f)},
        {0x111, std::bit_cast<std::uint32_t>(-2.0f)}, {0x112, std::bit_cast<std::uint32_t>(2.0f)},
        {0x113, std::bit_cast<std::uint32_t>(1.0f)}, {0x114, 0},
        {0xb4, 0}, {0xb5, std::bit_cast<std::uint32_t>(1.0f)},
        {0x2fe, 0}, {0x302, 0}, {0x306, 0}, {0x30a, 0},
    };
    std::vector<std::uint32_t> commands;
    Append(commands, 0x79, {0x242, 17});
    Append(commands, 0x79, {0x24a, 0});
    for (const auto& [offset, value] : context) Context(commands, offset, value);
    VertexProgram(commands, CornerVertexCode.data());
    Sh(commands, 0x8b, 1u << 1u);
    PixelProgram(commands, PixelCode.data());
    Sh(commands, 0x00b, 1u << 1u);
    Red(commands, 1.0f);
    Append(commands, 0x2f, {1});
    return commands;
}

void ParameterDraws(std::vector<std::uint32_t>& commands) {
    VertexProgram(commands, ParameterVertexCode.data());
    PixelProgram(commands, ParameterPixelCode.data());
    Context(commands, 0x1b6, 2);
    Context(commands, 0x1b3, 2);
    Context(commands, 0x1b4, 2);
    Context(commands, 0x191, 0);
    Context(commands, 0x192, 1u | FlatShade);
    ColorTarget(commands, FirstProvokingMemory);
    DrawAuto(commands, 3);
    Context(commands, 0x205, RasterMode | ProvokingVertexLast);
    ColorTarget(commands, LastProvokingMemory);
    DrawAuto(commands, 3);
    Context(commands, 0x205, RasterMode);
    Context(commands, 0x1b6, 0);
    Context(commands, 0x1b3, 0);
    Context(commands, 0x1b4, 0);
    PixelProgram(commands, PixelCode.data());
}

void BarycentricDraws(std::vector<std::uint32_t>& commands) {
    PixelProgram(commands, WeightPixelCode.data());
    for (std::size_t index = 0; index < WeightCases.size(); ++index) {
        const auto& draw = WeightCases[index];
        VertexProgram(commands, draw.cornerFirst ? CornerVertexCode.data() : ParameterVertexCode.data());
        Context(commands, 0x1b3, draw.input);
        Context(commands, 0x1b4, draw.input);
        Context(commands, 0x205, RasterMode | (draw.lastVertex ? ProvokingVertexLast : 0u));
        ColorTarget(commands, WeightMemory[index]);
        DrawAuto(commands, 3);
    }
    Context(commands, 0x205, RasterMode);
    Context(commands, 0x1b3, 0);
    Context(commands, 0x1b4, 0);
    PixelProgram(commands, PixelCode.data());
}

std::vector<std::uint32_t> EdgeDraws() {
    auto commands = Setup();
    ColorTarget(commands, ZeroAreaMemory);
    VertexProgram(commands, PointVertexCode.data());
    DrawAuto(commands, 3);
    VertexProgram(commands, LineVertexCode.data());
    DrawAuto(commands, 3);
    ColorTarget(commands, DiagonalMemory);
    VertexProgram(commands, CornerVertexCode.data());
    Viewport(commands, 2.0f, 10.0f);
    Context(commands, 0x1e0, BlendAddOneOne);
    Red(commands, 0.25f);
    DrawAuto(commands, 3);
    Context(commands, 0x1e0, 0);
    Red(commands, 1.0f);
    Viewport(commands, 32.0f, 32.0f);
    ColorTarget(commands, FirstVertexMemory);
    VertexProgram(commands, SlotVertexCode.data());
    Append(commands, 0x79, {0x24a, FirstVertex});
    DrawAuto(commands, 3);
    Append(commands, 0x79, {0x24a, 0});
    ColorTarget(commands, UserDataMemory);
    VertexProgram(commands, ShiftedVertexCode.data());
    VertexUserData(commands, FirstShift);
    DrawAuto(commands, 3);
    VertexUserData(commands, SecondShift);
    DrawAuto(commands, 3);
    VertexUserData(commands, 0.0f);
    ParameterDraws(commands);
    BarycentricDraws(commands);
    return commands;
}

std::vector<std::uint32_t> InvalidDraw() {
    auto commands = Setup();
    ColorTarget(commands, InvalidMemory);
    VertexProgram(commands, SlantedVertexCode.data());
    DrawAuto(commands, 3);
    return commands;
}

void RegisterPrograms() {
    Registered(CornerVertexHeader, CornerVertexCode.data(), sizeof(CornerVertexCode), 2);
    Registered(SlotVertexHeader, SlotVertexCode.data(), sizeof(SlotVertexCode), 2);
    Registered(PointVertexHeader, PointVertexCode.data(), sizeof(PointVertexCode), 2);
    Registered(LineVertexHeader, LineVertexCode.data(), sizeof(LineVertexCode), 2);
    Registered(SlantedVertexHeader, SlantedVertexCode.data(), sizeof(SlantedVertexCode), 2);
    Registered(ShiftedVertexHeader, ShiftedVertexCode.data(), sizeof(ShiftedVertexCode), 2);
    Registered(ParameterVertexHeader, ParameterVertexCode.data(), sizeof(ParameterVertexCode), 2);
    Registered(PixelHeader, PixelCode.data(), sizeof(PixelCode), 1);
    Registered(ParameterPixelHeader, ParameterPixelCode.data(), sizeof(ParameterPixelCode), 1);
    Registered(WeightPixelHeader, WeightPixelCode.data(), sizeof(WeightPixelCode), 1);
}

void Submit(std::vector<std::uint32_t>& commands) {
    Packet packet{commands.data(), static_cast<std::uint32_t>(commands.size()), 0, {}};
    Require(sceAgcDriverSubmitDcb(&packet) == 0, "the draw submission failed");
    AgcDriverWaitIdle_nid_postfix();
}

Pixel At(const Target& memory, std::uint32_t x, std::uint32_t y) {
    Pixel pixel{};
    const auto base = (y * Width + x) * 4u;
    for (std::uint32_t byte = 0; byte < 4; ++byte) pixel[byte] = static_cast<std::uint8_t>(memory[base + byte]);
    return pixel;
}

std::string Hex(const Pixel& pixel) {
    std::string text;
    for (const auto byte : pixel) {
        char digits[4];
        std::snprintf(digits, sizeof(digits), "%02x", byte);
        if (!text.empty()) text += ' ';
        text += digits;
    }
    return text;
}

std::string Name(std::uint32_t x, std::uint32_t y) {
    return "(" + std::to_string(x) + "," + std::to_string(y) + ")";
}

std::string Mismatches(const Target& memory, const std::function<Pixel(std::uint32_t, std::uint32_t)>& expected, const std::function<std::string(std::uint32_t, std::uint32_t, const Pixel&)>& describe) {
    std::string listed;
    std::size_t count = 0;
    for (std::uint32_t y = 0; y < Height; ++y) {
        for (std::uint32_t x = 0; x < Width; ++x) {
            const auto actual = At(memory, x, y);
            const auto wanted = expected(x, y);
            if (actual == wanted) continue;
            ++count;
            if (count > 16) continue;
            if (!listed.empty()) listed += "; ";
            listed += Name(x, y) + " is " + Hex(actual) + ", expected " + Hex(wanted);
            const auto meaning = describe(x, y, actual);
            if (!meaning.empty()) listed += " (" + meaning + ")";
        }
    }
    if (count == 0) return {};
    return std::to_string(count) + " pixel(s) differ: " + listed + (count > 16 ? "; ..." : "");
}

constexpr Pixel KeptPixel{0x40, 0x40, 0x40, 0x40};
constexpr Pixel Once{0x40, 0x00, 0x00, 0x40};
constexpr Pixel Untouched{0x00, 0x00, 0x00, 0x00};
constexpr Pixel Covered{0xff, 0x00, 0x00, 0xff};

void ZeroAreaDrawsNothing() {
    const auto wrong = Mismatches(ZeroAreaMemory, [](std::uint32_t, std::uint32_t) { return KeptPixel; }, [](std::uint32_t, std::uint32_t, const Pixel&) { return std::string("covered"); });
    Require(wrong.empty(), "zero area: the rect-list draws of three vertices at (0.5,0.5) and of three collinear vertices (-0.5,-0.5), (0,0), (0.5,0.5) must cover no pixel of the 64x4 target, but " + wrong);
}

bool InDiagonalSquare(std::uint32_t x, std::uint32_t) {
    return x >= 8 && x < 12;
}

void DiagonalCoveredOnce() {
    const auto wrong = Mismatches(
        DiagonalMemory, [](std::uint32_t x, std::uint32_t y) { return InDiagonalSquare(x, y) ? Once : Untouched; },
        [](std::uint32_t x, std::uint32_t y, const Pixel& actual) {
            if (!InDiagonalSquare(x, y)) return std::string("outside the square");
            if (actual[0] == 0) return std::string("a gap: neither triangle covered it");
            if (actual[0] == 0x80 || actual[0] == 0x7f) return std::string(x - 8u == y || x - 8u == 3u - y ? "on the diagonal, covered by both triangles" : "covered twice off the diagonal");
            return std::string();
        });
    Require(wrong.empty(), "diagonal blend: the 4x4 rect-list square with corners (8,4), (12,4), (8,0) drawn with red and alpha 0.25 and additive blending (CB_BLEND0_CONTROL 0x61010101) over zeroed memory must read 40 00 00 40 on pixels x 8..11 of every row exactly once and 00 00 00 00 elsewhere, but " + wrong);
}

void FirstVertexMovesTheRectangle() {
    std::uint32_t left = Width;
    std::uint32_t right = 0;
    for (std::uint32_t y = 0; y < Height; ++y) {
        for (std::uint32_t x = 0; x < Width; ++x) {
            if (At(FirstVertexMemory, x, y) == KeptPixel) continue;
            left = std::min(left, x);
            right = std::max(right, x);
        }
    }
    const std::string span = left > right ? "nothing was covered" : "covered columns " + std::to_string(left) + ".." + std::to_string(right) + " (slot " + std::to_string(left / 16u) + ")";
    const auto wrong = Mismatches(FirstVertexMemory, [](std::uint32_t x, std::uint32_t) { return x >= 16 && x < 24 ? Covered : KeptPixel; }, [](std::uint32_t, std::uint32_t, const Pixel&) { return std::string(); });
    Require(wrong.empty(), "first vertex: the rect-list draw of 3 vertices with GE_INDX_OFFSET " + std::to_string(FirstVertex) + " must give the vertex program indices 3..5 and cover columns 16..23 of every row (slot 1), with slot 0 meaning the offset was dropped and slot 2 that it was added twice; " + span + ", " + wrong);
}

bool InFirstShift(std::uint32_t x) {
    return x >= FirstShiftLeft && x < FirstShiftLeft + ShiftWidth;
}

bool InSecondShift(std::uint32_t x) {
    return x >= SecondShiftLeft && x < SecondShiftLeft + ShiftWidth;
}

std::string ShiftColumns(std::uint32_t left) {
    return std::to_string(left) + ".." + std::to_string(left + ShiftWidth - 1u);
}

void UserDataMovesEachDraw() {
    std::array<std::uint32_t, Width> coveredRows{};
    for (std::uint32_t y = 0; y < Height; ++y) {
        for (std::uint32_t x = 0; x < Width; ++x) {
            if (At(UserDataMemory, x, y) == Covered) ++coveredRows[x];
        }
    }
    const auto full = [&](std::uint32_t left) {
        for (std::uint32_t x = left; x < left + ShiftWidth; ++x) {
            if (coveredRows[x] != Height) return false;
        }
        return true;
    };
    std::string columns;
    for (std::uint32_t x = 0; x < Width; ++x) {
        if (coveredRows[x] == 0) continue;
        if (!columns.empty()) columns += ' ';
        columns += std::to_string(x);
    }
    std::string verdict;
    if (!full(FirstShiftLeft)) verdict += "draw A (user data " + std::to_string(FirstShift) + ") did not cover columns " + ShiftColumns(FirstShiftLeft) + " on every row; ";
    if (!full(SecondShiftLeft)) verdict += "draw B (user data " + std::to_string(SecondShift) + ") did not cover columns " + ShiftColumns(SecondShiftLeft) + " on every row, which a driver that reused draw A's user data would do; ";
    const auto wrong = Mismatches(
        UserDataMemory, [](std::uint32_t x, std::uint32_t) { return InFirstShift(x) || InSecondShift(x) ? Covered : KeptPixel; },
        [](std::uint32_t x, std::uint32_t, const Pixel& actual) {
            if (InFirstShift(x)) return std::string("inside draw A's rectangle");
            if (InSecondShift(x)) return std::string("inside draw B's rectangle");
            return std::string(actual == Covered ? "covered outside both rectangles: a draw was misplaced" : "outside both rectangles");
        });
    Require(wrong.empty(), "vertex user data: two rect-list draws with the same vertex and pixel programs and target, whose vertex program adds SPI_SHADER_USER_DATA_GS_0 (SH 0x8c, s8) to x, with " + std::to_string(FirstShift) + " and then " + std::to_string(SecondShift) + ", must cover columns " + ShiftColumns(FirstShiftLeft) + " and " + ShiftColumns(SecondShiftLeft) + " of every row and nothing else; " + verdict + "covered columns: " + (columns.empty() ? std::string("none") : columns) + "; " + wrong);
}

void ParametersReachEveryCorner(const Target& memory, std::uint8_t flat, const std::string& provoking) {
    const auto smooth = [](std::uint32_t x, std::uint32_t y) {
        const auto across = (static_cast<float>(x) + 0.5f) / static_cast<float>(Width);
        const auto up = 1.0f - (static_cast<float>(y) + 0.5f) / static_cast<float>(Height);
        return (0.125f + 0.5f * across + 0.25f * up) * 255.0f;
    };
    std::string listed;
    std::size_t count = 0;
    for (std::uint32_t y = 0; y < Height; ++y) {
        for (std::uint32_t x = 0; x < Width; ++x) {
            const auto actual = At(memory, x, y);
            const auto wanted = smooth(x, y);
            const bool smoothRight = std::abs(static_cast<float>(actual[0]) - wanted) <= 1.0f;
            if (smoothRight && actual[1] == flat && actual[2] == 0x00 && actual[3] == 0xff) continue;
            if (++count > 16) continue;
            if (!listed.empty()) listed += "; ";
            listed += Name(x, y) + " is " + Hex(actual) + ", expected red " + std::to_string(wanted) + " within 1, green " + std::to_string(flat);
        }
    }
    Require(count == 0, "parameters, " + provoking + " provoking vertex: a rect list with its right angle at vertex 1, smooth values 0.375, 0.125 and 0.625 (0.875 at the fourth corner) in red and flat values 0.25, 0.5 and 0.75 in green has " + std::to_string(count) + " wrong pixel(s): " + listed + (count > 16 ? "; ..." : ""));
}

void WeightsReachEveryCorner(const Target& memory, const WeightDraw& draw) {
    std::string listed;
    std::size_t count = 0;
    for (std::uint32_t y = 0; y < Height; ++y) {
        for (std::uint32_t x = 0; x < Width; ++x) {
            const auto across = (static_cast<float>(x) + 0.5f) / static_cast<float>(Width);
            const auto up = 1.0f - (static_cast<float>(y) + 0.5f) / static_cast<float>(Height);
            const auto red = (0.5f + 0.25f * (draw.cornerFirst ? across : 1.0f - across - up)) * 255.0f;
            const auto green = (0.5f + 0.25f * (draw.cornerFirst ? up : across)) * 255.0f;
            const auto actual = At(memory, x, y);
            if (std::abs(static_cast<float>(actual[0]) - red) <= 1.0f && std::abs(static_cast<float>(actual[1]) - green) <= 1.0f && actual[2] == 0x00 && actual[3] == 0xff) continue;
            if (++count > 16) continue;
            if (!listed.empty()) listed += "; ";
            listed += Name(x, y) + " is " + Hex(actual) + ", expected red " + std::to_string(red) + " and green " + std::to_string(green) + " within 1";
        }
    }
    Require(count == 0, "barycentrics, " + std::string(draw.name) + ": a rect list whose pixel program writes 0.5 + 0.25 * I and 0.5 + 0.25 * J has " + std::to_string(count) + " wrong pixel(s): " + listed + (count > 16 ? "; ..." : ""));
}

int Edges() {
    if (!OpenVulkanTestDevice()) return VulkanTestSkipped;
    const auto expandedBefore = AgcDriver::Graphics::ExpandedRectListDraws();
    ZeroAreaMemory.fill(Kept);
    DiagonalMemory.fill(std::byte{0});
    FirstVertexMemory.fill(Kept);
    UserDataMemory.fill(Kept);
    FirstProvokingMemory.fill(Kept);
    LastProvokingMemory.fill(Kept);
    for (auto& memory : WeightMemory) memory.fill(Kept);
    RegisterPrograms();
    auto commands = EdgeDraws();
    Submit(commands);
    ZeroAreaDrawsNothing();
    std::puts("zero area: rect-list draws of three equal and of three collinear vertices covered nothing and raised no fault");
    DiagonalCoveredOnce();
    std::puts("diagonal blend: every pixel of the 4x4 rect-list square, the diagonal included, was blended exactly once");
    FirstVertexMovesTheRectangle();
    std::puts("first vertex: the rect-list draw with GE_INDX_OFFSET 3 covered exactly the rectangle of vertices 3..5");
    UserDataMovesEachDraw();
    std::puts("vertex user data: two rect-list draws that differ only in vertex user data covered columns 8..15 and 40..47");
    ParametersReachEveryCorner(FirstProvokingMemory, FlatOfFirstVertex, "first");
    ParametersReachEveryCorner(LastProvokingMemory, FlatOfLastVertex, "last");
    std::puts("parameters: smooth values reached the fourth corner, and flat values came from the first or the last vertex as asked");
    for (std::size_t index = 0; index < WeightCases.size(); ++index) WeightsReachEveryCorner(WeightMemory[index], WeightCases[index]);
    std::puts("barycentrics: the weights of the three given corners ran on past the diagonal to the fourth corner");
    const auto expanded = AgcDriver::Graphics::ExpandedRectListDraws() - expandedBefore;
    Require(expanded == ExpandedDraws, std::to_string(expanded) + " of the " + std::to_string(ExpandedDraws) + " rect-list draws were drawn as two triangles per rectangle by the MSL vertex function, expected all of them");
    std::printf("route: %llu of %u rect-list draws drawn by the MSL vertex function\n", static_cast<unsigned long long>(expanded), ExpandedDraws);
    AgcDriverShutdown_nid_postfix();
    return 0;
}

int Invalid() {
    {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
    }
    InvalidMemory.fill(Kept);
    RegisterPrograms();
    auto commands = InvalidDraw();
    try {
        Submit(commands);
    } catch (const std::exception& error) {
        const std::string message = error.what();
        std::cout << "invalid rectangle: " << message << std::endl;
        std::_Exit(message.find(InvalidRectangleMessage) != std::string::npos ? 0 : 1);
    }
    std::cerr << "invalid rectangle: the rect-list draw of (-1,-1), (1,-1), (0,1), which has no right angle, finished without the invalid-rectangle fault\n";
    AgcDriverShutdown_nid_postfix();
    return 1;
}

}

int main(int argc, char** argv) {
    try {
        if (argc > 2 || (argc == 2 && std::string_view(argv[1]) != "--invalid")) {
            std::cerr << "usage: " << argv[0] << " [--invalid]\n";
            return 2;
        }
        return argc == 2 ? Invalid() : Edges();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        AgcDriverShutdown_nid_postfix();
        return 1;
    }
}
