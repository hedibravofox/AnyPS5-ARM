#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"
#include "prx/libc/include/HostRegionIndex.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstdint>
#include <exception>
#include <cerrno>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/mman.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>


namespace GuestArena {
namespace {

std::atomic<void (*)(std::uintptr_t, std::size_t)> hostWriteHook{nullptr};

std::atomic<void (*)(std::uintptr_t, std::size_t)> hostReadHook{nullptr};

std::atomic<void (*)(std::uintptr_t, std::size_t)> accessObserver{nullptr};

void noteAccess(const void* pointer, std::size_t bytes) {
    if (const auto callback = accessObserver.load(std::memory_order_acquire)) callback(reinterpret_cast<std::uintptr_t>(pointer), bytes);
}

constexpr std::uintptr_t GuestArenaOffset = GuestArena::GuestAddressOffset;
constexpr std::uintptr_t DefaultAllocationStart = 0x0000000200000000ull + GuestArenaOffset;
#ifdef __APPLE__
constexpr std::uintptr_t ArenaStart = DefaultAllocationStart;
#else
constexpr std::uintptr_t ArenaStart = GuestArenaOffset == 0 ? 0x10000ull : DefaultAllocationStart;
#endif
constexpr std::uintptr_t SystemReservedStart = 0x00000007FFFFC000ull + GuestArenaOffset;
constexpr std::uintptr_t SystemReservedEnd = 0x0000001000000000ull + GuestArenaOffset;
constexpr std::uintptr_t ApplicationAreaEnd = 0x000000FC00000000ull + GuestArenaOffset;

#ifdef __EMSCRIPTEN__
constexpr std::size_t EmscriptenArenaAlignment = std::size_t{1} << 32;
constexpr std::size_t EmscriptenArenaBytes = std::size_t{8} << 30;
#endif

std::uintptr_t alignUp(std::uintptr_t value, std::size_t alignment) {
    return (value + alignment - 1) & ~(static_cast<std::uintptr_t>(alignment) - 1);
}

bool Within(std::uintptr_t base, std::uintptr_t end, const void* pointer, std::size_t bytes) {
    const auto address = reinterpret_cast<std::uintptr_t>(pointer);
    return base != 0 && address >= base && bytes <= end - base && address - base <= (end - base) - bytes;
}

thread_local unsigned mapperAccessDepth = 0;

class Arena {
public:
    static Arena& Get() {
        static auto* arena = new Arena;
        return *arena;
    }

    bool Available() const {
        return _base != 0;
    }

    bool Contains(const void* pointer, std::size_t bytes) const {
        return Within(_base, _end, pointer, bytes) || InMapperWindow(pointer, bytes);
    }

    bool InUserWindow(const void* pointer, std::size_t bytes) const {
        return Within(_base, _end, pointer, bytes);
    }

    bool InMapperWindow(const void* pointer, std::size_t bytes) const {
        return Within(_mapperBase, _mapperEnd, pointer, bytes);
    }

    static bool OverlapsMapperWindow(const void* pointer, std::size_t bytes) {
        const auto address = reinterpret_cast<std::uintptr_t>(pointer);
        if (bytes > std::numeric_limits<std::uintptr_t>::max() - address || address >= MapperWindowStart + MapperWindowBytes) return false;
        return bytes > MapperWindowStart - std::min(address, MapperWindowStart);
    }

    std::uintptr_t MapperBase() const { return _mapperBase; }
    std::size_t MapperSize() const { return _mapperEnd - _mapperBase; }
    int MapperError() const { return _mapperError; }

    void* Allocate(std::size_t bytes, std::size_t alignment) {
        return AllocateAtOrAbove(0, bytes, alignment);
    }

    void* AllocateAtOrAbove(std::uintptr_t hint, std::size_t bytes, std::size_t alignment) {
        RequireAllocatable(alignment);
        std::lock_guard lock(_lock);
        if (hint >= _end) throw std::runtime_error("mapping address hint is above the guest address space arena");
        return Claim(FindAtOrAbove(hint, bytes, alignment), bytes, hint == 0 ? "an allocation" : "an allocation at or above the hint", hint, alignment);
    }

    void* AllocateFromHint(std::uintptr_t hint, std::size_t bytes, std::size_t alignment) {
        RequireAllocatable(alignment);
        std::lock_guard lock(_lock);
        auto candidate = hint >= _end ? 0 : InsideSealedRegion(hint) ? HighestFreeLocked(bytes, alignment, hint) : FindAtOrAbove(hint, bytes, alignment);
        if (candidate == 0 && hint > _base) candidate = FindAtOrAbove(hint < DefaultAllocationStart ? _base : DefaultAllocationStart, bytes, alignment);
        return Claim(candidate, bytes, hint == 0 ? "an allocation" : "an allocation from the hint", hint, alignment);
    }

    std::uintptr_t HighestFree(std::size_t bytes, std::size_t alignment) {
        if (_base == 0) throw std::runtime_error("guest address space arena is unavailable");
        if (bytes == 0 || alignment == 0 || (alignment & (alignment - 1)) != 0) throw std::invalid_argument("invalid guest arena window");
        std::lock_guard lock(_lock);
        return HighestFreeLocked(bytes, alignment, _base);
    }

    bool InsideSealedRegion(std::uintptr_t address) const {
        if (address >= SystemReservedStart && address < SystemReservedEnd) return false;
        return std::any_of(_sealedRegions.begin(), _sealedRegions.end(), [&](const auto& region) { return address >= region.first && address < region.second; });
    }

    std::uintptr_t HighestFreeLocked(std::size_t bytes, std::size_t alignment, std::uintptr_t floor) const {
        auto limit = _end;
        while (limit >= floor && bytes <= limit - floor) {
            const auto candidate = (limit - bytes) & ~(alignment - 1);
            if (candidate < floor) break;
            const auto next = _used.lower_bound(candidate + bytes);
            if (next == _used.begin() || std::prev(next)->second <= candidate) return candidate;
            limit = std::prev(next)->first;
        }
        return 0;
    }

    bool NextUsed(std::uintptr_t address, std::uintptr_t* start, std::uintptr_t* end) {
        std::lock_guard lock(_lock);
        auto it = _used.upper_bound(address);
        if (it != _used.begin() && std::prev(it)->second > address) --it;
        if (it == _used.end()) return false;
        *start = it->first;
        *end = it->second;
        return true;
    }

    bool MarkUsedForCommit(const void* pointer, std::size_t bytes) {
        std::lock_guard lock(_lock);
        const auto start = reinterpret_cast<std::uintptr_t>(pointer);
        const auto end = start + bytes;
        const auto exact = _used.find(start);
        if (exact != _used.end() && exact->second >= end) return false;
        const auto next = _used.lower_bound(start);
        if ((next != _used.end() && next->first < end) || (next != _used.begin() && std::prev(next)->second > start)) {
            char message[160];
            std::snprintf(message, sizeof(message), "guest arena commit 0x%llx+0x%zx overlaps a used range", static_cast<unsigned long long>(start), bytes);
            throw std::runtime_error(message);
        }
        _used.emplace(start, end);
        return true;
    }

    void MarkUsed(const void* pointer, std::size_t bytes) {
        std::lock_guard lock(_lock);
        const auto start = reinterpret_cast<std::uintptr_t>(pointer);
        const auto next = _used.lower_bound(start);
        if ((next != _used.end() && next->first < start + bytes) || (next != _used.begin() && std::prev(next)->second > start)) {
            char message[160];
            std::snprintf(message, sizeof(message), "fixed guest mapping 0x%llx+0x%zx overlaps %s", static_cast<unsigned long long>(start), bytes, OverlapsHostRegion(start, bytes) ? "a host region in the guest arena" : "a guest arena range");
            throw std::runtime_error(message);
        }
        _used.emplace(start, start + bytes);
    }

    void Release(const void* pointer, std::size_t bytes) {
        std::lock_guard lock(_lock);
        const auto start = reinterpret_cast<std::uintptr_t>(pointer);
        const auto end = start + bytes;
#ifdef __EMSCRIPTEN__
        NoteDirtyLocked(start, end);
#endif
        _occupiedPrefixEnd = std::min(_occupiedPrefixEnd, std::max(_base, start));
        _occupiedDefaultPrefixEnd = std::min(_occupiedDefaultPrefixEnd, std::max(DefaultAllocationStart, start));
        auto it = _used.upper_bound(start);
        if (it != _used.begin()) --it;
        while (it != _used.end() && it->first < end) {
            const auto rangeStart = it->first;
            const auto rangeEnd = it->second;
            if (rangeEnd <= start) {
                ++it;
                continue;
            }
            it = _used.erase(it);
            if (rangeStart < start) _used.emplace(rangeStart, start);
            if (rangeEnd > end) _used.emplace(end, rangeEnd);
        }
        for (const auto& [holeStart, holeEnd] : _holes) {
            if (holeStart < end && start < holeEnd) _used.emplace(holeStart, holeEnd);
        }
    }

private:
    Arena() {
#if defined(__EMSCRIPTEN__)
        void* const region = std::aligned_alloc(EmscriptenArenaAlignment, EmscriptenArenaBytes);
        if (region == nullptr) throw std::runtime_error("guest arena: cannot reserve the guest range in WebAssembly memory");
        _base = reinterpret_cast<std::uintptr_t>(region);
        _end = _base + EmscriptenArenaBytes;
#elif defined(__linux__) || defined(__APPLE__)
        SeedHostUsedRanges();
#endif
    }

    void RecordMapperWindow(bool reserved, int error) {
        _mapperError = error;
        if (!reserved) return;
        _mapperBase = MapperWindowStart;
        _mapperEnd = MapperWindowStart + MapperWindowBytes;
    }

#if defined(__linux__)
    static std::vector<std::pair<std::uintptr_t, std::uintptr_t>> HostMappings() {
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> mappings;
        std::ifstream maps("/proc/self/maps");
        if (!maps.is_open()) throw std::runtime_error("guest arena: cannot open /proc/self/maps");
        std::string line;
        while (std::getline(maps, line)) {
            std::istringstream fields(line);
            std::uintptr_t begin = 0, end = 0;
            char dash = 0;
            if (!(fields >> std::hex >> begin >> dash >> end) || dash != '-' || end <= begin) throw std::runtime_error("guest arena: malformed /proc/self/maps line: " + line);
            mappings.emplace_back(begin, end);
        }
        return mappings;
    }

    static int ReserveNoReplace(std::uintptr_t address, std::size_t bytes) {
        void* const wanted = reinterpret_cast<void*>(address);
        void* const placed = mmap(wanted, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
        if (placed == wanted) return 0;
        if (placed == MAP_FAILED) return errno;
        munmap(placed, bytes);
        return EINVAL;
    }
#elif defined(__APPLE__)
    static std::vector<std::pair<std::uintptr_t, std::uintptr_t>> HostMappings(std::vector<std::pair<std::uintptr_t, std::uintptr_t>>* sealed = nullptr) {
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> mappings;
        mach_vm_address_t address = ArenaStart;
        while (address < ApplicationAreaEnd) {
            mach_vm_size_t size = 0;
            vm_region_basic_info_data_64_t info{};
            mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
            mach_port_t object = MACH_PORT_NULL;
            const kern_return_t result = mach_vm_region(mach_task_self(), &address, &size, VM_REGION_BASIC_INFO_64, reinterpret_cast<vm_region_info_t>(&info), &count, &object);
            if (result == KERN_INVALID_ADDRESS) break;
            if (result != KERN_SUCCESS) throw std::runtime_error("guest arena: mach_vm_region failed");
            mappings.emplace_back(static_cast<std::uintptr_t>(address), static_cast<std::uintptr_t>(address + size));
            if (sealed != nullptr && info.max_protection == VM_PROT_NONE) sealed->push_back(mappings.back());
            address += size;
        }
        return mappings;
    }

    static int ReserveNoReplace(std::uintptr_t address, std::size_t bytes) {
        mach_vm_address_t wanted = address;
        const kern_return_t result = mach_vm_map(mach_task_self(), &wanted, bytes, 0, VM_FLAGS_FIXED, MEMORY_OBJECT_NULL, 0, FALSE, VM_PROT_NONE, VM_PROT_ALL, VM_INHERIT_DEFAULT);
        if (result == KERN_SUCCESS) return 0;
        return result == KERN_NO_SPACE ? EEXIST : ENOMEM;
    }
#endif

#if defined(__linux__) || defined(__APPLE__)
#ifdef __APPLE__
    static void ReleaseReservedWindow() {
        const auto* window = getsegbyname("__APS5WIN");
        if (window == nullptr || window->vmsize == 0) return;
        for (std::uint32_t index = 0; index < _dyld_image_count(); ++index) {
            const auto* header = _dyld_get_image_header(index);
            if (header == nullptr || header->filetype != MH_EXECUTE) continue;
            const auto start = static_cast<std::uintptr_t>(window->vmaddr) + static_cast<std::uintptr_t>(_dyld_get_image_vmaddr_slide(index));
            if (munmap(reinterpret_cast<void*>(start), window->vmsize) != 0)
                throw std::system_error(errno, std::system_category(), "guest arena: cannot release the window the executable reserves for the guest");
            return;
        }
        throw std::runtime_error("guest arena: no main executable among the loaded images");
    }
#endif

    void SeedHostUsedRanges() {
#ifdef __APPLE__
        ReleaseReservedWindow();
        for (const auto& [begin, end] : HostMappings(&_sealedRegions)) {
#else
        for (const auto& [begin, end] : HostMappings()) {
#endif
            if (end <= ArenaStart || begin >= ApplicationAreaEnd) continue;
            const auto first = std::max(begin, ArenaStart);
            const auto last = std::min(end, ApplicationAreaEnd);
            _used.emplace(first, last);
            _hostRegions.emplace_back(first, last);
        }
        _used.emplace(SystemReservedStart, SystemReservedEnd);
        _hostRegions.emplace_back(SystemReservedStart, SystemReservedEnd);
        ReserveFreeRanges();
        _base = ArenaStart;
        _end = ApplicationAreaEnd;
        const int mapperError = ReserveNoReplace(MapperWindowStart, MapperWindowBytes);
        RecordMapperWindow(mapperError == 0, mapperError);
    }

    static void TryReserve(std::vector<std::pair<std::uintptr_t, std::uintptr_t>>& occupied, std::uintptr_t from, std::uintptr_t to) {
        constexpr std::uintptr_t kChunk = 1ULL << 30;
        for (std::uintptr_t cursor = from; cursor < to; cursor += kChunk) {
            const auto end = std::min(cursor + kChunk, to);
            const int failed = ReserveNoReplace(cursor, end - cursor);
            if (failed == 0) continue;
            if (failed != EEXIST) {
                if (cursor < DefaultAllocationStart && (failed == EACCES || failed == EPERM)) {
                    occupied.emplace_back(cursor, end);
                    continue;
                }
                char message[128];
                std::snprintf(message, sizeof(message), "guest arena: cannot reserve 0x%llx+0x%llx",
                    static_cast<unsigned long long>(cursor), static_cast<unsigned long long>(end - cursor));
                throw std::system_error(failed, std::system_category(), message);
            }
            occupied.emplace_back(cursor, end);
        }
    }

    void ReserveFreeRanges() {
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> occupied;
        std::uintptr_t cursor = ArenaStart;
        for (const auto& [usedStart, usedEnd] : _used) {
            if (usedStart > ApplicationAreaEnd) break;
            if (usedStart > cursor) TryReserve(occupied, cursor, std::min(usedStart, ApplicationAreaEnd));
            if (usedEnd > cursor) cursor = usedEnd;
            if (cursor >= ApplicationAreaEnd) break;
        }
        if (cursor < ApplicationAreaEnd) TryReserve(occupied, cursor, ApplicationAreaEnd);
        for (const auto& [from, to] : occupied) {
            _used.emplace(from, to);
            _hostRegions.emplace_back(from, to);
        }
    }
#endif

#ifdef __EMSCRIPTEN__
    void NoteDirtyLocked(std::uintptr_t start, std::uintptr_t end) {
        auto it = _dirty.upper_bound(start);
        if (it != _dirty.begin() && std::prev(it)->second >= start) --it;
        while (it != _dirty.end() && it->first <= end) {
            start = std::min(start, it->first);
            end = std::max(end, it->second);
            it = _dirty.erase(it);
        }
        _dirty.emplace(start, end);
    }

public:
    void NoteDirty(const void* pointer, std::size_t bytes) {
        std::lock_guard lock(_lock);
        const auto start = reinterpret_cast<std::uintptr_t>(pointer);
        NoteDirtyLocked(start, start + bytes);
    }

    void ZeroDirty(void* pointer, std::size_t bytes) {
        std::lock_guard lock(_lock);
        const auto start = reinterpret_cast<std::uintptr_t>(pointer);
        const auto end = start + bytes;
        auto it = _dirty.upper_bound(start);
        if (it != _dirty.begin() && std::prev(it)->second > start) --it;
        while (it != _dirty.end() && it->first < end) {
            const auto [dirtyStart, dirtyEnd] = *it;
            const auto first = std::max(dirtyStart, start);
            const auto last = std::min(dirtyEnd, end);
            std::memset(reinterpret_cast<void*>(first), 0, last - first);
            it = _dirty.erase(it);
            if (dirtyStart < first) _dirty.emplace(dirtyStart, first);
            if (dirtyEnd > last) it = _dirty.emplace(last, dirtyEnd).first;
        }
    }

private:
    std::map<std::uintptr_t, std::uintptr_t> _dirty;
#endif

    std::mutex _lock;
    std::map<std::uintptr_t, std::uintptr_t> _used;
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> _holes;
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> _hostRegions;
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> _sealedRegions;
    HostRegionIndex _hostIndex;
    void RequireAllocatable(std::size_t alignment) const {
        if (_base == 0) throw std::runtime_error("guest address space arena is unavailable");
        if (alignment == 0 || (alignment & (alignment - 1)) != 0) throw std::invalid_argument("invalid guest arena alignment");
    }

    std::uintptr_t FindAtOrAbove(std::uintptr_t hint, std::size_t bytes, std::size_t alignment) {
        const auto first = hint == 0 ? DefaultAllocationStart : std::max(_base, hint);
        auto& prefixEnd = first >= DefaultAllocationStart ? _occupiedDefaultPrefixEnd : _occupiedPrefixEnd;
        std::uintptr_t candidate = alignUp(bytes == 0 ? first : std::max(prefixEnd, first), alignment);
        auto it = _used.upper_bound(candidate);
        if (it != _used.begin() && std::prev(it)->second > candidate) --it;
        for (; it != _used.end(); ++it) {
            const auto& [start, end] = *it;
            if (candidate <= _end && bytes <= _end - candidate && candidate + bytes <= start) break;
            if (start <= prefixEnd) prefixEnd = std::max(prefixEnd, end);
            candidate = std::max(candidate, alignUp(end, alignment));
        }
        if (candidate > _end || bytes > _end - candidate) return 0;
        return candidate;
    }

    void* Claim(std::uintptr_t candidate, std::size_t bytes, const char* request, std::uintptr_t hint, std::size_t alignment) {
        if (candidate == 0) ThrowExhausted(request, hint, bytes, alignment);
        _used.emplace(candidate, candidate + bytes);
        return reinterpret_cast<void*>(candidate);
    }

    static std::uintptr_t MergedBytes(std::vector<std::pair<std::uintptr_t, std::uintptr_t>> ranges, std::uintptr_t base, std::uintptr_t end) {
        std::sort(ranges.begin(), ranges.end());
        std::uintptr_t total = 0;
        std::uintptr_t cursor = base;
        for (const auto& [rangeStart, rangeEnd] : ranges) {
            const auto first = std::max(std::clamp(rangeStart, base, end), cursor);
            const auto last = std::clamp(rangeEnd, base, end);
            if (last <= first) continue;
            total += last - first;
            cursor = last;
        }
        return total;
    }

    [[noreturn]] void ThrowExhausted(const char* request, std::uintptr_t hint, std::size_t bytes, std::size_t alignment) const {
        std::uintptr_t cursor = _base;
        std::uintptr_t covered = 0;
        std::uintptr_t largestFree = 0;
        std::uintptr_t largestFreeStart = 0;
        std::uintptr_t largestGuest = 0;
        std::uintptr_t largestGuestStart = 0;
        std::size_t guestRanges = 0;
        const auto noteFree = [&](std::uintptr_t start, std::uintptr_t end) {
            if (end > start && end - start > largestFree) {
                largestFree = end - start;
                largestFreeStart = start;
            }
        };
        for (const auto& [rangeStart, rangeEnd] : _used) {
            const auto first = std::clamp(rangeStart, _base, _end);
            const auto last = std::clamp(rangeEnd, _base, _end);
            if (first > cursor) noteFree(cursor, first);
            if (last > std::max(first, cursor)) covered += last - std::max(first, cursor);
            cursor = std::max(cursor, last);
            if (last > first && !OverlapsHostRegion(first, last - first)) {
                ++guestRanges;
                if (last - first > largestGuest) {
                    largestGuest = last - first;
                    largestGuestStart = first;
                }
            }
        }
        if (_end > cursor) noteFree(cursor, _end);
        const auto host = std::min(covered, MergedBytes(_hostRegions, _base, _end));
        char message[512];
        std::snprintf(message, sizeof(message),
            "guest address space arena exhausted: no room for %s of 0x%zx bytes aligned 0x%zx (hint 0x%llx); largest free block 0x%llx at 0x%llx; "
            "arena 0x%llx-0x%llx holds 0x%llx free, 0x%llx host or unmappable, 0x%llx guest in %zu ranges (largest 0x%llx at 0x%llx)",
            request, bytes, alignment, static_cast<unsigned long long>(hint),
            static_cast<unsigned long long>(largestFree), static_cast<unsigned long long>(largestFreeStart),
            static_cast<unsigned long long>(_base), static_cast<unsigned long long>(_end),
            static_cast<unsigned long long>((_end - _base) - covered), static_cast<unsigned long long>(host),
            static_cast<unsigned long long>(covered - host), guestRanges,
            static_cast<unsigned long long>(largestGuest), static_cast<unsigned long long>(largestGuestStart));
        std::fprintf(stderr, "[memory] %s\n", message);
        throw std::runtime_error(message);
    }

    std::uintptr_t _base = 0;
    std::uintptr_t _end = 0;
    std::uintptr_t _mapperBase = 0;
    std::uintptr_t _mapperEnd = 0;
    int _mapperError = 0;
    std::uintptr_t _occupiedPrefixEnd = ArenaStart;
    std::uintptr_t _occupiedDefaultPrefixEnd = DefaultAllocationStart;
    bool _writeWatched = false;

public:
    std::uintptr_t Base() const { return _base; }
    std::size_t Size() const { return _end - _base; }
    bool WriteWatched() const { return _writeWatched; }
    bool OverlapsHostRegion(std::uintptr_t start, std::size_t bytes) const {
        return _hostIndex.Overlaps(_hostRegions, start, bytes);
    }
    const std::vector<std::pair<std::uintptr_t, std::uintptr_t>>& HostRegions() const { return _hostRegions; }
    bool HostRegionIndexActive() const { return _hostIndex.Active(); }

    void ReleaseHostRegion(const void* pointer, std::size_t bytes) {
#ifdef __EMSCRIPTEN__
        throw std::runtime_error("guest arena: host region release is unsupported in WebAssembly");
#else
        Release(pointer, bytes);
        std::lock_guard lock(_lock);
        const auto start = reinterpret_cast<std::uintptr_t>(pointer);
        const auto end = start + bytes;
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> kept;
        for (const auto& [regionStart, regionEnd] : _hostRegions) {
            if (regionEnd <= start || regionStart >= end) {
                kept.emplace_back(regionStart, regionEnd);
                continue;
            }
            if (regionStart < start) kept.emplace_back(regionStart, start);
            if (regionEnd > end) kept.emplace_back(end, regionEnd);
        }
        _hostRegions = std::move(kept);
        static_cast<void>(ReserveNoReplace(start, bytes));
#endif
    }
};

const bool g_reserved = (Arena::Get(), true);

}

bool GuestArenaAvailable_nid_postfix() {
    return Arena::Get().Available();
}

bool GuestArenaContains_nid_postfix(const void* pointer, std::size_t bytes) {
    return Arena::Get().Contains(pointer, bytes);
}

void* GuestArenaAllocate_nid_postfix(std::size_t bytes, std::size_t alignment) {
    return Arena::Get().Allocate(bytes, alignment);
}

void* GuestArenaAllocateAtOrAbove_nid_postfix(std::uintptr_t hint, std::size_t bytes, std::size_t alignment) {
    return Arena::Get().AllocateAtOrAbove(hint, bytes, alignment);
}

void* GuestArenaAllocateFromHint_nid_postfix(std::uintptr_t hint, std::size_t bytes, std::size_t alignment) {
    return Arena::Get().AllocateFromHint(hint, bytes, alignment);
}

std::uintptr_t GuestArenaHighestFree_nid_no_patch(std::size_t bytes, std::size_t alignment) {
    return Arena::Get().HighestFree(bytes, alignment);
}

bool GuestArenaNextUsed_nid_no_patch(std::uintptr_t address, std::uintptr_t* start, std::uintptr_t* end) {
    return Arena::Get().NextUsed(address, start, end);
}

void GuestArenaMarkUsed_nid_postfix(const void* pointer, std::size_t bytes) {
    Arena::Get().MarkUsed(pointer, bytes);
}

void GuestArenaRelease_nid_postfix(const void* pointer, std::size_t bytes) {
    Arena::Get().Release(pointer, bytes);
}

void GuestArenaRange_nid_postfix(std::uintptr_t* base, std::size_t* bytes) {
    *base = Arena::Get().Base();
    *bytes = Arena::Get().Size();
}

void GuestArenaMapperWindow_nid_no_patch(std::uintptr_t* base, std::size_t* bytes, int* error) {
    *base = Arena::Get().MapperBase();
    *bytes = Arena::Get().MapperSize();
    *error = Arena::Get().MapperError();
}

bool GuestArenaMapperOnly_nid_no_patch(const void* pointer, std::size_t bytes) {
    return mapperAccessDepth == 0 && Arena::OverlapsMapperWindow(pointer, bytes);
}

void GuestArenaBeginMapperAccess_nid_no_patch() {
    ++mapperAccessDepth;
}

void GuestArenaEndMapperAccess_nid_no_patch() {
    --mapperAccessDepth;
}

void GuestArenaRequireMapperAccess_nid_no_patch(const void* pointer, std::size_t bytes) {
    if (!GuestArenaMapperOnly_nid_no_patch(pointer, bytes)) return;
    char message[160];
    std::snprintf(message, sizeof(message), "a title's fixed mapping 0x%llx+0x%zx inside the AMM virtual address range", static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(pointer)), bytes);
    NotImplemented_nid_no_patch(message);
}

bool GuestArenaFixedTarget_nid_no_patch(const void* pointer, std::size_t bytes) {
    GuestArenaRequireMapperAccess_nid_no_patch(pointer, bytes);
    const auto& arena = Arena::Get();
    return arena.InUserWindow(pointer, bytes) || (mapperAccessDepth != 0 && arena.InMapperWindow(pointer, bytes));
}

namespace {

std::invalid_argument OutsideArena(const char* operation, const void* pointer, std::size_t bytes) {
    char message[128];
    std::snprintf(message, sizeof(message), "%s 0x%llx+0x%zx outside the guest arena", operation, static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(pointer)), bytes);
    return std::invalid_argument(message);
}

}


#if defined(__linux__) || defined(__APPLE__)
namespace {
int PosixProtection(std::uint32_t windowsProtection) {
    switch (windowsProtection) {
    case 0x01: return PROT_NONE;
    case 0x02: return PROT_READ;
    case 0x04: return PROT_READ | PROT_WRITE;
    case 0x08: return PROT_READ | PROT_WRITE;
    case 0x10: return PROT_EXEC;
    case 0x20: return PROT_READ | PROT_EXEC;
    case 0x40: return PROT_READ | PROT_WRITE | PROT_EXEC;
    default: throw std::runtime_error("guest arena: unmapped protection value");
    }
}

void* PlaceAt(void* pointer, std::size_t bytes, std::uint32_t protection) {
    return mmap(pointer, bytes, PosixProtection(protection), MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
}
}
#endif

#if defined(__linux__) || defined(__APPLE__)
void GuestArenaSetProtection_nid_postfix(std::uintptr_t address, std::size_t bytes, std::uint32_t protection) {
    if (!Arena::Get().Contains(reinterpret_cast<void*>(address), bytes)) throw OutsideArena("set protection", reinterpret_cast<void*>(address), bytes);
#if defined(__APPLE__) || defined(__linux__)
    if (const int error = GuestWriteWatch::GuestWriteWatchProtect_nid_postfix(reinterpret_cast<void*>(address), bytes, PosixProtection(protection)); error != 0)
        throw std::system_error(error, std::generic_category(), "guest arena protection failed");
#else
    if (mprotect(reinterpret_cast<void*>(address), bytes, PosixProtection(protection)) != 0)
        throw std::system_error(errno, std::generic_category(), "guest arena protection failed");
#endif
    noteAccess(reinterpret_cast<const void*>(address), bytes);
}

void GuestArenaCommit_nid_postfix(void* pointer, std::size_t bytes, std::uint32_t protection, std::size_t granule) {
    (void)granule;
    if (!Arena::Get().Contains(pointer, bytes)) throw OutsideArena("commit", pointer, bytes);
    const bool marked = Arena::Get().MarkUsedForCommit(pointer, bytes);
    try {
        if (PlaceAt(pointer, bytes, protection) == MAP_FAILED) throw std::system_error(errno, std::generic_category(), "guest arena commit failed");
    } catch (...) {
        if (marked) Arena::Get().Release(pointer, bytes);
        throw;
    }
    noteAccess(pointer, bytes);
}

void GuestArenaReset_nid_postfix(void* pointer, std::size_t bytes) {
    if (!Arena::Get().Contains(pointer, bytes)) throw OutsideArena("reset", pointer, bytes);
    if (PlaceAt(pointer, bytes, 0x01) == MAP_FAILED) throw std::system_error(errno, std::generic_category(), "guest arena reset failed");
}
#elif defined(__EMSCRIPTEN__)
void GuestArenaSetProtection_nid_postfix(std::uintptr_t address, std::size_t bytes, std::uint32_t protection) {
    static_cast<void>(protection);
    if (!Arena::Get().Contains(reinterpret_cast<void*>(address), bytes)) throw OutsideArena("set protection", reinterpret_cast<void*>(address), bytes);
}

void GuestArenaCommit_nid_postfix(void* pointer, std::size_t bytes, std::uint32_t protection, std::size_t granule) {
    static_cast<void>(protection);
    static_cast<void>(granule);
    if (!Arena::Get().Contains(pointer, bytes)) throw OutsideArena("commit", pointer, bytes);
    Arena::Get().MarkUsedForCommit(pointer, bytes);
    Arena::Get().ZeroDirty(pointer, bytes);
}

void GuestArenaReset_nid_postfix(void* pointer, std::size_t bytes) {
    if (!Arena::Get().Contains(pointer, bytes)) throw OutsideArena("reset", pointer, bytes);
    Arena::Get().NoteDirty(pointer, bytes);
}
#endif

bool GuestArenaArmOwned_nid_no_patch(std::uintptr_t address, std::size_t bytes, std::uint64_t* words, std::size_t count, unsigned flags) {
    static_cast<void>(address);
    static_cast<void>(bytes);
    static_cast<void>(words);
    static_cast<void>(count);
    static_cast<void>(flags);
    return false;
}

bool GuestArenaOwnedUnchanged_nid_no_patch(std::uintptr_t address, std::size_t bytes, const std::uint64_t* words, std::size_t count) {
    static_cast<void>(address);
    static_cast<void>(bytes);
    static_cast<void>(words);
    static_cast<void>(count);
    return false;
}

bool GuestArenaWriteWatched_nid_postfix() {
    return Arena::Get().WriteWatched();
}

namespace {

struct TracedHostWrite {
    std::uintptr_t address = 0;
    std::size_t bytes = 0;
    std::uint64_t ns = 0;
};
constexpr std::size_t TracedHostWriteSlots = 4096;
std::mutex tracedHostWritesMutex;
std::vector<TracedHostWrite> tracedHostWrites;
std::size_t tracedHostWriteNext = 0;

std::uint64_t SteadyNs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

void TraceHostWrite(void* pointer, std::size_t bytes) {
    if (!GuestArenaHostWritesTraced_nid_postfix() || bytes < 4096) return;
    std::lock_guard lock(tracedHostWritesMutex);
    if (tracedHostWrites.empty()) tracedHostWrites.resize(TracedHostWriteSlots);
    tracedHostWrites[tracedHostWriteNext++ % TracedHostWriteSlots] = {reinterpret_cast<std::uintptr_t>(pointer), bytes, SteadyNs()};
}

}

bool GuestArenaHostWritesTraced_nid_postfix() {
    static const bool traced = std::getenv("APS5_TRACE_HOST_WRITES") != nullptr;
    return traced;
}

bool GuestArenaHostWriteSince_nid_postfix(std::uintptr_t address, std::size_t bytes, std::uint64_t sinceNs, std::uintptr_t* hitAddress, std::size_t* hitBytes, std::uint64_t* hitNs) {
    if (!GuestArenaHostWritesTraced_nid_postfix()) return false;
    std::lock_guard lock(tracedHostWritesMutex);
    bool found = false;
    for (const auto& write : tracedHostWrites) {
        if (write.bytes == 0 || write.ns < sinceNs || write.address >= address + bytes || address >= write.address + write.bytes) continue;
        if (found && write.ns <= *hitNs) continue;
        *hitAddress = write.address;
        *hitBytes = write.bytes;
        *hitNs = write.ns;
        found = true;
    }
    return found;
}

void GuestArenaSetHostWriteHook_nid_no_patch(void (*hook)(std::uintptr_t, std::size_t)) {
    hostWriteHook.store(hook, std::memory_order_release);
}

void GuestArenaSetAccessObserver_nid_postfix(void (*callback)(std::uintptr_t address, std::size_t bytes)) {
    accessObserver.store(callback, std::memory_order_release);
}

void GuestArenaSetHostReadHook_nid_no_patch(void (*hook)(std::uintptr_t, std::size_t)) {
    hostReadHook.store(hook, std::memory_order_release);
}

void GuestArenaPrepareHostRead_nid_no_patch(const void* pointer, std::size_t bytes) {
    const auto address = reinterpret_cast<std::uintptr_t>(pointer);
    if (address == 0 || bytes == 0 || bytes > std::numeric_limits<std::uintptr_t>::max() - address) return;
    if (const auto hook = hostReadHook.load(std::memory_order_acquire)) hook(address, bytes);
}

bool GuestArenaBeginHostWrite_nid_postfix(void* pointer, std::size_t bytes) {
    static const bool unhooked = std::getenv("APS5_NO_HOST_WRITE_FLUSH") != nullptr;
    if (const auto hook = hostWriteHook.load(std::memory_order_acquire); hook != nullptr && !unhooked && pointer != nullptr && bytes != 0) hook(reinterpret_cast<std::uintptr_t>(pointer), bytes);
    TraceHostWrite(pointer, bytes);
#ifdef __APPLE__
    const auto first = reinterpret_cast<std::uintptr_t>(pointer);
    if (bytes != 0 && bytes <= UINTPTR_MAX - first && GuestWriteWatch::GuestWriteWatchOverlaps_nid_postfix(first, bytes)) {
        for (auto cursor = first; cursor < first + bytes;) {
            std::uintptr_t runEnd = first + bytes;
            const int protection = GuestWriteWatch::GuestWriteWatchProtection_nid_postfix(cursor, first + bytes, &runEnd);
            if (protection >= 0 && (protection & PROT_WRITE) == 0) return false;
            cursor = runEnd;
        }
    }
#endif
    return GuestArenaBeginImportWrite_nid_postfix(pointer, bytes);
}

bool GuestArenaBeginImportWrite_nid_postfix(void* pointer, std::size_t bytes) {
    GuestWriteWatch::GuestWriteWatchBeginHostWrite_nid_postfix(pointer, bytes);
    return true;
}

bool GuestArenaTryBeginHostWrite_nid_no_patch(void* pointer, std::size_t bytes) {
#if defined(__APPLE__)
    if (const auto hook = hostWriteHook.load(std::memory_order_acquire); hook != nullptr && bytes != 0) hook(reinterpret_cast<std::uintptr_t>(pointer), bytes);
    return GuestWriteWatch::GuestWriteWatchTryBeginHostWrite_nid_postfix(pointer, bytes);
#else
    return GuestArenaBeginHostWrite_nid_postfix(pointer, bytes);
#endif
}


void GuestArenaEndHostWrite_nid_postfix(void* pointer, std::size_t bytes) {
    GuestWriteWatch::GuestWriteWatchEndHostWrite_nid_postfix(pointer, bytes);
}

namespace {

std::atomic<SharedBackingResolver> sharedBackingResolver{nullptr};
std::atomic<SharedBackingWriter> sharedBackingWriter{nullptr};
std::atomic<SharedBackingRunsResolver> sharedBackingRunsResolver{nullptr};
std::atomic<SharedBackingHostFallback> sharedBackingHostFallback{nullptr};

}

void GuestArenaSetSharedBacking_nid_postfix(SharedBackingResolver resolver) {
    sharedBackingResolver.store(resolver, std::memory_order_release);
}

void GuestArenaSetSharedBackingWriter_nid_no_patch(SharedBackingWriter writer) {
    sharedBackingWriter.store(writer, std::memory_order_release);
}

bool GuestArenaWriteSharedBacking_nid_no_patch(std::uintptr_t address, const void* source, std::size_t bytes) {
    const auto writer = sharedBackingWriter.load(std::memory_order_acquire);
    return writer != nullptr && writer(address, source, bytes);
}

bool GuestArenaSharedBacking_nid_postfix(std::uintptr_t address, std::size_t bytes, int* file, std::uint64_t* offset) {
    const auto resolver = sharedBackingResolver.load(std::memory_order_acquire);
    return resolver != nullptr && resolver(address, bytes, file, offset);
}

void GuestArenaSetSharedBackingRuns_nid_postfix(SharedBackingRunsResolver resolver) {
    sharedBackingRunsResolver.store(resolver, std::memory_order_release);
}

bool GuestArenaSharedBackingRuns_nid_postfix(std::uintptr_t address, std::size_t bytes, int* file, SharedBackingRun* runs, std::size_t capacity, std::size_t* count) {
    const auto resolver = sharedBackingRunsResolver.load(std::memory_order_acquire);
    return resolver != nullptr && resolver(address, bytes, file, runs, capacity, count);
}

void GuestArenaSetSharedBackingHostFallback_nid_no_patch(SharedBackingHostFallback fallback) {
    sharedBackingHostFallback.store(fallback, std::memory_order_release);
}

bool GuestArenaSharedBackingHostFallback_nid_no_patch(std::uintptr_t address, std::size_t bytes) {
    const auto fallback = sharedBackingHostFallback.load(std::memory_order_acquire);
    return fallback != nullptr && fallback(address, bytes);
}

bool GuestArenaOverlapsHostRegion_nid_no_patch(std::uintptr_t address, std::size_t bytes) {
    return Arena::Get().OverlapsHostRegion(address, bytes);
}

void GuestArenaReleaseHostRegion_nid_no_patch(const void* pointer, std::size_t bytes) {
    Arena::Get().ReleaseHostRegion(pointer, bytes);
}

}
