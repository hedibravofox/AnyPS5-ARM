#include "prx/libc/include/GuestAllocations.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace {

using Spans = std::vector<std::pair<std::uint64_t, std::uint64_t>>;

constexpr std::size_t RegionBytes = 0x40000;
constexpr std::size_t Alignment = 0x10000;

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "guest allocation changes: %s\n", message);
    std::exit(1);
}

std::uint64_t Generation() {
    return GuestAllocations::GuestAllocationsGeneration_nid_postfix();
}

bool Since(std::uint64_t since, Spans& spans, Spans& retiring, std::uint64_t& current) {
    spans.clear();
    retiring.clear();
    return GuestAllocations::GuestAllocationsChangesSince_nid_no_patch(since, spans, retiring, current);
}

bool Since(std::uint64_t since, Spans& spans, std::uint64_t& current) {
    Spans retiring;
    return Since(since, spans, retiring, current) && retiring.empty();
}

bool Covers(Spans spans, std::uint64_t begin, std::uint64_t end) {
    std::sort(spans.begin(), spans.end());
    auto reached = begin;
    for (const auto& [first, last] : spans) {
        if (first > reached) break;
        reached = std::max(reached, last);
        if (reached >= end) return true;
    }
    return reached >= end;
}

struct Region {
    std::unique_ptr<unsigned char[]> storage{new unsigned char[RegionBytes + Alignment]};
    unsigned char* base = reinterpret_cast<unsigned char*>((reinterpret_cast<std::uintptr_t>(storage.get()) + Alignment - 1) & ~(Alignment - 1));
    std::uint64_t At(std::size_t offset) const { return reinterpret_cast<std::uintptr_t>(base) + offset; }
};

void Logged(const Region& region) {
    Spans spans;
    std::uint64_t current = 0;
    Require(!Since(0, spans, current), "a generation older than the log is answered");
    const auto start = Generation();
    Require(Since(start, spans, current) && spans.empty() && current == start, "the current generation reports changes");
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(region.base, 0x10000, true, true, false);
    }
    Require(Since(start, spans, current) && current == start + 1 && Covers(spans, region.At(0), region.At(0x10000)), "an added range is not logged");
    const auto added = current;
    {
        GuestAllocations::Mutation mutation;
        mutation.Protect(region.base + 0x4000, 0x4000, true, false, false, [] {});
    }
    Require(Since(added, spans, current) && Covers(spans, region.At(0), region.At(0x10000)), "a protection does not log the pieces it re-creates");
    Require(!Covers(spans, region.At(0x10000), region.At(0x10001)), "a protection logs memory outside its ranges");
    const auto protectedAt = current;
    {
        GuestAllocations::Mutation mutation;
        mutation.RequireUnpinned(region.base + 0x9000, 0x1000);
    }
    Require(Since(protectedAt, spans, current) && current == protectedAt + 1 && Covers(spans, region.At(0x8000), region.At(0x10000)), "a renewed backing is not logged over its whole range");
    const auto renewed = current;
    {
        GuestAllocations::Mutation mutation;
        mutation.Remove(region.base);
    }
    Require(Since(renewed, spans, current) && Covers(spans, region.At(0), region.At(0x10000)), "a removed allocation is not logged");
    const auto removed = current;
    GuestAllocations::GuestAllocationsInvalidate_nid_postfix(region.At(0x20000), 0x1000);
    Require(Since(removed, spans, current) && current == removed + 1 && Covers(spans, region.At(0x20000), region.At(0x21000)), "an invalidation is not logged");
    Require(Since(start, spans, current) && Covers(spans, region.At(0), region.At(0x10000)) && Covers(spans, region.At(0x20000), region.At(0x21000)), "older changes are not reported with newer ones");
}

bool Holds(const GuestAllocations::Lease& lease, std::uint64_t address) {
    return std::any_of(lease.begin(), lease.end(), [&](const auto& range) { return address >= range->address && address < range->address + range->bytes; });
}

void GpuOnlyLease(const Region& region) {
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(region.base, 0x10000, false, false, true, true);
    }
    GuestAllocations::Lease tried;
    Require(GuestAllocations::GuestAllocationsTryAcquire_nid_postfix(tried), "an uncontended registry refuses a lease");
    Require(Holds(tried, region.At(0)), "a lease taken without waiting leaves out GPU-only memory");
    Require(Holds(GuestAllocations::GuestAllocationsAcquire_nid_postfix(), region.At(0)), "the snapshot a lease taken without waiting published leaves out GPU-only memory");
    tried.clear();
    GuestAllocations::Mutation mutation;
    mutation.Remove(region.base);
}

void Overflow(const Region& region) {
    Spans spans;
    std::uint64_t current = 0;
    const auto old = Generation();
    for (std::size_t index = 0; index < 20000; ++index) GuestAllocations::GuestAllocationsInvalidate_nid_postfix(region.At(0x30000), 0x10);
    Require(!Since(old, spans, current), "a generation whose changes were dropped is answered");
    const auto recent = Generation();
    GuestAllocations::GuestAllocationsInvalidate_nid_postfix(region.At(0x31000), 0x10);
    Require(Since(recent, spans, current) && spans.size() == 1 && Covers(spans, region.At(0x31000), region.At(0x31010)), "a recent generation is refused after an overflow");
}

void Retiring(const Region& region) {
    Spans spans;
    std::uint64_t current = 0;
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(region.base, 0x10000, true, true, false);
    }
    const auto before = Generation();
    auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
    Require(std::any_of(lease.begin(), lease.end(), [&](const auto& range) { return range->address == region.At(0); }), "the leased registry misses the range");
    std::atomic<bool> done{false};
    std::thread remover([&] {
        GuestAllocations::Mutation mutation;
        mutation.Remove(region.base);
        done.store(true);
    });
    Spans retiring;
    bool listed = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!listed && std::chrono::steady_clock::now() < deadline) {
        Require(Since(before, spans, retiring, current), "changes are refused while a range waits for its lease");
        listed = !retiring.empty();
        if (!listed) std::this_thread::yield();
    }
    Require(listed && Covers(retiring, region.At(0), region.At(0x10000)), "a range waiting for its lease is not listed");
    Require(spans.empty() && current == before, "a range waiting for its lease is reported as changed");
    GuestAllocations::Range found{};
    while (!GuestAllocations::GuestAllocationsTryFindReadable_nid_no_patch(region.At(0x100), found)) std::this_thread::yield();
    Require(found.bytes == 0, "a range waiting for its lease is found as readable");
    GuestAllocations::GuestAllocationsInvalidate_nid_postfix(region.At(0x30000), 0x1000);
    Require(Since(before, spans, retiring, current) && current == before + 1 && Covers(spans, region.At(0x30000), region.At(0x31000)) && !retiring.empty(), "a change elsewhere is not logged while a range waits for its lease");
    Require(!done.load(), "a leased range was removed");
    lease.clear();
    remover.join();
    Require(Since(before, spans, current) && Covers(spans, region.At(0), region.At(0x10000)), "the removal after the lease is not logged");
}

void Readable(const Region& region) {
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(region.base, 0x4000, true, true, false);
        mutation.Add(region.base + 0x4000, 0x4000, true, false, false);
        mutation.Add(region.base + 0x8000, 0x4000, false, false, false);
        mutation.Add(region.base + 0xc000, 0x4000, false, false, true, true);
    }
    const auto find = [&](std::size_t offset) {
        GuestAllocations::Range range{};
        Require(GuestAllocations::GuestAllocationsTryFindReadable_nid_no_patch(region.At(offset), range), "an uncontended registry refuses a lookup");
        return range;
    };
    Require(find(0x3fff).address == region.At(0) && find(0x3fff).bytes == 0x4000 && find(0x3fff).writable, "a writable range is not found by its last byte");
    Require(find(0x4000).address == region.At(0x4000) && !find(0x4000).writable, "a read-only range is not found by its first byte");
    Require(find(0x8000).bytes == 0, "a range without read access is found as readable");
    Require(find(0xc000).address == region.At(0xc000), "GPU-only memory is not found as readable");
    Require(find(0x10000).bytes == 0, "an address past every range is found");
    std::vector<GuestAllocations::Range> visited;
    const auto visit = [](void* context, const GuestAllocations::Range& range) { static_cast<std::vector<GuestAllocations::Range>*>(context)->push_back(range); };
    Require(GuestAllocations::GuestAllocationsTryVisitReadable_nid_no_patch(visit, &visited), "an uncontended registry refuses a visit");
    const auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
    Require(visited.size() == lease.size() && std::equal(visited.begin(), visited.end(), lease.begin(), [](const auto& range, const auto& leased) { return range.address == leased->address && range.bytes == leased->bytes && range.writable == leased->writable; }), "a visit and a lease disagree on the readable ranges");
    std::thread([&] {
        const GuestAllocations::Mutation mutation;
        std::thread([&] {
            GuestAllocations::Range range{};
            Require(!GuestAllocations::GuestAllocationsTryFindReadable_nid_no_patch(region.At(0), range), "a lookup answers inside another thread's mutation");
            Require(!GuestAllocations::GuestAllocationsTryVisitReadable_nid_no_patch(visit, &visited), "a visit answers inside another thread's mutation");
        }).join();
    }).join();
}

void ReadableUnpinned(const Region& region) {
    GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix([](std::uintptr_t, std::size_t) -> bool {
        Require(false, "a lookup or a visit pins a range");
        return false;
    });
    GuestAllocations::Range range{};
    std::vector<GuestAllocations::Range> visited;
    Require(GuestAllocations::GuestAllocationsTryFindReadable_nid_no_patch(region.At(0), range) && range.bytes != 0, "a range is not found");
    Require(GuestAllocations::GuestAllocationsTryVisitReadable_nid_no_patch([](void* context, const GuestAllocations::Range& each) { static_cast<std::vector<GuestAllocations::Range>*>(context)->push_back(each); }, &visited) && !visited.empty(), "no range is visited");
    {
        GuestAllocations::Mutation mutation;
        for (std::size_t offset = 0; offset < 0x10000; offset += 0x4000) mutation.Remove(region.base + offset);
    }
    GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix(nullptr);
}

void Untracked() {
    Spans spans;
    std::uint64_t current = 0;
    const auto before = Generation();
    {
        GuestAllocations::Mutation mutation;
        mutation.RegisterMainImage();
    }
    Require(!Since(before, spans, current), "changes are answered across an image registration");
    const auto after = Generation();
    Require(Since(after, spans, current) && spans.empty(), "generations after an image registration are refused");
}

}

int main() {
    const Region region;
    Logged(region);
    GpuOnlyLease(region);
    Overflow(region);
    Retiring(region);
    Readable(region);
    ReadableUnpinned(region);
    Untracked();
    return 0;
}
