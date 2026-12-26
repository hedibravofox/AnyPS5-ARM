#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/ShaderResources.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureTiling.hpp"
#include "Recompiler.hpp"
#include "ExecutionHelpers.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <span>
#include <string>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
using ShaderRecompiler::ShaderStage;

constexpr std::uint32_t Threads = 32;
constexpr std::uint32_t Width = 128;
constexpr std::uint32_t Height = 4;
constexpr std::uint32_t Texels = Width * Height;
constexpr std::uint32_t Blocks = Width / 4u;
constexpr std::uint32_t Type2D = 9;
constexpr std::uint32_t IdentitySwizzle = 0xfacu;
constexpr std::size_t StorageBytes = 8192;
constexpr std::uint32_t Untouched = 0xdeadbeefu;

enum class Kind { Bc1, Bc2, Bc3, Bc4, Bc5, Bc6, Bc7, Snorm, Unorm, Sint, SharedExponent, Nibbles };

struct Row {
    const char* name;
    std::uint32_t guest;
    std::uint32_t swapped;
    Kind kind;
    std::uint32_t bytes;
    std::uint32_t channels;
    bool srgb;
    bool isSigned;
};

constexpr std::array Rows{
    Row{"BC1_UNORM", 169, 170, Kind::Bc1, 8, 4, false, false},
    Row{"BC1_SRGB", 170, 169, Kind::Bc1, 8, 4, true, false},
    Row{"BC2_UNORM", 171, 173, Kind::Bc2, 16, 4, false, false},
    Row{"BC2_SRGB", 172, 174, Kind::Bc2, 16, 4, true, false},
    Row{"BC3_UNORM", 173, 171, Kind::Bc3, 16, 4, false, false},
    Row{"BC3_SRGB", 174, 173, Kind::Bc3, 16, 4, true, false},
    Row{"BC4_UNORM", 175, 176, Kind::Bc4, 8, 1, false, false},
    Row{"BC4_SNORM", 176, 175, Kind::Bc4, 8, 1, false, true},
    Row{"BC5_UNORM", 177, 178, Kind::Bc5, 16, 2, false, false},
    Row{"BC5_SNORM", 178, 177, Kind::Bc5, 16, 2, false, true},
    Row{"BC6_UFLOAT", 179, 180, Kind::Bc6, 16, 3, false, false},
    Row{"BC6_SFLOAT", 180, 179, Kind::Bc6, 16, 3, false, true},
    Row{"BC7_UNORM", 181, 182, Kind::Bc7, 16, 4, false, false},
    Row{"BC7_SRGB", 182, 181, Kind::Bc7, 16, 4, true, false},
    Row{"8_SNORM", 2, 1, Kind::Snorm, 1, 1, false, true},
    Row{"8_SINT", 6, 5, Kind::Sint, 1, 1, false, true},
    Row{"8_8_SNORM", 15, 14, Kind::Snorm, 2, 2, false, true},
    Row{"8_8_SINT", 19, 18, Kind::Sint, 2, 2, false, true},
    Row{"16_16_UNORM", 23, 24, Kind::Unorm, 4, 2, false, false},
    Row{"16_16_SNORM", 24, 23, Kind::Snorm, 4, 2, false, true},
    Row{"16_16_SINT", 28, 27, Kind::Sint, 4, 2, false, true},
    Row{"16_16_16_16_SNORM", 66, 65, Kind::Snorm, 8, 4, false, true},
    Row{"16_16_16_16_SINT", 70, 69, Kind::Sint, 8, 4, false, true},
    Row{"32_32_SINT", 63, 70, Kind::Sint, 8, 2, false, true},
    Row{"5_9_9_9_FLOAT", 132, 36, Kind::SharedExponent, 4, 3, false, false},
    Row{"4_4_4_4_UNORM", 136, 134, Kind::Nibbles, 2, 4, false, false},
};

struct Component {
    double value = 0.0;
    double tolerance = 0.0;
    std::int32_t integer = 0;
};

using Texel = std::array<Component, 4>;

struct alignas(4096) Storage {
    std::array<std::uint8_t, StorageBytes> bytes{};
};

alignas(4096) std::array<Storage, Rows.size()> Textures;
alignas(256) std::array<std::uint32_t, Texels * 4u> Output{};
alignas(256) std::array<float, Threads * 3u> Input{};

alignas(256) constexpr std::array<std::uint32_t, 17> LoadCode{
    0x7e080218u, 0x343c0885u, 0x4a3c3d00u, 0x34063c84u, 0x2c3e3c87u, 0x363c3cffu, 0x0000007fu, 0x7e140280u,
    0x7e160280u, 0x7e180280u, 0x7e1a0280u, 0xf0001f08u, 0x00010a1eu, 0xbf8c3f70u, 0xe0781000u, 0x80000a03u,
    0xbf810000u,
};

alignas(256) constexpr std::array<std::uint32_t, 13> SampleCode{
    0x1614008cu, 0xe03c1000u, 0x8000010au, 0xbf8c3f70u, 0xf0900f08u, 0x00820401u, 0xbf8c3f70u,
    0x34160084u, 0xe0781000u, 0x8001040bu, 0xbf810000u, 0xbf810000u, 0xbf810000u,
};

constexpr std::array<std::uint32_t, 4> PointSampler{0x00000092u, 0x00fff000u, 0u, 0u};
constexpr std::array<std::uint32_t, 16> Weights{0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

bool Compressed(const Row& row) {
    return row.kind <= Kind::Bc7;
}

std::uint32_t Next(std::uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return state >> 8u;
}

struct Bits {
    std::array<std::uint8_t, 16> bytes{};
    std::uint32_t position = 0;

    void Put(std::uint32_t value, std::uint32_t count) {
        for (std::uint32_t bit = 0; bit < count; ++bit, ++position) {
            if (((value >> bit) & 1u) != 0u) bytes[position / 8u] |= static_cast<std::uint8_t>(1u << (position % 8u));
        }
    }
};

std::uint32_t Take(const std::uint8_t* bytes, std::uint32_t position, std::uint32_t count) {
    std::uint32_t value = 0;
    for (std::uint32_t bit = 0; bit < count; ++bit) value |= static_cast<std::uint32_t>((bytes[(position + bit) / 8u] >> ((position + bit) % 8u)) & 1u) << bit;
    return value;
}

std::array<std::uint8_t, 16> Element(const Row& row, std::uint32_t index) {
    std::uint32_t state = row.guest * 7919u + index * 104729u + 1u;
    Next(state);
    Bits bits;
    if (row.kind == Kind::Bc6) {
        bits.Put(3u, 5u);
        for (std::uint32_t field = 0; field < 6u; ++field) bits.Put(Next(state) & 1023u, 10u);
    } else if (row.kind == Kind::Bc7) {
        bits.Put(64u, 7u);
        for (std::uint32_t field = 0; field < 8u; ++field) bits.Put(Next(state) & 127u, 7u);
        bits.Put(Next(state) & 3u, 2u);
    }
    if (row.kind == Kind::Bc6 || row.kind == Kind::Bc7) {
        bits.Put(index & 7u, 3u);
        for (std::uint32_t texel = 1; texel < 16u; ++texel) bits.Put((texel + index) & 15u, 4u);
        Require(bits.position == 128u, "a generated block does not have 128 bits");
        return bits.bytes;
    }
    for (std::uint32_t byte = 0; byte < row.bytes; ++byte) bits.Put(Next(state) & 255u, 8u);
    if (row.kind == Kind::Snorm && index == 0u) std::fill_n(bits.bytes.begin(), row.bytes, std::uint8_t{0x80});
    return bits.bytes;
}

double Linear(double encoded) {
    return encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4);
}

Component Encoded(double value, bool srgb) {
    constexpr double step = 0.008;
    if (!srgb) return {value, step, 0};
    return {Linear(value), Linear(std::min(1.0, value + step)) - Linear(std::max(0.0, value - step)), 0};
}

void ColorBlock(const std::uint8_t* bytes, std::uint32_t texel, bool alwaysFour, bool srgb, Texel& result) {
    const auto first = Take(bytes, 0, 16);
    const auto second = Take(bytes, 16, 16);
    const auto index = Take(bytes, 32u + texel * 2u, 2);
    const auto channel = [](std::uint32_t color, std::uint32_t which) {
        return which == 0u ? (color >> 11u) / 31.0 : which == 1u ? ((color >> 5u) & 63u) / 63.0 : (color & 31u) / 31.0;
    };
    const bool four = alwaysFour || first > second;
    for (std::uint32_t which = 0; which < 3u; ++which) {
        const double a = channel(first, which);
        const double b = channel(second, which);
        const double value = index == 0u ? a : index == 1u ? b : four ? (index == 2u ? (2.0 * a + b) / 3.0 : (a + 2.0 * b) / 3.0) : index == 2u ? (a + b) / 2.0 : 0.0;
        result[which] = Encoded(value, srgb);
    }
    if (!alwaysFour) result[3] = {!four && index == 3u ? 0.0 : 1.0, 0.0001, 0};
}

double SingleChannel(const std::uint8_t* bytes, std::uint32_t texel, bool isSigned) {
    const auto endpoint = [&](std::uint32_t which) {
        const auto code = bytes[which];
        return isSigned ? std::max(-127, static_cast<int>(static_cast<std::int8_t>(code))) / 127.0 : code / 255.0;
    };
    const double a = endpoint(0);
    const double b = endpoint(1);
    const bool eight = isSigned ? static_cast<std::int8_t>(bytes[0]) > static_cast<std::int8_t>(bytes[1]) : bytes[0] > bytes[1];
    const auto index = Take(bytes, 16u + texel * 3u, 3);
    if (index == 0u) return a;
    if (index == 1u) return b;
    if (eight) return ((8.0 - index) * a + (index - 1.0) * b) / 7.0;
    if (index == 6u) return isSigned ? -1.0 : 0.0;
    if (index == 7u) return 1.0;
    return ((6.0 - index) * a + (index - 1.0) * b) / 5.0;
}

std::uint32_t LongIndex(const std::uint8_t* bytes, std::uint32_t texel) {
    return texel == 0u ? Take(bytes, 65, 3) : Take(bytes, 68u + (texel - 1u) * 4u, 4);
}

double HalfValue(std::uint32_t half) {
    const auto exponent = (half >> 10u) & 31u;
    const double mantissa = half & 1023u;
    const double magnitude = exponent == 0u ? std::ldexp(mantissa, -24) : std::ldexp(1024.0 + mantissa, static_cast<int>(exponent) - 25);
    return (half & 0x8000u) != 0u ? -magnitude : magnitude;
}

double HighRange(const std::uint8_t* bytes, std::uint32_t texel, std::uint32_t channel, bool isSigned) {
    const auto endpoint = [&](std::uint32_t which) {
        const auto code = static_cast<std::int32_t>(Take(bytes, 5u + (which * 3u + channel) * 10u, 10));
        if (!isSigned) return code == 0 ? 0 : code == 1023 ? 0xffff : ((code << 16) + 0x8000) >> 10;
        const auto value = code >= 512 ? code - 1024 : code;
        const auto magnitude = std::abs(value);
        const auto wide = magnitude == 0 ? 0 : magnitude >= 511 ? 0x7fff : ((magnitude << 15) + 0x4000) >> 9;
        return value < 0 ? -wide : wide;
    };
    const auto weight = static_cast<std::int32_t>(Weights[LongIndex(bytes, texel)]);
    const auto mixed = (endpoint(0) * (64 - weight) + endpoint(1) * weight + 32) >> 6;
    if (!isSigned) return HalfValue(static_cast<std::uint32_t>((mixed * 31) >> 6));
    const auto half = static_cast<std::uint32_t>((std::abs(mixed) * 31) >> 5);
    return HalfValue(mixed < 0 ? half | 0x8000u : half);
}

double SixteenLevels(const std::uint8_t* bytes, std::uint32_t texel, std::uint32_t channel) {
    const auto endpoint = [&](std::uint32_t which) { return (Take(bytes, 7u + (channel * 2u + which) * 7u, 7) << 1u) | Take(bytes, 63u + which, 1); };
    const auto weight = Weights[LongIndex(bytes, texel)];
    return static_cast<double>((endpoint(0) * (64u - weight) + endpoint(1) * weight + 32u) >> 6u) / 255.0;
}

Texel Expected(const Row& row, const std::array<std::uint8_t, 16>& element, std::uint32_t texel) {
    const auto* bytes = element.data();
    Texel result{};
    result[3] = {1.0, 0.0001, 1};
    switch (row.kind) {
        case Kind::Bc1:
            ColorBlock(bytes, texel, false, row.srgb, result);
            break;
        case Kind::Bc2:
            ColorBlock(bytes + 8, texel, true, row.srgb, result);
            result[3] = {Take(bytes, texel * 4u, 4) / 15.0, 0.008, 0};
            break;
        case Kind::Bc3:
            ColorBlock(bytes + 8, texel, true, row.srgb, result);
            result[3] = {SingleChannel(bytes, texel, false), 0.008, 0};
            break;
        case Kind::Bc4:
        case Kind::Bc5:
            for (std::uint32_t channel = 0; channel < row.channels; ++channel) result[channel] = {SingleChannel(bytes + channel * 8u, texel, row.isSigned), 0.008, 0};
            break;
        case Kind::Bc6:
            for (std::uint32_t channel = 0; channel < 3u; ++channel) {
                const double value = HighRange(bytes, texel, channel, row.isSigned);
                result[channel] = {value, std::fabs(value) * 0.01 + 0.000001, 0};
            }
            break;
        case Kind::Bc7:
            for (std::uint32_t channel = 0; channel < 4u; ++channel) result[channel] = channel == 3u ? Component{SixteenLevels(bytes, texel, channel), 0.008, 0} : Encoded(SixteenLevels(bytes, texel, channel), row.srgb);
            break;
        case Kind::Snorm:
        case Kind::Unorm:
        case Kind::Sint: {
            const auto width = row.bytes * 8u / row.channels;
            for (std::uint32_t channel = 0; channel < row.channels; ++channel) {
                const auto code = Take(bytes, channel * width, width);
                const auto value = row.isSigned ? static_cast<std::int32_t>(code << (32u - width)) >> (32u - width) : static_cast<std::int32_t>(code);
                if (row.kind == Kind::Sint) {
                    result[channel] = {0.0, 0.0, value};
                    continue;
                }
                const double largest = (1u << (width - (row.isSigned ? 1u : 0u))) - 1u;
                result[channel] = {std::max(-1.0, value / largest), 0.25 / largest, 0};
            }
            break;
        }
        case Kind::SharedExponent:
            for (std::uint32_t channel = 0; channel < 3u; ++channel) {
                const double value = std::ldexp(static_cast<double>(Take(bytes, channel * 9u, 9)), static_cast<int>(Take(bytes, 27, 5)) - 24);
                result[channel] = {value, value * 0.0001, 0};
            }
            break;
        case Kind::Nibbles:
            for (std::uint32_t channel = 0; channel < 4u; ++channel) result[channel] = {Take(bytes, channel * 4u, 4) / 15.0, 0.001, 0};
            break;
    }
    return result;
}

Texel ExpectedAt(const Row& row, std::uint32_t x, std::uint32_t y) {
    if (Compressed(row)) return Expected(row, Element(row, x / 4u), y * 4u + x % 4u);
    return Expected(row, Element(row, y * Width + x), 0u);
}

bool Matches(const Row& row, const Component& expected, std::uint32_t bits) {
    if (row.kind == Kind::Sint) return static_cast<std::int32_t>(bits) == expected.integer;
    const auto actual = static_cast<double>(std::bit_cast<float>(bits));
    return std::fabs(actual - expected.value) <= expected.tolerance;
}

void CheckReference() {
    const auto near = [](double actual, double expected, const char* what) { Require(std::fabs(actual - expected) < 0.000001, std::string("format rows reference: ") + what); };
    const std::array<std::uint8_t, 8> color{0x00, 0xf8, 0x1f, 0x00, 0xe4, 0x00, 0x00, 0x00};
    Texel texel{};
    ColorBlock(color.data(), 0, false, false, texel);
    near(texel[0].value, 1.0, "the first BC1 color is not red");
    ColorBlock(color.data(), 1, false, false, texel);
    near(texel[2].value, 1.0, "the second BC1 color is not blue");
    ColorBlock(color.data(), 2, false, false, texel);
    near(texel[0].value, 2.0 / 3.0, "the third BC1 color is not two thirds red");
    const std::array<std::uint8_t, 8> punch{0x1f, 0x00, 0x00, 0xf8, 0xe4, 0x00, 0x00, 0x00};
    ColorBlock(punch.data(), 3, false, false, texel);
    near(texel[3].value, 0.0, "the fourth color of a three-color BC1 block is not transparent");
    const std::array<std::uint8_t, 8> single{0x00, 0xff, 0x3e, 0x00, 0x00, 0x00, 0x00, 0x00};
    near(SingleChannel(single.data(), 0, false), 0.0, "index 6 of a six-value BC4 block is not 0");
    near(SingleChannel(single.data(), 1, false), 1.0, "index 7 of a six-value BC4 block is not 1");
    near(HalfValue(0x3c00u), 1.0, "half 0x3c00 is not 1");
    near(HalfValue(0xc000u), -2.0, "half 0xc000 is not -2");
    near(Linear(1.0), 1.0, "sRGB 1 is not 1");
}

void Fill(std::size_t index) {
    const auto& row = Rows[index];
    auto& storage = Textures[index].bytes;
    const auto mips = AgcDriver::Graphics::ComputeMipLayout(AgcDriver::Graphics::TextureTileMode::kLinear, row.guest, Width, Height, 1);
    Require(AgcDriver::Graphics::ComputeSurfaceSize(mips, 1) <= storage.size(), std::string(row.name) + ": the texture does not fit its storage");
    const std::uint32_t columns = Compressed(row) ? Blocks : Width;
    const std::uint32_t lines = Compressed(row) ? 1u : Height;
    for (std::uint32_t y = 0; y < lines; ++y) {
        for (std::uint32_t x = 0; x < columns; ++x) {
            const auto element = Element(row, y * columns + x);
            std::memcpy(storage.data() + mips[0].tiledOffset + static_cast<std::size_t>(y) * mips[0].pitchBytes + static_cast<std::size_t>(x) * row.bytes, element.data(), row.bytes);
        }
    }
}

std::array<std::uint32_t, 8> TextureDescriptor(const void* texels, std::uint32_t format) {
    const auto address = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(texels));
    return {
        static_cast<std::uint32_t>(address >> 8u),
        static_cast<std::uint32_t>((address >> 40u) & 0xffu) | (format << 20u) | (((Width - 1u) & 3u) << 30u),
        ((Width - 1u) >> 2u) | ((Height - 1u) << 14u),
        IdentitySwizzle | (Type2D << 28u),
        0u,
        0u,
        0u,
        0u,
    };
}

void Run(AgcDriver::VulkanDevice& device, std::span<const std::uint32_t> code, const std::vector<std::uint32_t>& userData, std::uint32_t groups, bool groupId) {
    Output.fill(Untouched);
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(code)}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{Threads, 1, 1}, 0u, {groupId, false, false}, false, 1};
    ShaderRecompiler::RecompileRequest request{
        {ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), code, 0, {}},
        {32, 0, userData, compute, std::nullopt, std::nullopt, memory},
        device.Target(),
        {0, 0, 0, 128}
    };
    request.useCache = false;
    const auto result = ShaderRecompiler::Recompile(request);
    device.Dispatch(result, groups, 1, 1, {}, reinterpret_cast<std::uintptr_t>(code.data()));
    device.WaitIdle();
}

void Load(AgcDriver::VulkanDevice& device, std::size_t index, std::uint32_t format) {
    std::vector<std::uint32_t> userData(24, 0u);
    const auto output = BufferDescriptor(Output.data(), static_cast<std::uint32_t>(sizeof(Output)));
    const auto texture = TextureDescriptor(Textures[index].bytes.data(), format);
    std::copy(output.begin(), output.end(), userData.begin());
    std::copy(texture.begin(), texture.end(), userData.begin() + 4);
    Run(device, LoadCode, userData, Texels / Threads, true);
}

std::array<std::uint32_t, 2> SampledTexel(std::uint32_t lane) {
    return {lane * 4u + lane % 4u, (lane / 4u) % 4u};
}

void Sample(AgcDriver::VulkanDevice& device, std::size_t index, std::uint32_t format) {
    for (std::uint32_t lane = 0; lane < Threads; ++lane) {
        const auto [x, y] = SampledTexel(lane);
        Input[lane * 3u] = (static_cast<float>(x) + 0.5f) / static_cast<float>(Width);
        Input[lane * 3u + 1u] = (static_cast<float>(y) + 0.5f) / static_cast<float>(Height);
        Input[lane * 3u + 2u] = 0.0f;
    }
    std::vector<std::uint32_t> userData(28, 0u);
    const auto input = BufferDescriptor(Input.data(), static_cast<std::uint32_t>(sizeof(Input)));
    const auto output = BufferDescriptor(Output.data(), static_cast<std::uint32_t>(sizeof(Output)));
    const auto texture = TextureDescriptor(Textures[index].bytes.data(), format);
    std::copy(input.begin(), input.end(), userData.begin());
    std::copy(output.begin(), output.end(), userData.begin() + 4);
    std::copy(texture.begin(), texture.end(), userData.begin() + 8);
    std::copy(PointSampler.begin(), PointSampler.end(), userData.begin() + 16);
    Run(device, SampleCode, userData, 1, false);
}

struct Difference {
    std::uint32_t count = 0;
    std::string first;
};

void Compare(const Row& row, std::uint32_t slot, std::uint32_t x, std::uint32_t y, Difference& difference) {
    const auto expected = ExpectedAt(row, x, y);
    for (std::uint32_t channel = 0; channel < 4u; ++channel) {
        const auto bits = Output[slot * 4u + channel];
        if (Matches(row, expected[channel], bits)) continue;
        if (difference.count++ != 0u) continue;
        const bool integer = row.kind == Kind::Sint;
        difference.first = "texel (" + std::to_string(x) + ", " + std::to_string(y) + ") channel " + std::to_string(channel) + " is " + (integer ? std::to_string(static_cast<std::int32_t>(bits)) : std::to_string(std::bit_cast<float>(bits))) + " (" + Hex(bits) + "), expected " + (integer ? std::to_string(expected[channel].integer) : std::to_string(expected[channel].value));
    }
}

Difference CompareLoad(const Row& row) {
    Difference difference;
    for (std::uint32_t texel = 0; texel < Texels; ++texel) Compare(row, texel, texel % Width, texel / Width, difference);
    return difference;
}

Difference CompareSample(const Row& row) {
    Difference difference;
    for (std::uint32_t lane = 0; lane < Threads; ++lane) {
        const auto [x, y] = SampledTexel(lane);
        Compare(row, lane, x, y, difference);
    }
    return difference;
}

void Check(AgcDriver::VulkanDevice& device, std::size_t index, std::vector<std::string>& failures) {
    const auto& row = Rows[index];
    const std::string name = row.name;
    const auto expectSame = [&](const Difference& difference, const char* how) {
        if (difference.count != 0u) failures.push_back(name + " " + how + ": " + std::to_string(difference.count) + " wrong values, first " + difference.first);
    };
    const auto expectDifferent = [&](const Difference& difference, const char* how) {
        if (difference.count == 0u) failures.push_back(name + " " + how + ": reading through format " + std::to_string(row.swapped) + " was not noticed");
    };
    Fill(index);
    Load(device, index, row.guest);
    expectSame(CompareLoad(row), "image_load");
    Sample(device, index, row.guest);
    expectSame(CompareSample(row), "image_sample");
    Load(device, index, row.swapped);
    expectDifferent(CompareLoad(row), "image_load");
    Sample(device, index, row.swapped);
    expectDifferent(CompareSample(row), "image_sample");
}

}

int main() {
    try {
        CheckReference();
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        std::vector<std::string> failures;
        for (std::size_t index = 0; index < Rows.size(); ++index) Check(*device, index, failures);
        for (const auto& failure : failures) std::cerr << failure << '\n';
        Require(failures.empty(), std::to_string(failures.size()) + " format checks failed");
        std::puts("image format row tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
