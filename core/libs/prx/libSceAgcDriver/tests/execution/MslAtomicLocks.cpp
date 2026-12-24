#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "Recompiler.hpp"
#include "MslBackend/MslEmitter.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
using Words = std::vector<std::uint32_t>;

constexpr std::string_view LockTake = "aps5_atomic_lock_take(v";
constexpr std::string_view DescriptorLockTake = "aps5_atomic_lock_take(tv";
constexpr std::string_view DescriptorLookup = "aps5_bda_lookup(aps5_b, tv";
constexpr std::uint32_t WaitCnt0 = 0xbf8c0070u;
constexpr std::uint32_t EndProgram = 0xbf810000u;
constexpr std::uint32_t Format32_32UInt = 62;
constexpr std::uint32_t Type2D = 9;

alignas(256) std::array<std::uint32_t, 64> Memory{};

struct Access {
    std::uint32_t first;
    std::uint32_t second;
};

constexpr Access BufferOr32{0xe0e81000u, 0x80000708u};
constexpr Access BufferOr64{0xe1681000u, 0x80000a08u};
constexpr Access BufferSwap64{0xe1401000u, 0x80000a08u};
constexpr Access BufferStore32{0xe0701000u, 0x80000708u};
constexpr Access LoadRecords{0xe0301000u, 0x80000c08u};
constexpr std::uint32_t ReadRecords = 0x7e04050cu;
constexpr Access GlobalOr32{0xdce88000u, 0x00040708u};
constexpr Access ImageAdd64{0xf0442308u, 0x00020a08u};

std::array<std::uint32_t, 8> TextureDescriptor(const void* data, std::uint32_t width, std::uint32_t height, std::uint32_t format) {
    const auto address = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(data));
    return {
        static_cast<std::uint32_t>(address >> 8u),
        static_cast<std::uint32_t>((address >> 40u) & 0xffu) | (format << 20u) | (((width - 1u) & 3u) << 30u),
        ((width - 1u) >> 2u) | ((height - 1u) << 14u),
        0xfacu | (Type2D << 28u),
        0u, 0u, 0u, 0u,
    };
}

void Check(const AgcDriver::VulkanDevice& device, const std::string& name, std::span<const Access> accesses, std::size_t locks, bool gpuDescriptor = false) {
    Words code{0x7e0e0281u, 0x7e100280u, 0x7e120280u, 0x7e140280u, 0x7e160281u};
    if (gpuDescriptor) code.insert(code.end(), {LoadRecords.first, LoadRecords.second, WaitCnt0, ReadRecords});
    for (const auto& access : accesses) code.insert(code.end(), {access.first, access.second});
    code.insert(code.end(), {WaitCnt0, EndProgram});
    const auto address = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(Memory.data()));
    const auto low = static_cast<std::uint32_t>(address);
    const auto high = static_cast<std::uint32_t>(address >> 32u);
    std::vector<std::uint32_t> userData{low, high & 0xffffu, static_cast<std::uint32_t>(sizeof(Memory)), 0x31016facu, low, high, 0u, 0u};
    const auto texture = TextureDescriptor(Memory.data(), 4u, 4u, Format32_32UInt);
    userData.insert(userData.end(), texture.begin(), texture.end());
    const std::span<const std::uint32_t> words(code);
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(words.data()), std::as_bytes(words)}}};
    for (const auto waveSize : {32u, 64u}) {
        const auto label = name + ", wave" + std::to_string(waveSize);
        const ShaderRecompiler::ShaderComputeStageInfo compute{{waveSize, 1, 1}, 0, {false, false, false}, false, 1};
        ShaderRecompiler::RecompileRequest request{
            {ShaderRecompiler::ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(words.data()), words, 0, {}},
            {waveSize, 0, userData, compute, std::nullopt, std::nullopt, memory}, device.Target(), {0, 0, 0, 128}};
        request.useCache = false;
        const auto result = ShaderRecompiler::Recompile(request);
        Require(!result.spirv.empty(), label + ": the program has no SPIR-V");
        if (!device.Target().mslModules) {
            Require(result.msl.empty(), label + ": the program was written as MSL on a SPIR-V target");
        } else {
            Require(!result.msl.empty(), label + ": the program was not written as MSL: " + std::string(result.mslRefusal));
            const auto source = ShaderRecompiler::UnpackMslModuleWords(result.msl.Words()).source;
            const auto take = gpuDescriptor ? DescriptorLockTake : LockTake;
            std::size_t taken = 0;
            for (auto at = source.find(take); at != std::string::npos; at = source.find(take, at + 1u)) ++taken;
            const auto expected = gpuDescriptor && waveSize == 2u * device.Target().subgroupSize ? 2u * locks : locks;
            Require(taken == expected, label + ": " + std::to_string(taken) + " atomics take a lock, expected " + std::to_string(expected));
            if (gpuDescriptor) Require(source.find(DescriptorLookup) != std::string::npos, label + ": no atomic goes through the GPU descriptor");
        }
    }
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        Check(*device, "buffer_atomic_or beside buffer_atomic_swap_x2", std::array{BufferOr32, BufferSwap64}, 2);
        Check(*device, "buffer_atomic_swap_x2 before buffer_atomic_or", std::array{BufferSwap64, BufferOr32}, 2);
        Check(*device, "global_atomic_or beside buffer_atomic_swap_x2", std::array{GlobalOr32, BufferSwap64}, 2);
        Check(*device, "buffer_atomic_swap_x2 alone", std::array{BufferSwap64}, 1);
        Check(*device, "buffer_atomic_or beside buffer_atomic_or_x2", std::array{BufferOr32, BufferOr64}, 0);
        Check(*device, "buffer_store_dword beside buffer_atomic_swap_x2", std::array{BufferStore32, BufferSwap64}, 1);
        Check(*device, "global_atomic_or alone", std::array{GlobalOr32}, 0);
        Check(*device, "image_atomic_add_x2", std::array{ImageAdd64}, 1);
        Check(*device, "buffer_atomic_swap_x2 through a GPU descriptor", std::array{BufferSwap64}, 1, true);
        Check(*device, "buffer_atomic_or beside buffer_atomic_swap_x2 through a GPU descriptor", std::array{BufferOr32, BufferSwap64}, 2, true);
        Check(*device, "buffer_atomic_or_x2 through a GPU descriptor", std::array{BufferOr64}, 0, true);
        std::puts("MSL atomic lock tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
