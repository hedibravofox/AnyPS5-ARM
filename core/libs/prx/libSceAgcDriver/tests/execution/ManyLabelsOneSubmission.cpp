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
constexpr std::size_t BlockBytes = 4 * CopyBytes + 0x10000;
constexpr int Rounds = 4;
constexpr std::size_t Labels = 300;

std::uint64_t AddressOf(const volatile void* data) {
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(data));
}

std::string Hex(std::uint32_t value) {
    char text[16];
    std::snprintf(text, sizeof(text), "%08x", value);
    return text;
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        std::vector<std::uint8_t> storage(BlockBytes + 0x10000u);
        auto* block = reinterpret_cast<std::uint8_t*>((reinterpret_cast<std::uintptr_t>(storage.data()) + 0xffffu) & ~std::uintptr_t{0xffffu});
        auto* primerSource = block + 2 * CopyBytes;
        auto* primerDestination = block + 3 * CopyBytes;
        std::memset(block, 0, BlockBytes);
        {
            GuestAllocations::Mutation mutation;
            mutation.Add(block, BlockBytes, true, true, true);
        }
        auto* labels = reinterpret_cast<volatile std::uint32_t*>(block);
        for (int round = 0; round < Rounds; ++round) {
            for (std::size_t at = 0; at < Labels; ++at) labels[at * 2] = 0x0badc0deu;
            std::memset(primerSource, static_cast<int>(0x40 + round), CopyBytes);
            {
                std::lock_guard lock(AgcDriver::GuestMemory::GpuMutex());
                const auto primed = device->CopyBuffer(AddressOf(primerDestination), AddressOf(primerSource), CopyBytes, 0, std::numeric_limits<std::size_t>::max(), 0, 0, 0, [](std::span<const std::byte>, std::uint64_t) {});
                if (primed.path != 1) {
                    std::printf("skipped, the copy took path %d instead of the GPU transfer\n", primed.path);
                    return VulkanTestSkipped;
                }
                for (std::size_t at = 0; at < Labels; ++at) {
                    const std::uint32_t value = 0x600d0000u + static_cast<std::uint32_t>(round) * 0x1000u + static_cast<std::uint32_t>(at);
                    const int reason = device->WriteLabelOnGpu(AddressOf(labels + at * 2), std::as_bytes(std::span(&value, 1)), static_cast<std::uint64_t>(round) * Labels + at + 1u, 0);
                    if (reason != 0) {
                        std::printf("skipped, label %zu was not recorded on the GPU (reason %d)\n", at, reason);
                        return VulkanTestSkipped;
                    }
                }
                device->SubmitRecorded(true);
            }
            device->WaitIdle();
            for (std::size_t at = 0; at < Labels; ++at) {
                const std::uint32_t value = 0x600d0000u + static_cast<std::uint32_t>(round) * 0x1000u + static_cast<std::uint32_t>(at);
                const std::uint32_t stored = labels[at * 2];
                Require(stored == value, "round " + std::to_string(round) + ": label " + std::to_string(at) + " of " + std::to_string(Labels) + " in one submission holds 0x" + Hex(stored) + ", expected 0x" + Hex(value));
            }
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
        std::puts("many labels tests passed: 300 labels in one submission, four times");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
