#include "prx/libSceAgcDriver/Execution/include/Driver.hpp"
#include "prx/libSceAgcDriver/Execution/include/Pm4.hpp"
#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <span>
#include <string>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
using ShaderRecompiler::ShaderStage;

constexpr std::uint32_t MaxThreads = 64;
constexpr std::uint32_t RecordWords = 16;
constexpr std::uint32_t LoadedWords = 8;
constexpr std::uint32_t GdsWords = static_cast<std::uint32_t>(AgcDriver::Pm4::GdsBytes / 4u);
constexpr std::uint32_t Untouched = 0x5eed0001u;
constexpr std::uint32_t Pattern = 0xa5000000u;
constexpr std::array<std::uint32_t, RecordWords> StoredFrom{0x1000, 0x2000, 0x1000, 0x2000, 0x3000, 0, 0, 0x4000, 0x1000, 0x2000, 0x3000, 0, 0x1000, 0x2000, 0x3000, 0x4000};
constexpr std::array<std::uint32_t, LoadedWords - 1> LoadedAt{1, 4, 7, 12, 13, 14, 15};
constexpr std::size_t StoreM0Literal = 10;
constexpr std::size_t StoreLanesLiteral = 13;
constexpr std::size_t StoreBeyondLiteral = 28;
constexpr std::size_t LoadM0Literal = 11;
constexpr std::size_t LoadBeyondLiteral = 13;
constexpr std::size_t LoadLanesLiteral = 18;
alignas(256) std::array<std::uint32_t, MaxThreads * LoadedWords> Output{};
alignas(256) std::array<std::uint32_t, GdsWords> Contents{};

alignas(256) auto StoreCode = std::to_array<std::uint32_t>({
    0x34020086,
    0x4a0400ff, 0x00001000,
    0x4a0600ff, 0x00002000,
    0x4a0800ff, 0x00003000,
    0x4a0a00ff, 0x00004000,
    0xbefc03ff, 0x00000000,
    0xd4d4007e, 0x020200ff, 0x00000000,
    0xd8360000, 0x00000201,
    0xd8360004, 0x00000301,
    0xd9360008, 0x00000201,
    0xd83a0704, 0x00050401,
    0xdb7a0020, 0x00000201,
    0xdb7e0030, 0x00000201,
    0xbefe04c1,
    0x7e0c02ff, 0x00000000,
    0xd8360000, 0x00000206,
    0xbf810000,
});

alignas(256) auto LoadCode = std::to_array<std::uint32_t>({
    0x34020086,
    0x7e0402ff, 0x5eed0001,
    0x7e060302,
    0x7e080302,
    0x7e0a0302,
    0x7e0c0302,
    0x7e0e0302,
    0x7e100302,
    0x7e120302,
    0xbefc03ff, 0x00000000,
    0x7e2802ff, 0x00000000,
    0xd8da0000, 0x09000014,
    0xd4d4007e, 0x020200ff, 0x00000000,
    0xd8da0004, 0x02000001,
    0xd8de0704, 0x03000001,
    0xdbfe0030, 0x05000001,
    0xbefe04c1,
    0xbf8c0000,
    0x34280085,
    0xe0781000, 0x80000214,
    0xe0781010, 0x80000614,
    0xbf810000,
});

struct Workgroup {
    std::uint32_t threads;
    std::uint32_t waveSize;
    std::uint32_t activeLanes;
    std::uint32_t base;

    std::string Name() const {
        return "wave" + std::to_string(waveSize) + " " + std::to_string(threads) + " threads, " + std::to_string(activeLanes) + " active, GDS base " + std::to_string(base);
    }
};

constexpr std::array<Workgroup, 5> Workgroups{{{32, 32, 32, 0}, {32, 32, 20, 0x400}, {64, 32, 40, 0x400}, {64, 64, 40, 0x400}, {64, 64, 64, 0}}};

std::array<std::uint32_t, 4> BufferDescriptor(const void* data, std::uint32_t count) {
    const auto address = reinterpret_cast<std::uintptr_t>(data);
    return {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu) | (4u << 16u), count, 0x11016facu};
}

void Transfer(AgcDriver::QueueState& queue, bool toGds) {
    const auto address = reinterpret_cast<std::uintptr_t>(Contents.data());
    const auto low = static_cast<std::uint32_t>(address);
    const auto high = static_cast<std::uint32_t>(address >> 32u);
    const auto bytes = static_cast<std::uint32_t>(AgcDriver::Pm4::GdsBytes);
    const std::vector<std::uint32_t> packet = toGds ? std::vector<std::uint32_t>{0xc0055000u, 0x00100000u, low, high, 0, 0, bytes} : std::vector<std::uint32_t>{0xc0055000u, 0x20000000u, 0, 0, low, high, bytes};
    AgcDriver::Pm4::Validate(packet, 0);
    AgcDriver::Pm4::Execute(packet, queue);
}

void Run(AgcDriver::VulkanDevice& device, const Workgroup& workgroup, std::span<const std::uint32_t> code) {
    const auto output = BufferDescriptor(Output.data(), static_cast<std::uint32_t>(Output.size()));
    const std::vector<std::uint32_t> userData(output.begin(), output.end());
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(code)}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{workgroup.threads, 1, 1}, 0, {false, false, false}, false, 1};
    ShaderRecompiler::RecompileRequest request{
        {ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), code, 0, {}},
        {workgroup.waveSize, 0, userData, compute, std::nullopt, std::nullopt, memory},
        device.Target(),
        {0, 0, 0, 128}
    };
    request.useCache = false;
    const auto result = ShaderRecompiler::Recompile(request);
    Require(!device.Target().mslModules || !result.msl.empty(), workgroup.Name() + ": no MSL version, " + std::string(result.mslRefusal));
    device.Dispatch(result, 1, 1, 1, {}, reinterpret_cast<std::uintptr_t>(code.data()));
    device.WaitIdle();
}

void FillContents() {
    for (std::uint32_t word = 0; word < GdsWords; ++word) Contents[word] = Pattern + word;
}

void CheckStores(AgcDriver::VulkanDevice& device, AgcDriver::QueueState& queue, const Workgroup& workgroup) {
    StoreCode[StoreM0Literal] = (workgroup.base << 16u) | 0xffffu;
    StoreCode[StoreLanesLiteral] = workgroup.activeLanes;
    StoreCode[StoreBeyondLiteral] = static_cast<std::uint32_t>(AgcDriver::Pm4::GdsBytes) - workgroup.base;
    FillContents();
    Transfer(queue, true);
    Run(device, workgroup, StoreCode);
    Contents.fill(0xdeadbeefu);
    Transfer(queue, false);
    for (std::uint32_t word = 0; word < GdsWords; ++word) {
        auto expected = Pattern + word;
        const auto first = workgroup.base / 4u;
        if (word >= first && (word - first) / RecordWords < workgroup.activeLanes) {
            const auto from = StoredFrom[(word - first) % RecordWords];
            if (from != 0) expected = from + (word - first) / RecordWords;
        }
        Require(Contents[word] == expected, workgroup.Name() + ": after the stores GDS dword " + std::to_string(word) + " is " + std::to_string(Contents[word]) + ", expected " + std::to_string(expected));
    }
}

void CheckLoads(AgcDriver::VulkanDevice& device, AgcDriver::QueueState& queue, const Workgroup& workgroup) {
    LoadCode[LoadM0Literal] = (workgroup.base << 16u) | 0xffffu;
    LoadCode[LoadLanesLiteral] = workgroup.activeLanes;
    LoadCode[LoadBeyondLiteral] = static_cast<std::uint32_t>(AgcDriver::Pm4::GdsBytes) - workgroup.base;
    FillContents();
    Transfer(queue, true);
    Output.fill(0xdeadbeefu);
    Run(device, workgroup, LoadCode);
    for (std::uint32_t lane = 0; lane < workgroup.threads; ++lane) {
        for (std::uint32_t word = 0; word < LoadedWords; ++word) {
            auto expected = Untouched;
            if (word == LoadedWords - 1) expected = 0;
            else if (lane < workgroup.activeLanes) expected = Pattern + workgroup.base / 4u + lane * RecordWords + LoadedAt[word];
            const auto actual = Output[lane * LoadedWords + word];
            Require(actual == expected, workgroup.Name() + ": lane " + std::to_string(lane) + " loaded " + std::to_string(actual) + " as result " + std::to_string(word) + ", expected " + std::to_string(expected));
        }
    }
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        if (device->Target().subgroupSize < 32) {
            std::printf("skipped, the device's subgroups are narrower than a wave32 (%u lanes)\n", device->Target().subgroupSize);
            return VulkanTestSkipped;
        }
        AgcDriver::QueueState queue;
        for (const auto& workgroup : Workgroups) {
            CheckStores(*device, queue, workgroup);
            CheckLoads(*device, queue, workgroup);
        }
        std::puts("gds load store tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
