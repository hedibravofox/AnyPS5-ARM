#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"
#include <sys/mman.h>
#include <unistd.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <limits>
#include <mutex>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace AgcDriver::GuestMemory;

constexpr std::size_t Block = 65536;
const std::size_t HostPage = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}


void* AllocateWatched(std::size_t bytes, bool crossLeaf = false) {
    const std::size_t alignment = crossLeaf ? std::size_t{1} << 32 : Block;
    const auto prefix = crossLeaf ? Block : 0;
    void* raw = mmap(nullptr, bytes + alignment, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (raw == MAP_FAILED) throw std::runtime_error("cannot map the watched block");
    const auto begin = reinterpret_cast<std::uintptr_t>(raw);
    const auto aligned = ((begin + prefix + alignment - 1) & ~static_cast<std::uintptr_t>(alignment - 1)) - prefix;
    if (aligned != begin) munmap(raw, aligned - begin);
    if (aligned + bytes != begin + bytes + alignment) munmap(reinterpret_cast<void*>(aligned + bytes), begin + alignment - aligned);
    void* block = reinterpret_cast<void*>(aligned);
    GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(block, bytes);
    Require(Watched(reinterpret_cast<std::uint64_t>(block), bytes), "the test block is not watched");
    return block;
}

void CheckSharedBlock() {
    void* memory = AllocateWatched(3 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    const auto boundary = base + 2 * Block - 0xb800;
    const auto firstBegin = base;
    const auto secondEnd = base + 3 * Block;
    const auto sharedFirst = boundary - (base + Block);
    const auto sharedSecond = base + 2 * Block - boundary;
    std::memset(memory, 0x11, 3 * Block);

    const auto synced = CollectWrites(base, 3 * Block);
    Require(synced != 0, "the test block is not collected");

    Require(MarkWritten(firstBegin, static_cast<std::size_t>(boundary - firstBegin)) != 0, "a driver store into watched memory is not stamped");
    std::array<std::uint64_t, 2> generations{synced, synced};
    std::array<std::uint8_t, 2> changed{};
    Require(ChangedBlocks(base + Block, 2 * Block, generations, changed) && changed[0] == BlockWritten && changed[1] == BlockUnchanged, "the shared block does not read as written");
    Require(!StoredOver(boundary, static_cast<std::size_t>(sharedSecond), synced), "a store of the neighbour's bytes counts for the second surface's part of the shared block");
    Require(StoredOver(base + Block, static_cast<std::size_t>(sharedFirst), synced), "the first surface's own store is not seen over its part of the shared block");
    Require(!StoredOver(boundary, static_cast<std::size_t>(secondEnd - boundary), synced), "the second surface reads as stored over");

    const auto touched = MarkWritten(boundary + 0x100, 4);
    Require(StoredOver(boundary, static_cast<std::size_t>(sharedSecond), synced), "a store over the second surface's bytes is not seen");
    Require(!StoredOver(boundary, static_cast<std::size_t>(sharedSecond), touched), "a store older than the generation is seen");

    const auto whole = TrackerGeneration();
    MarkWritten(base + Block, Block);
    Require(StoredOver(boundary, static_cast<std::size_t>(sharedSecond), whole), "a store over the whole block is not seen");
    const auto afterWhole = TrackerGeneration();
    MarkWritten(base + Block, static_cast<std::size_t>(sharedFirst));
    Require(!StoredOver(boundary, static_cast<std::size_t>(sharedSecond), afterWhole), "a partial store after a whole-block store is taken for the whole block");

    const auto many = TrackerGeneration();
    for (int store = 0; store < 6; ++store) MarkWritten(base + Block + static_cast<std::uint64_t>(store) * 64, 4);
    Require(StoredOver(boundary, static_cast<std::size_t>(sharedSecond), many), "forgotten driver stores are taken as missing the range");

    const auto beforeCpu = CollectWrites(base, 3 * Block);
    static_cast<volatile std::uint8_t*>(memory)[Block + 8] = 0x22;
    CollectWritesUncached(base, 3 * Block);
    Require(!StoredOver(boundary, static_cast<std::size_t>(sharedSecond), beforeCpu), "a CPU store outside the shared range counts for it");

    std::array<std::uint8_t, 64> unwatched{};
    const auto outside = reinterpret_cast<std::uint64_t>(unwatched.data());
    if (!Watched(outside, unwatched.size())) Require(StoredOver(outside, unwatched.size(), TrackerGeneration()), "an unwatched range reads as not stored over");
}

void CheckDriverStoredOver() {
    void* memory = AllocateWatched(2 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    std::memset(memory, 0x11, 2 * Block);
    const auto synced = CollectWrites(base, 2 * Block);
    Require(synced != 0, "the driver-store fixture is not collected");
    Require(!DriverStoredOver(base + 0x100, 8, synced), "a range nothing stored over reads as stored over by the driver");
    const auto stamped = MarkWritten(base + 0x100, 8);
    Require(DriverStoredOver(base + 0x100, 8, synced), "a driver store over the range is not seen");
    Require(!DriverStoredOver(base + 0x200, 8, synced), "a driver store beside the range counts for it");
    Require(!DriverStoredOver(base + 0x100, 8, stamped), "a driver store older than the generation is seen");
    const auto beforeCpu = CollectWrites(base, 2 * Block);
    static_cast<volatile std::uint8_t*>(memory)[0x300] = 0x22;
    CollectWritesUncached(base, 2 * Block);
    Require(StoredOver(base + 0x300, 8, beforeCpu), "a collected CPU store is not seen as stored over");
    Require(!DriverStoredOver(base + 0x300, 8, beforeCpu), "a collected CPU store counts as a driver store");
    Require(DriverStoredOver(base + 0x100, 8, 0), "a zero generation reads as not stored over by the driver");
    std::array<std::uint8_t, 64> unwatched{};
    const auto outside = reinterpret_cast<std::uint64_t>(unwatched.data());
    if (!Watched(outside, unwatched.size())) Require(DriverStoredOver(outside, unwatched.size(), TrackerGeneration()), "a range outside the write watch reads as not stored over by the driver");
}

void CheckStoredOverUsesPageEvidence() {
    auto* memory = static_cast<std::uint8_t*>(AllocateWatched(2 * Block));
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    std::memset(memory, 0x11, 2 * Block);
    const auto before = CollectWritesUncached(base, 2 * Block);
    Require(before != 0, "the stored-over page fixture was not collected");

    static_cast<volatile std::uint8_t*>(memory)[0] = 0x22;
    const auto after = CollectWritesUncached(base, Block);
    Require(after > before, "the page-local CPU write was not collected");
    Require(StoredOver(base, HostPage, before), "a collected CPU write on a page was not reported as stored over");
    Require(!StoredOver(base + HostPage, HostPage, before), "a page-local CPU write made an untouched page in the same block count as stored over");
}


void CheckRepeatedNeighbourStores() {
    void* memory = AllocateWatched(3 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    const auto boundary = base + 2 * Block - 0x9000;
    const auto sharedFirst = boundary - (base + Block);
    const auto neighbourBytes = static_cast<std::size_t>(base + 3 * Block - boundary);
    std::memset(memory, 0x11, 3 * Block);

    const auto synced = CollectWrites(base, 3 * Block);
    Require(synced != 0, "the test block is not collected");
    for (int store = 0; store < 6; ++store) MarkWritten(boundary, neighbourBytes);
    Require(!StoredOver(base + Block, static_cast<std::size_t>(sharedFirst), synced), "repeated stores of the neighbour's bytes count for the first surface's part of the shared block");
    Require(StoredAllSince_nid_no_patch(boundary, neighbourBytes, synced), "repeated stores of the neighbour's bytes forget that they covered them");

    const auto pieces = TrackerGeneration();
    for (int store = 0; store < 3; ++store) MarkWritten(boundary + static_cast<std::uint64_t>(store) * 0x100, 4);
    MarkWritten(boundary, 0x400);
    Require(StoredOver(boundary + 0x200, 4, pieces) && !StoredOver(boundary + 0x400, 4, pieces), "a store over earlier pieces of the block answers for other bytes than its own");
    MarkWritten(boundary + 0x800, 4);
    MarkWritten(boundary + 0x900, 4);
    Require(!StoredOver(base + Block, static_cast<std::size_t>(sharedFirst), pieces), "a store over earlier pieces counts for the first surface's part of the shared block");

    void* fresh = AllocateWatched(2 * Block);
    const auto freshBase = reinterpret_cast<std::uint64_t>(fresh);
    std::memset(fresh, 0x11, 2 * Block);
    const auto freshSynced = CollectWrites(freshBase, 2 * Block);
    const auto neighbour = freshBase + Block - 0x9000;
    MarkWritten(neighbour, 0x100);
    const auto secondStored = MarkWritten(neighbour + 0x1000, 0x100);
    const auto thirdStored = MarkWritten(neighbour + 0x2000, 0x100);
    MarkWritten(neighbour + 0x3000, 0x100);
    const auto settled = TrackerGeneration();
    MarkWritten(neighbour, 0x100);
    MarkWritten(neighbour, 0x100);
    MarkWritten(neighbour + 0x5000, 0x100);
    Require(!StoredOver(freshBase, static_cast<std::size_t>(neighbour - freshBase), secondStored), "a full exact ring evicted a newer piece instead of its oldest");
    Require(StoredOver(freshBase, static_cast<std::size_t>(neighbour - freshBase), freshSynced), "a forgotten store is not taken as a store over the rest of the block");

    const auto partial = TrackerGeneration();
    MarkWritten(neighbour + 0x5080, 0x100);
    Require(StoredOver(neighbour + 0x5000, 0x10, settled) && StoredOver(neighbour + 0x5100, 0x10, partial), "a store that overlaps an earlier piece without containing it replaces it");
    Require(!StoredOver(freshBase, static_cast<std::size_t>(neighbour - freshBase), thirdStored), "a store that overlaps without containing evicted a newer piece instead of the oldest");
}

void CheckStoredAllSince() {
    constexpr std::size_t bytes = 4 * Block;
    auto* memory = static_cast<std::uint8_t*>(AllocateWatched(bytes));
    struct Cleanup {
        void* memory;
        ~Cleanup() {
            GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(memory, bytes);
            munmap(memory, bytes);
        }
    } cleanup{memory};
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    std::memset(memory, 0x11, bytes);
    auto before = CollectWritesUncached(base, bytes);
    Require(before != 0, "the complete-store block is not collected");
    Require(!StoredAllSince_nid_no_patch(base, 64, before), "a range with no driver store has complete coverage");

    MarkWritten(base + Block, Block);
    Require(StoredAllSince_nid_no_patch(base + Block, Block, before), "the first whole-block driver store has no complete coverage");
    Require(StoredAllSince_nid_no_patch(base + Block + 1, Block - 2, before), "a whole-block store lost its interior coverage");
    const auto whole = TrackerGeneration();
    Require(!StoredAllSince_nid_no_patch(base + Block, Block, whole), "a whole-block store at the baseline is taken as newer");

    before = TrackerGeneration();
    static_cast<volatile std::uint8_t*>(memory)[2 * Block + 7] = 0x22;
    CollectWritesUncached(base + 2 * Block, Block);
    Require(!StoredAllSince_nid_no_patch(base + 2 * Block, Block, before), "CPU-only stores prove complete driver coverage");

    before = TrackerGeneration();
    const std::array<std::byte, 4> dword{};
    Write(base + 16, dword);
    Require(StoredAllSince_nid_no_patch(base + 16, dword.size(), before), "a tracked dword store is absent from its exact range");
    Require(!StoredAllSince_nid_no_patch(base, 64, before), "one dword store proves complete surface coverage");
    Require(!StoredAllSince_nid_no_patch(base + 15, 5, before) && !StoredAllSince_nid_no_patch(base + 16, 5, before), "a dword store covers an unstored boundary byte");
    const auto dwordStored = TrackerGeneration();
    Require(!StoredAllSince_nid_no_patch(base + 16, dword.size(), dwordStored), "a dword store at the baseline is taken as newer");
    MarkWritten(base, 64);
    Require(StoredAllSince_nid_no_patch(base, 64, before), "a complete non-block-aligned range store is absent");

    before = TrackerGeneration();
    MarkPossiblyWritten(base + 2048, 16);
    Require(StoredOver(base + 2048, 16, before), "a possible driver write did not invalidate its exact range");
    Require(!StoredOver(base + 2064, 16, before), "a possible driver write invalidated an adjacent range");
    Require(!UnchangedSince(base + 2048, 16, before), "a possible driver write left its exact range unchanged");
    Require(UnchangedSince(base + 2064, 16, before), "a possible driver write changed an adjacent range");
    Require(!StoredAllSince_nid_no_patch(base + 2048, 16, before), "a possible driver write proved complete byte coverage");
    for (unsigned repeat = 0; repeat < 6; ++repeat) MarkPossiblyWritten(base + 2048, 16);
    Require(StoredOver(base + 2048, 16, before), "repeated possible writes lost their overlap evidence");
    Require(!StoredOver(base + 2064, 16, before), "repeated possible writes invalidated an adjacent range");
    Require(!StoredAllSince_nid_no_patch(base + 2048, 16, before), "repeated possible writes proved complete byte coverage");

    before = TrackerGeneration();
    constexpr unsigned PossibleIntervals = 8;
    auto beforeNewest = before;
    for (unsigned interval = 0; interval < PossibleIntervals; ++interval) {
        beforeNewest = TrackerGeneration();
        MarkPossiblyWritten(base + 4096 + static_cast<std::uint64_t>(interval) * 32, 16);
    }
    Require(StoredOver(base + 4096, 16, before), "an evicted possible-write interval was forgotten instead of marking its block");
    Require(StoredOver(base + 4096 + 16, 16, before), "an evicted possible write did not mark the rest of its block");
    Require(StoredOver(base + 4096 + (PossibleIntervals - 1) * 32, 16, beforeNewest), "the newest possible-write interval was evicted");
    const auto beforeRecord = TrackerGeneration();
    MarkPossiblyWritten(base + 4096, 16);
    Require(StoredOver(base + 4096, 16, beforeRecord), "a possible-write interval was not retained after being re-recorded");
    Require(!StoredAllSince_nid_no_patch(base + 4096, 16, before), "possible-write eviction or re-recording proved complete byte coverage");

    before = TrackerGeneration();
    MarkWritten(base + 2560, 16);
    MarkPossiblyWritten(base, Block);
    Require(StoredAllSince_nid_no_patch(base + 2560, 16, before), "a possible whole-block range erased an exact partial-store proof");
    Require(!StoredAllSince_nid_no_patch(base, Block, before), "a possible whole-block range proved complete block coverage");

    before = TrackerGeneration();
    MarkWritten(base + 512, 16);
    MarkWritten(base + 544, 16);
    Require(!StoredAllSince_nid_no_patch(base + 512, 48, before), "split driver stores prove coverage across a hole");
    MarkWritten(base + 528, 16);
    Require(StoredAllSince_nid_no_patch(base + 512, 48, before), "out-of-order split driver stores did not form complete coverage");
    Require(!StoredAllSince_nid_no_patch(base + 512, 49, before), "split coverage includes an unstored final byte");

    before = TrackerGeneration();
    MarkWritten(base + 1024 + 8, 24);
    MarkWritten(base + 1024, 16);
    Require(StoredAllSince_nid_no_patch(base + 1024, 32, before), "overlapping driver intervals did not form complete coverage");

    before = TrackerGeneration();
    MarkWritten(base + Block - 4, 8);
    Require(StoredAllSince_nid_no_patch(base + Block - 4, 8, before), "a tracked store across a block boundary lost coverage");
    Require(!StoredAllSince_nid_no_patch(base + Block - 5, 9, before) && !StoredAllSince_nid_no_patch(base + Block - 4, 9, before), "a boundary store covers an unstored adjacent byte");

    before = TrackerGeneration();
    for (unsigned piece = 0; piece < 6; ++piece) MarkWritten(base + static_cast<std::uint64_t>(piece) * 64, 4);
    Require(!StoredAllSince_nid_no_patch(base, 4, before), "dropped driver evidence proves complete coverage");
    MarkWritten(base, Block);
    Require(StoredAllSince_nid_no_patch(base, Block, before), "a new whole-block store did not replace dropped evidence");

    before = TrackerGeneration();
    MarkWritten(base, 3 * Block);
    Require(StoredAllSince_nid_no_patch(base, 3 * Block, before), "complete multi-block stores lost coverage");
    Require(StoredAllSince_nid_no_patch(base + 1, 3 * Block - 2, before) && StoredAllSince_nid_no_patch(base + 3 * Block - 1, 1, before), "complete multi-block stores lost edge bytes");
    const auto complete = TrackerGeneration();
    Require(!StoredAllSince_nid_no_patch(base, 3 * Block, complete), "stores older than the baseline prove complete coverage");

    before = TrackerGeneration();
    MarkWritten(base + 2 * Block, Block);
    const auto driverStored = TrackerGeneration();
    static_cast<volatile std::uint8_t*>(memory)[2 * Block + 7] = 0x33;
    CollectWritesUncached(base + 2 * Block, Block);
    Require(StoredAllSince_nid_no_patch(base + 2 * Block, Block, before), "a later CPU store erased the proof that the driver stored every byte");
    Require(!UnchangedSinceCollected(base + 2 * Block, Block, driverStored), "the separate CPU-write check missed a store after complete driver coverage");

    Require(!StoredAllSince_nid_no_patch(base, 0, before) && !StoredAllSince_nid_no_patch(base, 1, 0), "empty or unknown-baseline complete coverage is accepted");
    Require(!StoredAllSince_nid_no_patch(std::numeric_limits<std::uint64_t>::max(), 2, before), "overflowing complete coverage is accepted");
    Unwatch(base + 3 * Block, Block);
    Require(MarkWritten(base + 3 * Block, Block) == 0, "an unwatched whole store acquired trusted driver coverage");
    Require(!StoredAllSince_nid_no_patch(base + 3 * Block, Block, before), "unwatched stores prove complete coverage");
    Require(!StoredAllSince_nid_no_patch(base + 3 * Block - 1, 2, before), "a range entering unwatched memory has complete coverage");
    std::array<std::uint8_t, 16> outside{};
    const auto outsideAddress = reinterpret_cast<std::uint64_t>(outside.data());
    if (!Watched(outsideAddress, outside.size())) {
        MarkWritten(outsideAddress, outside.size());
        Require(!StoredAllSince_nid_no_patch(outsideAddress, outside.size(), before), "an outside untracked range has complete coverage");
    }
}

void CheckSharedBlockProofs() {
    const auto page = HostPage;
    const auto pages = Block / page;
    Require(pages >= 4, "the proof blocks need at least 4 host pages");
    const auto storedPage = pages / 8;
    const auto untouchedPage = pages / 4;
    const auto rangePage = pages / 2;
    const auto ownPage = pages / 4 * 3;
    const auto lastPage = pages - std::max<std::size_t>(1, pages / 8);
    void* memory = AllocateWatched(2 * Block);
    auto* guest = static_cast<volatile std::uint8_t*>(memory);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    const auto range = base + Block + rangePage * page;
    const std::size_t rangeBytes = pages / 4 * page;
    std::memset(memory, 0x11, 2 * Block);
    const auto synced = CollectWrites(base, 2 * Block);
    Require(synced != 0, "the proof blocks are not collected");

    Require(MarkWritten(base + Block, 64) != 0, "a driver store into watched memory is not stamped");
    guest[Block + storedPage * page + 5] = 0x22;
    CollectWritesUncached(base, 2 * Block);
    Require(UnchangedSince(range, rangeBytes, synced), "stores beside the range in its 64 KiB block count for it");
    const std::array<UnchangedQuery, 2> beside{{{range, rangeBytes, synced}, {base + Block + untouchedPage * page, page, synced}}};
    Require(UnchangedSinceAll(beside), "a batch over ranges beside the stores reads as changed");

    const auto beforeCpu = TrackerGeneration();
    guest[Block + (rangePage + pages / 16) * page + 5] = 0x33;
    CollectWritesUncached(base, 2 * Block);
    Require(!UnchangedSince(range, rangeBytes, beforeCpu), "a CPU store inside the range is not seen");
    const std::array<UnchangedQuery, 2> mixed{{{base + Block + untouchedPage * page, page, beforeCpu}, {range, rangeBytes, beforeCpu}}};
    Require(!UnchangedSinceAll(mixed), "a batch with a range written by the CPU reads as unchanged");

    const auto beforeDriver = TrackerGeneration();
    MarkWritten(range + 100, 4);
    Require(!UnchangedSince(range, rangeBytes, beforeDriver), "a driver store inside the range is not seen");

    const auto beforeWhole = TrackerGeneration();
    MarkWritten(base + Block, Block);
    Require(!UnchangedSince(range, rangeBytes, beforeWhole), "a store over the whole block is not seen");

    const auto beforeOwn = TrackerGeneration();
    const auto stored = base + Block + ownPage * page + 0x100;
    StoreOwnBytes(stored, 64, [&] {
        std::memset(reinterpret_cast<void*>(stored), 0x55, 64);
        guest[Block + ownPage * page + 0x800] = 0x66;
    });
    Require(!UnchangedSince(base + Block + ownPage * page + 0x800, 16, beforeOwn), "a guest store beside a driver store in its page during the store is not seen");
    Require(UnchangedSince(base + Block + untouchedPage * page, page, beforeOwn), "a driver store counts for another page of its block");

    const auto beforeNoRecord = TrackerGeneration();
    guest[storedPage * page + 5] = 0x44;
    CollectWritesUncached(base, 2 * Block);
    Require(UnchangedSince(base + rangePage * page, page, beforeNoRecord), "a CPU store beside the range in a block without driver stores counts for it");

    const auto beforeFirstWhole = TrackerGeneration();
    MarkWritten(base, Block);
    Require(!UnchangedSince(base + rangePage * page, page, beforeFirstWhole), "a whole-block store in a block without earlier driver stores is not seen");
    MarkWritten(base, 64);
    Require(!UnchangedSince(base + rangePage * page, page, beforeFirstWhole), "a partial store after a whole-block store hides it");

    const auto beforeSpan = TrackerGeneration();
    const std::vector<std::byte> span((untouchedPage - storedPage + pages / 4) * page, std::byte{0x77});
    Write(base + storedPage * page, span);
    Require(!UnchangedSince(base + untouchedPage * page, page, beforeSpan), "a store over several pages of a block is not seen");
    Require(UnchangedSince(base + ownPage * page, page, beforeSpan), "a store over several pages of a block counts for the rest of it");

    const auto beforeExact = TrackerGeneration();
    const std::vector<std::byte> nearlyWhole(Block - 512, std::byte{0x5a});
    Write(base + Block + 256, nearlyWhole);
    Require(StoredAllSince_nid_no_patch(base + Block + 256, nearlyWhole.size(), beforeExact), "an own store lost its exact coverage");
    Require(!StoredAllSince_nid_no_patch(base + Block, Block, beforeExact), "the dirty pages of an own store prove its whole block stored");
    Require(!StoredAllSince_nid_no_patch(base + Block, 256, beforeExact), "the dirty first page of an own store proves the bytes before the store stored");

    const auto beforeClear = TrackerGeneration();
    MarkWritten(base + Block + 0x100, 64);
    const std::array<std::byte, 64> label{};
    for (const auto at : {untouchedPage, rangePage, ownPage}) Write(base + Block + at * page + 0x200, label);
    Require(StoredAllSince_nid_no_patch(base + Block + 0x100, 64, beforeClear), "own stores elsewhere in the block forget a driver store's complete coverage");

    const auto beforeNeighbour = TrackerGeneration();
    Write(base + Block + lastPage * page + 0x100, label);
    Require(!StoredOver(base + Block + lastPage * page + 0x800, 16, beforeNeighbour), "a neighbour in the page of an own store reads as stored over");
    Require(!UnchangedSince(base + Block + lastPage * page + 0x800, 16, beforeNeighbour), "a range in the page an own store dirtied reads as unchanged");
}

void CheckRepeatedPossibleStores() {
    void* memory = AllocateWatched(3 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    const auto boundary = base + 2 * Block - 0x9000;
    std::memset(memory, 0x11, 3 * Block);

    const auto synced = CollectWrites(base, 3 * Block);
    Require(synced != 0, "the test block is not collected");

    const auto exact = TrackerGeneration();
    MarkWritten(base + Block, 0x100);
    for (std::uint64_t store = 0; store < 5; ++store) MarkPossiblyWritten(boundary + store * 0x1000, 0x100);
    Require(StoredAllSince_nid_no_patch(base + Block, 0x100, exact), "possible writes beyond the ring forgot an exact store's coverage");

    void* fresh = AllocateWatched(2 * Block);
    const auto freshBase = reinterpret_cast<std::uint64_t>(fresh);
    std::memset(fresh, 0x11, 2 * Block);
    const auto freshSynced = CollectWrites(freshBase, 2 * Block);
    const auto neighbour = freshBase + Block - 0x9000;
    MarkPossiblyWritten(neighbour, 0x100);
    const auto secondStored = MarkPossiblyWritten(neighbour + 0x1000, 0x100);
    const auto thirdStored = MarkPossiblyWritten(neighbour + 0x2000, 0x100);
    MarkPossiblyWritten(neighbour + 0x3000, 0x100);
    const auto settled = TrackerGeneration();
    MarkPossiblyWritten(neighbour, 0x100);
    MarkPossiblyWritten(neighbour, 0x100);
    MarkPossiblyWritten(neighbour + 0x5000, 0x100);
    Require(!StoredOver(freshBase, static_cast<std::size_t>(neighbour - freshBase), secondStored), "a full possible ring evicted a newer piece instead of its oldest");
    Require(StoredOver(freshBase, static_cast<std::size_t>(neighbour - freshBase), freshSynced), "an evicted possible write is not taken as a store over the rest of the block");

    const auto partial = TrackerGeneration();
    MarkPossiblyWritten(neighbour + 0x5080, 0x100);
    Require(StoredOver(neighbour + 0x5000, 0x10, settled) && StoredOver(neighbour + 0x5100, 0x10, partial), "a possible write that overlaps an earlier piece without containing it replaced it");
    Require(!StoredOver(freshBase, static_cast<std::size_t>(neighbour - freshBase), thirdStored), "a possible write that overlaps without containing evicted a newer piece instead of the oldest");
}

void CheckOwnStore() {
    void* memory = AllocateWatched(2 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    const auto second = base + Block;
    std::memset(memory, 0x11, 2 * Block);
    const auto synced = CollectWrites(base, 2 * Block);
    Require(synced != 0, "the own-store block is not collected");

    std::array<std::byte, 8192> bytes{};
    bytes.fill(std::byte{0x44});
    Write(second, bytes);
    const auto stored = TrackerGeneration();
    Require(!UnchangedSince(second, bytes.size(), synced), "the driver store is not stamped");
    CollectWritesUncached(base, 2 * Block);
    Require(UnchangedSince(second, Block, stored), "a walk after a driver store reports the store again as a newer write");
    Require(UnchangedSinceCollected(second, bytes.size(), synced), "the driver store's own page faults are stamped as a CPU write");

    static_cast<volatile std::uint8_t*>(memory)[Block + 3 * HostPage + 8] = 0x22;
    const std::array<std::byte, 64> label{};
    Write(second + 3 * HostPage + 64, label);
    Require(!UnchangedSinceCollected(second + 3 * HostPage, HostPage, stored), "a CPU write before a driver store in its page is not stamped as one");

    const auto beforeCpu = TrackerGeneration();
    static_cast<volatile std::uint8_t*>(memory)[16] = 0x33;
    CollectWritesUncached(base, 2 * Block);
    Require(!UnchangedSince(base, 64, beforeCpu), "a CPU write after the driver store is not seen");
}

void CheckGpuWriteNotListed() {
    void* memory = AllocateWatched(Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    std::memset(memory, 0x11, Block);
    std::vector<std::pair<std::uint64_t, std::uint64_t>> written;
    const auto since = CollectWrittenBlocks(base, Block, std::numeric_limits<std::uint64_t>::max(), written);
    Require(since != 0 && written.empty(), "the block of the GPU write was not collected");
    Require(MarkWritten(base + 0x100, 4) > since, "the GPU write was not stamped");
    CollectWrittenBlocks(base, Block, since, written);
    Require(written.empty(), "a block only a GPU write stamped was listed as written by the CPU");
}

void CheckOwnStoreImages() {
    const auto bytes = 16 * HostPage;
    const auto at = [](std::uint64_t page, std::uint64_t offset = 0) { return page * HostPage + offset; };
    void* memory = AllocateWatched(bytes);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    auto* guest = static_cast<volatile std::uint8_t*>(memory);
    std::memset(memory, 0x11, bytes);
    guest[at(4, 0x123)] = 0x6d;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> written;
    auto since = CollectWrittenBlocks(base, bytes, std::numeric_limits<std::uint64_t>::max(), written);
    Require(since != 0 && written.empty(), "the own-store image block was not collected");
    std::string failures;
    const auto expect = [&](const std::vector<std::pair<std::uint64_t, std::uint64_t>>& expected, const char* message) {
        since = CollectWrittenBlocks(base, bytes, since, written);
        if (written != expected) failures += std::string(failures.empty() ? "" : "; ") + message;
    };
    const auto page = [&](std::uint64_t index) { return std::vector<std::pair<std::uint64_t, std::uint64_t>>{{base + at(index), base + at(index + 1)}}; };
    const auto writePage = [&](std::uint64_t index) { return std::vector<std::pair<std::uint64_t, std::uint64_t>>{{base + at(index), base + at(index) + 4096u}}; };
    StoreOwnBytes(base + at(12, 0x100), 8, [&] { std::atomic_ref(*reinterpret_cast<std::uint64_t*>(base + at(12, 0x100))).fetch_add(1); });
    expect({}, "a driver store made while no capture compares was listed");
    SetOwnStoreCompare(true);
    const std::array<std::byte, 8> eight{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}, std::byte{5}, std::byte{6}, std::byte{7}, std::byte{8}};
    Write(base + 0x100, eight);
    expect({}, "a Write no other store met in its page was listed as a CPU write");
    StoreOwnBytes(base + at(1, 0x100), std::span<const std::byte>(eight));
    expect({}, "a store of given bytes no other store met in its page was listed as a CPU write");
    AgcDriverStoreGuestLabel_nid_postfix(reinterpret_cast<std::uint64_t*>(base + at(2, 0x100)), 7);
    expect({}, "a guest label store no other store met in its page was listed as a CPU write");
    const std::vector<std::byte> original(4096, std::byte{0x11});
    auto current = original;
    current[0x10] = std::byte{0x5a};
    WriteChanged(base + at(4), current, original);
    expect({}, "a write-back no other store met in its page was listed as a CPU write");
    guest[at(13, 0x20)] = 0x33;
    expect(page(13), "a CPU write before a keep-guest write-back was not listed");
    auto kept = original;
    kept[0x20] = std::byte{0x5b};
    kept[0x30] = std::byte{0x5c};
    WriteChangedKeepingGuest(base + at(13), kept, original);
    if (guest[at(13, 0x20)] != 0x33 || guest[at(13, 0x30)] != 0x5c) failures += std::string(failures.empty() ? "" : "; ") + "the keep-guest write-back did not keep the guest byte and store the other";
    expect({}, "a keep-guest write-back that kept a guest byte was listed as a CPU write");
    StoreOwnBytes(base + at(6) - 0x100, 0x200, [&](std::span<std::byte> image) {
        std::memset(reinterpret_cast<void*>(base + at(6) - 0x100), 0x44, 0x200);
        if (!image.empty()) std::memset(image.data(), 0x44, image.size());
        std::thread([&] { guest[at(5, 0x800)] = 0x7e; }).join();
    });
    expect(writePage(5), "a store another thread made beside a driver store during the store did not list exactly its page");
    StoreOwnBytes(base + at(8, 0x100), 4, [&](std::span<std::byte> image) {
        const std::uint32_t stored = 4;
        std::memcpy(reinterpret_cast<void*>(base + at(8, 0x100)), &stored, sizeof(stored));
        if (!image.empty()) std::memcpy(image.data(), &stored, sizeof(stored));
        std::thread([&] { *reinterpret_cast<volatile std::uint32_t*>(base + at(8, 0x100)) = 9; }).join();
    });
    expect(writePage(8), "a store another thread made over a driver store's bytes during the store was not listed");
    StoreOwnBytes(base + at(10, 0x100), 8, [&] {
        std::atomic_ref word(*reinterpret_cast<std::uint64_t*>(base + at(10, 0x100)));
        word.fetch_add(1);
        std::thread([&] { word.fetch_sub(1); }).join();
    });
    expect(writePage(10), "a store another thread made that undid a driver store which gives no bytes was not listed");
    expect({}, "a page listed after a driver store was listed again");
    SetOwnStoreCompare(false);
    Require(failures.empty(), failures);
}

void CheckUnwatch() {
    void* memory = AllocateWatched(3 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    const auto imported = base + Block;
    std::memset(memory, 0x11, 3 * Block);
    BumpCollectEpoch();
    const auto before = CollectWrites(base, 3 * Block);
    Require(before != 0 && UnchangedSince(imported, Block, before), "the import range was not initially watched");
    Unwatch(imported, Block);
    Require(!Watched(imported, Block) && !UnchangedSince(imported, Block, before), "unwatch kept trusting import stamps");
    Require(CollectWrites(base, 3 * Block) == 0 && CollectWritesUncached(imported, Block) == 0, "unwatch did not invalidate a cached collect");
    Require(Watched(base, Block) && Watched(base + 2 * Block, Block), "unwatch disabled unrelated memory");
    const auto beforeDriverWrite = TrackerGeneration();
    Require(MarkWritten(imported, Block) == 0, "an unwatched import still produces trusted stamps");
    Require(TrackerGeneration() > beforeDriverWrite, "an unwatched driver write did not invalidate byte comparisons");
    const auto beforeOwnWrite = TrackerGeneration();
    StoreOwnBytes(imported, 1, [&] { *reinterpret_cast<std::uint8_t*>(imported) = 0x42; });
    Require(TrackerGeneration() > beforeOwnWrite, "an unwatched CPU store did not invalidate byte comparisons");
    std::array<std::uint64_t, 1> generations{before};
    std::array<std::uint8_t, 1> changed{};
    Require(!ChangedBlocks(imported, Block, generations, changed), "an unwatched import still uses block stamps");
    Unwatch(imported, Block);
    const auto adjacent = CollectWrites(base, Block);
    Require(adjacent != 0, "unwatch broke the adjacent block's collect");
    static_cast<volatile std::uint8_t*>(memory)[0] = 0x33;
    CollectWritesUncached(base, Block);
    Require(!UnchangedSince(base, Block, adjacent), "unwatch hid a CPU edit in unrelated memory");
}

void CheckNewestStamp() {
    void* memory = AllocateWatched(4 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    const auto first = base + Block;
    const auto second = base + 2 * Block;
    std::memset(memory, 0x11, 4 * Block);
    BumpCollectEpoch();
    CollectWrites(base, 4 * Block);
    Unwatch(first, 2 * Block);
    const auto firstBefore = NewestStamp(first, Block);
    const auto secondBefore = NewestStamp(second, Block);
    MarkWritten(second + 16, 4);
    Require(NewestStamp(second, Block) > secondBefore, "a driver store into unwatched memory did not advance its stamp");
    Require(NewestStamp(first, Block) == firstBefore, "a driver store advanced the stamp of other unwatched memory");
    const auto generation = TrackerGeneration();
    static_cast<volatile std::uint8_t*>(memory)[0] = 0x22;
    CollectWritesUncached(base, Block);
    Require(TrackerGeneration() > generation && NewestStamp(first, Block) == firstBefore, "a CPU store into watched memory advanced the stamp of unwatched memory");
    StoreOwnBytes(first, 1, [&] { *reinterpret_cast<std::uint8_t*>(first) = 0x42; });
    Require(NewestStamp(first, Block) > firstBefore, "an own store into unwatched memory did not advance its stamp");
    const auto partial = NewestStamp(base + 3 * Block - 8, Block + 8);
    static_cast<volatile std::uint8_t*>(memory)[3 * Block] = 0x33;
    CollectWritesUncached(base + 3 * Block, Block);
    Require(NewestStamp(base + 3 * Block - 8, Block + 8) > partial, "a CPU store into the watched part of a partly watched range did not advance its stamp");
}

void CheckPartlyWatchedStore() {
    void* memory = AllocateWatched(3 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    const auto stored = base + Block;
    const auto unwatched = base + 2 * Block;
    std::memset(memory, 0x11, 3 * Block);
    BumpCollectEpoch();
    Unwatch(unwatched, Block);
    const auto before = CollectWrites(base, 2 * Block);
    Require(before != 0 && UnchangedSince(base, 2 * Block, before), "the watched blocks were not collected");
    Require(MarkWritten(unwatched - 64, 128) == 0, "a driver store into partly watched memory is trusted");
    Require(!UnchangedSince(stored, Block, before), "a driver store into partly watched memory left its watched block unchanged");
    Require(StoredOver(unwatched - 64, 64, before), "a driver store into partly watched memory is not seen over its watched bytes");
    Require(!StoredOver(stored, Block - 64, before), "a driver store into partly watched memory is seen over watched bytes it did not store");
    Require(UnchangedSince(base, Block, before), "a driver store into partly watched memory stamped a block it did not store into");
    const auto beforeOwn = TrackerGeneration();
    Require(StoreOwnBytes(unwatched - 64, 128, [&] { std::memset(reinterpret_cast<void*>(unwatched - 64), 0x22, 128); }) == 0, "an own store into partly watched memory is trusted");
    Require(!UnchangedSince(stored, Block, beforeOwn), "an own store into partly watched memory left its watched block unchanged");
    Require(UnchangedSince(base, Block, beforeOwn), "an own store into partly watched memory stamped a block it did not store into");
    void* split = AllocateWatched(Block);
    const auto splitBase = reinterpret_cast<std::uint64_t>(split);
    const auto watchedHalf = splitBase + Block / 2;
    std::memset(split, 0x11, Block);
    Unwatch(splitBase, Block / 2);
    const auto beforeSplit = CollectWrites(watchedHalf, Block / 2);
    Require(beforeSplit != 0 && UnchangedSince(watchedHalf, Block / 2, beforeSplit), "the watched half of a split block was not collected");
    Require(MarkWritten(splitBase + 64, 128) == 0 && UnchangedSince(watchedHalf, Block / 2, beforeSplit), "a driver store into the unwatched half of a split block stamped its watched half");
    Require(MarkWritten(watchedHalf - 64, 128) == 0, "a driver store across the halves of a split block is trusted");
    Require(!UnchangedSince(watchedHalf, Block / 2, beforeSplit), "a driver store across the halves of a split block left its watched half unchanged");
}

void CheckWatchOverlaps() {
    const auto page = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    void* memory = AllocateWatched(Block);
    const auto base = reinterpret_cast<std::uintptr_t>(memory);
    Require(GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(memory, page), "cannot unwatch the block's first page");
    Require(GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(reinterpret_cast<void*>(base + 3 * page), Block - 3 * page), "cannot unwatch the block's last pages");
    Require(!GuestWriteWatch::GuestWriteWatchCovers_nid_postfix(base, Block), "a block with unwatched pages is covered");
    Require(GuestWriteWatch::GuestWriteWatchOverlaps_nid_postfix(base, Block), "a block with watched pages inside does not overlap the watch");
    Require(GuestWriteWatch::GuestWriteWatchOverlaps_nid_postfix(base + page - 1, 2), "a range ending in a watched page does not overlap the watch");
    Require(GuestWriteWatch::GuestWriteWatchOverlaps_nid_postfix(base + 3 * page - 1, 2), "a range starting in a watched page does not overlap the watch");
    Require(!GuestWriteWatch::GuestWriteWatchOverlaps_nid_postfix(base, page), "an unwatched page before the watched ones overlaps the watch");
    Require(!GuestWriteWatch::GuestWriteWatchOverlaps_nid_postfix(base + 3 * page, Block - 3 * page), "unwatched pages after the watched ones overlap the watch");
    Require(!GuestWriteWatch::GuestWriteWatchOverlaps_nid_postfix(base + page, 0), "an empty range overlaps the watch");
}

void CheckWatchedMiddleStore() {
    const auto page = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    void* memory = AllocateWatched(Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    const auto middle = base + page;
    std::memset(memory, 0x11, Block);
    Unwatch(base, page);
    Unwatch(base + 3 * page, Block - 3 * page);
    const auto before = CollectWrites(middle, 2 * page);
    Require(before != 0 && UnchangedSince(middle, 2 * page, before), "the watched middle of a block was not collected");
    Require(MarkWritten(base + 3 * page + 64, 128) == 0 && UnchangedSince(middle, 2 * page, before), "a driver store into an unwatched end of a block stamped its watched middle");
    Require(MarkWritten(base + page / 2, 3 * page) == 0, "a driver store around the watched middle of a block is trusted");
    Require(!UnchangedSince(middle, 2 * page, before), "a driver store around the watched middle of a block left it unchanged");
    Require(StoredOver(middle, 2 * page, before), "a driver store around the watched middle of a block is not seen over it");
    const auto beforeOwn = TrackerGeneration();
    Require(StoreOwnBytes(base + page / 2, 3 * page, [&] { std::memset(reinterpret_cast<void*>(base + page / 2), 0x22, 3 * page); }) == 0, "an own store around the watched middle of a block is trusted");
    Require(!UnchangedSince(middle, 2 * page, beforeOwn), "an own store around the watched middle of a block left it unchanged");
}

void CheckCoarseRuns() {
    constexpr std::size_t bytes = 192 * Block;
    void* memory = AllocateWatched(bytes);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    std::memset(memory, 0x11, bytes);
    BumpCollectEpoch();
    const auto collected = CollectWrites(base, bytes);
    Require(collected != 0 && UnchangedSince(base, bytes, collected), "a range nothing wrote after its collect reports a change");
    const auto stored = MarkWritten(base + bytes / 2, 4);
    Require(stored > collected && !UnchangedSince(base, bytes, collected), "a driver store inside whole 4 MiB runs of the range is not seen");
    Require(UnchangedSince(base, bytes / 2, collected), "a driver store after a range made it changed");
    Require(UnchangedSince(base, bytes, stored), "a range checked at its newest stamp reports a change");
    static_cast<volatile std::uint8_t*>(memory)[bytes - 1] = 0x22;
    CollectWritesUncached(base + bytes - Block, Block);
    Require(!UnchangedSince(base, bytes, stored), "a CPU store into the last block of the range is not seen");
}


void CheckVersionRanges() {
    constexpr std::size_t count = 80;
    constexpr auto bytes = count * Block;
    auto* memory = static_cast<std::uint8_t*>(AllocateWatched(bytes, true));
    struct Cleanup {
        void* memory;
        ~Cleanup() {
            GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(memory, bytes);
            munmap(memory, bytes);
        }
    } cleanup{memory};
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    Require(UnchangedSince(base, bytes, TrackerGeneration()), "a new range has newer version stamps");
    std::memset(memory, 17, bytes);
    const auto initial = CollectWritesUncached(base, bytes);
    Require(initial != 0, "version ranges could not be collected");
    struct Write { std::size_t block; std::uint64_t generation; std::size_t begin; std::size_t end; };
    std::vector<Write> history;
    std::vector<std::uint64_t> checkpoints{initial};
    std::uint32_t random = 0x61387a29;
    const auto next = [&] { random = random * 1664525u + 1013904223u; return random; };
    const auto blocksUnchanged = [&](const UnchangedQuery& query) {
        for (const auto& write : history) {
            const auto begin = base + write.block * Block;
            if (write.generation > query.generation && begin < query.address + query.bytes && query.address < begin + Block) return false;
        }
        return true;
    };
    const auto bytesUnchanged = [&](const UnchangedQuery& query) {
        for (const auto& write : history) {
            const auto begin = base + write.block * Block + write.begin;
            const auto end = base + write.block * Block + write.end;
            if (write.generation > query.generation && begin < query.address + query.bytes && query.address < end) return false;
        }
        return true;
    };
    for (unsigned step = 0; step < 512; ++step) {
        const auto block = step < 3 ? step : next() % count;
        std::uint64_t generation;
        Write write{block, 0, 13, 17};
        if (step % 3 == 0) {
            memory[block * Block + 9] ^= 1;
            generation = CollectWritesUncached(base + block * Block, Block);
            write.begin = 0;
            write.end = HostPage;
        } else if (step % 7 == 1) {
            generation = MarkWritten(base + block * Block, Block);
            write.begin = 0;
            write.end = Block;
        } else generation = MarkWritten(base + block * Block + 13, 4);
        Require(generation > checkpoints.back(), "version range write did not advance the tracker");
        write.generation = generation;
        history.push_back(write);
        checkpoints.push_back(generation);
        for (unsigned check = 0; check < 16; ++check) {
            std::array<UnchangedQuery, 3> queries;
            bool all = true;
            for (auto& query : queries) {
                const auto offset = next() % bytes;
                query = {base + offset, 1 + next() % (bytes - offset), checkpoints[next() % checkpoints.size()]};
                const auto same = UnchangedSince(query.address, query.bytes, query.generation);
                Require(!same || bytesUnchanged(query), "version range reads as unchanged over a newer write in it");
                Require(same || !blocksUnchanged(query), "version range reads as changed while its blocks are unchanged");
                all = all && same;
            }
            Require(UnchangedSinceAll(queries) == all, "batched version ranges disagree with the single ranges");
        }
    }
    Require(!UnchangedSince(base, bytes, 0), "an unknown generation was accepted");
    Require(UnchangedSince(base, bytes, checkpoints.back()), "the latest checkpoint was rejected");
}

void CheckCollectBoundaries() {
    constexpr std::size_t bytes = 3 * Block;
    auto* memory = static_cast<std::uint8_t*>(AllocateWatched(bytes));
    struct Cleanup {
        void* memory;
        ~Cleanup() {
            Unwatch(reinterpret_cast<std::uint64_t>(memory), bytes);
            munmap(memory, bytes);
        }
    } cleanup{memory};
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    std::memset(memory, 17, bytes);
    bool unboundedObserved = false;
    std::thread observer([&] {
        const auto before = CollectWrites(base + 7, 1);
        memory[7] = 19;
        const auto after = CollectWrites(base + 7, 1);
        unboundedObserved = before != 0 && after > before && !UnchangedSince(base + 7, 1, before);
    });
    observer.join();
    Require(unboundedObserved, "a thread without collect epochs reused a stale observation");
    for (const auto offset : {std::size_t{7}, HostPage + 3, Block - 8, Block + 3}) {
        BumpCollectEpoch();
        const auto before = CollectWrites(base + offset, 16);
        Require(before != 0, "an epoch lost watched coverage");
        memory[offset] ^= 1;
        BumpCollectEpoch();
        Require(CollectWrites(base + offset, 16) > before && !UnchangedSince(base + offset, 16, before), "a new epoch missed a CPU write");
        const auto observed = TrackerGeneration();
        memory[offset + 1] ^= 1;
        Require(CollectWritesUncached(base + offset, 16) > observed && !UnchangedSince(base + offset, 16, observed), "an uncached observation reused an epoch result");
        const auto stored = MarkWritten(base + offset + 2, 1);
        Require(CollectWrites(base + offset, 16) >= stored && !UnchangedSince(base + offset, 16, observed), "a memoized observation hid a driver write");
    }
    BumpCollectEpoch();
    Require(CollectWrites(base, 1) != 0, "initial partial-block observation failed");
    Unwatch(base + HostPage, HostPage);
    Require(CollectWrites(base + HostPage, 1) == 0, "an unwatched neighbor retained an epoch observation");
    BumpCollectEpoch();
    const auto before = CollectWrites(base, 16);
    Require(before != 0, "an unwatched neighbor prevented collecting a watched prefix");
    memory[0] ^= 1;
    BumpCollectEpoch();
    Require(CollectWrites(base, 16) > before && !UnchangedSince(base, 16, before), "partial-block collection missed a CPU write");
    GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(memory + HostPage, HostPage);
    Require(CollectWrites(base + HostPage, 1) != 0, "a re-registered neighbor stayed unwatched");
}
}


void CheckImportWindow() {
    void* memory = AllocateWatched(3 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    auto* bytes = static_cast<volatile std::uint8_t*>(memory);
    std::memset(memory, 0x11, 3 * Block);
    const auto synced = CollectWritesUncached(base, 3 * Block);
    Require(synced != 0, "the import window block is not collected");
    Require(ImportWatched(base, 3 * Block, [&] {
        bytes[0x100] = 0x11;
        bytes[Block + 0x2000] = 0x22;
        return true;
    }, true, false), "the import window import failed");
    Require(Watched(base, 3 * Block), "an import window left its range unwatched");
    const std::array<std::uint64_t, 3> generations{synced, synced, synced};
    std::array<std::uint8_t, 3> changed{};
    std::array<std::uint8_t, 3> cpu{};
    Require(ChangedBlocks(base, 3 * Block, generations, changed, cpu), "the import window block is not tracked");
    Require(changed[0] == BlockUnchanged && UnchangedSince(base, Block, synced), "a page an import window resolved without changing its bytes reads as written");
    Require(changed[1] == BlockWritten && WrittenSince(base + Block, Block, synced) && cpu[1] == 1, "a store of new bytes within an import window was missed");
    Require(changed[2] == BlockUnchanged && cpu[2] == 0, "a block the import window did not touch reads as written");
    Require(cpu[0] == 1, "a page an import window resolved no longer counts as possibly touched by the CPU");
    bytes[2 * HostPage + 0x10] = 0x44;
    static_cast<void>(CollectWritesUncached(base, 3 * Block));
    Require(!StoredOver(base, HostPage, synced), "a neighbouring store made an unchanged import-window page read as stored");
    Require(StoredOver(base + 2 * HostPage, HostPage, synced), "a store beside an unchanged import-window page was missed");
    Require(!UnchangedSinceLastCollect(base, HostPage, synced), "an unchanged import-window page lost its possible CPU touch");
    bytes[0x200] = 0x11;
    static_cast<void>(CollectWritesUncached(base, 3 * Block));
    Require(StoredOver(base, HostPage, synced), "a same-value CPU store after an import-window touch was missed");
    const auto after = CollectWritesUncached(base, 3 * Block);
    bytes[0x100] = 0x33;
    static_cast<void>(CollectWritesUncached(base, 3 * Block));
    Require(!UnchangedSince(base, Block, after), "a store after the import window was missed");
}

void CheckImportWindowTouchIsNotAStore() {
    void* memory = AllocateWatched(2 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    auto* bytes = static_cast<volatile std::uint8_t*>(memory);
    std::memset(memory, 0x11, 2 * Block);
    const auto synced = CollectWritesUncached(base, 2 * Block);
    Require(synced != 0, "the import window touch block is not collected");
    Require(ImportWatched(base, 2 * Block, [&] {
        bytes[0x100] = 0x11;
        bytes[Block + 0x100] = 0x22;
        return true;
    }, true, false), "the import window touch import failed");
    static_cast<void>(CollectWritesUncached(base, 2 * Block));
    Require(!UnchangedSinceLastCollect(base, HostPage, synced), "a page an import window resolved no longer counts as possibly touched by the CPU");
    Require(StoreUnchangedSinceLastCollect(base, HostPage, synced) && StoreUnchangedSinceLastCollect(base + 0x100, 1, synced), "a page an import window resolved without changing its bytes reads as stored");
    Require(StoreUnchangedSinceLastCollect(base + HostPage, Block - HostPage, synced), "pages the import window did not touch read as stored");
    Require(!StoreUnchangedSinceLastCollect(base + Block, HostPage, synced), "a store of new bytes within an import window reads as unstored");
    bytes[2 * HostPage + 0x10] = 0x44;
    static_cast<void>(CollectWritesUncached(base, 2 * Block));
    Require(StoreUnchangedSinceLastCollect(base, HostPage, synced) && StoreUnchangedSinceLastCollect(base + 0x100, 1, synced), "a store to another page of its block made an import window touch read as stored");
    Require(!StoreUnchangedSinceLastCollect(base + 2 * HostPage, HostPage, synced) && !StoreUnchangedSinceLastCollect(base + 2 * HostPage + 0x10, 1, synced), "a store beside an import window touch reads as unstored");
    bytes[0x200] = 0x11;
    static_cast<void>(CollectWritesUncached(base, 2 * Block));
    Require(!StoreUnchangedSinceLastCollect(base, HostPage, synced) && !StoreUnchangedSinceLastCollect(base + 0x100, 1, synced), "a same-value store after an import window touch reads as unstored");
    Require(StoreUnchangedSinceLastCollect(base + HostPage, HostPage, synced) && StoreUnchangedSinceLastCollect(base + 3 * HostPage, Block - 3 * HostPage, synced), "a store after the import window marked other pages as stored");
}

void CheckImportUnderUntrappedAccess() {
    void* memory = AllocateWatched(2 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    auto* bytes = static_cast<volatile std::uint8_t*>(memory);
    Require(CollectWritesUncached(base, 2 * Block) != 0, "the untrapped import range is not collected");
    std::memset(memory, 0x11, 2 * Block);
    Require(GuestWriteWatch::GuestWriteWatchBeginUntrappedAccess_nid_postfix(memory, 2 * Block), "the untrapped access was refused");
    const bool imported = ImportWatched(base, 2 * Block, [] { return true; });
    GuestWriteWatch::GuestWriteWatchEndUntrappedAccess_nid_postfix(memory, 2 * Block);
    Require(imported && Watched(base, 2 * Block), "the import under an untrapped access left the watch");
    const auto stored = WriteGeneration();
    static_cast<void>(CollectWritesUncached(base, 2 * Block));
    Require(!CpuWroteSince(base, 2 * Block, stored) && !StoredOver(base, 2 * Block, stored), "CPU stores made before an import read as newer than the GPU result that follows it");
    bytes[0x100] = 0x11;
    bytes[Block + 0x100] = 0x22;
    static_cast<void>(CollectWritesUncached(base, 2 * Block));
    Require(CpuWroteSince(base, Block, stored) && StoredOver(base, 4096, stored), "a same-value CPU store after an import was missed");
    Require(CpuWroteSince(base + Block, Block, stored) && StoredOver(base + Block, 4096, stored), "a CPU store after an import was missed");
}

void CheckCpuStoresAcrossUntrappedImports() {
    constexpr std::size_t Pages = 8;
    constexpr std::size_t Stride = Block / 4;
    void* memory = AllocateWatched(2 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    auto* bytes = static_cast<volatile std::uint8_t*>(memory);
    const auto import = [&](const std::function<bool()>& inside) {
        while (!GuestWriteWatch::GuestWriteWatchBeginUntrappedAccess_nid_postfix(memory, 2 * Block)) std::this_thread::yield();
        const bool imported = ImportWatched(base, 2 * Block, inside);
        GuestWriteWatch::GuestWriteWatchEndUntrappedAccess_nid_postfix(memory, 2 * Block);
        Require(imported && Watched(base, 2 * Block), "an import under an untrapped access left the watch");
    };
    auto seen = CollectWritesUncached(base, 2 * Block);
    Require(seen != 0, "the untrapped import range is not collected");
    import([&] {
        std::thread([&] { bytes[Block + 0x100] = 0x22; }).join();
        return true;
    });
    static_cast<void>(CollectWritesUncached(base, 2 * Block));
    Require(!StoredOver(base, Block, seen), "a block no store touched reads as stored after an import");
    Require(CpuWroteSince(base + Block, Block, seen) && StoredOver(base + Block, 4096, seen), "a CPU store during an import was missed");
    const auto slot = [&](std::size_t page) { return std::atomic_ref<std::uint32_t>(*reinterpret_cast<std::uint32_t*>(base + page * Stride)); };
    std::array<std::uint32_t, Pages> mirror{};
    const auto follow = [&] {
        const auto collected = CollectWritesUncached(base, 2 * Block);
        for (std::size_t page = 0; page < Pages; ++page)
            if (StoredOver(base + page * Stride, 4096, seen)) mirror[page] = slot(page).load();
        seen = collected;
    };
    follow();
    for (std::size_t page = 0; page < Pages; ++page) mirror[page] = slot(page).load();
    std::atomic<bool> stop{false};
    std::thread writer([&] {
        for (std::uint32_t value = 1; !stop.load(); ++value) slot(value % Pages).store(value);
    });
    for (int round = 0; round < 400; ++round) {
        import([] { return true; });
        if (round % 3 != 0) follow();
    }
    stop.store(true);
    writer.join();
    follow();
    for (std::size_t page = 0; page < Pages; ++page) Require(mirror[page] == slot(page).load(), "a CPU store made while imports ran was never reported");
}

void CheckImportTouchesAreNotStores() {
    for (const bool stays : {false, true}) for (const bool stored : {false, true}) {
        void* memory = AllocateWatched(4 * Block);
        const auto base = reinterpret_cast<std::uint64_t>(memory);
        auto* bytes = static_cast<volatile std::uint8_t*>(memory);
        std::memset(memory, 0x11, 4 * Block);
        const auto since = CollectWritesUncached(base, 4 * Block);
        Require(since != 0, "the imported range is not collected");
        if (stored) bytes[0x100] = 0x22;
        const auto import = [&] {
            if (stored) std::thread([&] { bytes[2 * Block + 0x100] = 0x33; }).join();
            return true;
        };
        Require(ImportWatched(base, 4 * Block, import, stays), "the import failed");
        Require(Watched(base, 4 * Block) == stays, stays ? "the import left the watch" : "the import stayed in the watch");
        std::vector<std::pair<std::uint64_t, std::uint64_t>> written;
        static_cast<void>(CollectWrittenBlocks(base, 4 * Block, since, written, false, true));
        const auto holds = [&](std::uint64_t address) { return std::any_of(written.begin(), written.end(), [&](const auto& range) { return range.first <= address && address < range.second; }); };
        Require(holds(base + 0x100) == stored, stored ? "a CPU store before an import was missed" : "an import reads as a CPU store");
        Require(holds(base + 2 * Block + 0x100) == stored, stored ? "a CPU store during an import was missed" : "an import reads as a CPU store");
        Require(!holds(base + Block + 0x100) && !holds(base + 3 * Block + 0x100), "an import marked a block no CPU store touched");
    }
}

#if defined(__APPLE__) || defined(__linux__)
void ResolveUnderGpuMutex(std::uintptr_t begin, std::uintptr_t end) {
    const std::lock_guard held(GpuMutex());
    std::memset(reinterpret_cast<void*>(begin), 0x33, end - begin);
    GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(begin, end - begin);
}

std::size_t TrappedBytes(std::uint64_t address, std::size_t bytes) {
    std::size_t trapped = 0;
    GuestWriteWatch::GuestWriteWatchReadTraps_nid_postfix(static_cast<std::uintptr_t>(address), bytes, +[](void* context, std::uintptr_t begin, std::uintptr_t end) { *static_cast<std::size_t*>(context) += end - begin; }, &trapped);
    return trapped;
}

void CheckImportOverReadTraps() {
    ::alarm(20);
    constexpr std::size_t bytes = 256 * Block;
    void* memory = AllocateWatched(bytes);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    std::memset(memory, 0x11, bytes);
    const auto synced = CollectWritesUncached(base, bytes);
    Require(synced != 0, "the read-trapped import range is not collected");
    Require(GuestWriteWatch::GuestWriteWatchSetReadTrapResolver_nid_postfix(&ResolveUnderGpuMutex), "cannot set the read trap resolver");
    {
        const std::lock_guard held(GpuMutex());
        Require(ImportWatched(base, bytes, [&] {
            std::memset(memory, 0x22, bytes);
            return GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(base, bytes);
        }, true, false), "the import under the GPU mutex failed");
        Require(TrappedBytes(base, bytes) == bytes, "the import took read traps off its range");
    }
    Require(Watched(base, bytes), "the import under the GPU mutex left its range unwatched");
    Require(WrittenSince(base, bytes, synced), "the stores within the import were missed");
    std::uint8_t seen = 0;
    std::thread reader([&] { seen = *static_cast<const volatile std::uint8_t*>(memory); });
    reader.join();
    Require(seen == 0x33, "a read after the import did not see the bytes its trap stores");
}

#if defined(__linux__)
void CheckImportKeepsReadTraps() {
    ::alarm(20);
    constexpr std::size_t bytes = 4 * Block;
    void* memory = AllocateWatched(bytes);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    std::memset(memory, 0x11, bytes);
    Require(CollectWritesUncached(base, bytes) != 0, "the read-trapped import range is not collected");
    Require(GuestWriteWatch::GuestWriteWatchSetReadTrapResolver_nid_postfix(&ResolveUnderGpuMutex), "cannot set the read trap resolver");
    Require(GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(base, bytes), "cannot set a read trap on the import range");
    std::size_t trappedInside = 0;
    Require(ImportWatched(base, bytes, [&] {
        trappedInside = TrappedBytes(base, bytes);
        return true;
    }, false), "the import over a read-trapped range failed");
    Require(trappedInside == bytes, "an import took the read traps off its range");
    GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(base, bytes);
    Require(static_cast<const volatile std::uint8_t*>(memory)[0] == 0x11, "an import ran the read trap resolver on the importing thread, which holds the write tracker lock the resolver's store takes");
}
#endif
#endif

void CheckImportWindowOtherThread() {
    void* memory = AllocateWatched(2 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    auto* bytes = static_cast<volatile std::uint8_t*>(memory);
    std::memset(memory, 0x11, 2 * Block);
    const auto synced = CollectWritesUncached(base, 2 * Block);
    Require(synced != 0, "the other-thread import window block is not collected");
    Require(ImportWatched(base, 2 * Block, [&] {
        std::thread store([&] {
            bytes[0x100] = 0x11;
            bytes[Block + 0x100] = 0x77;
        });
        store.join();
        return true;
    }, true, false), "the other-thread import window import failed");
    const std::array<std::uint64_t, 2> generations{synced, synced};
    std::array<std::uint8_t, 2> changed{};
    std::array<std::uint8_t, 2> cpu{};
    Require(ChangedBlocks(base, 2 * Block, generations, changed, cpu), "the other-thread import window block is not tracked");
    Require(changed[0] == BlockUnchanged && cpu[0] == 1, "a same-value store from another thread within an import window lost its possible CPU touch");
    Require(changed[1] == BlockWritten && WrittenSince(base + Block, Block, synced) && cpu[1] == 1, "a store of new bytes from another thread within an import window was missed");
    std::vector<std::pair<std::uint64_t, std::uint64_t>> written;
    CollectWrittenBlocks(base, Block, synced, written);
    Require(written.size() == 1 && written.front() == std::pair<std::uint64_t, std::uint64_t>{base, base + HostPage}, "a page only an import window stamped as a possible CPU touch was not listed");
}

void CheckImportWindowZeroPages() {
    void* memory = AllocateWatched(5 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    auto* bytes = static_cast<volatile std::uint8_t*>(memory);
    auto* plain = static_cast<std::uint8_t*>(memory);
    std::memset(plain, 0x11, Block);
    std::memset(plain + Block, 0, 2 * Block);
    std::memset(plain + 3 * Block, 0x44, Block);
    std::memset(plain + 4 * Block, 0x66, Block);
    const auto synced = CollectWritesUncached(base, 5 * Block);
    Require(synced != 0, "the zero page import window block is not collected");
    Require(ImportWatched(base, 5 * Block, [&] {
        bytes[0x100] = 0x11;
        bytes[Block + 0x100] = 0;
        bytes[2 * Block + 0x2000] = 0x22;
        bytes[3 * Block + 0x3000] = 0x44;
        bytes[4 * Block + 0x100] = 0x55;
        return true;
    }), "the zero page import window import failed");
    const std::array<std::uint64_t, 5> generations{synced, synced, synced, synced, synced};
    std::array<std::uint8_t, 5> changed{};
    std::array<std::uint8_t, 5> cpu{};
    Require(ChangedBlocks(base, 5 * Block, generations, changed, cpu), "the zero page import window block is not tracked");
    Require(changed[0] == BlockUnchanged && cpu[0] == 1, "a page before the zero pages of an import window reads as written");
    Require(changed[1] == BlockUnchanged && UnchangedSince(base + Block, Block, synced), "a zero page an import window resolved without changing its bytes reads as written");
    Require(changed[2] == BlockWritten && WrittenSince(base + 2 * Block, Block, synced), "a store of new bytes to a zero page within an import window was missed");
    Require(changed[3] == BlockUnchanged && UnchangedSince(base + 3 * Block, Block, synced), "a page after the zero pages of an import window was compared with other bytes");
    Require(changed[4] == BlockWritten && WrittenSince(base + 4 * Block, Block, synced), "a store of new bytes after the zero pages of an import window was missed");
}

void CheckImportWindowOverUnwatchedBlock() {
    void* memory = AllocateWatched(4 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    auto* bytes = static_cast<volatile std::uint8_t*>(memory);
    std::memset(memory, 0x11, 4 * Block);
    Unwatch(base + Block, Block);
    const auto synced = CollectWritesUncached(base + 2 * Block, 2 * Block);
    const auto syncedFirst = CollectWritesUncached(base, Block);
    Require(synced != 0 && syncedFirst != 0, "the watched blocks around the unwatched one are not collected");
    bytes[0x500] = 0x44;
    Require(ImportWatched(base, 4 * Block, [&] {
        bytes[0x100] = 0x11;
        bytes[2 * Block + 0x100] = 0x11;
        bytes[3 * Block + 0x2000] = 0x22;
        return true;
    }), "the import over an unwatched block failed");
    Require(!Watched(base + Block, Block), "an import window made an unwatched block watched");
    Require(Watched(base, Block) && Watched(base + 2 * Block, 2 * Block), "an import window over an unwatched block took the watched blocks out of the write watch");
    const std::array<std::uint64_t, 2> generations{synced, synced};
    std::array<std::uint8_t, 2> changed{};
    std::array<std::uint8_t, 2> cpu{};
    Require(ChangedBlocks(base + 2 * Block, 2 * Block, generations, changed, cpu), "the watched blocks after an unwatched block are not tracked");
    Require(changed[0] == BlockUnchanged && UnchangedSince(base + 2 * Block, Block, synced), "a page an import window over an unwatched block resolved without changing its bytes reads as written");
    Require(changed[1] == BlockWritten && WrittenSince(base + 3 * Block, Block, synced), "a store of new bytes within an import window over an unwatched block was missed");
    Require(WrittenSince(base, Block, syncedFirst), "a store before an import window over an unwatched block was missed");
    const auto after = CollectWritesUncached(base, Block);
    bytes[0x100] = 0x33;
    static_cast<void>(CollectWritesUncached(base, Block));
    Require(after != 0 && !UnchangedSince(base, Block, after), "a store after an import window over an unwatched block was missed");
}

void CheckImportWindowAcrossThreads() {
    constexpr std::size_t blocks = 264;
    constexpr std::size_t gap = 130;
    constexpr std::size_t pageBytes = 4096;
    void* memory = AllocateWatched(blocks * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    auto* bytes = static_cast<volatile std::uint8_t*>(memory);
    auto* plain = static_cast<std::uint8_t*>(memory);
    std::memset(plain, 0x11, blocks * Block);
    for (std::size_t page = 0; page < blocks * Block / pageBytes; ++page) {
        const std::uint64_t mark = (page + 1) * 0x9E3779B97F4A7C15ull;
        std::memcpy(plain + page * pageBytes, &mark, sizeof(mark));
    }
    Unwatch(base + gap * Block, Block);
    const auto synced = CollectWritesUncached(base, gap * Block);
    const auto syncedAfter = CollectWritesUncached(base + (gap + 1) * Block, (blocks - gap - 1) * Block);
    Require(synced != 0 && syncedAfter != 0, "the blocks of a large import window are not collected");
    constexpr std::array<std::size_t, 4> written{3, 70, 140, 250};
    Require(ImportWatched(base, blocks * Block, [&] {
        for (std::size_t page = 0; page < blocks * Block / pageBytes; ++page) {
            if (page * pageBytes / Block != gap) bytes[page * pageBytes + 0x100] = 0x11;
        }
        for (const auto block : written) bytes[block * Block + 0x3100] = 0x22;
        return true;
    }), "the large import window import failed");
    Require(Watched(base, gap * Block) && Watched(base + (gap + 1) * Block, (blocks - gap - 1) * Block) && !Watched(base + gap * Block, Block), "a large import window changed which blocks are watched");
    const auto since = [&](std::size_t block) { return block < gap ? synced : syncedAfter; };
    for (std::size_t block = 0; block < blocks; ++block) {
        if (block == gap) continue;
        const bool stored = std::find(written.begin(), written.end(), block) != written.end();
        if (stored) Require(WrittenSince(base + block * Block, Block, since(block)), "a store of new bytes within a large import window was missed in block " + std::to_string(block));
        else Require(UnchangedSince(base + block * Block, Block, since(block)), "a page a large import window resolved without changing its bytes reads as written in block " + std::to_string(block));
    }
}

#if defined(__linux__)
void CheckImportWindowOverAlias() {
    const int file = memfd_create("aps5-import-window-alias", 0);
    Require(file >= 0 && ftruncate(file, Block) == 0, "cannot create the aliased import window backing");
    void* raw = mmap(nullptr, 3 * Block, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(raw != MAP_FAILED, "cannot reserve the aliased import window");
    const auto low = (reinterpret_cast<std::uintptr_t>(raw) + Block - 1) & ~static_cast<std::uintptr_t>(Block - 1);
    const auto high = low + Block;
    for (const auto view : {low, high}) {
        Require(mmap(reinterpret_cast<void*>(view), Block, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, file, 0) != MAP_FAILED, "cannot map an import window alias");
        GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(reinterpret_cast<void*>(view), Block);
    }
    if (GuestWriteWatch::GuestWriteWatchAlias_nid_postfix(reinterpret_cast<void*>(low), reinterpret_cast<void*>(high), Block)) {
        auto* bytes = reinterpret_cast<volatile std::uint8_t*>(low);
        std::memset(reinterpret_cast<void*>(low), 0x11, Block);
        const auto synced = CollectWritesUncached(low, 2 * Block);
        Require(synced != 0, "the aliased import window is not collected");
        Require(ImportWatched(high, Block, [&] {
            bytes[0x100] = 0x22;
            return true;
        }, true, false), "the aliased import window import failed");
        Require(Watched(low, 2 * Block), "an import window over an alias left a view unwatched");
        Require(WrittenSince(high, Block, synced) && WrittenSince(low, Block, synced), "a store through an alias during an import window was missed at one of its views");
    } else {
        std::cout << "write watch aliases unavailable: import window over an alias skipped\n";
    }
    GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(reinterpret_cast<void*>(low), 2 * Block);
    munmap(raw, 3 * Block);
    close(file);
}

struct WriteInReportWindow {
    std::uintptr_t page;
    bool wrote = false;
    bool seenAfterWrite = false;
};

void WriteAfterFirstReport(void* context, std::uintptr_t begin, std::uintptr_t end) {
    auto& probe = *static_cast<WriteInReportWindow*>(context);
    if (probe.wrote) {
        probe.seenAfterWrite = probe.seenAfterWrite || (begin <= probe.page && probe.page < end);
        return;
    }
    probe.wrote = true;
    *reinterpret_cast<volatile std::uint8_t*>(probe.page) = 0x5a;
}

void CheckWriteAfterFreshReport() {
    void* memory = mmap(nullptr, Block, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(memory != MAP_FAILED, "cannot map the fresh report block");
    std::memset(memory, 0, Block);
    const auto base = reinterpret_cast<std::uintptr_t>(memory);
    GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(memory, Block);
    WriteInReportWindow probe{base + 0x1000};
    for (int pass = 0; pass < 2; ++pass) {
        Require(GuestWriteWatch::GuestWriteWatchCollect_nid_postfix(base, Block, &WriteAfterFirstReport, &probe), "cannot collect the fresh report block");
    }
    Require(probe.wrote, "the fresh range was not reported");
    Require(probe.seenAfterWrite, "a store made after a fresh range was reported was never reported");
    GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(memory, Block);
    munmap(memory, Block);
}

struct LinkInCollectWindow {
    std::uintptr_t low;
    std::uintptr_t high;
    bool linked = false;
    bool aliased = false;
    bool throughHigh = false;
};

void LinkAndWriteAfterFirstReport(void* context, std::uintptr_t begin, std::uintptr_t end) {
    auto& probe = *static_cast<LinkInCollectWindow*>(context);
    if (!probe.linked) {
        probe.linked = true;
        probe.aliased = GuestWriteWatch::GuestWriteWatchAlias_nid_postfix(reinterpret_cast<void*>(probe.low), reinterpret_cast<void*>(probe.high), Block);
        *reinterpret_cast<volatile std::uint8_t*>(probe.low + 0x1100) = 0x22;
        return;
    }
    probe.throughHigh = probe.throughHigh || (begin <= probe.high + 0x1100 && probe.high + 0x1100 < end);
}

void IgnoreReport(void*, std::uintptr_t, std::uintptr_t) {
}

void CheckLinkDuringCollect() {
    const int file = memfd_create("aps5-link-during-collect", 0);
    Require(file >= 0 && ftruncate(file, Block) == 0, "cannot create the link window backing");
    void* raw = mmap(nullptr, 3 * Block, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(raw != MAP_FAILED, "cannot reserve the link window");
    const auto low = (reinterpret_cast<std::uintptr_t>(raw) + Block - 1) & ~static_cast<std::uintptr_t>(Block - 1);
    const auto high = low + Block;
    for (const auto view : {low, high}) {
        Require(mmap(reinterpret_cast<void*>(view), Block, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, file, 0) != MAP_FAILED, "cannot map a link window view");
        std::memset(reinterpret_cast<void*>(view), 0, Block);
        GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(reinterpret_cast<void*>(view), Block);
    }
    Require(GuestWriteWatch::GuestWriteWatchCollect_nid_postfix(high, Block, &IgnoreReport, nullptr), "cannot arm the second view");
    LinkInCollectWindow probe{low, high};
    Require(GuestWriteWatch::GuestWriteWatchCollect_nid_postfix(low, Block, &LinkAndWriteAfterFirstReport, &probe), "cannot collect the first view");
    Require(probe.linked && probe.aliased, "the views were not linked during the collect");
    Require(probe.throughHigh, "a store through a view linked during a collect was not reported at its alias");
    GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(reinterpret_cast<void*>(low), 2 * Block);
    munmap(raw, 3 * Block);
    close(file);
}
#endif

void CheckImportWindowFootprint() {
#ifdef __GLIBC__
    constexpr std::size_t bytes = std::size_t{64} << 20;
    void* memory = AllocateWatched(bytes);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    std::memset(memory, 0x5a, bytes);
    Require(CollectWritesUncached(base, bytes) != 0, "the footprint import window block is not collected");
    const auto heapBytes = [] {
        const auto info = mallinfo2();
        return info.uordblks + info.hblkhd;
    };
    const auto before = heapBytes();
    std::size_t during = 0;
    Require(ImportWatched(base, bytes, [&] {
        during = heapBytes();
        return true;
    }), "the footprint import window import failed");
    Require(Watched(base, bytes), "the footprint import window left its range unwatched");
    const auto held = during > before ? during - before : 0;
    Require(held <= bytes / 64, "an import window over " + std::to_string(bytes >> 20) + " MiB held " + std::to_string(held >> 20) + " MiB of host memory during the import: it copies the range instead of hashing its pages");
    auto* plain = static_cast<volatile std::uint8_t*>(memory);
    const auto synced = CollectWritesUncached(base, bytes);
    Require(ImportWatched(base, bytes, [&] {
        plain[0x100] = 0x5a;
        plain[Block + 0x100] = 0x5b;
        return true;
    }), "the footprint import window re-import failed");
    Require(UnchangedSince(base, Block, synced), "a page a hashed import window resolved without changing its bytes reads as written");
    Require(WrittenSince(base + Block, Block, synced), "a store of new bytes within a hashed import window was missed");
#endif
}

void ProtectPage(std::uint64_t address, bool readable) {
    Require(mprotect(reinterpret_cast<void*>(address), HostPage, readable ? PROT_READ | PROT_WRITE : PROT_NONE) == 0, "cannot change the protection of a test page");
    GuestAllocations::GuestAllocationsInvalidate_nid_postfix(static_cast<std::uintptr_t>(address), HostPage);
}

void CheckStoreAcrossImports() {
    void* memory = AllocateWatched(3 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    const auto boundary = base + 2 * Block;
    std::memset(memory, 0x11, 3 * Block);
    Require(ImportWatched(base, 2 * Block, [] { return true; }) && Watched(base, 2 * Block), "an import that stays watched left the watch");
    Require(ImportWatched(boundary, Block, [] { return true; }, false) && !Watched(boundary, Block), "an import that leaves the watch stayed watched");
    const auto before = CollectWrites(base, 2 * Block);
    Require(before != 0 && UnchangedSince(base, 2 * Block, before), "the watched import was not collected");
    Require(MarkWritten(boundary - 64, 128) == 0, "a GPU write across a watched import and an unwatched one is trusted");
    Require(!UnchangedSince(base + Block, Block, before), "a GPU write across a watched import and an unwatched one left the watched import's last block unchanged");
    Require(StoredOver(boundary - 64, 64, before) && !StoredOver(base + Block, Block - 64, before), "a GPU write across a watched import and an unwatched one is not seen over exactly its watched bytes");
    Require(UnchangedSince(base, Block, before), "a GPU write across a watched import and an unwatched one stamped a block it did not write");
    const auto beforeOwn = TrackerGeneration();
    Require(StoreOwnBytes(boundary - 64, 128, [&] { std::memset(reinterpret_cast<void*>(boundary - 64), 0x22, 128); }) == 0, "an own store across a watched import and an unwatched one is trusted");
    Require(!UnchangedSince(base + Block, Block, beforeOwn) && UnchangedSince(base, Block, beforeOwn), "an own store across a watched import and an unwatched one did not stamp exactly the watched block it wrote");
}

void CheckUnwatchedImport() {
    void* memory = AllocateWatched(3 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    auto* bytes = static_cast<volatile std::uint8_t*>(memory);
    std::memset(memory, 0x11, 3 * Block);
    const auto synced = CollectWritesUncached(base, 3 * Block);
    Require(synced != 0, "the unwatched import block is not collected");
    const auto imported = base + Block / 2;
    const std::size_t importedBytes = Block + Block / 2;
    const auto unreadable = base + Block + 3 * HostPage;
    ProtectPage(unreadable, false);
    bool threw = false;
    bool ran = false;
    try {
        static_cast<void>(ImportWatched(imported, importedBytes, [&] {
            ran = true;
            return true;
        }));
    } catch (const std::runtime_error&) {
        threw = true;
    }
    Require(threw && !ran, "an import that stays watched did not read its range before the import");
    threw = false;
    try {
        Require(ImportWatched(imported, importedBytes, [&] {
            bytes[Block / 2 + 0x100] = 0x22;
            ran = true;
            return true;
        }, false), "an import that leaves the watch failed");
    } catch (const std::runtime_error&) {
        threw = true;
    }
    Require(!threw && ran, "an import that leaves the watch read its range");
    ProtectPage(unreadable, true);
    Require(!Watched(imported, importedBytes) && !Watched(imported, HostPage) && !Watched(base + Block, Block), "an import that leaves the watch is still watched");
    Require(Watched(base + 2 * Block, Block), "an import that leaves the watch unwatched a block outside its range");
    Require(UnchangedSince(base + 2 * Block, Block, synced), "an import that leaves the watch stamped a block outside its range");
    Require(Watched(base, Block / 2), "an import that leaves the watch unwatched the pages before its range");
    const std::array<std::uint64_t, 1> generations{synced};
    std::array<std::uint8_t, 1> changed{};
    std::array<std::uint8_t, 1> cpu{};
    Require(ChangedBlocks(base, Block / 2, generations, changed, cpu), "the pages before an import that leaves the watch are not tracked");
    Require(changed[0] == BlockUnchanged && UnchangedSince(base, Block / 2, synced) && !WrittenSince(base, Block / 2, synced), "a store to a page that left the watch reads as a store to the watched pages of its block");
    Require(cpu[0] == 1, "a page resolved while an import left the watch no longer counts as possibly touched by the CPU");
    const auto after = CollectWritesUncached(base, Block / 2);
    bytes[0x100] = 0x33;
    static_cast<void>(CollectWritesUncached(base, Block / 2));
    Require(after != 0 && !UnchangedSince(base, Block / 2, after), "a store beside an import that left the watch was missed");
}

struct ImportHookCall {
    std::uint64_t begin;
    std::uint64_t end;
    bool watched;
    bool proven;
};

std::vector<ImportHookCall> importHookCalls;
std::uint64_t importHookProbe = 0;

void RecordImportHook(std::uint64_t address, std::size_t bytes) {
    importHookCalls.push_back({address, address + bytes, Watched(importHookProbe, Block), UnwatchWritesProven()});
}

void CheckImportWalkUnwatchHooks() {
    void* memory = AllocateWatched(4 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    std::memset(memory, 0x11, 4 * Block);
    Require(CollectWritesUncached(base, 4 * Block) != 0, "the import walk block is not collected");
    struct Reset {
        ~Reset() {
            SetImportWalkFailureForTest(0);
            SetUnwatchHook(nullptr);
        }
    } reset;
    SetUnwatchHook(&RecordImportHook);
    for (const int walk : {1, 2}) {
        const std::string what = walk == 1 ? "an import that stays watched whose page walk failed before the import" : "an import that stays watched whose page walk failed after the import";
        const auto imported = base + static_cast<std::uint64_t>(walk - 1) * 2 * Block;
        Require(Watched(imported, Block), what + ": its block was not watched before the import");
        importHookCalls.clear();
        importHookProbe = imported;
        bool hookedBeforeImport = false;
        SetImportWalkFailureForTest(walk);
        Require(ImportWatched(imported, Block, [&] {
            hookedBeforeImport = !importHookCalls.empty();
            return true;
        }), what + ": the import failed");
        SetImportWalkFailureForTest(0);
        Require(importHookCalls.size() == 1, what + " did not run the unwatch hook once");
        const auto& call = importHookCalls.front();
        Require(call.begin <= imported && imported + Block <= call.end, what + " gave the unwatch hook a range that misses its block");
        Require(call.watched, what + " ran the unwatch hook after its block left the write watch");
        Require(!call.proven, what + " ran the unwatch hook as if the CPU writes to its block were proven");
        Require(hookedBeforeImport == (walk == 1), what + (walk == 1 ? " ran the unwatch hook after the import" : " ran the unwatch hook before the import"));
        Require(!Watched(imported, Block), what + " left its block watched");
    }
    importHookCalls.clear();
    importHookProbe = base + 3 * Block;
    Unwatch(base + 3 * Block, Block);
    Require(importHookCalls.size() == 1 && importHookCalls.front().watched && importHookCalls.front().proven, "Unwatch did not run the unwatch hook once, while watched, with its CPU writes proven");
}

std::uint64_t collectDuringHookAddress = 0;
std::size_t collectDuringHookBytes = 0;
std::size_t collectDuringHookCalls = 0;

void CollectDuringHook(std::uint64_t, std::size_t) {
    if (collectDuringHookCalls++ == 0) static_cast<void>(CollectWritesUncached(collectDuringHookAddress, collectDuringHookBytes));
}

void CheckImportWalkHookKeepsLaterWindows() {
    void* memory = AllocateWatched(4 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    auto* bytes = static_cast<volatile std::uint8_t*>(memory);
    std::memset(memory, 0x11, 4 * Block);
    Unwatch(base + Block, Block);
    const auto synced = CollectWritesUncached(base + 2 * Block, 2 * Block);
    Require(synced != 0 && CollectWritesUncached(base, Block) != 0, "the blocks around the unwatched one are not collected");
    struct Reset {
        ~Reset() {
            SetImportWalkFailureForTest(0);
            SetUnwatchHook(nullptr);
        }
    } reset;
    collectDuringHookAddress = base + 2 * Block;
    collectDuringHookBytes = 2 * Block;
    collectDuringHookCalls = 0;
    SetUnwatchHook(&CollectDuringHook);
    SetImportWalkFailureForTest(2, base);
    Require(ImportWatched(base, 4 * Block, [&] {
        bytes[0x100] = 0x11;
        bytes[2 * Block + 0x100] = 0x11;
        bytes[3 * Block + 0x2000] = 0x22;
        return true;
    }), "the import whose first span failed its page walk failed");
    SetImportWalkFailureForTest(0);
    SetUnwatchHook(nullptr);
    Require(collectDuringHookCalls == 1, "the span whose page walk failed after the import did not run the unwatch hook once");
    Require(!Watched(base, Block), "the span whose page walk failed after the import stayed watched");
    Require(Watched(base + 2 * Block, 2 * Block), "the span whose page walk succeeded left the write watch");
    const std::array<std::uint64_t, 2> generations{synced, synced};
    std::array<std::uint8_t, 2> changed{};
    std::array<std::uint8_t, 2> cpu{};
    Require(ChangedBlocks(base + 2 * Block, 2 * Block, generations, changed, cpu), "the span after the failed one is not tracked");
    Require(changed[0] == BlockUnchanged && UnchangedSince(base + 2 * Block, Block, synced), "a collect run by the unwatch hook of an earlier span counted a page the import touched without changing it as a CPU write");
    Require(cpu[0] == 1, "a page the import touched lost its import window walk to the unwatch hook of an earlier span");
    Require(changed[1] == BlockWritten && WrittenSince(base + 3 * Block, Block, synced), "a store of new bytes within the import was missed after the unwatch hook of an earlier span");
}

struct HookCall {
    std::uint64_t address;
    std::size_t bytes;
    bool watched;
};

std::vector<HookCall> hookCalls;
std::uint64_t hookProbe = 0;
std::size_t hookProbeBytes = 0;

void RecordHook(std::uint64_t address, std::size_t bytes) {
    hookCalls.push_back({address, bytes, Watched(hookProbe, hookProbeBytes)});
}

struct RecordedHook {
    RecordedHook() {
        hookCalls.clear();
        SetUnwatchHook(&RecordHook);
    }
    ~RecordedHook() { SetUnwatchHook(nullptr); }
    RecordedHook(const RecordedHook&) = delete;
    RecordedHook& operator=(const RecordedHook&) = delete;
};

void RequireHookOver(std::uint64_t address, std::size_t bytes, const std::string& path) {
    Require(hookCalls.size() == 1, path + " did not run the unwatch hook once");
    const auto& call = hookCalls.front();
    Require(call.address <= address && address + bytes <= call.address + call.bytes, path + " gave the unwatch hook a range that misses its own");
    Require(call.watched, path + " ran the unwatch hook after its range left the write watch");
}

void CheckUnwatchHooks() {
    void* memory = AllocateWatched(8 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    std::memset(memory, 0x11, 8 * Block);
    Require(CollectWritesUncached(base, 8 * Block) != 0, "the hooked block is not collected");
    const RecordedHook recorded;
    hookProbe = base;
    hookProbeBytes = Block;
    Unwatch(base, Block);
    RequireHookOver(base, Block, "Unwatch");
    Require(!Watched(base, Block), "Unwatch left its range watched");

    hookCalls.clear();
    hookProbe = base + Block;
    bool hookedBeforeImport = false;
    Require(ImportWatched(base + Block, Block, [&] {
        hookedBeforeImport = hookCalls.size() == 1;
        return true;
    }, false), "an import that does not stay watched failed");
    RequireHookOver(base + Block, Block, "an import that does not stay watched");
    Require(hookedBeforeImport, "an import that does not stay watched ran the unwatch hook after the import");
    Require(!Watched(base + Block, Block), "an import that does not stay watched left its range watched");

    hookCalls.clear();
    Require(ImportWatched(base + 2 * Block, Block, [] { return true; }), "an import that stays watched failed");
    Require(hookCalls.empty() && Watched(base + 2 * Block, Block), "an import whose page walk vouched for its pages ran the unwatch hook or gave up its range");

    hookCalls.clear();
    const auto late = base + 4 * Block;
    hookProbe = late;
    bool hookedBeforeLoss = false;
    Require(ImportWatched(late, 3 * Block, [&] {
        GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(reinterpret_cast<const void*>(late + 2 * Block), Block);
        hookedBeforeLoss = !hookCalls.empty();
        return true;
    }), "an import whose range lost a block during the import failed");
    RequireHookOver(late, 3 * Block, "an import whose page walk failed after the import");
    Require(!hookedBeforeLoss, "an import whose page walk failed after the import ran the unwatch hook before it");
    Require(!Watched(late, Block), "an import whose page walk failed after the import left its range watched");
}

class PartlyCommitted {
public:
    static constexpr std::size_t Bytes = 4 * Block;

    PartlyCommitted() {
        void* raw = mmap(nullptr, Bytes + Block, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        Require(raw != MAP_FAILED, "cannot reserve the partly committed range");
        const auto begin = reinterpret_cast<std::uintptr_t>(raw);
        const auto aligned = (begin + Block - 1) & ~static_cast<std::uintptr_t>(Block - 1);
        if (aligned != begin) munmap(raw, aligned - begin);
        if (aligned + Bytes != begin + Bytes + Block) munmap(reinterpret_cast<void*>(aligned + Bytes), begin + Block - aligned);
        memory = reinterpret_cast<std::uint8_t*>(aligned);
        Require(memory != nullptr, "cannot reserve the partly committed range");
    }

    ~PartlyCommitted() {
        GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(memory, Bytes);
        munmap(memory, Bytes);
        GuestAllocations::GuestAllocationsInvalidate_nid_postfix(Address(), Bytes);
    }

    PartlyCommitted(const PartlyCommitted&) = delete;
    PartlyCommitted& operator=(const PartlyCommitted&) = delete;

    void Commit(std::size_t block) {
        Require(mmap(memory + block * Block, Block, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != MAP_FAILED, "cannot commit a block of the partly committed range");
        GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(memory + block * Block, Block);
        GuestAllocations::GuestAllocationsInvalidate_nid_postfix(Address(block), Block);
    }

    void Decommit(std::size_t block) {
        GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(memory + block * Block, Block);
        Require(mmap(memory + block * Block, Block, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) != MAP_FAILED, "cannot decommit a block of the partly committed range");
        GuestAllocations::GuestAllocationsInvalidate_nid_postfix(Address(block), Block);
    }

    std::uint8_t* Data() const { return memory; }
    std::uint64_t Address(std::size_t block = 0) const { return reinterpret_cast<std::uint64_t>(memory) + block * Block; }

private:
    std::uint8_t* memory = nullptr;
};

using Runs = std::vector<std::pair<std::uint64_t, std::uint64_t>>;

std::uint64_t CollectCommitted(const PartlyCommitted& range, Runs& runs) {
    BumpCollectEpoch();
    return CollectCommittedWrites(range.Address(), PartlyCommitted::Bytes, runs);
}

void CheckCommittedRanges() {
    PartlyCommitted range;
    const auto base = range.Address();
    range.Commit(0);
    std::memset(range.Data(), 0x11, Block);
    Require(CollectWrites(base, PartlyCommitted::Bytes) == 0, "a partly committed range was collected as a whole");
    Runs runs;
    const Runs first{{base, base + Block}};
    const auto synced = CollectCommitted(range, runs);
    Require(synced != 0 && runs == first, "the committed part of a partly committed range was not collected");
    Require(UnchangedCommittedSince(runs, synced), "a collected committed part reads as changed");

    range.Data()[8] = 0x22;
    const auto written = CollectCommitted(range, runs);
    Require(written > synced && runs == first && !UnchangedCommittedSince(runs, synced) && UnchangedCommittedSince(runs, written), "a CPU write to the committed part was missed");
    Require(MarkWritten(base + 16, 4) != 0 && !UnchangedCommittedSince(first, written), "a driver store into the committed part was missed");
    Require(UnchangedCommittedSince(first, CollectCommitted(range, runs)), "a collect after a driver store reads the committed part as changed");

    const auto beforeCommit = CollectCommitted(range, runs);
    range.Commit(2);
    const Runs both{{base, base + Block}, {range.Address(2), range.Address(3)}};
    const auto grown = CollectCommitted(range, runs);
    Require(grown != 0 && runs == both, "a block committed inside the range is not described");
    Require(!UnchangedCommittedSince(runs, beforeCommit), "a block committed inside the range reads as unchanged since before the commit");
    Require(UnchangedCommittedSince(runs, grown), "the committed parts read as changed after their collect");

    range.Decommit(2);
    range.Commit(2);
    const auto recommitted = CollectCommitted(range, runs);
    Require(recommitted != 0 && runs == both && !UnchangedCommittedSince(runs, grown), "a block decommitted and committed again reads as unchanged");

    range.Decommit(2);
    Require(CollectCommitted(range, runs) != 0 && runs == first, "a decommitted block is still described as committed");


    range.Decommit(0);
    Require(CollectCommitted(range, runs) != 0 && runs.empty() && UnchangedCommittedSince(runs, TrackerGeneration()), "a range with no committed page did not collect as empty");
    Require(!UnchangedCommittedSince(first, 0), "an unknown generation was accepted for the committed parts");
}

void CheckAdoptLatestEpoch() {
    std::uint64_t bumped = 0;
    std::thread([&] {
        BumpCollectEpoch();
        bumped = CollectEpoch();
    }).join();
    Require(bumped != 0, "a bumped thread has no collect epoch");
    std::uint64_t before = 1;
    std::uint64_t adopted = 0;
    bool keptOwn = false;
    std::thread([&] {
        before = CollectEpoch();
        AdoptLatestCollectEpoch();
        adopted = CollectEpoch();
        BumpCollectEpoch();
        const auto own = CollectEpoch();
        AdoptLatestCollectEpoch();
        keptOwn = CollectEpoch() == own;
    }).join();
    Require(before == 0, "a thread that never bumped had a collect epoch");
    Require(adopted == bumped, "a thread that never bumped did not take the newest bumped collect epoch");
    Require(keptOwn, "adopting the newest collect epoch moved a thread off its own");
}

std::uint64_t neighbourHookBegin = 0;
std::uint64_t neighbourHookEnd = 0;

void RecordNeighbourUnwatch(std::uint64_t address, std::size_t bytes) {
    neighbourHookBegin = neighbourHookBegin == 0 ? address : std::min(neighbourHookBegin, address);
    neighbourHookEnd = std::max(neighbourHookEnd, address + bytes);
}

void CheckUnwatchReachesHostPageNeighbours() {
    const auto page = static_cast<std::uint64_t>(getpagesize());
    void* memory = AllocateWatched(3 * Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    std::memset(memory, 0x22, 3 * Block);
    const auto generation = CollectWrites(base, 3 * Block);
    if (generation == 0) {
        std::cout << "unwatch neighbours without write watching skipped\n";
        return;
    }
    const auto dropped = base + Block + 4096;
    const auto hostBegin = dropped & ~(page - 1);
    const auto hostEnd = (dropped + 4096 + page - 1) & ~(page - 1);
    neighbourHookBegin = neighbourHookEnd = 0;
    SetUnwatchHook(&RecordNeighbourUnwatch);
    Unwatch(dropped, 4096);
    SetUnwatchHook(nullptr);
    Require(!Watched(dropped, 4096), "the dropped range is still watched");
    Require(neighbourHookBegin <= hostBegin && neighbourHookEnd >= hostEnd, "the unwatch hook was not told every page that lost its watch with the dropped range");
    const auto neighbour = hostBegin == dropped ? dropped + 4096 : hostBegin;
    if (neighbour >= hostBegin && neighbour + 4096 <= hostEnd) {
        static_cast<volatile std::uint8_t*>(reinterpret_cast<void*>(neighbour))[0] = 0x33;
        CollectWrites(neighbour, 4096);
        Require(!UnchangedSince(neighbour, 4096, generation), "a write to a neighbour on the dropped range's host page counted as unchanged");
    }
    Require(Watched(base, Block) && Watched(base + 2 * Block, Block), "the unwatch reached blocks beyond the host page");
    void* closed = AllocateWatched(3 * Block);
    const auto closedBase = reinterpret_cast<std::uint64_t>(closed);
    std::memset(closed, 0x44, 3 * Block);
    if (CollectWrites(closedBase, 3 * Block) == 0) return;
    const auto closedDrop = closedBase + Block + 4096;
    const auto closedPage = closedDrop & ~(page - 1);
    Require(mprotect(reinterpret_cast<void*>(closedPage), page, PROT_NONE) == 0, "cannot close the host page of the second dropped range");
    neighbourHookBegin = neighbourHookEnd = 0;
    SetUnwatchHook(&RecordNeighbourUnwatch);
    Unwatch(closedDrop, 4096);
    SetUnwatchHook(nullptr);
    Require(neighbourHookBegin <= closedDrop && neighbourHookEnd >= closedDrop + 4096, "the unwatch hook was not told the dropped range on a host page that cannot be read");
    Require(!Watched(closedDrop, 4096), "the dropped range on a host page that cannot be read is still watched");
}

void CheckGenerationWrap() {
    constexpr std::uint64_t Wrap = std::uint64_t{1} << 32u;
    constexpr std::size_t bytes = 192 * Block;
    void* memory = AllocateWatched(bytes);
    void* scratch = AllocateWatched(Block);
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    const auto other = reinterpret_cast<std::uint64_t>(scratch);
    std::memset(memory, 0x11, bytes);
    std::memset(scratch, 0x11, Block);
    BumpCollectEpoch();
    Require(CollectWrites(base, bytes) != 0 && CollectWrites(other, Block) != 0, "the wrap fixture was not collected");
    AdvanceTrackerGenerationForTest(Wrap - 4);
    BumpCollectEpoch();
    const auto before = CollectWritesUncached(base, bytes);
    Require(before >= Wrap - 4 && before < Wrap, "the stamp before the crossing was not taken just below 2^32");
    Require(UnchangedSince(base, bytes, before), "a range nothing wrote after its collect reports a change");
    for (int store = 0; store < 8; ++store) MarkWritten(other, 4);
    Require(TrackerGeneration() > Wrap, "the tracker generation did not cross 2^32");
    const auto middle = base + bytes / 2;
    const auto stored = MarkWritten(middle, 4);
    Require(stored > Wrap && stored > before, "a driver store after 2^32 returned a stamp not newer than one taken before");
    Require(!UnchangedSince(base, bytes, before), "a driver store after 2^32 was reported unchanged over whole coarse runs");
    Require(!UnchangedSince(middle, Block, before), "a driver store after 2^32 was reported unchanged in its block");
    Require(WrittenSince(base, bytes, before) && StoredOver(middle, 4, before), "a driver store after 2^32 was not seen as written since the earlier stamp");
    Require(NewestStamp(middle, Block) > before, "the newest stamp after 2^32 is not newer than the earlier stamp");
    Require(!StoredAllSince_nid_no_patch(middle, 4, stored) && StoredAllSince_nid_no_patch(middle, 4, before), "the driver piece of a store after 2^32 lost its generation");
    Require(UnchangedSince(base, bytes / 2, before) && UnchangedSince(base, bytes, stored), "a store after 2^32 changed other blocks or a later stamp");
    static_cast<volatile std::uint8_t*>(memory)[bytes - 1] = 0x22;
    const auto last = base + bytes - Block;
    Require(CollectWritesUncached(last, Block) > Wrap, "a collect after 2^32 returned a wrapped generation");
    Require(!UnchangedSince(last, Block, before) && !UnchangedSinceCollected(last, Block, before), "a CPU store after 2^32 was reported unchanged");
    std::array<std::uint64_t, 3> generations{before, before, before};
    std::array<std::uint8_t, 3> changed{};
    std::array<std::uint8_t, 3> cpu{};
    Require(ChangedBlocks(base + bytes - 3 * Block, 3 * Block, generations, changed, cpu), "the changed-block query over the wrap fixture failed");
    Require(changed[0] == BlockUnchanged && changed[2] == BlockWritten && cpu[0] == 0 && cpu[2] == 1, "per-block changes after 2^32 were misreported");
}

void CheckReadTrappedPageIsReadable() {
#ifdef __APPLE__
    const auto page = static_cast<std::uint64_t>(getpagesize());
    auto* memory = static_cast<std::uint8_t*>(AllocateWatched(3 * Block));
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    if (!GuestWriteWatch::GuestWriteWatchSetReadTrapResolver_nid_postfix([](std::uintptr_t begin, std::uintptr_t end) { GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(begin, end - begin); })) {
        std::cout << "read-trapped check without a read trap resolver skipped\n";
        return;
    }
    std::memset(memory, 0x5c, 3 * Block);
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(memory, 3 * Block, true, true, true);
    }
    const auto trapped = base + Block;
    Require(GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(trapped, page), "the watched page could not be read-trapped");
    void* gone = mmap(nullptr, page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(gone != MAP_FAILED && munmap(gone, page) == 0, "cannot make an unmapped page");
    void* closed = mmap(nullptr, page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(closed != MAP_FAILED, "cannot map a closed page outside the watch");
    std::atomic<bool> held{false};
    std::atomic<bool> release{false};
    std::thread holder([&] {
        GuestAllocations::Mutation mutation;
        held.store(true);
        while (!release.load()) std::this_thread::yield();
    });
    while (!held.load()) std::this_thread::yield();
    const bool soft = Accessible(reinterpret_cast<const void*>(trapped), page);
    bool hard = true;
    try {
        CheckRange(reinterpret_cast<const void*>(trapped), page, 1);
    } catch (const std::exception&) {
        hard = false;
    }
    const bool softWrite = Accessible(reinterpret_cast<const void*>(trapped), page, true);
    const bool goneReadable = Accessible(gone, page);
    const bool closedReadable = Accessible(closed, page);
    std::array<std::byte, 64> read{};
    bool delivered = soft && hard;
    if (delivered) {
        Read(trapped + 8, read);
        delivered = std::all_of(read.begin(), read.end(), [](std::byte value) { return value == std::byte{0x5c}; });
    }
    release.store(true);
    holder.join();
    munmap(closed, page);
    Require(soft, "a read-trapped page of mapped guest memory was not accessible while the registry was busy");
    Require(hard, "the range check refused a read-trapped page of mapped guest memory while the registry was busy");
    Require(softWrite, "a read-trapped page of writable guest memory was not accessible for writing while the registry was busy");
    Require(delivered, "a read of a read-trapped page did not deliver the page's bytes");
    Require(!goneReadable, "an unmapped page counted as accessible");
    Require(!closedReadable, "a closed page the write watch does not hold counted as accessible");
#else
    std::cout << "read-trapped check skipped, no read traps on this host\n";
#endif
}

void CheckMarkPossiblyWrittenOrder() {
    auto* memory = static_cast<std::uint8_t*>(AllocateWatched(2 * Block));
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    std::memset(memory, 0x11, 2 * Block);
    Require(CollectWrites(base, 2 * Block) != 0, "the mark-order fixture was not collected");

    std::uint64_t emptyOrder = 1;
    Require(MarkPossiblyWritten(base, 0, emptyOrder) == 0 && emptyOrder == 0, "an empty possible write returned a tracker order");
    std::uint64_t trackedOrder = 0;
    const auto trackedProof = MarkPossiblyWritten(base + 8, 4, trackedOrder);
    Require(trackedProof != 0 && trackedOrder == trackedProof, "a tracked possible write did not return its stamped order");
    const auto later = MarkWritten(base + Block + 8, 4);
    Require(later > trackedOrder && trackedOrder == trackedProof, "a later generation increment changed the captured mark order");

    Unwatch(base, Block);
    Require(MarkPossiblyWritten(base + 16, 4) == 0, "the two-argument possible write trusted an untracked range");
    const auto beforeUntracked = TrackerGeneration();
    std::uint64_t untrackedOrder = 0;
    Require(MarkPossiblyWritten(base + 16, 4, untrackedOrder) == 0, "the ordered possible write trusted an untracked range");
    Require(untrackedOrder > beforeUntracked && untrackedOrder == TrackerGeneration(), "an untracked possible write did not return its atomic tracker order");

    constexpr std::size_t MarkCount = 128;
    std::array<std::uint64_t, MarkCount> proofs{};
    std::array<std::uint64_t, MarkCount> orders{};
    std::atomic<bool> start{false};
    std::thread marker([&] {
        while (!start.load(std::memory_order_acquire)) std::this_thread::yield();
        for (std::size_t i = 0; i < MarkCount; ++i) proofs[i] = MarkPossiblyWritten(base + Block + 16, 4, orders[i]);
    });
    std::thread advancing([&] {
        while (!start.load(std::memory_order_acquire)) std::this_thread::yield();
        for (std::size_t i = 0; i < MarkCount; ++i) MarkWritten(base + Block + 64, 4);
    });
    start.store(true, std::memory_order_release);
    marker.join();
    advancing.join();
    for (std::size_t i = 0; i < MarkCount; ++i) Require(proofs[i] != 0 && proofs[i] == orders[i], "a concurrent generation increment changed a possible-write order");

}

void CheckStoreOverReadTrappedPage() {
#ifdef __APPLE__
    const auto page = static_cast<std::uint64_t>(getpagesize());
    auto* memory = static_cast<std::uint8_t*>(AllocateWatched(3 * Block));
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    static std::atomic<int> resolved{0};
    if (!GuestWriteWatch::GuestWriteWatchSetReadTrapResolver_nid_postfix([](std::uintptr_t begin, std::uintptr_t end) {
            const std::lock_guard gpu(GpuMutex());
            GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(begin, end - begin);
            {
                GuestArena::HostWrite write(reinterpret_cast<void*>(begin), end - begin);
                std::memset(reinterpret_cast<void*>(begin), 0x77, end - begin);
            }
            MarkWritten(begin, end - begin);
            resolved.fetch_add(1);
        })) {
        std::cout << "store over a read-trapped page without a read trap resolver skipped\n";
        return;
    }
    std::memset(memory, 0x11, 3 * Block);
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(memory, 3 * Block, true, true, true);
    }
    if (CollectWrites(base, 3 * Block) == 0) {
        std::cout << "store over a read-trapped page without write watching skipped\n";
        return;
    }
    const auto trapped = base + Block;
    SetOwnStoreCompare(true);
    Require(GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(trapped, page), "the watched page could not be read-trapped");
    std::array<std::byte, 64> source;
    source.fill(std::byte{0x99});
    StoreOwnBytes(trapped + 128, source);
    SetOwnStoreCompare(false);
    Require(resolved.load() != 0, "the store ran without the read trap being resolved");
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(trapped);
    bool right = true;
    for (std::uint64_t at = 0; at < page; ++at) right = right && bytes[at] == (at >= 128 && at < 192 ? 0x99 : 0x77);
    Require(right, "the page does not hold the resolved bytes with the driver's store over them");
    Require(GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(trapped, page), "the page could not be read-trapped again after the store");
    GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(trapped, page);
#else
    std::cout << "store over a read-trapped page skipped, no read traps on this host\n";
#endif
}

void CheckHolderStoreWhileResolverWaits() {
#ifdef __APPLE__
    const auto page = static_cast<std::uint64_t>(getpagesize());
    auto* memory = static_cast<std::uint8_t*>(AllocateWatched(3 * Block));
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    static std::atomic<int> waiting{0};
    static std::atomic<int> resolved{0};
    GuestWriteWatch::GuestWriteWatchSetReadTrapBypass_nid_postfix([] { return GpuMutex().HeldByThisThread(); });
    if (!GuestWriteWatch::GuestWriteWatchSetReadTrapResolver_nid_postfix([](std::uintptr_t begin, std::uintptr_t end) {
            waiting.fetch_add(1);
            const std::lock_guard gpu(GpuMutex());
            GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(begin, end - begin);
            resolved.fetch_add(1);
        })) {
        std::cout << "holder store while the resolver waits without a read trap resolver skipped\n";
        return;
    }
    std::memset(memory, 0x11, 3 * Block);
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(memory, 3 * Block, true, true, true);
    }
    if (CollectWrites(base, 3 * Block) == 0) {
        std::cout << "holder store while the resolver waits without write watching skipped\n";
        return;
    }
    const auto trapped = base + Block;
    std::array<std::byte, 64> source;
    source.fill(std::byte{0x99});
    std::thread reader;
    {
        const std::lock_guard gpu(GpuMutex());
        Require(GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(trapped, page), "the watched page could not be read-trapped");
        reader = std::thread([&] { static_cast<void>(static_cast<volatile std::uint8_t*>(reinterpret_cast<void*>(trapped))[0]); });
        while (waiting.load() == 0) std::this_thread::yield();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        StoreOwnBytes(trapped + 128, source);
        Require(resolved.load() == 0, "the resolver ran although the storing thread held the GPU mutex");
    }
    reader.join();
    Require(resolved.load() != 0, "the resolver never finished after the GPU mutex was free");
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(trapped);
    bool right = true;
    for (std::uint64_t at = 0; at < page; ++at) right = right && bytes[at] == (at >= 128 && at < 192 ? 0x99 : 0x11);
    Require(right, "the page does not hold the holder's store after the resolver finished");
#else
    std::cout << "holder store while the resolver waits skipped, no read traps on this host\n";
#endif
}

void CheckHeldOpenPageTrappedAgain() {
    const auto page = static_cast<std::uint64_t>(getpagesize());
    auto* memory = static_cast<std::uint8_t*>(AllocateWatched(3 * Block));
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    static std::atomic<int> resolved{0};
    GuestWriteWatch::GuestWriteWatchSetReadTrapBypass_nid_postfix([] { return GpuMutex().HeldByThisThread(); });
    if (!GuestWriteWatch::GuestWriteWatchSetReadTrapResolver_nid_postfix([](std::uintptr_t begin, std::uintptr_t end) {
            const std::lock_guard gpu(GpuMutex());
            std::memset(reinterpret_cast<void*>(begin), 0x5a, end - begin);
            GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(begin, end - begin);
            resolved.fetch_add(1);
        })) {
        std::cout << "held open page without a read trap resolver skipped\n";
        return;
    }
    std::memset(memory, 0x11, 3 * Block);
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(memory, 3 * Block, true, true, true);
    }
    if (CollectWrites(base, 3 * Block) == 0) {
        std::cout << "held open page without write watching skipped\n";
        return;
    }
    const auto trapped = base + Block;
    const auto* bytes = reinterpret_cast<const volatile std::uint8_t*>(trapped);
    {
        const std::lock_guard gpu(GpuMutex());
        Require(GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(trapped, page), "the watched page could not be read-trapped");
        {
            const std::lock_guard nested(GpuMutex());
            Require(bytes[0] == 0x11, "the holder does not read the bytes from before the store");
        }
        Require(bytes[1] == 0x11 && resolved.load() == 0, "the holder's page did not stay open for its whole hold");
    }
    std::uint8_t seen = 0;
    std::thread([&] { seen = bytes[0]; }).join();
    Require(seen == 0x5a && resolved.load() == 1, "a read after the holder gave up the GPU mutex saw the bytes from before the store");
}

void CheckRegistryChangeOverReadTrap() {
#ifdef __APPLE__
    const auto page = static_cast<std::uint64_t>(getpagesize());
    auto* memory = static_cast<std::uint8_t*>(AllocateWatched(3 * Block));
    const auto base = reinterpret_cast<std::uint64_t>(memory);
    static std::atomic<int> resolved{0};
    if (!GuestWriteWatch::GuestWriteWatchSetReadTrapResolver_nid_postfix([](std::uintptr_t begin, std::uintptr_t end) {
            static_cast<void>(GuestAllocations::GuestAllocationsLookup_nid_postfix(begin, false));
            GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(begin, end - begin);
            resolved.fetch_add(1);
        })) {
        std::cout << "registry change over a read trap without a read trap resolver skipped\n";
        return;
    }
    std::memset(memory, 0x11, 3 * Block);
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(memory, 3 * Block, true, true, true);
    }
    const auto trapped = base + Block;
    Require(GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(trapped, page), "the watched page could not be read-trapped");
    {
        GuestAllocations::Mutation mutation;
        mutation.RequireUnpinned(reinterpret_cast<const void*>(trapped), page);
        Require(resolved.load() != 0, "the registry change went on with the read trap still set");
        Require(!GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(trapped, page), "a read trap could be set over the range while the registry change was open");
        Require(GuestWriteWatch::GuestWriteWatchProtect_nid_postfix(reinterpret_cast<void*>(trapped), page, PROT_READ) == 0, "the protection of the range could not be changed");
        Require(GuestWriteWatch::GuestWriteWatchProtect_nid_postfix(reinterpret_cast<void*>(trapped), page, PROT_READ | PROT_WRITE) == 0, "the protection of the range could not be changed back");
    }
    Require(memory[Block] == 0x11, "the page lost its bytes");
    Require(GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(trapped, page), "the page could not be read-trapped again after the registry change");
    GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(trapped, page);
#else
    std::cout << "registry change over a read trap skipped, no read traps on this host\n";
#endif
}

int main(int argc, char** argv) {
    try {
        if (!WriteWatched()) {
            std::cout << "no write watching: skipped\n";
            return 77;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--read-trapped-check") {
            CheckReadTrappedPageIsReadable();
            std::cout << "read-trapped check test passed\n";
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--generation-wrap") {
            CheckGenerationWrap();
            std::cout << "generation wrap test passed\n";
            return 0;
        }
#if defined(__APPLE__) || defined(__linux__)
        if (argc == 2 && std::string_view(argv[1]) == "--import-over-read-traps") {
            CheckImportOverReadTraps();
            std::cout << "import over read traps test passed\n";
            return 0;
        }
#if defined(__linux__)
        if (argc == 2 && std::string_view(argv[1]) == "--import-keeps-read-traps") {
            CheckImportKeepsReadTraps();
            std::cout << "import keeps read traps test passed\n";
            return 0;
        }
#endif
#endif
        if (argc == 2 && std::string_view(argv[1]) == "--unwatch-neighbours") {
            CheckUnwatchReachesHostPageNeighbours();
            std::cout << "unwatch neighbours test passed\n";
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--untrapped-imports") {
            CheckImportUnderUntrappedAccess();
            CheckCpuStoresAcrossUntrappedImports();
            std::cout << "untrapped imports test passed\n";
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--import-touches") {
            CheckImportTouchesAreNotStores();
            std::cout << "import touches test passed\n";
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--store-over-read-trap") {
            CheckStoreOverReadTrappedPage();
            std::cout << "store over a read-trapped page test passed\n";
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--holder-store-resolver-waits") {
            CheckHolderStoreWhileResolverWaits();
            std::cout << "holder store while the resolver waits test passed\n";
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--held-open-page") {
            CheckHeldOpenPageTrappedAgain();
            std::cout << "held open page test passed\n";
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--registry-change-over-read-trap") {
            CheckRegistryChangeOverReadTrap();
            std::cout << "registry change over a read trap test passed\n";
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--mark-order") {
            CheckMarkPossiblyWrittenOrder();
            std::cout << "mark order test passed\n";
            return 0;
        }
        const std::vector<std::pair<const char*, void (*)()>> checks{
            {"CheckSharedBlock", &CheckSharedBlock},
            {"CheckStoredOverUsesPageEvidence", &CheckStoredOverUsesPageEvidence},
            {"CheckDriverStoredOver", &CheckDriverStoredOver},
            {"CheckRepeatedNeighbourStores", &CheckRepeatedNeighbourStores},
            {"CheckStoredAllSince", &CheckStoredAllSince},
            {"CheckSharedBlockProofs", &CheckSharedBlockProofs},
            {"CheckRepeatedPossibleStores", &CheckRepeatedPossibleStores},
            {"CheckOwnStore", &CheckOwnStore},
            {"CheckGpuWriteNotListed", &CheckGpuWriteNotListed},
            {"CheckUnwatch", &CheckUnwatch},
            {"CheckNewestStamp", &CheckNewestStamp},
            {"CheckPartlyWatchedStore", &CheckPartlyWatchedStore},
            {"CheckWatchOverlaps", &CheckWatchOverlaps},
            {"CheckWatchedMiddleStore", &CheckWatchedMiddleStore},
            {"CheckCoarseRuns", &CheckCoarseRuns},
            {"CheckVersionRanges", &CheckVersionRanges},
            {"CheckCollectBoundaries", &CheckCollectBoundaries},
            {"CheckImportWindow", &CheckImportWindow},
            {"CheckImportWindowTouchIsNotAStore", &CheckImportWindowTouchIsNotAStore},
            {"CheckImportWindowZeroPages", &CheckImportWindowZeroPages},
            {"CheckImportWindowOtherThread", &CheckImportWindowOtherThread},
            {"CheckImportWindowOverUnwatchedBlock", &CheckImportWindowOverUnwatchedBlock},
            {"CheckImportWindowAcrossThreads", &CheckImportWindowAcrossThreads},
#if defined(__linux__)
            {"CheckImportWindowOverAlias", &CheckImportWindowOverAlias},
            {"CheckWriteAfterFreshReport", &CheckWriteAfterFreshReport},
            {"CheckLinkDuringCollect", &CheckLinkDuringCollect},
#endif
            {"CheckStoreAcrossImports", &CheckStoreAcrossImports},
            {"CheckImportWindowFootprint", &CheckImportWindowFootprint},
            {"CheckUnwatchedImport", &CheckUnwatchedImport},
            {"CheckImportWalkUnwatchHooks", &CheckImportWalkUnwatchHooks},
            {"CheckImportWalkHookKeepsLaterWindows", &CheckImportWalkHookKeepsLaterWindows},
            {"CheckUnwatchHooks", &CheckUnwatchHooks},
            {"CheckCommittedRanges", &CheckCommittedRanges},
            {"CheckAdoptLatestEpoch", &CheckAdoptLatestEpoch},
            {"CheckOwnStoreImages", &CheckOwnStoreImages},
        };
        std::size_t failed = 0;
        for (const auto& [name, check] : checks) {
            try {
                check();
            } catch (const std::exception& error) {
                ++failed;
                std::cerr << name << " failed: " << error.what() << "\n";
            }
        }
        if (failed != 0) throw std::runtime_error(std::to_string(failed) + " of " + std::to_string(checks.size()) + " checks failed");
    } catch (const std::exception& error) {
        std::cerr << "write tracking test failed: " << error.what() << "\n";
        return 1;
    }
    std::cout << "write tracking tests passed\n";
    return 0;
}
