#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/ShaderResources.hpp"
#include "VulkanTestDevice.hpp"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <limits>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;

constexpr std::size_t CopyBytes = 0x40000;
constexpr std::size_t LabelInSource = 0x1000;
constexpr std::size_t BlockBytes = 4 * CopyBytes + 0x10000;
constexpr int Rounds = 32;

std::uint64_t AddressOf(const volatile void* data) {
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(data));
}

std::string Hex(std::uint32_t value) {
    char text[16];
    std::snprintf(text, sizeof(text), "%08x", value);
    return text;
}

std::uint8_t Pattern(int round, std::size_t at) {
    return static_cast<std::uint8_t>(0x31u + (at + static_cast<std::size_t>(round) * 7u) % 67u);
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        std::vector<std::uint8_t> storage(BlockBytes + 0x10000u);
        auto* block = reinterpret_cast<std::uint8_t*>((reinterpret_cast<std::uintptr_t>(storage.data()) + 0xffffu) & ~std::uintptr_t{0xffffu});
        auto* source = block;
        auto* destination = block + CopyBytes;
        auto* primerSource = block + 2 * CopyBytes;
        auto* primerDestination = block + 3 * CopyBytes;
        auto* label = reinterpret_cast<volatile std::uint32_t*>(source + LabelInSource);
        std::memset(block, 0, BlockBytes);
        {
            GuestAllocations::Mutation mutation;
            mutation.Add(block, BlockBytes, true, true, true);
        }
        std::vector<std::uint8_t> seen(CopyBytes);
        for (int round = 0; round < Rounds; ++round) {
            const bool split = (round & 1) != 0;
            for (std::size_t at = 0; at < CopyBytes; ++at) source[at] = Pattern(round, at);
            std::memset(destination, 0xa5, CopyBytes);
            std::memset(primerSource, static_cast<int>(0x40 + round), CopyBytes);
            *label = 0x0badc0deu;
            const std::uint32_t value = 0x600d0001u + static_cast<std::uint32_t>(round);
            {
                std::lock_guard lock(AgcDriver::GuestMemory::GpuMutex());
                const auto primed = device->CopyBuffer(AddressOf(primerDestination), AddressOf(primerSource), CopyBytes, 0, std::numeric_limits<std::size_t>::max(), 0, 0, 0, [](std::span<const std::byte>, std::uint64_t) {});
                if (primed.path != 1) {
                    std::printf("skipped, the first copy took path %d instead of the GPU transfer\n", primed.path);
                    return VulkanTestSkipped;
                }
                const int reason = device->WriteLabelOnGpu(AddressOf(label), std::as_bytes(std::span(&value, 1)), static_cast<std::uint64_t>(round) + 1u, 0);
                if (reason != 0) {
                    std::printf("skipped, the label was not recorded on the GPU (reason %d)\n", reason);
                    return VulkanTestSkipped;
                }
                if (split) device->SubmitRecorded(true);
                const auto outcome = device->CopyBuffer(AddressOf(destination), AddressOf(source), CopyBytes, 0, std::numeric_limits<std::size_t>::max(), 0, 0, 0, [](std::span<const std::byte>, std::uint64_t) {});
                if (outcome.path != 1) {
                    std::printf("skipped, the copy took path %d instead of the GPU transfer\n", outcome.path);
                    return VulkanTestSkipped;
                }
                device->SubmitRecorded(true);
            }
            device->WaitIdle();
            std::memcpy(seen.data(), destination, CopyBytes);
            std::uint32_t copied = 0;
            std::memcpy(&copied, seen.data() + LabelInSource, sizeof(copied));
            Require(copied == value, "round " + std::to_string(round) + (split ? " (label and copy in two submissions)" : " (label and copy in one submission)") + ": the GPU copy read 0x" + Hex(copied) + " where the label stored just before it holds 0x" + Hex(value));
            std::size_t stale = 0;
            for (std::size_t at = 0; at < CopyBytes; ++at) stale += (at < LabelInSource || at >= LabelInSource + sizeof(value)) && seen[at] != Pattern(round, at);
            Require(stale == 0, "round " + std::to_string(round) + ": the GPU copy left " + std::to_string(stale) + " of " + std::to_string(CopyBytes) + " destination bytes not copied");
            Require(*label == value, "round " + std::to_string(round) + ": the label did not reach guest memory");
        }
        {
            std::lock_guard lock(AgcDriver::GuestMemory::GpuMutex());
            AgcDriver::Graphics::FlushCachedTextures(device->Device());
        }
        device->WaitIdle();
        {
            GuestAllocations::Mutation mutation;
            mutation.Remove(block);
        }
        std::puts("label before import copy tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
