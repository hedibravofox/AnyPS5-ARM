#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <span>
#include <string>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;

constexpr std::uint32_t Lanes = 32;
alignas(256) std::array<std::uint32_t, 4> Table{};
constexpr std::size_t TargetBytes = 65536;
std::uint32_t* Target = nullptr;
alignas(256) std::array<std::uint32_t, Lanes> Output{};

struct Operation {
    const char* name;
    std::uint32_t opcode;
    std::uint32_t (*apply)(std::uint32_t old, std::uint32_t value);
};

constexpr std::array<Operation, 3> Operations{{
    {"buffer_atomic_add", 0x32u, [](std::uint32_t old, std::uint32_t value) { return old + value; }},
    {"buffer_atomic_swap", 0x30u, [](std::uint32_t, std::uint32_t value) { return value; }},
    {"buffer_atomic_umax", 0x38u, [](std::uint32_t old, std::uint32_t value) { return std::max(old, value); }},
}};

std::array<std::uint32_t, 4> BufferDescriptor(const void* data, std::uint32_t bytes) {
    const auto address = reinterpret_cast<std::uintptr_t>(data);
    return {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu), bytes, 0x31016facu};
}

std::string Hex(std::uint32_t value) {
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08x", value);
    return text;
}

std::vector<std::uint32_t> Code(std::uint32_t opcode) {
    std::vector<std::uint32_t> code{0xe0380000u, 0x80000400u, 0xbf8c3f70u};
    for (std::uint32_t index = 0; index < 4u; ++index) code.push_back(0x7e000400u | ((8u + index) << 17u) | (256u + 4u + index));
    code.push_back(0x34020082u);
    code.push_back(0x4a040081u);
    code.push_back(0xe0005000u | (opcode << 18u));
    code.push_back(0x80020201u);
    code.push_back(0xbf8c3f70u);
    code.push_back(0xe0701000u);
    code.push_back(0x80030201u);
    code.push_back(0xbf810000u);
    return code;
}

std::uint32_t Initial(std::uint32_t lane) {
    return 0x10u + lane * 3u;
}

void Run(AgcDriver::VulkanDevice& device, const Operation& operation) {
    for (std::uint32_t lane = 0; lane < Lanes; ++lane) Target[lane] = Initial(lane);
    Output.fill(0xdeadbeefu);
    Table = BufferDescriptor(Target, Lanes * 4u);
    const auto code = Code(operation.opcode);
    std::vector<std::uint32_t> userData(16, 0u);
    const auto table = BufferDescriptor(Table.data(), sizeof(Table));
    const auto output = BufferDescriptor(Output.data(), sizeof(Output));
    std::copy(table.begin(), table.end(), userData.begin());
    std::copy(output.begin(), output.end(), userData.begin() + 12);
    const std::span<const std::uint32_t> words(code);
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(words)}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{Lanes, 1, 1}, 0u, {false, false, false}, false, 1};
    ShaderRecompiler::RecompileRequest request{
        {ShaderRecompiler::ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), words, 0, {}},
        {Lanes, 0, userData, compute, std::nullopt, std::nullopt, memory}, device.Target(), {0, 0, 0, 128}};
    request.useCache = false;
    const auto result = ShaderRecompiler::Recompile(request);
    device.Dispatch(result, 1, 1, 1, {}, reinterpret_cast<std::uintptr_t>(code.data()));
    device.WaitIdle();
    for (std::uint32_t lane = 0; lane < Lanes; ++lane) {
        const auto value = lane + 1u;
        const auto expectedTarget = operation.apply(Initial(lane), value);
        Require(Output[lane] == Initial(lane), std::string(operation.name) + " through a GPU descriptor: lane " + std::to_string(lane) + " returned " + Hex(Output[lane]) + ", expected " + Hex(Initial(lane)));
        Require(Target[lane] == expectedTarget, std::string(operation.name) + " through a GPU descriptor: lane " + std::to_string(lane) + " left " + Hex(Target[lane]) + ", expected " + Hex(expectedTarget));
    }
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        Target = static_cast<std::uint32_t*>(std::aligned_alloc(TargetBytes, TargetBytes));
        Require(Target != nullptr, "GPU descriptor buffer atomic: cannot allocate the target block");
        GuestAllocations::Mutation().Add(Target, TargetBytes, true, true, true);
        for (const auto& operation : Operations) Run(*device, operation);
        GuestAllocations::Mutation().Remove(Target);
        std::free(Target);
        std::puts("GPU descriptor buffer atomic tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
