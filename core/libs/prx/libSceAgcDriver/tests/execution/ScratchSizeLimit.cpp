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
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
using Words = std::vector<std::uint32_t>;

constexpr std::uint32_t WaitCnt0 = 0xbf8c0070u;
constexpr std::uint32_t EndProgram = 0xbf810000u;
constexpr std::uint32_t StoreDwordOp = 0x1cu;
constexpr std::uint32_t LoadDwordOp = 0x0cu;
constexpr std::uint32_t ScratchSegment = 1u << 14u;
constexpr std::uint32_t Literal = 255u;
constexpr std::uint32_t LaneTag = 0x5c000000u;
constexpr std::uint32_t MslScratchBytes = 65536u;

constexpr std::uint32_t Vgpr(std::uint32_t index) { return 256u + index; }
constexpr std::uint32_t Inline(std::uint32_t value) { return 128u + value; }

std::array<std::uint32_t, 4> BufferDescriptor(const void* data, std::uint32_t bytes) {
    const auto address = reinterpret_cast<std::uintptr_t>(data);
    return {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu), bytes, 0x31016facu};
}

std::string Hex(std::uint32_t value) {
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08x", value);
    return text;
}

std::uint32_t VMov(std::uint32_t vdst, std::uint32_t source) {
    return 0x7e000000u | (vdst << 17u) | (1u << 9u) | source;
}

std::uint32_t VShiftLeft(std::uint32_t vdst, std::uint32_t amount, std::uint32_t vsrc) {
    return 0x34000000u | (vdst << 17u) | (vsrc << 9u) | (128u + amount);
}

std::uint32_t VOr(std::uint32_t vdst, std::uint32_t source0, std::uint32_t vsrc1) {
    return 0x38000000u | (vdst << 17u) | (vsrc1 << 9u) | source0;
}

void EmitScratch(Words& code, std::uint32_t op, std::uint32_t vdst, std::uint32_t data, std::uint32_t address) {
    code.push_back(0xdc000000u | (op << 18u) | ScratchSegment);
    code.push_back((vdst << 24u) | (0x7du << 16u) | (data << 8u) | address);
}

void EmitOutputStore(Words& code, std::uint32_t vdata, std::uint32_t offset) {
    code.push_back(0xe0701000u | offset);
    code.push_back(0x80000001u | (vdata << 8u));
}

Words EdgeKernel(std::uint32_t scratchDwords) {
    Words code{VShiftLeft(1u, 4u, 0u), VOr(2u, Literal, 0u), LaneTag, VMov(3u, Literal), (scratchDwords - 1u) * 4u, VMov(4u, Literal), scratchDwords * 4u, VMov(5u, Inline(0u))};
    EmitScratch(code, StoreDwordOp, 0u, 2u, 3u);
    EmitScratch(code, StoreDwordOp, 0u, 0u, 5u);
    EmitScratch(code, StoreDwordOp, 0u, 2u, 4u);
    code.push_back(WaitCnt0);
    EmitScratch(code, LoadDwordOp, 10u, 0u, 3u);
    EmitScratch(code, LoadDwordOp, 11u, 0u, 5u);
    EmitScratch(code, LoadDwordOp, 12u, 0u, 4u);
    code.push_back(WaitCnt0);
    EmitOutputStore(code, 10u, 0u);
    EmitOutputStore(code, 11u, 4u);
    EmitOutputStore(code, 12u, 8u);
    code.push_back(EndProgram);
    return code;
}

void Run(AgcDriver::VulkanDevice& device, std::uint32_t waveSize, std::uint32_t scratchDwords, bool fitsMsl) {
    const std::string name = "scratch size limit wave" + std::to_string(waveSize) + " with " + std::to_string(scratchDwords) + " dwords";
    std::vector<std::uint32_t> output(waveSize * 4u, 0xdeadbeefu);
    std::vector<std::uint32_t> userData(4, 0u);
    const auto outputDescriptor = BufferDescriptor(output.data(), static_cast<std::uint32_t>(output.size() * 4u));
    std::copy(outputDescriptor.begin(), outputDescriptor.end(), userData.begin());
    const auto code = EdgeKernel(scratchDwords);
    const std::span<const std::uint32_t> codeSpan(code);
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(codeSpan.data()), std::as_bytes(codeSpan)}}};
    ShaderRecompiler::ShaderComputeStageInfo compute{{waveSize, 1, 1}, 0, {false, false, false}, false, 1};
    compute.scratchDwords = scratchDwords;
    ShaderRecompiler::RecompileRequest request{
        {ShaderRecompiler::ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(codeSpan.data()), codeSpan, 0, {}},
        {waveSize, 0, userData, compute, std::nullopt, std::nullopt, memory}, device.Target(), {0, 0, 0, 128}};
    request.useCache = false;
    const auto result = ShaderRecompiler::Recompile(request);
    if (device.Target().mslModules) {
        Require(result.msl.empty() != fitsMsl, name + (fitsMsl ? ": the program was not written as MSL" : ": the program was written as MSL past the scratch limit"));
    }
    if (device.Target().mslModules && !fitsMsl) {
        std::string error;
        try {
            device.Dispatch(result, 1, 1, 1, {}, reinterpret_cast<std::uintptr_t>(code.data()));
            device.WaitIdle();
        } catch (const std::exception& refused) {
            error = refused.what();
        }
        Require(error.find("cannot run on Metal: scratch of ") != std::string::npos, name + ": the dispatch did not stop with the scratch limit: " + (error.empty() ? "no error" : error));
        return;
    }
    device.Dispatch(result, 1, 1, 1, {}, reinterpret_cast<std::uintptr_t>(code.data()));
    device.WaitIdle();
    for (std::uint32_t lane = 0; lane < waveSize; ++lane) {
        const std::array<std::uint32_t, 3> expected{LaneTag | lane, lane, 0u};
        const std::array<const char*, 3> what{"last dword", "first dword", "dword past the end"};
        for (std::uint32_t index = 0; index < 3u; ++index) {
            const auto actual = output[lane * 4u + index];
            Require(actual == expected[index], name + ": lane " + std::to_string(lane) + " " + what[index] + " reads " + Hex(actual) + ", expected " + Hex(expected[index]));
        }
    }
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        const bool wave64 = device->Target().subgroupSize >= 32u;
        for (const std::uint32_t waveSize : {32u, 64u}) {
            if (waveSize == 64u && !wave64) continue;
            Run(*device, waveSize, MslScratchBytes / 4u / (waveSize / 32u), true);
        }
        for (const std::uint32_t waveSize : {32u, 64u}) {
            if (waveSize == 64u && !wave64) continue;
            Run(*device, waveSize, MslScratchBytes / 4u + 1u, false);
        }
        std::puts("scratch size limit tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
