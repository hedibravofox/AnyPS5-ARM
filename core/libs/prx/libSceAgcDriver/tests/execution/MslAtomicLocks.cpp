#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "Recompiler.hpp"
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

constexpr std::string_view LockReason = "32-bit atomics beside 64-bit buffer atomics that take a lock";
constexpr std::uint32_t WaitCnt0 = 0xbf8c0070u;
constexpr std::uint32_t EndProgram = 0xbf810000u;

alignas(256) std::array<std::uint32_t, 64> Memory{};

struct Access {
    std::uint32_t first;
    std::uint32_t second;
};

constexpr Access BufferOr32{0xe0e81000u, 0x80000708u};
constexpr Access BufferOr64{0xe1681000u, 0x80000a08u};
constexpr Access BufferSwap64{0xe1401000u, 0x80000a08u};
constexpr Access BufferStore32{0xe0701000u, 0x80000708u};
constexpr Access GlobalOr32{0xdce88000u, 0x00040708u};

void Check(const AgcDriver::VulkanDevice& device, const std::string& name, std::span<const Access> accesses, bool locked) {
    Words code{0x7e0e0281u, 0x7e100280u, 0x7e140280u, 0x7e160281u};
    for (const auto& access : accesses) code.insert(code.end(), {access.first, access.second});
    code.insert(code.end(), {WaitCnt0, EndProgram});
    const auto address = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(Memory.data()));
    const auto low = static_cast<std::uint32_t>(address);
    const auto high = static_cast<std::uint32_t>(address >> 32u);
    const std::vector<std::uint32_t> userData{low, high & 0xffffu, static_cast<std::uint32_t>(sizeof(Memory)), 0x31016facu, low, high};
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
        } else if (locked) {
            Require(result.msl.empty(), label + ": the program was written as MSL without the lock for its 32-bit atomic");
            Require(result.mslRefusal == LockReason, label + ": the program stays on SPIR-V because of \"" + std::string(result.mslRefusal) + "\"");
        } else {
            Require(!result.msl.empty(), label + ": the program was not written as MSL: " + std::string(result.mslRefusal));
        }
    }
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        Check(*device, "buffer_atomic_or beside buffer_atomic_swap_x2", std::array{BufferOr32, BufferSwap64}, true);
        Check(*device, "buffer_atomic_swap_x2 before buffer_atomic_or", std::array{BufferSwap64, BufferOr32}, true);
        Check(*device, "global_atomic_or beside buffer_atomic_swap_x2", std::array{GlobalOr32, BufferSwap64}, true);
        Check(*device, "buffer_atomic_swap_x2 alone", std::array{BufferSwap64}, false);
        Check(*device, "buffer_atomic_or beside buffer_atomic_or_x2", std::array{BufferOr32, BufferOr64}, false);
        Check(*device, "buffer_store_dword beside buffer_atomic_swap_x2", std::array{BufferStore32, BufferSwap64}, false);
        Check(*device, "global_atomic_or alone", std::array{GlobalOr32}, false);
        std::puts("MSL atomic lock tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
