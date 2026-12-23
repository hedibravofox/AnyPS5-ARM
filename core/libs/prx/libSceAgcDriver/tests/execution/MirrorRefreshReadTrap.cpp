#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/GuestBufferMemory.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Texture.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__) || defined(__APPLE__)
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

using AgcDriver::Graphics::Require;
using ShaderRecompiler::ShaderStage;

#if defined(__linux__) || defined(__APPLE__)
constexpr std::uint32_t Threads = 64;
constexpr std::uint64_t Block = 65536;
constexpr std::uint64_t HeapBytes = 8u << 20u;
constexpr std::uint64_t ChangedBlocks = 16;

constexpr std::uint64_t ThreadStride = 16384;

alignas(256) constexpr std::array<std::uint32_t, 10> ReadCode{
    0x3404008e, 0xdc388000, 0x04000002, 0x34060082, 0xbf8c3f70, 0xe0701000, 0x80010403, 0xe0701000, 0x80020303, 0xbf810000,
};

std::atomic<unsigned> resolves{0};

void ResolveUnderTheGpuMutex(std::uintptr_t, std::uintptr_t) {
    const std::lock_guard lock(AgcDriver::GuestMemory::GpuMutex());
    resolves.fetch_add(1, std::memory_order_acq_rel);
}

class GuestHeap {
public:
    GuestHeap() {
        raw = ::mmap(nullptr, HeapBytes + Block, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        Require(raw != MAP_FAILED, "mirror refresh read trap: cannot map the guest heap");
        base = reinterpret_cast<std::uint8_t*>((reinterpret_cast<std::uintptr_t>(raw) + Block - 1) / Block * Block);
        GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(base, HeapBytes);
        GuestAllocations::Mutation().Add(base, HeapBytes, true, false, true);
    }

    ~GuestHeap() {
        GuestAllocations::Mutation().Remove(base);
        GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(base, HeapBytes);
        ::munmap(raw, HeapBytes + Block);
    }

    GuestHeap(const GuestHeap&) = delete;
    GuestHeap& operator=(const GuestHeap&) = delete;

    std::uint64_t Address() const { return reinterpret_cast<std::uintptr_t>(base); }
    void Store(std::uint64_t offset, std::uint32_t value) const { std::memcpy(base + offset, &value, sizeof(value)); }

private:
    void* raw = nullptr;
    std::uint8_t* base = nullptr;
};

class OutputBlock {
public:
    OutputBlock() {
        block = static_cast<std::uint32_t*>(std::aligned_alloc(Block, Block));
        Require(block != nullptr, "mirror refresh read trap: cannot allocate the output block");
        GuestAllocations::Mutation().Add(block, Block, true, true, true);
    }

    ~OutputBlock() {
        GuestAllocations::Mutation().Remove(block);
        std::free(block);
    }

    OutputBlock(const OutputBlock&) = delete;
    OutputBlock& operator=(const OutputBlock&) = delete;

    std::uint32_t* Data() const { return block; }

private:
    std::uint32_t* block = nullptr;
};

struct ImportBudget {
    explicit ImportBudget(std::uint64_t bytes) { AgcDriver::Graphics::SetHostImportBudget(bytes); }
    ~ImportBudget() { AgcDriver::Graphics::SetHostImportBudget(0); }
    ImportBudget(const ImportBudget&) = delete;
    ImportBudget& operator=(const ImportBudget&) = delete;
};

std::array<std::uint32_t, 4> BufferDescriptor(std::uint64_t address, std::uint32_t bytes) {
    return {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu), bytes, 0x31016facu};
}

void Read(AgcDriver::VulkanDevice& device, std::uint64_t heap, const OutputBlock& output, const OutputBlock& stores) {
    std::fill(output.Data(), output.Data() + Threads, 0xdeadbeefu);
    std::vector<std::uint32_t> userData(12, 0u);
    userData[0] = static_cast<std::uint32_t>(heap);
    userData[1] = static_cast<std::uint32_t>(heap >> 32u);
    const auto out = BufferDescriptor(reinterpret_cast<std::uintptr_t>(output.Data()), static_cast<std::uint32_t>(Threads * sizeof(std::uint32_t)));
    const auto store = BufferDescriptor(reinterpret_cast<std::uintptr_t>(stores.Data()), static_cast<std::uint32_t>(Threads * sizeof(std::uint32_t)));
    std::copy(out.begin(), out.end(), userData.begin() + 4);
    std::copy(store.begin(), store.end(), userData.begin() + 8);
    const std::array<ShaderRecompiler::MemoryRegion, 1> regions{{{reinterpret_cast<std::uintptr_t>(ReadCode.data()), std::as_bytes(std::span(ReadCode))}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{Threads, 1, 1}, 0, {false, false, false}, false, 1};
    ShaderRecompiler::RecompileRequest request{
        {ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(ReadCode.data()), ReadCode, 0, {}},
        {32, 0, userData, compute, std::nullopt, std::nullopt, regions},
        device.Target(),
        {0, 0, 0, 128}
    };
    request.useCache = false;
    const auto result = ShaderRecompiler::Recompile(request);
    device.Dispatch(result, 1, 1, 1, {}, reinterpret_cast<std::uintptr_t>(ReadCode.data()));
    device.WaitIdle();
}

std::uint32_t Value(std::uint32_t round, std::uint32_t thread) {
    return 0x5a000000u + round * 0x00100000u + thread;
}

int RefreshOverTrappedBlocks(AgcDriver::VulkanDevice& device) {
    if (!GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix()) {
        std::puts("skipped, no guest write watch: heap mirrors need one");
        return VulkanTestSkipped;
    }
    const GuestHeap heap;
    const OutputBlock output;
    const OutputBlock stores;
    const ImportBudget budget(AgcDriver::Graphics::HostImportLiveBytes() + Block);
    const auto initial = AgcDriver::Graphics::MirrorCounters();
    for (std::uint32_t thread = 0; thread < Threads; ++thread) heap.Store(thread * ThreadStride, Value(0, thread));
    Read(device, heap.Address(), output, stores);
    for (std::uint32_t thread = 0; thread < Threads; ++thread) Require(output.Data()[thread] == Value(0, thread), "mirror refresh read trap: the first read got wrong bytes at thread " + std::to_string(thread));
    Require(AgcDriver::Graphics::MirrorCounters().heapMirrors > initial.heapMirrors, "mirror refresh read trap: the heap was not heap mirrored");
    if (!GuestWriteWatch::GuestWriteWatchSetReadTrapResolver_nid_postfix(&ResolveUnderTheGpuMutex)) {
        std::puts("skipped, the host write watch cannot set read traps");
        return VulkanTestSkipped;
    }
    GuestWriteWatch::GuestWriteWatchSetReadTrapBypass_nid_postfix(&AgcDriver::Graphics::LabelTrapBypassed);
    for (std::uint32_t thread = 0; thread < Threads; ++thread) heap.Store(thread * ThreadStride, Value(1, thread));
    const auto page = static_cast<std::uint64_t>(::getpagesize());
    const auto trappedBegin = heap.Address();
    const auto trappedBytes = ChangedBlocks * Block;
    for (std::uint64_t at = trappedBegin; at < trappedBegin + trappedBytes; at += page) Require(GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(at, page), "mirror refresh read trap: a page of a changed block was not trapped");
    const auto before = AgcDriver::Graphics::MirrorCounters();
    std::atomic<bool> finished{false};
    std::exception_ptr failure;
    std::thread holder([&] {
        try {
            const std::lock_guard lock(AgcDriver::GuestMemory::GpuMutex());
            Read(device, heap.Address(), output, stores);
        } catch (...) {
            failure = std::current_exception();
        }
        finished.store(true, std::memory_order_release);
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!finished.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (!finished.load(std::memory_order_acquire)) {
        std::cerr << "mirror refresh read trap: a copy by the GPU mutex holder over " << ChangedBlocks << " changed, read-trapped heap blocks did not finish within 30 s\n";
        std::_Exit(1);
    }
    holder.join();
    for (std::uint64_t at = trappedBegin; at < trappedBegin + trappedBytes; at += page) GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(at, page);
    if (failure) std::rethrow_exception(failure);
    const auto after = AgcDriver::Graphics::MirrorCounters();
    const auto copied = after.blocksCopied - before.blocksCopied;
    Require(copied >= ChangedBlocks, "mirror refresh read trap: the refresh copied " + std::to_string(copied) + " blocks into the heap mirror, expected the " + std::to_string(ChangedBlocks) + " changed ones, so the refresh pool's helpers were not reached");
    for (std::uint32_t thread = 0; thread < Threads; ++thread) {
        Require(output.Data()[thread] == Value(1, thread), "mirror refresh read trap: thread " + std::to_string(thread) + " read " + std::to_string(output.Data()[thread]) + " after the refresh, expected " + std::to_string(Value(1, thread)));
    }
    Require(resolves.load(std::memory_order_acquire) == 0u, "mirror refresh read trap: a page the refresh helpers read for the GPU mutex holder was resolved instead of read through the bypass");
    std::cout << "mirror refresh helpers read " << copied << " changed read-trapped blocks for the GPU mutex holder through the bypass\n";
    return 0;
}
#endif

}

int main() {
    try {
#if defined(__linux__) || defined(__APPLE__)
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        const auto result = RefreshOverTrappedBlocks(*device);
        return result;
#else
        std::cout << "skipped, the read trap resolver this test drives exists on Linux and macOS\n";
        return VulkanTestSkipped;
#endif
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
