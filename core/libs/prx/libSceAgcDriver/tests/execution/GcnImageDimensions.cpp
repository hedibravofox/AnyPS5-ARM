#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "Recompiler.hpp"
#include "RdnaDecoder/RdnaInstructionDecoder.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
using ShaderRecompiler::ShaderStage;

constexpr std::size_t BlockBytes = 524288;
constexpr std::uintptr_t GcnAddressLimit = std::uintptr_t{1} << 44u;
constexpr std::uint32_t Size = 64;
constexpr std::uint32_t Slices = 12;
constexpr std::uint32_t SliceWords = Size * Size;
constexpr std::uint32_t OutputOffset = 0;
constexpr std::uint32_t TexelOffset = 65536;
constexpr std::uint32_t Fill = 0xdeadbeefu;

class LowBlock {
public:
    LowBlock() : block(static_cast<std::uint32_t*>(GuestArena::GuestArenaAllocate_nid_postfix(BlockBytes, 65536))) {
        Require(block != nullptr, "GCN image dimensions: cannot allocate the block in the guest arena");
        GuestArena::GuestArenaCommit_nid_postfix(block, BlockBytes, 0x04u, 65536);
    }

    ~LowBlock() {
        GuestArena::GuestArenaReset_nid_postfix(block, BlockBytes);
        GuestArena::GuestArenaRelease_nid_postfix(block, BlockBytes);
    }

    LowBlock(const LowBlock&) = delete;
    LowBlock& operator=(const LowBlock&) = delete;

    std::uintptr_t Address() const { return reinterpret_cast<std::uintptr_t>(block); }
    bool Addressable() const { return Address() + BlockBytes <= GcnAddressLimit; }
    std::uint32_t* Words(std::uint32_t offset) const { return block + offset / 4u; }

private:
    std::uint32_t* block = nullptr;
};

struct Case {
    const char* what;
    std::uint32_t type;
    bool array;
    bool sample;
    std::uint32_t second;
    std::uint32_t third;
    std::uint32_t row;
    std::uint32_t slice;
};

constexpr std::uint32_t Type1D = 8;
constexpr std::uint32_t Type2D = 9;
constexpr std::uint32_t Type3D = 10;
constexpr std::uint32_t TypeCube = 11;
constexpr std::uint32_t Type1DArray = 12;
constexpr std::uint32_t Type2DArray = 13;

constexpr std::array<Case, 14> Cases{{
    {"image_load of a 1D T#", Type1D, false, false, 5u, 7u, 0u, 0u},
    {"image_load of a 2D T#", Type2D, false, false, 5u, 7u, 5u, 0u},
    {"image_load of a 2D-array T# without DA", Type2DArray, false, false, 5u, 7u, 5u, 0u},
    {"image_load of a 3D T#", Type3D, false, false, 5u, 7u, 5u, 7u},
    {"image_load of a 2D-array T# with DA", Type2DArray, true, false, 5u, 7u, 5u, 7u},
    {"image_load of a 2D T# with DA and slice 7", Type2D, true, false, 5u, 7u, 5u, 0u},
    {"image_load of a 1D-array T# with DA", Type1DArray, true, false, 5u, 7u, 5u, 0u},
    {"image_sample_lz of a 2D T#", Type2D, false, true, 0x3db00000u, 0x40e00000u, 5u, 0u},
    {"image_sample_lz of a 2D-array T# with DA", Type2DArray, true, true, 0x3db00000u, 0x40e00000u, 5u, 7u},
    {"image_sample_lz of a 2D T# with DA and slice 7", Type2D, true, true, 0x3db00000u, 0x40e00000u, 5u, 0u},
    {"image_sample_lz of a 3D T#", Type3D, false, true, 0x3db00000u, 0x3f200000u, 5u, 7u},
    {"image_sample_lz of cube face 4", TypeCube, false, true, 0x3f8b0000u, 0x40800000u, 5u, 4u},
    {"image_sample_lz of cube 1, face 3 with DA", TypeCube, true, true, 0x3f8b0000u, 0x41300000u, 5u, 9u},
    {"image_sample_lz of cube 0, face 5 with DA", TypeCube, true, true, 0x3f8b0000u, 0x40a00000u, 5u, 5u},
}};

std::vector<std::uint32_t> CodeOf(const Case& test) {
    std::vector<std::uint32_t> code{0x340e0084u};
    if (test.sample) {
        code.insert(code.end(), {0x7e020d00u, 0x100202ffu, 0x3c800000u, 0x060202ffu, test.type == TypeCube ? 0x3f810000u : 0x3c000000u});
    } else {
        code.push_back(0x7e020300u);
    }
    code.insert(code.end(), {0x7e0402ffu, test.second, 0x7e0602ffu, test.third});
    const auto array = test.array ? 0x4000u : 0u;
    if (test.sample) code.insert(code.end(), {0xf09c0f00u | array, 0x00400301u});
    else code.insert(code.end(), {0xf0000f00u | array, 0x00000301u});
    code.insert(code.end(), {0xbf8c0f70u, 0xe0781000u, 0x80030307u, 0xbf810000u});
    return code;
}

std::array<std::uint32_t, 8> ImageWords(std::uintptr_t address, std::uint32_t type) {
    const bool line = type == Type1D || type == Type1DArray;
    const bool layered = type == Type1DArray || type == Type2DArray || type == TypeCube;
    const auto last = Slices - 1u;
    return {
        static_cast<std::uint32_t>(address >> 8u),
        static_cast<std::uint32_t>((address >> 40u) & 0xffu) | (10u << 20u) | (4u << 26u),
        (Size - 1u) | ((line ? 0u : Size - 1u) << 14u),
        0xfacu | (8u << 20u) | (type << 28u),
        (layered || type == Type3D ? last : 0u) | ((Size - 1u) << 13u),
        layered ? last << 13u : 0u,
        0u,
        0u,
    };
}

std::array<std::uint32_t, 4> BufferDescriptor(std::uintptr_t address, std::uint32_t bytes) {
    return {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu), bytes, 0x00027facu};
}

void Run(AgcDriver::VulkanDevice& device, const LowBlock& block, const Case& test, const std::vector<std::uint32_t>& code) {
    std::fill(block.Words(OutputOffset), block.Words(OutputOffset) + Size * 4u, Fill);
    std::vector<std::uint32_t> userData(16, 0u);
    const auto image = ImageWords(reinterpret_cast<std::uintptr_t>(block.Words(TexelOffset)), test.type);
    std::copy(image.begin(), image.end(), userData.begin());
    const auto output = BufferDescriptor(reinterpret_cast<std::uintptr_t>(block.Words(OutputOffset)), Size * 16u);
    std::copy(output.begin(), output.end(), userData.begin() + 12);
    const std::span<const std::uint32_t> words(code);
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(words)}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{Size, 1, 1}, 0u, {false, false, false}, false, 1};
    ShaderRecompiler::RecompileRequest request{
        {ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), words, 0, {}},
        {64, 0, userData, compute, std::nullopt, std::nullopt, memory},
        device.Target(),
        {0, 0, 0, 128}
    };
    request.useCache = false;
    const auto result = ShaderRecompiler::Recompile(request);
    device.Dispatch(result, 1, 1, 1, {}, reinterpret_cast<std::uintptr_t>(code.data()));
    device.WaitIdle();
    std::array<std::uint32_t, Size * 4u> stored{};
    AgcDriver::GuestMemory::Read(reinterpret_cast<std::uintptr_t>(block.Words(OutputOffset)), std::as_writable_bytes(std::span(stored)), 4);
    for (std::uint32_t thread = 0; thread < Size; ++thread) {
        const std::array<std::uint32_t, 4> expected{thread, test.row, test.slice, 0xa5u};
        for (std::uint32_t component = 0; component < 4u; ++component) {
            const auto got = stored[thread * 4u + component];
            if (got == expected[component]) continue;
            char text[256];
            std::snprintf(text, sizeof(text), "GCN image dimensions: %s, thread %u component %u is 0x%08x, expected 0x%08x", test.what, thread, component, got, expected[component]);
            throw std::runtime_error(text);
        }
    }
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        ShaderRecompiler::SetGcnGuestShaders(true);
        const LowBlock block;
        if (!block.Addressable()) {
            std::printf("skipped, the guest arena block at 0x%llx lies above the 44-bit GCN address range\n", static_cast<unsigned long long>(block.Address()));
            return VulkanTestSkipped;
        }
        auto* texels = block.Words(TexelOffset);
        for (std::uint32_t slice = 0; slice < Slices; ++slice) {
            for (std::uint32_t texel = 0; texel < SliceWords; ++texel) texels[slice * SliceWords + texel] = (texel % Size) | ((texel / Size) << 8u) | (slice << 16u) | 0xa5000000u;
        }
        std::vector<std::vector<std::uint32_t>> codes;
        for (const auto& test : Cases) codes.push_back(CodeOf(test));
        std::uint32_t failures = 0;
        for (std::size_t index = 0; index < Cases.size(); ++index) {
            try {
                Run(*device, block, Cases[index], codes[index]);
            } catch (const std::exception& error) {
                const std::string message(error.what());
                std::cerr << Cases[index].what << ": " << message.substr(0, message.find("RecompileRequest:")) << '\n';
                ++failures;
            }
        }
        if (failures != 0u) return 1;
        std::puts("GCN image dimension tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
