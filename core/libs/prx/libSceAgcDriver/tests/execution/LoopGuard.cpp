#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <span>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
using ShaderRecompiler::ShaderStage;

constexpr std::uint32_t Threads = 64;
constexpr std::uint32_t Stride = 4;
constexpr std::uint32_t RoundsRegister = 4;
constexpr std::uint32_t Rounds = 1000;
alignas(256) std::array<std::uint32_t, Threads * Stride> Output{};

alignas(256) constexpr std::array<std::uint32_t, 9> Code{
    0x34020082, 0xbe890380, 0x80098109, 0xbf0a0409, 0xbf85fffd, 0x7e080209, 0xe0702000, 0x80000401, 0xbf810000,
};

void Run(AgcDriver::VulkanDevice& device, std::chrono::milliseconds watched) {
    Output.fill(0xdeadbeefu);
    const auto address = reinterpret_cast<std::uintptr_t>(Output.data());
    std::vector<std::uint32_t> userData{static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu) | (4u << 16u), static_cast<std::uint32_t>(Output.size()), 0x01016facu, 0u};
    userData[RoundsRegister] = Rounds;
    const std::span<const std::uint32_t> code(Code);
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(code)}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{Threads, 1, 1}, 0, {false, false, false}, false, 1};
    ShaderRecompiler::RecompileRequest request{
        {ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), code, 0, {}},
        {32, 0, userData, compute, std::nullopt, std::nullopt, memory},
        device.Target(),
        {0, 0, 0, 128}
    };
    request.useCache = false;
    const auto result = ShaderRecompiler::Recompile(request);
    device.Dispatch(result, 1, 1, 1, {}, reinterpret_cast<std::uintptr_t>(code.data()));
    if (watched.count() != 0) {
        device.SubmitRecorded(false);
        std::this_thread::sleep_for(watched);
    }
    device.WaitIdle();
}

bool Finishes(const char* limit, std::chrono::milliseconds watched = {}) {
    setenv("APS5_METAL_LOOP_GUARD", limit, 1);
    const auto device = OpenVulkanTestDevice();
    Require(device != nullptr, "loop guard: the device disappeared");
    std::ostringstream address;
    address << "compute program 0x" << std::hex << reinterpret_cast<std::uintptr_t>(Code.data());
    try {
        Run(*device, watched);
    } catch (const std::exception& error) {
        const std::string message = error.what();
        Require(message.find(std::string("limit of ") + limit + " rounds") != std::string::npos && message.find(address.str()) != std::string::npos, "loop guard: a limit of " + std::string(limit) + " reports: " + message);
        return false;
    }
    for (std::uint32_t thread = 0; thread < Threads; ++thread) {
        const auto actual = Output[thread * Stride];
        Require(actual == Rounds, "loop guard: with a limit of " + std::string(limit) + " thread " + std::to_string(thread) + " is " + std::to_string(actual) + ", expected " + std::to_string(Rounds));
    }
    return true;
}

}

int main() {
    try {
#ifndef __APPLE__
        std::puts("skipped, the loop guard belongs to the Metal backend");
        return VulkanTestSkipped;
#endif
        if (!OpenVulkanTestDevice()) return VulkanTestSkipped;
        Require(Finishes("0"), "loop guard: a loop is given up without a limit");
        Require(Finishes("65536"), "loop guard: the default limit gives up a loop of 1000 rounds");
        Require(Finishes("1001"), "loop guard: a limit just above the rounds gives up the loop");
        Require(!Finishes("999"), "loop guard: a limit just below the rounds is not reported");
        Require(!Finishes("999", std::chrono::milliseconds(300)), "loop guard: a stop that the progress watcher sees first is not reported");
        Require(Finishes("1001"), "loop guard: a new device keeps the stop of an earlier one");
        std::puts("loop guard tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
