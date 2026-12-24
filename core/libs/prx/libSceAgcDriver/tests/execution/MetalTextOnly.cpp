#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <span>
#include <string>

namespace {

using AgcDriver::Graphics::Require;
using AgcDriver::VulkanDevice;

constexpr std::uint32_t Threads = 32u;
constexpr std::uint32_t Untouched = 0xdeadbeefu;
alignas(256) std::array<std::uint32_t, Threads> Output{};
alignas(256) constexpr std::array<std::uint32_t, 6> Code{
    0x34020082u, 0x7e0402ffu, 0x12345678u, 0xe0701000u, 0x80000201u, 0xbf810000u
};

void run(VulkanDevice& device) {
    const auto address = reinterpret_cast<std::uintptr_t>(Output.data());
    const std::array<std::uint32_t, 4> userData{static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu), static_cast<std::uint32_t>(sizeof(Output)), 0x31016facu};
    const std::span<const std::uint32_t> code(Code);
    const auto program = reinterpret_cast<std::uintptr_t>(code.data());
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{program, std::as_bytes(code)}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{Threads, 1u, 1u}, 0u, {false, false, false}, false, 1u};
    ShaderRecompiler::RecompileRequest request{
        {ShaderRecompiler::ShaderStage::Compute, program, code, 0u, {}},
        {32u, 0u, userData, compute, std::nullopt, std::nullopt, memory},
        device.Target(),
        {0u, 0u, 0u, 128u}
    };
    request.useCache = false;
    auto result = ShaderRecompiler::Recompile(request);
    Require(!result.msl.empty(), "the program has no Metal text: " + result.mslRefusal);
    Require(result.SpirvWords() == result.spirv.size() && result.emittedSpirvWords != 0u, "the SPIR-V word count is not kept");
    result.spirv = ShaderRecompiler::SharedSpirv{};
    Require(result.HasModule() && result.SpirvWords() == result.emittedSpirvWords, "a program with only Metal text lost its module or its word count");

    Require(device.ComputePipelineAhead(result) == VulkanDevice::PipelineAhead::Start, "a program with only Metal text cannot be built ahead");
    device.PrebuildComputePipeline(result, program);
    Require(device.ComputePipelineReady(result), "a program with only Metal text was not built ahead");
    Output.fill(Untouched);
    device.Dispatch(result, 1u, 1u, 1u, {}, program);
    device.WaitIdle();
    for (std::uint32_t thread = 0; thread < Threads; ++thread) Require(Output[thread] == Code[2], "thread " + std::to_string(thread) + " stored " + std::to_string(Output[thread]));

    auto absent = result;
    absent.msl = ShaderRecompiler::SharedSpirv{};
    Require(!absent.HasModule() && device.ComputePipelineAhead(absent) == VulkanDevice::PipelineAhead::Unavailable, "a program without a module was offered for building");
    bool refused = false;
    try {
        device.Dispatch(absent, 1u, 1u, 1u, {}, program);
    } catch (const std::exception&) {
        refused = true;
    }
    Require(refused, "a dispatch of a program without a module was accepted");
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        if (!device->Target().mslModules) {
            std::puts("skipped, the device takes no Metal text");
            return VulkanTestSkipped;
        }
        run(*device);
        std::puts("a compute program with only Metal text is built ahead and dispatched");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
