#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_GUESTARENA_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_GUESTARENA_HPP

#include <cstddef>
#include <cstdint>


namespace GuestArena {

#ifdef ANYPS5_ENABLE_ASAN
inline constexpr std::uintptr_t GuestAddressOffset = 0x0000100000000000ull;
#else
inline constexpr std::uintptr_t GuestAddressOffset = 0;
#endif

#ifdef ANYPS5_ENABLE_TSAN
inline constexpr std::uintptr_t MapperWindowStart = 0x00007E8000000000ull;
#else
inline constexpr std::uintptr_t MapperWindowStart = 0x0000080000000000ull + GuestAddressOffset;
#endif
inline constexpr std::size_t MapperWindowBytes = std::size_t{512} << 30;

using SharedBackingResolver = bool (*)(std::uintptr_t address, std::size_t bytes, int* file, std::uint64_t* offset);
using SharedBackingWriter = bool (*)(std::uintptr_t address, const void* source, std::size_t bytes);
using SharedBackingHostFallback = bool (*)(std::uintptr_t address, std::size_t bytes);
struct SharedBackingRun {
    std::uint64_t offset;
    std::size_t bytes;
};
using SharedBackingRunsResolver = bool (*)(std::uintptr_t address, std::size_t bytes, int* file, SharedBackingRun* runs, std::size_t capacity, std::size_t* count);

extern "C" {

bool GuestArenaAvailable_nid_postfix();
bool GuestArenaContains_nid_postfix(const void* pointer, std::size_t bytes);
void* GuestArenaAllocate_nid_postfix(std::size_t bytes, std::size_t alignment);
void* GuestArenaAllocateAtOrAbove_nid_postfix(std::uintptr_t hint, std::size_t bytes, std::size_t alignment);
void* GuestArenaAllocateFromHint_nid_postfix(std::uintptr_t hint, std::size_t bytes, std::size_t alignment);
std::uintptr_t GuestArenaHighestFree_nid_no_patch(std::size_t bytes, std::size_t alignment);
bool GuestArenaNextUsed_nid_no_patch(std::uintptr_t address, std::uintptr_t* start, std::uintptr_t* end);
void GuestArenaMarkUsed_nid_postfix(const void* pointer, std::size_t bytes);
void GuestArenaRelease_nid_postfix(const void* pointer, std::size_t bytes);
// The reserved range, and whether it was reserved with page write watching (Windows MEM_WRITE_WATCH).
void GuestArenaRange_nid_postfix(std::uintptr_t* base, std::size_t* bytes);
bool GuestArenaWriteWatched_nid_postfix();
void GuestArenaMapperWindow_nid_no_patch(std::uintptr_t* base, std::size_t* bytes, int* error);
bool GuestArenaMapperOnly_nid_no_patch(const void* pointer, std::size_t bytes);
void GuestArenaBeginMapperAccess_nid_no_patch();
void GuestArenaEndMapperAccess_nid_no_patch();
void GuestArenaRequireMapperAccess_nid_no_patch(const void* pointer, std::size_t bytes);
bool GuestArenaFixedTarget_nid_no_patch(const void* pointer, std::size_t bytes);
void GuestArenaSetProtection_nid_postfix(std::uintptr_t address, std::size_t bytes, std::uint32_t protection);
void GuestArenaCommit_nid_postfix(void* pointer, std::size_t bytes, std::uint32_t protection, std::size_t granule);
void GuestArenaReset_nid_postfix(void* pointer, std::size_t bytes);
void GuestArenaSetAccessObserver_nid_postfix(void (*callback)(std::uintptr_t address, std::size_t bytes));
void GuestArenaSetSharedBacking_nid_postfix(SharedBackingResolver resolver);
void GuestArenaSetSharedBackingWriter_nid_no_patch(SharedBackingWriter writer);
bool GuestArenaWriteSharedBacking_nid_no_patch(std::uintptr_t address, const void* source, std::size_t bytes);
bool GuestArenaSharedBacking_nid_postfix(std::uintptr_t address, std::size_t bytes, int* file, std::uint64_t* offset);
void GuestArenaSetSharedBackingRuns_nid_postfix(SharedBackingRunsResolver resolver);
bool GuestArenaSharedBackingRuns_nid_postfix(std::uintptr_t address, std::size_t bytes, int* file, SharedBackingRun* runs, std::size_t capacity, std::size_t* count);
void GuestArenaSetSharedBackingHostFallback_nid_no_patch(SharedBackingHostFallback fallback);
bool GuestArenaSharedBackingHostFallback_nid_no_patch(std::uintptr_t address, std::size_t bytes);
bool GuestArenaOverlapsHostRegion_nid_no_patch(std::uintptr_t address, std::size_t bytes);
void GuestArenaReleaseHostRegion_nid_no_patch(const void* pointer, std::size_t bytes);
bool GuestArenaArmOwned_nid_no_patch(std::uintptr_t address, std::size_t bytes, std::uint64_t* words, std::size_t count, unsigned flags);
bool GuestArenaOwnedUnchanged_nid_no_patch(std::uintptr_t address, std::size_t bytes, const std::uint64_t* words, std::size_t count);
bool GuestArenaBeginHostWrite_nid_postfix(void* pointer, std::size_t bytes);
// A host write that leaves the bytes as they are (the GPU driver importing the range): no flush, which
// would take the write watch the importer already holds.
bool GuestArenaBeginImportWrite_nid_postfix(void* pointer, std::size_t bytes);
bool GuestArenaTryBeginHostWrite_nid_no_patch(void* pointer, std::size_t bytes);
void GuestArenaEndHostWrite_nid_postfix(void* pointer, std::size_t bytes);
// APS5_TRACE_HOST_WRITES: the newest host write (a kernel read into guest memory, 4 KiB or more)
// overlapping the range made at or after `sinceNs` (steady clock), for the GPU clobber trace.
bool GuestArenaHostWritesTraced_nid_postfix();
bool GuestArenaHostWriteSince_nid_postfix(std::uintptr_t address, std::size_t bytes, std::uint64_t sinceNs, std::uintptr_t* hitAddress, std::size_t* hitBytes, std::uint64_t* hitNs);
// Called before a host write (a kernel read into guest memory) lands: the GPU driver flushes the
// GPU writes still pending over the range there, so a late write-back cannot land over the data.
// APS5_NO_HOST_WRITE_FLUSH skips it.
void GuestArenaSetHostWriteHook_nid_no_patch(void (*hook)(std::uintptr_t address, std::size_t bytes));
void GuestArenaSetHostReadHook_nid_no_patch(void (*hook)(std::uintptr_t address, std::size_t bytes));
void GuestArenaPrepareHostRead_nid_no_patch(const void* pointer, std::size_t bytes);

}

class HostWrite {
public:
    struct Import {};
    struct TryTag {};
    static constexpr TryTag Try{};
    HostWrite(void* pointer, std::size_t bytes) : pointer(pointer), bytes(bytes), open(GuestArenaBeginHostWrite_nid_postfix(pointer, bytes)) {}
    HostWrite(void* pointer, std::size_t bytes, Import) : pointer(pointer), bytes(bytes), open(GuestArenaBeginImportWrite_nid_postfix(pointer, bytes)) {}
    HostWrite(void* pointer, std::size_t bytes, TryTag) : pointer(pointer), bytes(bytes), open(GuestArenaTryBeginHostWrite_nid_no_patch(pointer, bytes)) {}
    ~HostWrite() {
        if (open) GuestArenaEndHostWrite_nid_postfix(pointer, bytes);
    }
    HostWrite(const HostWrite&) = delete;
    HostWrite& operator=(const HostWrite&) = delete;
    bool Open() const { return open; }

private:
    void* pointer;
    std::size_t bytes;
    bool open;
};

class MapperAccess {
public:
    MapperAccess() { GuestArenaBeginMapperAccess_nid_no_patch(); }
    ~MapperAccess() { GuestArenaEndMapperAccess_nid_no_patch(); }
    MapperAccess(const MapperAccess&) = delete;
    MapperAccess& operator=(const MapperAccess&) = delete;
};


}

#endif
