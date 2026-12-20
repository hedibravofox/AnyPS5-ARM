#include "prx/libSceAgcDriver/Execution/include/Driver/Draw/DrawPipeline.hpp"
#include "prx/libSceAgcDriver/Execution/include/Driver/Driver.hpp"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureTiling.hpp"
#include "prx/libSceAgcDriver/Submit/include/Dcb.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "VulkanTestDevice.hpp"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;

alignas(256) constexpr std::array<std::uint32_t, 16> TriangleVertexCode{
    0x7e000d05u, 0x080200f4u, 0x10020300u, 0x100202f4u, 0x060202f3u, 0x060400f3u, 0x10040500u, 0x060404f3u,
    0x7e060280u, 0x7e0802f2u, 0xf80008cfu, 0x04030201u, 0xbf810000u,
};
alignas(256) constexpr std::array<std::uint32_t, 18> TablePixelCode{
    0xf40c0200u, 0xfa000000u, 0xf4080400u, 0xfa000020u, 0x7e0002ffu, 0x3fc00000u, 0x7e0202ffu, 0x3fc00000u, 0x7e0402ffu, 0x41000000u,
    0xbf8cc07fu, 0xf09c0118u, 0x00820300u, 0xbf8c3f70u, 0xf800180fu, 0x03030303u, 0xbf810000u, 0xbf810000u,
};
alignas(256) constexpr std::array<std::uint32_t, 13> DirectPixelCode{
    0x7e0002ffu, 0x3fc00000u, 0x7e0202ffu, 0x3fc00000u, 0x7e0402ffu, 0x41000000u,
    0xf09c0118u, 0x00400300u, 0xbf8c3f70u, 0xf800180fu, 0x03030303u, 0xbf810000u, 0xbf810000u,
};
alignas(256) constexpr std::array<std::uint32_t, 10> ComputeCode{
    0x34020085u, 0xe03c1000u, 0x80000201u, 0xbf8c3f70u, 0xf09c0118u, 0x00610602u, 0xbf8c3f70u, 0xe0701010u, 0x80000601u, 0xbf810000u,
};
constexpr std::uint32_t Threads = 32;
constexpr std::uint32_t ThreadWords = 8;
constexpr std::uint32_t ResultWord = 4;
alignas(256) constexpr std::array<std::uint32_t, 15> ComparePixelCode{
    0x7e0002ffu, 0x3e0ca226u, 0x7e0202ffu, 0x3fc00000u, 0x7e0402ffu, 0x3fc00000u, 0x7e0602ffu, 0x41000000u,
    0xf0bc0118u, 0x00400300u, 0xbf8c3f70u, 0xf800180fu, 0x03030303u, 0xbf810000u, 0xbf810000u,
};
constexpr std::uint32_t Format16UNorm = 7;
constexpr std::uint32_t CompareEqual = 2;
constexpr std::uint32_t Size = 64;
constexpr std::uint32_t Slices = 12;
constexpr std::uint32_t Format32Float = 22;
constexpr std::uint32_t TypeCube = 11;
constexpr std::uint32_t Type2DArray = 13;
constexpr std::uint32_t CubeSlice = 6;
constexpr std::uint32_t ArraySlice = 8;
constexpr std::size_t BlockBytes = 65536;
alignas(8192) std::array<std::byte, Size * Size * 4 * Slices> Texels{};
alignas(8192) std::array<std::byte, Size * Size * 4 * Slices> CodeTexels{};
alignas(8192) std::array<std::byte, Size * Size * 4 * Slices> ExactTexels{};
alignas(256) std::array<std::byte, 1024> ColorMemory{};

struct Header {
    Shader shader{};
    ShaderUserData userData{};
};

alignas(8) Header VertexHeader{};
alignas(8) Header TablePixelHeader{};
alignas(8) Header DirectPixelHeader{};
alignas(8) Header ComputeHeader{};
alignas(8) Header ComparePixelHeader{};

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

std::uint32_t* GuestBlock() {
#ifdef _WIN32
    auto* block = static_cast<std::uint32_t*>(VirtualAlloc(nullptr, BlockBytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
#else
    auto* block = static_cast<std::uint32_t*>(std::aligned_alloc(BlockBytes, BlockBytes));
#endif
    Require(block != nullptr, "image kind between draws: cannot allocate a guest block");
    std::memset(block, 0, BlockBytes);
    GuestAllocations::Mutation().Add(block, BlockBytes, true, true, true);
    return block;
}

void Append(std::vector<std::uint32_t>& commands, std::uint32_t opcode, std::initializer_list<std::uint32_t> payload) {
    commands.push_back(0xc0000000u | (static_cast<std::uint32_t>(payload.size() - 1) << 16u) | (opcode << 8u));
    commands.insert(commands.end(), payload);
}

std::vector<std::uint32_t> Setup(const std::uint32_t* pixelCode, std::uint32_t pixelUserSgprs) {
    const auto color = reinterpret_cast<std::uintptr_t>(ColorMemory.data());
    const auto vertex = reinterpret_cast<std::uintptr_t>(TriangleVertexCode.data());
    const auto pixel = reinterpret_cast<std::uintptr_t>(pixelCode);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> context{
        {0x2d5, 0x2000},
        {0x1b6, 0}, {0x207, 0}, {0x200, 0}, {0x203, 0x800},
        {0x2dc, 0xaa00}, {0x2f8, 0}, {0x292, 2}, {0x293, 0},
        {0x80, 0}, {0x8d, 0}, {0x83, 0xffff}, {0x8c, 0xa},
        {0x2f9, 0x2d}, {0x313, 0x6000}, {0x30e, 0xffffffff}, {0x30f, 0xffffffff},
        {0x206, 0x43f}, {0x204, 0x80000}, {0x205, 0x240},
        {0x8e, 0xf}, {0x8f, 0xf}, {0x202, 0xcc0010},
        {0x1c4, 0}, {0x1c5, 9}, {0x1c3, 4}, {0x31c, 0x28028},
        {0x31b, 0}, {0x31d, 0}, {0x3b0, (63u << 14u) | 3u},
        {0x3b8, 0x9000000}, {0x1e0, 0},
        {0xc, 0}, {0xd, 0x40040},
        {0x81, 0x80000000}, {0x82, 0x40040},
        {0x90, 0x80000000}, {0x91, 0x40040},
        {0x94, 0x80000000}, {0x95, 0x40040},
        {0x318, static_cast<std::uint32_t>(color >> 8u)}, {0x390, static_cast<std::uint32_t>(color >> 40u)},
        {0x10f, std::bit_cast<std::uint32_t>(32.0f)}, {0x110, std::bit_cast<std::uint32_t>(32.0f)},
        {0x111, std::bit_cast<std::uint32_t>(-2.0f)}, {0x112, std::bit_cast<std::uint32_t>(2.0f)},
        {0x113, std::bit_cast<std::uint32_t>(1.0f)}, {0x114, 0},
        {0xb4, 0}, {0xb5, std::bit_cast<std::uint32_t>(1.0f)},
    };
    const std::vector<std::pair<std::uint32_t, std::uint32_t>> shader{
        {0xc8, static_cast<std::uint32_t>(vertex >> 8u)}, {0xc9, static_cast<std::uint32_t>(vertex >> 40u)}, {0x8b, 0u}, {0x8c, 0},
        {0x008, static_cast<std::uint32_t>(pixel >> 8u)}, {0x009, static_cast<std::uint32_t>(pixel >> 40u)}, {0x00b, pixelUserSgprs << 1u},
    };
    context.insert(context.end(), {{0x2fe, 0}, {0x302, 0}, {0x306, 0}, {0x30a, 0}});
    std::vector<std::uint32_t> commands;
    Append(commands, 0x79, {0x242, 4});
    for (const auto& [offset, value] : context) Append(commands, 0x69, {offset, value});
    for (const auto& [offset, value] : shader) Append(commands, 0x76, {offset, value});
    return commands;
}

AgcDriver::DriverDetail::DrawEntryCounters Submit(std::vector<std::uint32_t> commands) {
    Packet packet{commands.data(), static_cast<std::uint32_t>(commands.size()), 0, {}};
    Require(sceAgcDriverSubmitDcb(&packet) == 0, "the draw submission failed");
    AgcDriverWaitIdle_nid_postfix();
    return AgcDriver::DriverDetail::Driver::Get().DrawCacheCounters();
}

unsigned BrightestColorByte() {
    AgcDriver::GuestMemory::FlushGpuWrites(reinterpret_cast<std::uintptr_t>(ColorMemory.data()), ColorMemory.size());
    unsigned brightest = 0;
    for (const auto value : ColorMemory) brightest = std::max(brightest, static_cast<unsigned>(std::to_integer<std::uint8_t>(value)));
    return brightest;
}

float SliceValue(std::uint32_t slice) {
    return static_cast<float>(slice + 1u) / 16.0f;
}

std::array<std::uint32_t, 12> ImageAndSampler(std::uint32_t type) {
    const auto address = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(Texels.data()));
    return {
        static_cast<std::uint32_t>(address >> 8u),
        static_cast<std::uint32_t>((address >> 40u) & 0xffu) | (Format32Float << 20u) | (((Size - 1u) & 3u) << 30u),
        ((Size - 1u) >> 2u) | ((Size - 1u) << 14u),
        0xfacu | (type << 28u),
        Slices - 1u, 0u, 0u, 0u,
        0u, 0xfffu << 12u, 1u << 26u, 0u,
    };
}

void FillTexture() {
    const auto words = ImageAndSampler(Type2DArray);
    std::array<std::uint32_t, 8> descriptor{};
    std::copy_n(words.begin(), descriptor.size(), descriptor.begin());
    const auto surface = AgcDriver::Graphics::DescribeSurface(AgcDriver::Graphics::DecodeTextureResource(descriptor));
    Require(surface.layers == Slices && surface.guestBytes <= Texels.size(), "image kind between draws: the slices do not fit the texel storage");
    for (std::uint32_t slice = 0; slice < Slices; ++slice) {
        const auto value = std::bit_cast<std::array<std::byte, 4>>(SliceValue(slice));
        for (std::uint64_t offset = 0; offset < surface.layerBytes; offset += value.size()) std::copy(value.begin(), value.end(), &Texels[surface.GuestLayerOffset(slice) + offset]);
    }
}

void RequireKind(const std::string& what, std::uint32_t draw, std::uint32_t type, unsigned actual) {
    const auto expected = static_cast<unsigned>(SliceValue(type == TypeCube ? CubeSlice : ArraySlice) * 255.0f + 0.5f);
    Require(actual + 2 >= expected && actual <= expected + 2, what + ": draw " + std::to_string(draw) + " sampled as a " + (type == TypeCube ? "cube" : "2D array") + " wrote " + std::to_string(actual) + ", expected " + std::to_string(expected));
}

constexpr std::array<std::uint32_t, 11> Kinds{Type2DArray, Type2DArray, Type2DArray, TypeCube, TypeCube, TypeCube, Type2DArray, TypeCube, Type2DArray, TypeCube, Type2DArray};

void KindChangesInTheTable() {
    Registered(TablePixelHeader, TablePixelCode.data(), sizeof(TablePixelCode), 1);
    auto* table = GuestBlock();
    const auto address = reinterpret_cast<std::uintptr_t>(table);
    for (std::uint32_t draw = 0; draw < Kinds.size(); ++draw) {
        const auto words = ImageAndSampler(Kinds[draw]);
        std::copy(words.begin(), words.end(), table);
        auto commands = draw == 0 ? Setup(TablePixelCode.data(), 2) : std::vector<std::uint32_t>{};
        Append(commands, 0x76, {0x00c, static_cast<std::uint32_t>(address)});
        Append(commands, 0x76, {0x00d, static_cast<std::uint32_t>(address >> 32u)});
        Append(commands, 0x2d, {3, 2});
        Submit(std::move(commands));
        RequireKind("a descriptor rewritten in its table", draw, Kinds[draw], BrightestColorByte());
    }
}

void KindChangesInTheUserData() {
    Registered(DirectPixelHeader, DirectPixelCode.data(), sizeof(DirectPixelCode), 1);
    for (std::uint32_t draw = 0; draw < Kinds.size(); ++draw) {
        auto commands = draw == 0 ? Setup(DirectPixelCode.data(), 12) : std::vector<std::uint32_t>{};
        const auto words = ImageAndSampler(Kinds[draw]);
        for (std::uint32_t word = 0; word < words.size(); ++word) Append(commands, 0x76, {0x00c + word, words[word]});
        Append(commands, 0x2d, {3, 2});
        Submit(std::move(commands));
        RequireKind("a descriptor in user data", draw, Kinds[draw], BrightestColorByte());
    }
}

std::array<std::uint32_t, 12> CompareImageAndSampler(std::uint32_t format, bool exact = false) {
    const auto address = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(exact ? ExactTexels.data() : CodeTexels.data()));
    return {
        static_cast<std::uint32_t>(address >> 8u),
        static_cast<std::uint32_t>((address >> 40u) & 0xffu) | (format << 20u) | (((Size - 1u) & 3u) << 30u),
        ((Size - 1u) >> 2u) | ((Size - 1u) << 14u),
        0xfacu | (Type2DArray << 28u),
        Slices - 1u, 0u, 0u, 0u,
        CompareEqual << 12u, 0xfffu << 12u, 1u << 26u, 0u,
    };
}

void FillCodeTexture() {
    for (const auto format : {Format16UNorm, Format32Float}) {
        const auto words = CompareImageAndSampler(format);
        std::array<std::uint32_t, 8> descriptor{};
        std::copy_n(words.begin(), descriptor.size(), descriptor.begin());
        const auto surface = AgcDriver::Graphics::DescribeSurface(AgcDriver::Graphics::DecodeTextureResource(descriptor));
        Require(surface.layers == Slices && surface.guestBytes <= CodeTexels.size(), "image kind between draws: the compare slices do not fit the texel storage");
    }
    const std::uint16_t code = 9000;
    for (std::size_t offset = 0; offset < CodeTexels.size(); offset += sizeof(code)) std::memcpy(&CodeTexels[offset], &code, sizeof(code));
    const float exact = 9000.0f / 65535.0f;
    for (std::size_t offset = 0; offset < ExactTexels.size(); offset += sizeof(exact)) std::memcpy(&ExactTexels[offset], &exact, sizeof(exact));
}

void RoundingChangesInTheUserData() {
    const auto reference = std::bit_cast<float>(ComparePixelCode[1]) * 65535.0f;
    Require(reference > 9000.3f && reference < 9000.5f, "image kind between draws: the compare shader does not hold a reference 0.4 codes above the texel");
    Registered(ComparePixelHeader, ComparePixelCode.data(), sizeof(ComparePixelCode), 1);
    FillCodeTexture();
    enum Source : std::uint32_t { SharedFloat, SharedUnorm, ExactFloat };
    constexpr std::array<Source, 13> sources{ExactFloat, ExactFloat, SharedUnorm, SharedUnorm, SharedFloat, SharedUnorm, ExactFloat, SharedUnorm, SharedFloat, ExactFloat, SharedUnorm, ExactFloat, SharedFloat};
    for (std::uint32_t draw = 0; draw < sources.size(); ++draw) {
        auto commands = draw == 0 ? Setup(ComparePixelCode.data(), 12) : std::vector<std::uint32_t>{};
        const bool unorm = sources[draw] == SharedUnorm;
        const auto words = CompareImageAndSampler(unorm ? Format16UNorm : Format32Float, sources[draw] == ExactFloat);
        for (std::uint32_t word = 0; word < words.size(); ++word) Append(commands, 0x76, {0x00c + word, words[word]});
        Append(commands, 0x2d, {3, 2});
        Submit(std::move(commands));
        const auto actual = BrightestColorByte();
        const unsigned expected = unorm ? 255u : 0u;
        const char* what = unorm ? "16_UNORM image holding the code" : sources[draw] == ExactFloat ? "32_FLOAT image holding the exact value" : "32_FLOAT view of the 16-bit codes";
        Require(actual + 2 >= expected && actual <= expected + 2, "a compare against a reference 0.4 codes above the texel: draw " + std::to_string(draw) + " of a " + what + " wrote " + std::to_string(actual) + ", expected " + std::to_string(expected));
    }
}

void KindChangesInADispatch() {
    Registered(ComputeHeader, ComputeCode.data(), sizeof(ComputeCode), 0);
    auto* buffer = GuestBlock();
    const auto address = reinterpret_cast<std::uintptr_t>(buffer);
    const auto code = reinterpret_cast<std::uintptr_t>(ComputeCode.data());
    const auto before = AgcDriver::DriverDetail::Driver::Get().DispatchCacheCounters();
    for (std::uint32_t dispatch = 0; dispatch < Kinds.size(); ++dispatch) {
        for (std::uint32_t thread = 0; thread < Threads; ++thread) {
            auto* words = buffer + thread * ThreadWords;
            std::fill_n(words, ThreadWords, 0xdeadbeefu);
            words[0] = std::bit_cast<std::uint32_t>(1.5f);
            words[1] = std::bit_cast<std::uint32_t>(1.5f);
            words[2] = std::bit_cast<std::uint32_t>(static_cast<float>(thread % 16u));
        }
        const auto words = ImageAndSampler(Kinds[dispatch]);
        std::vector<std::uint32_t> commands;
        Append(commands, 0x76, {0x20c, static_cast<std::uint32_t>(code >> 8u), static_cast<std::uint32_t>(code >> 40u)});
        Append(commands, 0x76, {0x207, Threads, 1u, 1u});
        Append(commands, 0x76, {0x213, 16u << 1u});
        Append(commands, 0x76, {0x240, static_cast<std::uint32_t>(address), static_cast<std::uint32_t>(address >> 32u) & 0xffffu, Threads * ThreadWords * 4u, 0x31016facu});
        for (std::uint32_t word = 0; word < words.size(); ++word) Append(commands, 0x76, {0x244 + word, words[word]});
        Append(commands, 0x15, {1u, 1u, 1u, 0x8041u});
        Packet packet{commands.data(), static_cast<std::uint32_t>(commands.size()), 0, {}};
        Require(sceAgcDriverSubmitDcb(&packet) == 0, "image kind between draws: the dispatch submission failed");
        AgcDriverWaitIdle_nid_postfix();
        AgcDriver::GuestMemory::FlushGpuWrites(address, Threads * ThreadWords * 4u);
        for (std::uint32_t thread = 0; thread < Threads; ++thread) {
            const auto guest = thread % 16u;
            const auto slice = Kinds[dispatch] == TypeCube ? std::min(guest >> 3u, Slices / 6u - 1u) * 6u + std::min(guest & 7u, 5u) : std::min(guest, Slices - 1u);
            const auto actual = std::bit_cast<float>(buffer[thread * ThreadWords + ResultWord]);
            Require(actual == SliceValue(slice), "a descriptor in a dispatch's user data: dispatch " + std::to_string(dispatch) + " sampled as a " + (Kinds[dispatch] == TypeCube ? "cube" : "2D array") + " read " + std::to_string(actual) + " at layer coordinate " + std::to_string(guest) + ", expected " + std::to_string(SliceValue(slice)));
        }
    }
    const auto after = AgcDriver::DriverDetail::Driver::Get().DispatchCacheCounters();
    std::cout << "dispatch cache: " << after.lookups - before.lookups << " lookups, " << after.equal - before.equal << " equal\n";
}

}

int main() {
    try {
        {
            const auto device = OpenVulkanTestDevice();
            if (!device) return VulkanTestSkipped;
        }
        FillTexture();
        Registered(VertexHeader, TriangleVertexCode.data(), sizeof(TriangleVertexCode), 2);
        KindChangesInTheTable();
        KindChangesInTheUserData();
        KindChangesInADispatch();
        RoundingChangesInTheUserData();
        const auto counters = AgcDriver::DriverDetail::Driver::Get().DrawCacheCounters();
        AgcDriverShutdown_nid_postfix();
        std::cout << "every draw sampled its own image kind (" << counters.lookups << " draw cache lookups, " << counters.hits << " hits, " << counters.dataHits << " data-only hits)\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        AgcDriverShutdown_nid_postfix();
        return 1;
    }
}
