#include "BdaTests.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestHeap.hpp"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Graphics/include/GuestBufferMemory.hpp"
#include <cstring>
#include <atomic>
#include <exception>
#include <memory>
#include <thread>
#include <array>
#include <span>
#include <algorithm>
#include <utility>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;

template<typename TAction>
void reject(TAction action) {
    try { action(); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error("expected guest allocation ownership rejection");
}

void heapHeaderTests() {
    for (const auto [alignment, bytes] : std::array<std::pair<std::size_t, std::size_t>, 4>{{{32, 32}, {256, 32}, {32, 131072}, {32, 0}}}) {
        void* pointer = GuestHeap::GuestHeapAlign_nid_postfix(alignment, bytes);
        void* neighbor = GuestHeap::GuestHeapAlign_nid_postfix(alignment, bytes);
        auto& raw = reinterpret_cast<void**>(pointer)[-2];
        auto& blockBytes = reinterpret_cast<std::size_t*>(pointer)[-1];
        void* savedRaw = raw;
        const auto savedBytes = blockBytes;
        void* forgedRaw = static_cast<std::byte*>(pointer) - 2 * sizeof(void*);
        if (forgedRaw == savedRaw) forgedRaw = reinterpret_cast<void*>(reinterpret_cast<std::uintptr_t>(savedRaw) - sizeof(void*));
        raw = forgedRaw;
        reject([&] { GuestHeap::GuestHeapFree_nid_postfix(pointer); });
        reject([&] { GuestHeap::GuestHeapReallocate_nid_postfix(pointer, 64); });
        reject([&] { GuestHeap::GuestHeapRealign_nid_postfix(pointer, 64, 256); });
        reject([&] { GuestHeap::GuestHeapReallocate_nid_postfix(pointer, 0); });
        reject([&] { GuestHeap::GuestHeapRealign_nid_postfix(pointer, 0, alignment); });
        {
            const auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
            Require(lease.size() == (bytes == 0 ? 0u : 2u), "rejected heap operation changed the registered allocations");
            const auto found = std::find_if(lease.begin(), lease.end(), [&](const auto& range) { return range->address == reinterpret_cast<std::uintptr_t>(pointer); });
            Require(bytes == 0 || (found != lease.end() && (*found)->bytes == bytes), "rejected free lost the original registered range");
        }
        Require(GuestHeap::GuestHeapUsableSize_nid_postfix(pointer) == bytes && GuestHeap::GuestHeapUsableSize_nid_postfix(neighbor) == bytes, "rejected free lost a registered allocation");
        void* next = GuestHeap::GuestHeapAlign_nid_postfix(alignment, bytes);
        void* nextRaw = reinterpret_cast<void**>(next)[-2];
        const auto nextBytes = reinterpret_cast<std::size_t*>(next)[-1];
        const auto start = reinterpret_cast<std::uintptr_t>(savedRaw);
        const auto nextStart = reinterpret_cast<std::uintptr_t>(nextRaw);
        Require(nextRaw != forgedRaw && (nextStart >= start + savedBytes || start >= nextStart + nextBytes), "same-class allocation received a forged overlapping block");
        GuestHeap::GuestHeapFree_nid_postfix(next);
        raw = savedRaw;
        for (const auto corruptedBytes : {std::size_t{0}, savedBytes * 2}) {
            blockBytes = corruptedBytes;
            reject([&] { GuestHeap::GuestHeapFree_nid_postfix(pointer); });
            Require(GuestHeap::GuestHeapUsableSize_nid_postfix(pointer) == bytes, "size corruption removed the allocation");
        }
        blockBytes = savedBytes;
        raw = reinterpret_cast<void**>(neighbor)[-2];
        reject([&] { GuestHeap::GuestHeapFree_nid_postfix(pointer); });
        raw = savedRaw;
        GuestHeap::GuestHeapFree_nid_postfix(pointer);
        GuestHeap::GuestHeapFree_nid_postfix(neighbor);
        Require(GuestAllocations::GuestAllocationsAcquire_nid_postfix().empty(), "restored heap allocations remain registered");
    }
    alignas(32) std::array<std::byte, 128> mapping{};
    void* pointer = mapping.data() + 32;
    reinterpret_cast<void**>(pointer)[-2] = mapping.data();
    reinterpret_cast<std::size_t*>(pointer)[-1] = mapping.size();
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(pointer, 32, true, true, false);
    }
    reject([&] { GuestHeap::GuestHeapFree_nid_postfix(pointer); });
    GuestAllocations::Mutation().Remove(pointer);
}

void leaseSnapshotTests() {
    std::array<std::byte, 128> memory{};
    const auto address = reinterpret_cast<std::uintptr_t>(memory.data());
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(memory.data(), 64, true, true, true);
    }
    std::weak_ptr<const GuestAllocations::Range> held;
    {
        const auto first = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        const auto second = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        Require(!first.empty() && first.size() == second.size() && &first[0] == &second[0], "two leases taken without a registry change do not share one snapshot");
        const auto found = std::find_if(first.begin(), first.end(), [&](const auto& range) { return range->address == address; });
        Require(found != first.end(), "the shared snapshot misses a registered range");
        held = *found;
        Require(held.use_count() == 2, "the shared snapshot of two leases holds a range more than once");
        {
            GuestAllocations::Mutation mutation;
            mutation.Add(memory.data() + 64, 64, true, true, true);
        }
        const auto third = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        Require(&third[0] != &first[0] && std::any_of(third.begin(), third.end(), [&](const auto& range) { return range->address == address + 64; }), "a lease taken after a registry change still shares the old snapshot");
    }
    const auto* kept = &GuestAllocations::GuestAllocationsAcquire_nid_postfix()[0];
    Require(&GuestAllocations::GuestAllocationsAcquire_nid_postfix()[0] == kept, "a lease taken after the others ended, without a registry change, rebuilt the snapshot");
    Require(held.use_count() == 2, "the kept snapshot does not hold the range once");
    {
        GuestAllocations::Mutation mutation;
    }
    Require(held.use_count() == 1, "a snapshot outlived a registry change");
    std::weak_ptr<const GuestAllocations::Range> readable;
    {
        const auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        const auto found = std::find_if(lease.begin(), lease.end(), [&](const auto& range) { return range->address == address + 64; });
        Require(found != lease.end(), "the snapshot misses a readable range");
        readable = *found;
        Require(!GuestAllocations::GuestAllocationsAcquireAll_nid_postfix().empty(), "the snapshot of all ranges is empty");
    }
    Require(readable.use_count() == 3, "the kept snapshots do not hold a readable range once each");
    {
        GuestAllocations::Mutation mutation;
        mutation.Protect(memory.data() + 64, 64, false, false, false, [] {});
    }
    Require(readable.expired(), "a kept snapshot holds a range that a protection change replaced");
    {
        const auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        Require(std::none_of(lease.begin(), lease.end(), [&](const auto& range) { return range->address == address + 64; }), "a lease taken after a range turned unreadable returned the old snapshot");
        const auto all = GuestAllocations::GuestAllocationsAcquireAll_nid_postfix();
        const auto found = std::find_if(all.begin(), all.end(), [&](const auto& range) { return range->address == address + 64; });
        Require(found != all.end() && !(*found)->readable && !(*found)->writable && !(*found)->gpu, "a lease of all ranges taken after a range turned unreadable returned the old snapshot");
    }
    {
        GuestAllocations::Mutation mutation;
        mutation.Protect(memory.data() + 64, 64, false, false, true, true, [] {});
    }
    {
        const auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        Require(std::any_of(lease.begin(), lease.end(), [&](const auto& range) { return range->address == address + 64 && !range->readable && !range->writable && range->gpu && range->gpuWritable; }), "a lease taken after a range turned gpu-only missed it");
    }
    {
        GuestAllocations::Mutation mutation;
        mutation.Protect(memory.data() + 64, 64, true, true, true, [] {});
    }
    {
        const auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        Require(std::any_of(lease.begin(), lease.end(), [&](const auto& range) { return range->address == address + 64 && range->readable; }), "a lease taken after a range turned readable again returned the old snapshot");
    }
    GuestAllocations::Mutation mutation;
    mutation.Remove(memory.data());
    mutation.Remove(memory.data() + 64);
}

}

void RunGuestLeaseWaitTests() {
    std::array<std::byte, 128> memory{};
    const auto address = reinterpret_cast<std::uintptr_t>(memory.data());
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(memory.data(), 64, true, true, true);
        mutation.Add(memory.data() + 64, 64, true, true, true);
    }
    GuestAllocations::Lease::Ranges lease;
    for (const auto& range : GuestAllocations::GuestAllocationsAcquire_nid_postfix()) {
        if (range->address == address) lease.push_back(range);
    }
    std::atomic<bool> mutationEntered = false;
    std::atomic<bool> lookupFinished = false;
    std::exception_ptr failure;
    bool unmapped = false;
    std::jthread mutator([&] {
        try {
            GuestAllocations::Mutation mutation;
            mutationEntered.store(true);
            mutationEntered.notify_one();
            mutation.Unmap(memory.data(), 64, [&](const void*, std::size_t, const void*, bool) {
                Require(lookupFinished.load(), "the allocation was unmapped before its lease holder finished");
                unmapped = true;
            });
        } catch (...) { failure = std::current_exception(); }
    });
    mutationEntered.wait(false);
    GuestAllocations::Lease::Ranges other;
    for (const auto& range : GuestAllocations::GuestAllocationsAcquire_nid_postfix()) {
        if (range->address == address + 64) other.push_back(range);
    }
    const bool found = other.size() == 1 && other.front()->address == address + 64;
    lookupFinished.store(true);
    lease.clear();
    mutator.join();
    other.clear();
    {
        GuestAllocations::Mutation mutation;
        if (!unmapped) mutation.Remove(memory.data());
        mutation.Remove(memory.data() + 64);
    }
    Require(found, "a lease holder could not query another allocation during an unmap wait");
    if (failure) std::rethrow_exception(failure);
    Require(unmapped, "waiting unmap did not resume after the lease was released");
}

void RunGuestAllocationTests() {
    leaseSnapshotTests();
    void* pointer = GuestHeap::GuestHeapAllocate_nid_postfix(32);
    Require(reinterpret_cast<std::uintptr_t>(pointer) % alignof(std::max_align_t) == 0, "guest malloc is not suitably aligned");
    std::memset(pointer, 0x55, 32);
    {
        auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        Require(lease.size() == 1 && lease.front()->address == reinterpret_cast<std::uintptr_t>(pointer), "guest heap registration is missing");
        reject([&] { GuestHeap::GuestHeapFree_nid_postfix(pointer); });
        reject([&] { GuestHeap::GuestHeapReallocate_nid_postfix(pointer, 64); });
        GuestAllocations::Mutation mutation;
        bool applied = false;
        reject([&] { mutation.Protect(pointer, 32, true, false, true, [&] { applied = true; }); });
        Require(!applied, "pinned guest protection changed");
    }
    pointer = GuestHeap::GuestHeapReallocate_nid_postfix(pointer, 64);
    for (std::size_t i = 0; i < 32; ++i) Require(static_cast<unsigned char*>(pointer)[i] == 0x55, "guest realloc lost data");
    GuestHeap::GuestHeapFree_nid_postfix(pointer);
    pointer = GuestHeap::GuestHeapAlign_nid_postfix(4, 32);
    Require(reinterpret_cast<std::uintptr_t>(pointer) % 4 == 0, "small guest alignment was not respected");
    GuestHeap::GuestHeapFree_nid_postfix(pointer);
    pointer = GuestHeap::GuestHeapAlign_nid_postfix(256, 32);
    Require(reinterpret_cast<std::uintptr_t>(pointer) % 256 == 0, "guest aligned allocation lost alignment");
    std::memset(pointer, 0x66, 32);
    pointer = GuestHeap::GuestHeapReallocate_nid_postfix(pointer, 64);
    Require(static_cast<unsigned char*>(pointer)[31] == 0x66, "aligned guest realloc lost data");
    GuestHeap::GuestHeapFree_nid_postfix(pointer);
    Require(GuestAllocations::GuestAllocationsAcquire_nid_postfix().empty(), "freed guest allocations remain registered");
    heapHeaderTests();
    std::array<std::byte, 128> mapping{};
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(mapping.data(), mapping.size(), true, true, true);
        reject([&] { mutation.RequireAvailable(mapping.data() + 32, 16); });
        mutation.Protect(mapping.data() + 32, 32, true, false, true, [] {});
    }
    {
        const auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        Require(lease.size() == 3 && lease[0]->bytes == 32 && !lease[1]->writable && lease[2]->bytes == 64, "partial protection did not split the mapping");
        GuestAllocations::Mutation mutation;
        reject([&] { mutation.Unmap(mapping.data() + 32, 32, [](const void*, std::size_t, const void*, bool) {}); });
    }
    {
        GuestAllocations::Mutation mutation;
        bool applied = false;
        mutation.Unmap(mapping.data() + 32, 32, [&](const void*, std::size_t, const void* allocation, bool last) {
            Require(allocation == mapping.data() && !last, "partial unmap released the allocation");
            applied = true;
        });
        Require(applied, "partial unmap callback was not called");
        reject([&] { mutation.Protect(mapping.data(), mapping.size(), true, true, true, [] {}); });
        mutation.Unmap(mapping.data(), 32, [&](const void*, std::size_t, const void* allocation, bool last) {
            Require(allocation == mapping.data() && !last, "first fragment released remaining mapping");
        });
        mutation.Unmap(mapping.data() + 64, 64, [&](const void*, std::size_t, const void* allocation, bool last) {
            Require(allocation == mapping.data() && last, "last fragment did not release the original allocation");
        });
    }
    Require(GuestAllocations::GuestAllocationsAcquire_nid_postfix().empty(), "unmapped fragments remain registered");
}

void RunUnmappedGapTests() {
}

void RunVanishedPageReadTests() {
}

void RunPageBlockTests() {
}
