#include "ExecutionHelpers.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <span>
#include <string>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
using ShaderRecompiler::ShaderStage;

constexpr std::uint32_t Threads = 128;
constexpr std::uint32_t Rounds = 16;
constexpr std::uint32_t LdsDwords = 512;
constexpr std::uint32_t Fill = 0xdeadbeefu;
alignas(256) std::array<std::uint32_t, Threads> Output{};

alignas(256) constexpr std::array<std::uint32_t, 25> Code{
    0x34040082, 0x7e080281, 0x3606008f, 0x34020903, 0x36060087, 0x340c0903, 0x7e0e02ff, Fill, 0x7e0a0280,
    0xd8340000, 0x00000702, 0xbf8cc07f, 0xbf8a0000, 0xd87c0000, 0x00000105, 0xd8780005, 0x00000605, 0xbf8cc07f,
    0xbf8a0000, 0xd8d80000, 0x03000002, 0xbf8cc07f, 0xe0701000, 0x80000302, 0xbf810000,
};

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        const auto target = device->ComputeTarget(32);
        if (target.subgroupSize != 32u) {
            std::printf("skipped, wave32 programs do not run on 32-lane subgroups (%u lanes)\n", target.subgroupSize);
            return VulkanTestSkipped;
        }
        if (!target.mslModules) {
            std::puts("skipped, the device does not take Metal shader texts");
            return VulkanTestSkipped;
        }
        std::vector<std::uint32_t> userData(4, 0u);
        const auto output = BufferDescriptor(Output.data(), static_cast<std::uint32_t>(Output.size() * 4u));
        std::copy(output.begin(), output.end(), userData.begin());
        const std::span<const std::uint32_t> code(Code);
        const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(code)}}};
        const ShaderRecompiler::ShaderComputeStageInfo compute{{Threads, 1, 1}, LdsDwords, {false, false, false}, false, 1};
        ShaderRecompiler::RecompileRequest request{
            {ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), code, 0, {}},
            {32, 0, userData, compute, std::nullopt, std::nullopt, memory},
            target,
            {0, 0, 0, 128}
        };
        request.useCache = false;
        const auto result = ShaderRecompiler::Recompile(request);
        Require(!result.msl.empty(), "the LDS subword store race program has no Metal text: " + result.mslRefusal);
        for (std::uint32_t round = 0; round < Rounds; ++round) {
            Output.fill(0u);
            device->Dispatch(result, 1, 1, 1, {}, reinterpret_cast<std::uintptr_t>(code.data()));
            device->WaitIdle();
            const auto where = " in round " + std::to_string(round);
            Require((Output[0] & 0xffff0000u) == (Fill & 0xffff0000u) && std::has_single_bit(Output[0] & 0xffffu), "128 threads stored one bit each to the same LDS halfword, the dword is " + Hex(Output[0]) + where);
            Require((Output[1] & 0xffff00ffu) == (Fill & 0xffff00ffu) && std::has_single_bit((Output[1] >> 8u) & 0xffu), "128 threads stored one bit each to the same LDS byte, the dword is " + Hex(Output[1]) + where);
            for (std::uint32_t dword = 2; dword < Threads; ++dword) Require(Output[dword] == Fill, "LDS dword " + std::to_string(dword) + " changed to " + Hex(Output[dword]) + where);
        }
        std::puts("LDS subword store race tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
