#include "prx/libkernel/DirectMemory/DirectMemory.hpp"
#include "prx/libkernel/Pthread/include/Pthread.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <memory>
#include <new>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "prx/libc/include/specifics/linux/ElfTypes.hpp"
#include <atomic>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <string>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <unistd.h>

namespace {

constexpr int GuestMapFixedFlag = 0x10;
constexpr int GuestProtGpuWrite = 0x20;
constexpr int GuestProtGpuReadWrite = 0x30;
constexpr int GuestProtCpuExecute = 0x4;

bool RegistersGpu(int prot, bool zero) {
    return !zero && (prot & GuestProtGpuReadWrite) != 0;
}

// The kernel searches for an anywhere allocation from the address passed in, and the mask aligns it.
void* MapAtOrAbove(std::uintptr_t start, size_t len, int prot, size_t alignment) {
    auto address = static_cast<mach_vm_address_t>(start);
    const auto result = mach_vm_map(mach_task_self(), &address, len, alignment - 1, VM_FLAGS_ANYWHERE, MEMORY_OBJECT_NULL, 0, FALSE, prot, VM_PROT_ALL, VM_INHERIT_DEFAULT);
    if (result != KERN_SUCCESS) throw std::runtime_error(std::string("Hinted mach_vm_map failed: ") + mach_error_string(result));
    if (address < start) {
        mach_vm_deallocate(mach_task_self(), address, len);
        throw std::runtime_error("No free range above the mapping address hint");
    }
    return reinterpret_cast<void*>(address);
}

// MAP_FIXED_NOREPLACE: a fixed mach_vm_map without VM_FLAGS_OVERWRITE refuses an occupied range.
void* MapFixedNoReplace(void* addr, size_t len, int prot) {
    auto address = reinterpret_cast<mach_vm_address_t>(addr);
    const auto result = mach_vm_map(mach_task_self(), &address, len, 0, VM_FLAGS_FIXED, MEMORY_OBJECT_NULL, 0, FALSE, prot, VM_PROT_ALL, VM_INHERIT_DEFAULT);
    if (result == KERN_NO_SPACE) {
        errno = EEXIST;
        return MAP_FAILED;
    }
    if (result != KERN_SUCCESS) {
        errno = ENOMEM;
        return MAP_FAILED;
    }
    return reinterpret_cast<void*>(address);
}

void ValidateLength(size_t len) {
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0) {
        // return SCE_KERNEL_ERROR_EINVAL;
        throw std::invalid_argument("Memory length must be a positive multiple of the guest page size");
    }
}

size_t ValidateAlignment(size_t alignment) {
    if (alignment == 0) return PS5_PAGE_SIZE;
    if (alignment < PS5_PAGE_SIZE || (alignment & (alignment - 1)) != 0) {
        // return SCE_KERNEL_ERROR_EINVAL;
        throw std::invalid_argument("Memory alignment must be a power of two no smaller than the guest page size");
    }
    return alignment;
}

void ValidateRange(const void* addr, size_t len, size_t alignment) {
    ValidateLength(len);
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    if (!addr || (start & (alignment - 1)) != 0 || len > std::numeric_limits<std::uintptr_t>::max() - start) {
        // return SCE_KERNEL_ERROR_EINVAL;
        throw std::invalid_argument("Invalid memory address, alignment or range");
    }
}

int LinuxProtFromSce(int prot) {
    if ((prot & ~0x3F7) != 0) {
        // return SCE_KERNEL_ERROR_EINVAL;
        throw std::invalid_argument("Unsupported memory protection bits: " + std::to_string(prot));
    }
    int result = PROT_NONE;
    if (prot & 0x113) result |= PROT_READ;
    if (prot & 0x222) result |= PROT_READ | PROT_WRITE;
    if (prot & 4) result |= PROT_READ | PROT_EXEC;
#if defined(__aarch64__)
    if ((result & PROT_WRITE) != 0) result &= ~PROT_EXEC;
#endif
    return result;
}

bool TraceEnabled() {
    static const bool enabled = std::getenv("APS5_TRACE_MEMORY") != nullptr;
    return enabled;
}

void Trace(const char* format, ...) {
    if (!TraceEnabled()) return;
    va_list args;
    va_start(args, format);
    std::fprintf(stderr, "[memory] ");
    std::vfprintf(stderr, format, args);
    std::fputc('\n', stderr);
    va_end(args);
}

// Direct memory descriptors live at or above this number, out of the guest's way.
constexpr int HostOnlyDescriptorFloor = 4096;

// Every direct memory block holds a descriptor, and apps opened from Finder start with a soft limit of 256.
bool RaiseOpenFileLimit() {
    rlimit limit {};
    if (::getrlimit(RLIMIT_NOFILE, &limit) != 0) return false;
    int perProcess = OPEN_MAX;
    std::size_t length = sizeof(perProcess);
    ::sysctlbyname("kern.maxfilesperproc", &perProcess, &length, nullptr, 0);
    const rlim_t ceiling = std::min<rlim_t>(limit.rlim_max, static_cast<rlim_t>(perProcess));
    if (limit.rlim_cur >= ceiling) return false;
    limit.rlim_cur = ceiling;
    return ::setrlimit(RLIMIT_NOFILE, &limit) == 0;
}


class PhysicalBacking {
public:
    PhysicalBacking(std::size_t bytes, std::uint64_t start) : bytes(bytes) {
        static_cast<void>(start);
        memory_object_size_t size = bytes;
        const kern_return_t created = mach_make_memory_entry_64(mach_task_self(), &size, 0, MAP_MEM_NAMED_CREATE | VM_PROT_ALL, &entry, MACH_PORT_NULL);
        if (created != KERN_SUCCESS || size < bytes) {
            if (created == KERN_SUCCESS) mach_port_deallocate(mach_task_self(), entry);
            throw std::system_error(ENOMEM, std::generic_category(), std::string("create direct memory backing: ") + mach_error_string(created));
        }
    }

    ~PhysicalBacking() {
        mach_port_deallocate(mach_task_self(), entry);
    }

    PhysicalBacking(const PhysicalBacking&) = delete;
    PhysicalBacking& operator=(const PhysicalBacking&) = delete;

    void Map(std::uintptr_t address, std::size_t bytes, std::uint64_t offset, int protection) const {
        auto target = static_cast<mach_vm_address_t>(address);
        const kern_return_t mapped = mach_vm_map(mach_task_self(), &target, bytes, 0, VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE, entry, offset, FALSE, protection, VM_PROT_ALL, VM_INHERIT_SHARE);
        if (mapped != KERN_SUCCESS) throw std::system_error(mapped == KERN_INVALID_ARGUMENT ? EINVAL : ENOMEM, std::generic_category(), std::string("map direct memory backing: ") + mach_error_string(mapped));
    }

private:
    std::size_t bytes;
    mach_port_t entry = MACH_PORT_NULL;
};

struct PhysicalPage {
    std::shared_ptr<PhysicalBacking> backing;
    std::uint64_t offset;
};

struct PhysicalBlock {
    std::uint64_t end;
    std::uint64_t base;
    std::shared_ptr<PhysicalBacking> backing;
};

struct DirectMapping {
    std::uintptr_t end;
    std::uint64_t phys;
    int nativeProtection;
    std::shared_ptr<PhysicalBacking> backing;
};

struct PhysicalSpan {
    std::uint64_t end;
    std::vector<std::uintptr_t> bases;
};

struct ProtectedRange {
    std::uintptr_t end;
    int prot;
};

struct DirectMemoryState {
    std::map<std::uint64_t, PhysicalSpan> physicalSpans;
    std::mutex directLock;
    std::map<std::uint64_t, PhysicalBlock> physBlocks;
    std::map<std::uint64_t, PhysicalPage> physPages;
    std::map<std::uintptr_t, DirectMapping> directMappings;
    std::map<std::uint64_t, std::uint64_t> releaseClaims;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> mapHolds;
    std::mutex protectionLock;
    std::map<std::uintptr_t, ProtectedRange> protections;
    std::mutex reservationLock;
    std::map<std::uintptr_t, std::uintptr_t> reservations;
};

DirectMemoryState& MemoryState() {
    static auto* state = new DirectMemoryState;
    return *state;
}

auto& g_directLock = MemoryState().directLock;
auto& g_physBlocks = MemoryState().physBlocks;
auto& g_physPages = MemoryState().physPages;
auto& g_directMappings = MemoryState().directMappings;
auto& g_releaseClaims = MemoryState().releaseClaims;
auto& g_mapHolds = MemoryState().mapHolds;
auto& g_physicalSpans = MemoryState().physicalSpans;
auto& g_protectionLock = MemoryState().protectionLock;
auto& g_protections = MemoryState().protections;
auto& g_reservationLock = MemoryState().reservationLock;
auto& g_reservations = MemoryState().reservations;

void SplitPhysicalSpan(std::uint64_t at) {
    auto span = g_physicalSpans.upper_bound(at);
    if (span == g_physicalSpans.begin()) return;
    --span;
    if (span->first == at || span->second.end <= at) return;
    g_physicalSpans.emplace_hint(std::next(span), at, PhysicalSpan{span->second.end, span->second.bases});
    span->second.end = at;
}

std::map<std::uintptr_t, DirectMapping>::iterator InsertMapping(std::uintptr_t base, DirectMapping mapping) {
    const auto [inserted, added] = g_directMappings.emplace(base, std::move(mapping));
    if (!added) throw std::runtime_error("direct mapping inserted over a live one");
    const auto first = inserted->second.phys;
    const auto last = first + (inserted->second.end - base);
    SplitPhysicalSpan(first);
    SplitPhysicalSpan(last);
    auto span = g_physicalSpans.lower_bound(first);
    for (auto cursor = first; cursor < last; ++span) {
        if (span == g_physicalSpans.end() || span->first > cursor) span = g_physicalSpans.emplace_hint(span, cursor, PhysicalSpan{span == g_physicalSpans.end() ? last : std::min(last, span->first), {}});
        auto& bases = span->second.bases;
        bases.insert(std::upper_bound(bases.begin(), bases.end(), base), base);
        cursor = span->second.end;
    }
    return inserted;
}

std::map<std::uintptr_t, DirectMapping>::iterator RemoveMapping(std::map<std::uintptr_t, DirectMapping>::iterator mapping) {
    const auto base = mapping->first;
    const auto first = mapping->second.phys;
    const auto last = first + (mapping->second.end - base);
    for (auto span = g_physicalSpans.lower_bound(first); span != g_physicalSpans.end() && span->first < last;) {
        auto& bases = span->second.bases;
        bases.erase(std::lower_bound(bases.begin(), bases.end(), base));
        span = bases.empty() ? g_physicalSpans.erase(span) : std::next(span);
    }
    for (auto span = g_physicalSpans.lower_bound(first); span != g_physicalSpans.end() && span->first <= last;) {
        if (span != g_physicalSpans.begin()) {
            const auto before = std::prev(span);
            if (before->second.end == span->first && before->second.bases == span->second.bases) {
                before->second.end = span->second.end;
                span = g_physicalSpans.erase(span);
                continue;
            }
        }
        ++span;
    }
    return g_directMappings.erase(mapping);
}

std::vector<std::uintptr_t> MappingsSharingPhys(std::uint64_t first, std::uint64_t last) {
    std::vector<std::uintptr_t> bases;
    for (auto span = g_physicalSpans.lower_bound(first); span != g_physicalSpans.end() && span->first < last; ++span) bases.insert(bases.end(), span->second.bases.begin(), span->second.bases.end());
    if (auto span = g_physicalSpans.lower_bound(first); span != g_physicalSpans.begin() && (--span)->second.end > first) bases.insert(bases.end(), span->second.bases.begin(), span->second.bases.end());
    std::sort(bases.begin(), bases.end());
    bases.erase(std::unique(bases.begin(), bases.end()), bases.end());
    return bases;
}

void EraseMappings(std::uintptr_t start, std::uintptr_t end) {
    auto it = g_directMappings.lower_bound(start);
    if (it != g_directMappings.begin() && std::prev(it)->second.end > start) --it;
    while (it != g_directMappings.end() && it->first < end) {
        const auto base = it->first;
        const auto mapping = it->second;
        it = RemoveMapping(it);
        if (base < start) InsertMapping(base, DirectMapping{start, mapping.phys, mapping.nativeProtection, mapping.backing});
        if (mapping.end > end) it = InsertMapping(end, DirectMapping{mapping.end, mapping.phys + end - base, mapping.nativeProtection, mapping.backing});
    }
}

void SplitPhysicalBlock(std::uint64_t at) {
    auto block = g_physBlocks.upper_bound(at);
    if (block == g_physBlocks.begin()) return;
    --block;
    if (block->first == at || block->second.end <= at) return;
    g_physBlocks.emplace_hint(std::next(block), at, PhysicalBlock{block->second.end, block->second.base, block->second.backing});
    block->second.end = at;
}

void ErasePhysMappings(std::uint64_t first, std::uint64_t last) {
    for (const auto base : MappingsSharingPhys(first, last)) {
        const auto it = g_directMappings.find(base);
        if (it == g_directMappings.end()) continue;
        const auto mapping = it->second;
        const auto mappingLast = mapping.phys + (mapping.end - base);
        if (mapping.phys >= last || mappingLast <= first) continue;
        RemoveMapping(it);
        if (mapping.phys < first) {
            const auto keep = first - mapping.phys;
            InsertMapping(base, DirectMapping{base + keep, mapping.phys, mapping.nativeProtection, mapping.backing});
        }
        if (mappingLast > last) {
            const auto skip = last - mapping.phys;
            InsertMapping(base + skip, DirectMapping{mapping.end, last, mapping.nativeProtection, mapping.backing});
        }
    }
}

std::optional<std::uint64_t> FirstUnallocatedPage(std::uint64_t phys, std::size_t len) {
    const auto last = phys + len;
    auto it = g_physBlocks.upper_bound(phys);
    if (it != g_physBlocks.begin()) --it;
    for (auto cursor = phys; cursor < last;) {
        if (it == g_physBlocks.end() || it->first > cursor || it->second.end <= cursor) return cursor;
        cursor = std::min(last, it->second.end);
        ++it;
    }
    return std::nullopt;
}

void ValidatePhysicalRange(std::uint64_t phys, std::size_t len) {
    const auto missing = FirstUnallocatedPage(phys, len);
    if (!missing) return;
    char message[160];
    std::snprintf(message, sizeof(message), "direct memory range 0x%llx+0x%zx references unallocated physical page 0x%llx", static_cast<unsigned long long>(phys), len, static_cast<unsigned long long>(*missing));
    throw std::invalid_argument(message);
}

bool ReleasingLocked(std::uint64_t first, std::uint64_t last, std::uint64_t* claimEnd = nullptr) {
    auto claim = g_releaseClaims.lower_bound(last);
    if (claim == g_releaseClaims.begin()) return false;
    --claim;
    if (claim->second <= first) return false;
    if (claimEnd) *claimEnd = claim->second;
    return true;
}

bool MapHeldLocked(std::uint64_t first, std::uint64_t last) {
    return std::any_of(g_mapHolds.begin(), g_mapHolds.end(), [&](const auto& hold) { return hold.first < last && first < hold.second; });
}

class DirectMapHold {
public:
    DirectMapHold(std::uint64_t first, std::uint64_t last) : first(first), last(last) {
        std::lock_guard lock(g_directLock);
        if (FirstUnallocatedPage(first, last - first) || ReleasingLocked(first, last)) return;
        g_mapHolds.emplace_back(first, last);
        held = true;
    }

    ~DirectMapHold() {
        if (!held) return;
        {
            std::lock_guard lock(g_directLock);
            g_mapHolds.erase(std::find(g_mapHolds.begin(), g_mapHolds.end(), std::pair{first, last}));
        }
        DirectMemoryWakeReleaseClaims();
    }

    DirectMapHold(const DirectMapHold&) = delete;
    DirectMapHold& operator=(const DirectMapHold&) = delete;

    explicit operator bool() const { return held; }

private:
    std::uint64_t first;
    std::uint64_t last;
    bool held = false;
};

void RequireNotReleasing(std::uint64_t phys, std::size_t len) {
    if (!ReleasingLocked(phys, phys + len)) return;
    char message[160];
    std::snprintf(message, sizeof(message), "direct memory range 0x%llx+0x%zx is being released", static_cast<unsigned long long>(phys), len);
    throw std::invalid_argument(message);
}

void WatchMapping(std::uintptr_t address, std::size_t len) {
    GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(reinterpret_cast<const void*>(address), len);
    const auto end = address + len;
    auto added = g_directMappings.lower_bound(address);
    if (added != g_directMappings.begin() && std::prev(added)->second.end > address) --added;
    for (; added != g_directMappings.end() && added->first < end; ++added) {
        const auto low = std::max<std::uintptr_t>(added->first, address);
        const auto high = std::min<std::uintptr_t>(added->second.end, end);
        const auto addedPhys = added->second.phys + (low - added->first);
        const auto addedPhysEnd = addedPhys + (high - low);
        for (const auto base : MappingsSharingPhys(addedPhys, addedPhysEnd)) {
            const auto& other = g_directMappings.at(base);
            if (base == added->first || (base >= address && base < end) || other.backing != added->second.backing) continue;
            const auto first = std::max(addedPhys, other.phys);
            const auto last = std::min(addedPhysEnd, other.phys + (other.end - base));
            if (first >= last) continue;
            const auto* addedAt = reinterpret_cast<const void*>(low + (first - addedPhys));
            const auto* otherAt = reinterpret_cast<const void*>(base + (first - other.phys));
            if (GuestWriteWatch::GuestWriteWatchAlias_nid_postfix(addedAt, otherAt, last - first)) continue;
            GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(addedAt, last - first);
            GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(otherAt, last - first);
        }
    }
}

void AddMapping(std::uintptr_t address, std::size_t len, std::uint64_t phys, int nativeProt, bool records = true) {
    ValidatePhysicalRange(phys, len);
    RequireNotReleasing(phys, len);
    if (records) EraseMappings(address, address + len);
    const auto last = phys + len;
    auto it = g_physBlocks.upper_bound(phys);
    --it;
    for (auto cursor = phys; cursor < last; ++it) {
        const auto runEnd = std::min(last, it->second.end);
        const auto bytes = static_cast<std::size_t>(runEnd - cursor);
        it->second.backing->Map(address + (cursor - phys), bytes, cursor - it->second.base, nativeProt);
        if (records) InsertMapping(address + (cursor - phys), DirectMapping{address + (cursor - phys) + bytes, cursor, nativeProt, it->second.backing});
        cursor = runEnd;
    }
    WatchMapping(address, len);
}

void RequireResidentUnpinned(GuestAllocations::Mutation& mutation, std::uintptr_t address, std::size_t len) {
    static_cast<void>(mutation);
    static_cast<void>(address);
    static_cast<void>(len);
}

void RequireAliasesUnpinned(GuestAllocations::Mutation& mutation, std::uint64_t phys, std::size_t len) {
    static_cast<void>(mutation);
    static_cast<void>(phys);
    static_cast<void>(len);
}

bool InMapperWindow(const void* addr, size_t len) {
    std::uintptr_t base = 0;
    std::size_t bytes = 0;
    int error = 0;
    GuestArena::GuestArenaMapperWindow_nid_no_patch(&base, &bytes, &error);
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    return base != 0 && start >= base && len <= bytes && start - base <= bytes - len;
}

bool RemapFixedIntoRegistered(GuestAllocations::Mutation& mutation, void* addr, size_t len, int prot, int flags, int64_t physStart = -1, bool zero = false) {
    constexpr int GuestMapFixed = 0x10;
    constexpr int GuestMapNoOverwrite = 0x80;
    if (addr == nullptr || (flags & GuestMapFixed) == 0 || (flags & GuestMapNoOverwrite) != 0 || !mutation.Covers(addr, len)) return false;
    ValidateRange(addr, len, PS5_PAGE_SIZE);
    RequireResidentUnpinned(mutation, reinterpret_cast<std::uintptr_t>(addr), len);
    if (physStart >= 0) RequireAliasesUnpinned(mutation, static_cast<std::uint64_t>(physStart), len);
    Trace("remap fixed %p+0x%zx prot=0x%x phys=0x%llx", addr, len, prot, static_cast<long long>(physStart));
    const auto nativeProtection = LinuxProtFromSce(prot);
    const bool gpu = RegistersGpu(prot, zero);
    mutation.Protect(addr, len, (prot & 3) != 0, (prot & 2) != 0, gpu, gpu && (prot & GuestProtGpuWrite) != 0, [&] {
        const auto address = reinterpret_cast<std::uintptr_t>(addr);
        std::lock_guard lock(g_directLock);
        if (physStart >= 0) {
            const auto phys = static_cast<std::uint64_t>(physStart);
            auto existing = g_directMappings.upper_bound(address);
            if (existing != g_directMappings.begin() && (--existing)->first <= address && existing->second.end >= address + len && existing->second.phys + (address - existing->first) == phys && existing->second.nativeProtection == nativeProtection) {
                AddMapping(address, len, phys, nativeProtection, false);
                return;
            }
            AddMapping(address, len, phys, nativeProtection);
        } else {
            EraseMappings(address, address + len);
            const bool unwatched = nativeProtection == PROT_NONE && InMapperWindow(addr, len);
            const bool watched = unwatched && GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(addr, len);
            if (::mmap(addr, len, nativeProtection, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED) {
                const int error = errno;
                if (watched) GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(addr, len);
                throw std::system_error(error, std::generic_category(), "remap anonymous memory");
            }
            if (!unwatched) GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(addr, len);
        }
    });
    if (gpu) mutation.NoteGpuMapping(addr, len);
    return true;
}

bool ArenaAvailable() { return GuestArena::GuestArenaAvailable_nid_postfix(); }

void* ArenaCommit(void* addr, size_t len, int prot) {
    return mmap(addr, len, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
}

void ArenaForget(void* addr, size_t len) {
    if (GuestArena::GuestArenaContains_nid_postfix(addr, len)) GuestArena::GuestArenaRelease_nid_postfix(addr, len);
}

void Unmap(void* addr, size_t len) {
    GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(addr, len);
    if (ArenaAvailable() && GuestArena::GuestArenaContains_nid_postfix(addr, len))
        GuestArena::GuestArenaReset_nid_postfix(addr, len);
    else if (munmap(addr, len) != 0) throw std::system_error(errno, std::generic_category(), "munmap failed");
    ArenaForget(addr, len);
}

void* PlaceMapping(void* addr, size_t len, int prot, int flags, size_t alignment) {
    ValidateLength(len);
    alignment = ValidateAlignment(alignment);
    constexpr int GuestMapFixed = 0x10;
    constexpr int GuestMapNoOverwrite = 0x80;
    constexpr int GuestMapNoCoalesce = 0x400000;
    constexpr int SupportedFlags = GuestMapFixed | GuestMapNoOverwrite | GuestMapNoCoalesce;
    if ((flags & ~SupportedFlags) != 0) {
        char message[64];
        std::snprintf(message, sizeof(message), "Unsupported memory mapping flags 0x%x", flags);
        throw std::invalid_argument(message);
    }
    if ((flags & GuestMapFixed) != 0) {
        ValidateRange(addr, len, PS5_PAGE_SIZE);
        GuestArena::GuestArenaRequireMapperAccess_nid_no_patch(addr, len);
        // On macOS too a fixed mapping inside the arena is marked used there, so the arena does not hand
        // its range out again. One outside the arena is mapped where it asks, as before.
        if (ArenaAvailable() && GuestArena::GuestArenaContains_nid_postfix(addr, len)) {
            GuestArena::GuestArenaMarkUsed_nid_postfix(addr, len);
            if (void* placed = ArenaCommit(addr, len, prot); placed != MAP_FAILED) return placed;
            GuestArena::GuestArenaRelease_nid_postfix(addr, len);
            throw std::system_error(errno, std::generic_category(), "Arena mapping failed");
        }
        void* result = (flags & GuestMapNoOverwrite) != 0 ? MapFixedNoReplace(addr, len, prot) : mmap(addr, len, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        if (result == MAP_FAILED) {
            // return SCE_KERNEL_ERROR_ENOMEM;
            throw std::system_error(errno, std::generic_category(), "Fixed mmap failed");
        }
        return result;
    }
    if (addr) {
        if (ArenaAvailable()) {
            void* placed = GuestArena::GuestArenaAllocateFromHint_nid_postfix(
                reinterpret_cast<std::uintptr_t>(addr), len, alignment);
            if (void* committed = ArenaCommit(placed, len, prot); committed != MAP_FAILED) return committed;
            ArenaForget(placed, len);
            throw std::system_error(errno, std::generic_category(), "Arena mapping failed");
        }
        return MapAtOrAbove(reinterpret_cast<std::uintptr_t>(addr), len, prot, alignment);
    }
    // macOS places guest mappings in the arena too, as upstream's macOS port does (#14466): guest code
    // checks that its direct memory lies in the guest address space.
    if (ArenaAvailable()) {
        void* placed = GuestArena::GuestArenaAllocate_nid_postfix(len, alignment);
        if (void* committed = ArenaCommit(placed, len, prot); committed != MAP_FAILED) return committed;
        ArenaForget(placed, len);
        throw std::system_error(errno, std::generic_category(), "Arena mapping failed");
    }
    if (len > std::numeric_limits<size_t>::max() - alignment) {
        throw std::overflow_error("Aligned mapping size overflow");
    }
    const size_t allocLen = len + alignment;
    void* result = mmap(nullptr, allocLen, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (result == MAP_FAILED) {
        // return SCE_KERNEL_ERROR_ENOMEM;
        throw std::system_error(errno, std::generic_category(), "Aligned mmap failed");
    }
    const auto raw = reinterpret_cast<std::uintptr_t>(result);
    const size_t prefix = (alignment - (raw & (alignment - 1))) & (alignment - 1);
    void* aligned = reinterpret_cast<void*>(raw + prefix);
    const size_t suffix = allocLen - prefix - len;
    if (prefix != 0 && munmap(result, prefix) != 0) {
        const int error = errno;
        Unmap(result, allocLen);
        throw std::system_error(error, std::generic_category(), "Mapping prefix munmap failed");
    }
    if (suffix != 0 && munmap(reinterpret_cast<void*>(raw + prefix + len), suffix) != 0) {
        const int error = errno;
        Unmap(aligned, allocLen - prefix);
        throw std::system_error(error, std::generic_category(), "Mapping suffix munmap failed");
    }
    return aligned;
}

void EraseProtections(std::uintptr_t start, std::uintptr_t end, std::map<std::uintptr_t, ProtectedRange>& protections = g_protections) {
    auto it = protections.lower_bound(start);
    if (it != protections.begin() && std::prev(it)->second.end > start) --it;
    while (it != protections.end() && it->first < end) {
        const auto rangeStart = it->first;
        const auto range = it->second;
        it = protections.erase(it);
        if (rangeStart < start) protections.emplace(rangeStart, ProtectedRange{start, range.prot});
        if (range.end > end) it = protections.emplace(end, ProtectedRange{range.end, range.prot}).first;
    }
}

void EraseReservations(const void* addr, size_t len) {
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    const auto end = start + len;
    std::lock_guard lock(g_reservationLock);
    auto it = g_reservations.lower_bound(start);
    if (it != g_reservations.begin() && std::prev(it)->second > start) --it;
    while (it != g_reservations.end() && it->first < end) {
        const auto rangeStart = it->first;
        const auto rangeEnd = it->second;
        it = g_reservations.erase(it);
        if (rangeStart < start) g_reservations.emplace(rangeStart, start);
        if (rangeEnd > end) it = g_reservations.emplace(end, rangeEnd).first;
    }
}

void RecordReservation(const void* addr, size_t len) {
    EraseReservations(addr, len);
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    std::lock_guard lock(g_reservationLock);
    g_reservations.emplace(start, start + len);
}

int ReportedProtection(int prot) {
    if ((prot & 0x2) != 0) prot |= 0x1;
    if ((prot & 0x80) != 0) prot |= 0x40;
    if ((prot & 0x200) != 0) prot |= 0x100;
    return prot;
}

void RecordProtection(const void* addr, size_t len, int prot) {
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    std::lock_guard lock(g_protectionLock);
    EraseProtections(start, start + len);
    if (prot >= 0) g_protections.emplace(start, ProtectedRange{start + len, ReportedProtection(prot)});
}

void* MapPlaced(const char* kind, void* addr, size_t len, int prot, int flags, size_t alignment) {
    try {
        return PlaceMapping(addr, len, prot, flags, alignment);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[memory] %s of 0x%zx bytes at 0x%llx (flags 0x%x, alignment 0x%zx) failed: %s\n", kind, len,
            static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(addr)), flags, alignment, error.what());
        throw;
    }
}

void* MapAligned(const char* kind, void* addr, size_t len, int prot, int flags, size_t alignment, [[maybe_unused]] bool watch = true) {
    void* mapped = MapPlaced(kind, addr, len, prot, flags, alignment);
    if (watch) GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(mapped, len);
    return mapped;
}

void ValidateOutput(void** addr) {
    if (!addr) {
        // return SCE_KERNEL_ERROR_EINVAL;
        throw std::invalid_argument("Null memory mapping output");
    }
}

}

bool Reserved(const void* addr, size_t len) {
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    const auto end = start + len;
    std::lock_guard lock(g_reservationLock);
    auto it = g_reservations.upper_bound(start);
    if (it == g_reservations.begin()) return false;
    auto cursor = start;
    for (--it; it != g_reservations.end() && it->first <= cursor; ++it) {
        cursor = std::max(cursor, it->second);
        if (cursor >= end) return true;
    }
    return false;
}

void UnmapRegistered(GuestAllocations::Mutation& mutation, void* addr, size_t len) {
    RequireResidentUnpinned(mutation, reinterpret_cast<std::uintptr_t>(addr), len);
    mutation.Unmap(addr, len, [&](const void* piece, std::size_t pieceBytes, const void* allocation, bool last) {
        auto* pieceAddress = const_cast<void*>(piece);
        std::lock_guard lock(g_directLock);
        EraseMappings(reinterpret_cast<std::uintptr_t>(piece), reinterpret_cast<std::uintptr_t>(piece) + pieceBytes);
        Unmap(pieceAddress, pieceBytes);
    });
    EraseReservations(addr, len);
    RecordProtection(addr, len, -1);
}

void ReplaceFixedOverlap(GuestAllocations::Mutation& mutation, void* addr, size_t len, int flags) {
    constexpr int GuestMapNoOverwrite = 0x80;
    if (addr == nullptr || (flags & GuestMapFixedFlag) == 0) return;
    if ((flags & GuestMapNoOverwrite) == 0 && mutation.Overlaps(addr, len)) UnmapRegistered(mutation, addr, len);
    mutation.RequireAvailable(addr, len);
}

void RequireFixedTarget(void* addr, size_t len, int flags, size_t alignment, int prot) {
    constexpr int GuestMapNoOverwrite = 0x80;
    constexpr int GuestMapNoCoalesce = 0x400000;
    if (addr == nullptr || (flags & GuestMapFixedFlag) == 0 || !GuestArena::GuestArenaMapperOnly_nid_no_patch(addr, len)) return;
    ValidateAlignment(alignment);
    ValidateRange(addr, len, PS5_PAGE_SIZE);
    if ((flags & ~(GuestMapFixedFlag | GuestMapNoOverwrite | GuestMapNoCoalesce)) != 0) throw std::invalid_argument("Unsupported memory mapping flags");
    LinuxProtFromSce(prot);
    GuestArena::GuestArenaRequireMapperAccess_nid_no_patch(addr, len);
}

bool FixedReserveValid(const void* addr, size_t len, size_t alignment) {
    if (alignment == 0) alignment = PS5_PAGE_SIZE;
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    return alignment >= PS5_PAGE_SIZE && (alignment & (alignment - 1)) == 0 && (start & (alignment - 1)) == 0 && len <= std::numeric_limits<std::uintptr_t>::max() - start;
}

void RequireProtectTarget(const void* addr, size_t len, int prot) {
    const auto address = reinterpret_cast<std::uintptr_t>(addr);
    constexpr auto pageMask = static_cast<std::uintptr_t>(PS5_PAGE_SIZE - 1);
    const auto limit = std::numeric_limits<std::uintptr_t>::max();
    if (address == 0 || len == 0 || len > limit - address || address + len > limit - pageMask || (prot & ~0x3F7) != 0) return;
    GuestArena::GuestArenaRequireMapperAccess_nid_no_patch(addr, len);
}

bool FixedNoOverwriteConflict(const GuestAllocations::Mutation& mutation, void* addr, size_t len, int flags) {
    constexpr int GuestMapNoOverwrite = 0x80;
    if (addr == nullptr || (flags & GuestMapFixedFlag) == 0 || (flags & GuestMapNoOverwrite) == 0) return false;
    return mutation.Overlaps(addr, len);
}

int PlaceHintInReservation(void** addr, size_t len, int flags, size_t alignment) {
    if (*addr == nullptr || (flags & GuestMapFixedFlag) != 0) return flags;
    alignment = ValidateAlignment(alignment);
    constexpr auto top = std::numeric_limits<std::uintptr_t>::max();
    const auto hint = reinterpret_cast<std::uintptr_t>(*addr);
    if (hint > top - (alignment - 1)) return flags;
    const auto placed = (hint + alignment - 1) & ~(alignment - 1);
    if (len > top - placed || GuestArena::GuestArenaMapperOnly_nid_no_patch(reinterpret_cast<void*>(placed), len) || !Reserved(reinterpret_cast<void*>(placed), len)) return flags;
    *addr = reinterpret_cast<void*>(placed);
    return flags | GuestMapFixedFlag;
}

static int DoMapDirectImpl(void** addr, size_t len, int prot, int flags, int64_t physStart, size_t alignment) {
    ValidateOutput(addr);
    ValidateAlignment(alignment);
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0) return SCE_KERNEL_ERROR_EINVAL;
    if (physStart < 0 || (static_cast<std::uint64_t>(physStart) & (PS5_PAGE_SIZE - 1)) != 0 || static_cast<std::uint64_t>(physStart) >= DIRECT_MEMORY_SIZE || len > DIRECT_MEMORY_SIZE - static_cast<std::uint64_t>(physStart)) {
        return SCE_KERNEL_ERROR_EINVAL;
    }
    if ((prot & ~0x3F7) == 0 && (prot & GuestProtCpuExecute) != 0) return SCE_KERNEL_ERROR_EINVAL;
    RequireFixedTarget(*addr, len, flags, alignment, prot);
    const DirectMapHold hold(static_cast<std::uint64_t>(physStart), static_cast<std::uint64_t>(physStart) + len);
    if (!hold) return SCE_KERNEL_ERROR_ENOMEM;
    GuestAllocations::Mutation mutation;
    if (FixedNoOverwriteConflict(mutation, *addr, len, flags)) return SCE_KERNEL_ERROR_ENOMEM;
    void* placed = *addr;
    flags = PlaceHintInReservation(&placed, len, flags, alignment);
    if (RemapFixedIntoRegistered(mutation, placed, len, prot, flags, physStart)) {
        EraseReservations(placed, len);
        RecordProtection(placed, len, prot);
        *addr = placed;
        return 0;
    }
    ReplaceFixedOverlap(mutation, placed, len, flags);
    RequireAliasesUnpinned(mutation, static_cast<std::uint64_t>(physStart), len);
    std::lock_guard lock(g_directLock);
    void* mapped = MapAligned("direct memory map", placed, len, PROT_NONE, flags, alignment);
    try {
        AddMapping(reinterpret_cast<std::uintptr_t>(mapped), len, static_cast<std::uint64_t>(physStart), LinuxProtFromSce(prot));
        mutation.Add(mapped, len, (prot & 3) != 0, (prot & 2) != 0, (prot & GuestProtGpuReadWrite) != 0, (prot & GuestProtGpuWrite) != 0);
        if ((prot & GuestProtGpuReadWrite) != 0) mutation.NoteGpuMapping(mapped, len);
    } catch (...) {
        EraseMappings(reinterpret_cast<std::uintptr_t>(mapped), reinterpret_cast<std::uintptr_t>(mapped) + len);
        Unmap(mapped, len);
        throw;
    }
    *addr = mapped;
    EraseReservations(mapped, len);
    RecordProtection(mapped, len, prot);
    Trace("map direct %p+0x%zx phys=0x%llx prot=0x%x flags=0x%x align=0x%zx", mapped, len, static_cast<unsigned long long>(physStart), prot, flags, alignment);
    return 0;
}

int DoMapDirect(void** addr, size_t len, int prot, int flags, int64_t physStart, size_t alignment) {
    void* const requested = addr ? *addr : nullptr;
    const int result = DoMapDirectImpl(addr, len, prot, flags, physStart, alignment);
    if (result != 0)
        Trace("map direct %p+0x%zx phys=0x%llx prot=0x%x flags=0x%x align=0x%zx failed: 0x%x", requested, len,
            static_cast<unsigned long long>(physStart), prot, flags, alignment, static_cast<unsigned>(result));
    return result;
}

static int MapAnonymous(void** addr, size_t len, int prot, int flags, size_t alignment, bool exclusive, bool zero) {
    GuestAllocations::Mutation mutation;
    if (exclusive && mutation.Overlaps(*addr, len)) return SCE_KERNEL_ERROR_ENOMEM;
    if (FixedNoOverwriteConflict(mutation, *addr, len, flags)) return SCE_KERNEL_ERROR_ENOMEM;
    void* placed = *addr;
    flags = PlaceHintInReservation(&placed, len, flags, alignment);
    if (RemapFixedIntoRegistered(mutation, placed, len, prot, flags, -1, zero)) {
        EraseReservations(placed, len);
        RecordProtection(placed, len, prot);
        *addr = placed;
        return 0;
    }
    ReplaceFixedOverlap(mutation, placed, len, flags);
    void* mapped = MapAligned("anonymous map", placed, len, LinuxProtFromSce(prot), flags, alignment);
    try {
        const bool gpu = RegistersGpu(prot, zero);
        mutation.Add(mapped, len, (prot & 3) != 0, (prot & 2) != 0, gpu, gpu && (prot & GuestProtGpuWrite) != 0);
        if (gpu) mutation.NoteGpuMapping(mapped, len);
    } catch (...) {
        Unmap(mapped, len);
        throw;
    }
    *addr = mapped;
    EraseReservations(mapped, len);
    RecordProtection(mapped, len, prot);
    Trace("map anon %p+0x%zx prot=0x%x flags=0x%x", mapped, len, prot, flags);
    return 0;
}

int DoMapFlexibleAnon(void** addr, size_t len, int prot, int flags) {
    return DoMapAnon(addr, len, prot, flags);
}

int DoMapAnon(void** addr, size_t len, int prot, int flags, size_t alignment, bool exclusive, [[maybe_unused]] bool allowStackReplacement) {
    ValidateOutput(addr);
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0) return SCE_KERNEL_ERROR_EINVAL;
    RequireFixedTarget(*addr, len, flags, alignment, prot);
    return MapAnonymous(addr, len, prot, flags, alignment, exclusive, false);
}

int DoMapZero(void** addr, size_t len, int prot, int flags) {
    ValidateOutput(addr);
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0) return SCE_KERNEL_ERROR_EINVAL;
    RequireFixedTarget(*addr, len, flags, PS5_PAGE_SIZE, prot);
    return MapAnonymous(addr, len, prot, flags, PS5_PAGE_SIZE, false, true);
}

int DoMapFileBacked_nid_no_patch(void** addr, size_t len, int prot, int flags, int descriptor, std::uint64_t offset, size_t alignment) {
    ValidateOutput(addr);
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0 || (offset & (PS5_PAGE_SIZE - 1)) != 0 || len > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max()) || offset > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) - len) return SCE_KERNEL_ERROR_EINVAL;
    RequireFixedTarget(*addr, len, flags & ~3, alignment, prot);
    const bool shared = (flags & 3) == 1;
    GuestAllocations::Mutation mutation;
    const int placementFlags = flags & (GuestMapFixedFlag | 0x80 | 0x400000);
    void* placed = *addr;
    flags = PlaceHintInReservation(&placed, len, placementFlags, alignment);
    if (FixedNoOverwriteConflict(mutation, placed, len, flags)) return SCE_KERNEL_ERROR_ENOMEM;
    ReplaceFixedOverlap(mutation, placed, len, flags);
    void* mapped = MapPlaced("file map", placed, len, PROT_NONE, flags, alignment);
    GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(mapped, len);
    const int nativeProtection = LinuxProtFromSce(prot);
    const int nativeFlags = (shared ? MAP_SHARED : MAP_PRIVATE) | MAP_FIXED;
    const int mappedProtection = nativeProtection & ~PROT_EXEC;
    if (::mmap(mapped, len, mappedProtection, nativeFlags, descriptor, static_cast<off_t>(offset)) == MAP_FAILED) {
        const int error = errno;
        Unmap(mapped, len);
        throw std::system_error(error, std::generic_category(), "map guest shared memory");
    }
    if (mappedProtection != nativeProtection && ::mprotect(mapped, len, nativeProtection) != 0) {
        const int error = errno;
        Unmap(mapped, len);
        throw std::system_error(error, std::generic_category(), "make a guest file mapping executable");
    }
    try {
        mutation.Add(mapped, len, (prot & 3) != 0, (prot & 2) != 0, false);
    } catch (...) {
        Unmap(mapped, len);
        throw;
    }
    *addr = mapped;
    EraseReservations(mapped, len);
    RecordProtection(mapped, len, prot);
    Trace("map file %p+0x%zx offset=0x%llx prot=0x%x flags=0x%x", mapped, len, static_cast<unsigned long long>(offset), prot, flags);
    return 0;
}

int DoMapShared(void** addr, size_t len, int prot, HostSharedMemory object) {
    ValidateOutput(addr);
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0) return SCE_KERNEL_ERROR_EINVAL;
    const auto nativeProtection = LinuxProtFromSce(prot);
    GuestAllocations::Mutation mutation;
    void* mapped = MapPlaced("shared memory map", *addr, len, PROT_NONE, 0, PS5_PAGE_SIZE);
    try {
        if (::mmap(mapped, len, nativeProtection & ~PROT_EXEC, MAP_SHARED | MAP_FIXED, object, 0) == MAP_FAILED) throw std::system_error(errno, std::generic_category(), "map shared memory");
        if ((nativeProtection & PROT_EXEC) != 0 && ::mprotect(mapped, len, nativeProtection) != 0) throw std::system_error(errno, std::generic_category(), "make shared memory executable");
        mutation.Add(mapped, len, (prot & 3) != 0, (prot & 2) != 0, false);
    } catch (...) {
        Unmap(mapped, len);
        throw;
    }
    *addr = mapped;
    RecordProtection(mapped, len, prot);
    Trace("map shared %p+0x%zx prot=0x%x", mapped, len, prot);
    return 0;
}

struct GuestImageOverlap {
    std::uintptr_t base = 0;
    bool guestModule = false;
    bool containsStart = false;
};

struct GuestImageSearch {
    std::uintptr_t start = 0;
    std::uintptr_t end = 0;
    std::uintptr_t requested = 0;
    std::uintptr_t pageSize = 0;
    bool first = true;
    std::vector<GuestImageOverlap> images;
};

static int FindImagesOverlapping(dl_phdr_info* image, std::size_t, void* data) {
    auto& search = *static_cast<GuestImageSearch*>(data);
    const bool main = search.first;
    search.first = false;
    GuestImageOverlap overlap{.base = image->dlpi_addr, .guestModule = image->dlpi_name != nullptr && std::string_view(image->dlpi_name).ends_with(".guest.prx")};
    bool overlaps = false;
    for (int index = 0; index < image->dlpi_phnum; ++index) {
        const auto& header = image->dlpi_phdr[index];
        if (header.p_type != PT_LOAD) continue;
        const auto start = (image->dlpi_addr + header.p_vaddr) & ~(search.pageSize - 1);
        const auto end = (image->dlpi_addr + header.p_vaddr + header.p_memsz + search.pageSize - 1) & ~(search.pageSize - 1);
        if (search.end <= start || search.start >= end) continue;
        overlaps = true;
        if (search.requested >= start && search.requested < end) overlap.containsStart = true;
    }
    if (overlaps && !main) search.images.push_back(overlap);
    return 0;
}

int DoMprotect(const void* addr, size_t len, int prot, bool requireMappedStart) {
    Trace("protect %p+0x%zx prot=0x%x", addr, len, prot);
    const auto address = reinterpret_cast<std::uintptr_t>(addr);
    constexpr auto pageMask = static_cast<std::uintptr_t>(PS5_PAGE_SIZE - 1);
    const auto limit = std::numeric_limits<std::uintptr_t>::max();
    if (address == 0 || len == 0 || len > limit - address || address + len > limit - pageMask) throw std::invalid_argument("Invalid guest memory protection range");
    auto first = address & ~pageMask;
    auto end = (address + len + pageMask) & ~pageMask;
    GuestAllocations::GuestAllocationsGuestPages_nid_postfix(address, len, PS5_PAGE_SIZE, &first, &end);
    auto bytes = static_cast<std::size_t>(end - first);
    const void* pointer = reinterpret_cast<const void*>(first);
    const auto nativeProtection = LinuxProtFromSce(prot);
    RequireProtectTarget(addr, len, prot);
    if (GuestThreadStackHostRangeOverlaps(address, address + len))
        throw std::system_error(EACCES, std::generic_category(), "mprotect overlaps host-only guest thread stack pages");
    std::uintptr_t stackStart = 0;
    std::uintptr_t stackEnd = 0;
    if ((prot & GuestProtGpuReadWrite) == 0 && GuestThreadStack(address, &stackStart, &stackEnd) && address >= stackStart && address + len <= stackEnd) {
        constexpr std::uintptr_t hostPageMask = 0xfff;
        const auto requested = std::max(first, (stackStart + hostPageMask) & ~hostPageMask);
        const auto insideEnd = std::min(end, stackEnd & ~hostPageMask);
        if (requested >= insideEnd) return 0;
        auto* requestedPointer = reinterpret_cast<void*>(requested);
        const auto requestedBytes = static_cast<std::size_t>(insideEnd - requested);
        const auto inside = requested;
        auto* insidePointer = reinterpret_cast<void*>(inside);
        const auto insideBytes = static_cast<std::size_t>(insideEnd - inside);
        const int error = GuestWriteWatch::GuestWriteWatchProtect_nid_postfix(insidePointer, insideBytes, nativeProtection);
        if (error != 0) errno = error;
        const bool protectedPages = error == 0;
        if (!protectedPages) throw std::system_error(errno, std::generic_category(), "mprotect failed");
        if (inside != requested) RecordProtection(requestedPointer, static_cast<std::size_t>(inside - requested), prot);
        NoteGuestStackProtection(inside, insideBytes, (prot & 3) == 3);
        GuestAllocations::GuestAllocationsInvalidate_nid_postfix(inside, insideBytes);
        RecordProtection(insidePointer, insideBytes, prot);
        return 0;
    }
    GuestAllocations::Mutation mutation;
    mutation.RegisterMainImage();
    GuestImageSearch search{.start = first, .end = end, .requested = address, .pageSize = static_cast<std::uintptr_t>(::sysconf(_SC_PAGESIZE))};
    dl_iterate_phdr(FindImagesOverlapping, &search);
    for (const auto& image : search.images) {
        if (image.guestModule) mutation.RegisterImage(reinterpret_cast<const void*>(image.base));
        else if (image.containsStart) throw std::invalid_argument("Memory protection of a foreign image is not supported");
    }
    mutation.TrimToRegistered(PS5_PAGE_SIZE, pointer, bytes);
    std::vector<std::pair<const void*, std::size_t>> spans;
    mutation.ForRegistered(pointer, bytes, [&](const void* span, std::size_t spanBytes) { spans.emplace_back(span, spanBytes); });
    if (requireMappedStart && (spans.empty() || spans.front().first != pointer)) return SCE_KERNEL_ERROR_EINVAL;
    for (const auto& [span, spanBytes] : spans) mutation.RequireUnpinned(span, spanBytes);
    for (const auto& [span, spanBytes] : spans) {
        mutation.Protect(span, spanBytes, (prot & 3) != 0, (prot & 2) != 0, (prot & GuestProtGpuReadWrite) != 0, (prot & GuestProtGpuWrite) != 0, [&] {
            if (const int error = GuestWriteWatch::GuestWriteWatchProtect_nid_postfix(const_cast<void*>(span), spanBytes, nativeProtection); error != 0)
                throw std::system_error(error, std::generic_category(), "mprotect failed");
        });
        RecordProtection(span, spanBytes, prot);
    }
    return 0;
}

std::atomic<void (*)()> g_retypePause{nullptr};

int DoMtypeprotect(const void* addr, size_t len, int type, int prot, bool requireMappedStart) {
    const int result = DoMprotect(addr, len, prot, requireMappedStart);
    if (result != 0) return result;
    const auto address = reinterpret_cast<std::uintptr_t>(addr);
    constexpr auto pageMask = static_cast<std::uintptr_t>(PS5_PAGE_SIZE - 1);
    const auto first = address & ~pageMask;
    const auto end = (address + len + pageMask) & ~pageMask;
    const auto pool = DirectMemoryPoolLock();
    std::lock_guard lock(g_directLock);
    std::vector<std::pair<std::uint64_t, std::size_t>> physical;
    auto it = g_directMappings.lower_bound(first);
    if (it != g_directMappings.begin() && std::prev(it)->second.end > first) --it;
    for (; it != g_directMappings.end() && it->first < end; ++it) {
        const auto low = std::max(it->first, first);
        const auto high = std::min(it->second.end, end);
        physical.emplace_back(it->second.phys + low - it->first, high - low);
    }
    if (const auto pause = g_retypePause.load(std::memory_order_acquire)) pause();
    for (const auto& [phys, bytes] : physical) DirectMemoryRetypeLocked(pool, static_cast<int64_t>(phys), bytes, type);
    return result;
}

int DoMunmap(void* addr, size_t len) {
    Trace("unmap %p+0x%zx", addr, len);
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0 || !addr) return SCE_KERNEL_ERROR_EINVAL;
    GuestArena::GuestArenaRequireMapperAccess_nid_no_patch(addr, len);
    GuestAllocations::Mutation mutation;
    if (!mutation.Overlaps(addr, len)) return 0;
    UnmapRegistered(mutation, addr, len);
    return 0;
}

static bool RegisteredPiecesReleasable(const GuestAllocations::Mutation& mutation, const void* addr, size_t len) {
    bool releasable = true;
    mutation.ForRegistered(addr, len, [&](const void* piece, std::size_t bytes) { releasable = releasable && mutation.Covers(piece, bytes); });
    return releasable;
}

static bool ArenaUsedOutsideRegistered(const GuestAllocations::Mutation& mutation, const void* addr, size_t len) {
    if (!GuestArena::GuestArenaAvailable_nid_postfix()) return false;
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    auto cursor = start;
    bool used = false;
    const auto checkGapBefore = [&](std::uintptr_t end) {
        std::uintptr_t usedStart = 0, usedEnd = 0;
        if (cursor < end && GuestArena::GuestArenaNextUsed_nid_no_patch(cursor, &usedStart, &usedEnd) && usedStart < end) used = true;
    };
    mutation.ForRegistered(addr, len, [&](const void* piece, std::size_t bytes) {
        const auto base = reinterpret_cast<std::uintptr_t>(piece);
        checkGapBefore(base);
        cursor = base + bytes;
    });
    checkGapBefore(start + len);
    return used;
}

static int DoReserveVirtualImpl(void** addr, size_t len, int flags, size_t alignment) {
    ValidateOutput(addr);
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0) return SCE_KERNEL_ERROR_EINVAL;
    GuestAllocations::Mutation mutation;
    const bool fixed = *addr != nullptr && (flags & GuestMapFixedFlag) != 0;
    if (fixed) {
        if (GuestArena::GuestArenaMapperOnly_nid_no_patch(*addr, len)) {
            if (!FixedReserveValid(*addr, len, alignment)) return SCE_KERNEL_ERROR_EINVAL;
            GuestArena::GuestArenaRequireMapperAccess_nid_no_patch(*addr, len);
        }
        if (GuestArena::GuestArenaAvailable_nid_postfix() && !GuestArena::GuestArenaFixedTarget_nid_no_patch(*addr, len)) return SCE_KERNEL_ERROR_EINVAL;
        if (FixedNoOverwriteConflict(mutation, *addr, len, flags)) return SCE_KERNEL_ERROR_ENOMEM;
        if (mutation.Covers(*addr, len)) {
            constexpr int GuestMapNoOverwrite = 0x80;
            if ((flags & GuestMapNoOverwrite) == 0 && RemapFixedIntoRegistered(mutation, *addr, len, 0, GuestMapFixedFlag)) {
                RecordProtection(*addr, len, -1);
                RecordReservation(*addr, len);
                return 0;
            }
        }
        if (!RegisteredPiecesReleasable(mutation, *addr, len)) mutation.RequireAvailable(*addr, len);
        RequireResidentUnpinned(mutation, reinterpret_cast<std::uintptr_t>(*addr), len);
        mutation.RequireUnpinned(*addr, len);
        if (ArenaUsedOutsideRegistered(mutation, *addr, len)) {
            Trace("reserve %p+0x%zx blocked by a used range outside its registered pieces", *addr, len);
            return SCE_KERNEL_ERROR_ENOMEM;
        }
        try {
            ValidateRange(*addr, len, ValidateAlignment(alignment));
        } catch (const std::invalid_argument&) {
            return SCE_KERNEL_ERROR_EINVAL;
        }
        ReplaceFixedOverlap(mutation, *addr, len, flags);
    }
    constexpr int GuestMapNoCoalesce = 0x400000;
    void* mapped = nullptr;
    if (fixed) {
        try {
            mapped = MapAligned("virtual range reservation", *addr, len, PROT_NONE, GuestMapFixedFlag | (flags & GuestMapNoCoalesce), alignment, !InMapperWindow(*addr, len));
        } catch (const std::invalid_argument&) {
            return SCE_KERNEL_ERROR_EINVAL;
        }
    } else {
        mapped = MapAligned("virtual range reservation", *addr, len, PROT_NONE, 0, alignment);
    }
    try {
        mutation.Add(mapped, len, false, false, false);
    } catch (...) {
        Unmap(mapped, len);
        throw;
    }
    *addr = mapped;
    RecordReservation(mapped, len);
    Trace("reserve %p+0x%zx flags=0x%x align=0x%zx", mapped, len, flags, alignment);
    return 0;
}

int DoReserveVirtual(void** addr, size_t len, int flags, size_t alignment) {
    void* const requested = addr ? *addr : nullptr;
    const int result = DoReserveVirtualImpl(addr, len, flags, alignment);
    if (result != 0) Trace("reserve %p+0x%zx flags=0x%x failed: 0x%x", requested, len, flags, static_cast<unsigned>(result));
    return result;
}

void CreateDirectMemoryBacking(int64_t start, size_t len) {
    std::lock_guard lock(g_directLock);
    const auto first = static_cast<std::uint64_t>(start);
    const auto last = first + len;
    if (auto block = g_physBlocks.upper_bound(first); (block != g_physBlocks.end() && block->first < last) || (block != g_physBlocks.begin() && std::prev(block)->second.end > first)) throw std::runtime_error("physical allocation overlaps live direct memory");
    const auto backing = std::make_shared<PhysicalBacking>(len, first);
    std::map<std::uint64_t, PhysicalPage> pages;
    for (std::size_t offset = 0; offset < len; offset += PS5_PAGE_SIZE) pages.emplace(first + offset, PhysicalPage{backing, offset});
    g_physBlocks.emplace(first, PhysicalBlock{last, first, backing});
    g_physPages.merge(pages);
    Trace("allocate physical 0x%llx+0x%zx", static_cast<unsigned long long>(first), len);
}

void ForgetDirectMemory(int64_t start, size_t len) {
    const auto first = static_cast<std::uint64_t>(start);
    std::lock_guard lock(g_directLock);
    ValidatePhysicalRange(first, len);
    SplitPhysicalBlock(first);
    SplitPhysicalBlock(first + len);
    g_physBlocks.erase(g_physBlocks.lower_bound(first), g_physBlocks.lower_bound(first + len));
    g_physPages.erase(g_physPages.lower_bound(first), g_physPages.lower_bound(first + len));
    ErasePhysMappings(first, first + len);
    Trace("release physical 0x%llx+0x%zx", static_cast<unsigned long long>(first), len);
}

bool GuestReservation(std::uintptr_t addr, std::uintptr_t* start, std::uintptr_t* end) {
    std::lock_guard lock(g_reservationLock);
    const auto next = g_reservations.upper_bound(addr);
    if (next == g_reservations.begin()) return false;
    const auto containing = std::prev(next);
    if (addr >= containing->second) return false;
    *start = containing->first;
    *end = containing->second;
    return true;
}

bool GuestProtection(uintptr_t addr, int* prot) {
    std::lock_guard lock(g_protectionLock);
    auto next = g_protections.upper_bound(addr);
    if (next == g_protections.begin()) return false;
    const auto containing = std::prev(next);
    if (addr >= containing->second.end) return false;
    *prot = containing->second.prot;
    return true;
}

void GuestPageTableUsage(std::uint64_t granularity, std::uint64_t* cpuEntries, std::uint64_t* gpuEntries) {
    constexpr std::uint64_t GpuDirectorySpan = 1ULL << 30;
    struct DirectSpan {
        std::uintptr_t start;
        std::uintptr_t end;
        std::uint64_t phys;
    };
    std::vector<DirectSpan> direct;
    {
        std::lock_guard lock(g_directLock);
        direct.reserve(g_directMappings.size());
        for (const auto& [start, mapping] : g_directMappings) direct.push_back({start, mapping.end, mapping.phys});
    }
    const auto largePage = [&](std::uintptr_t granule) {
        const auto next = std::upper_bound(direct.begin(), direct.end(), granule, [](std::uintptr_t address, const DirectSpan& span) { return address < span.start; });
        if (next == direct.begin()) return false;
        const auto& span = *std::prev(next);
        return granule + granularity <= span.end && (span.phys + (granule - span.start)) % granularity == 0;
    };
    std::uint64_t cpu = 0;
    std::uint64_t gpu = 0;
    std::uint64_t cpuNext = 0;
    std::uint64_t gpuNext = 0;
    std::uint64_t directoryNext = 0;
    std::lock_guard lock(g_protectionLock);
    for (const auto& [start, range] : g_protections) {
        if (range.end <= start) continue;
        const auto first = start / granularity;
        const auto last = (range.end - 1) / granularity;
        if (last + 1 > std::max(first, cpuNext)) cpu += last + 1 - std::max(first, cpuNext);
        cpuNext = std::max(cpuNext, last + 1);
        if ((range.prot & GuestProtGpuReadWrite) == 0) continue;
        const auto firstDirectory = start / GpuDirectorySpan;
        const auto lastDirectory = (range.end - 1) / GpuDirectorySpan;
        if (lastDirectory + 1 > std::max(firstDirectory, directoryNext)) gpu += lastDirectory + 1 - std::max(firstDirectory, directoryNext);
        directoryNext = std::max(directoryNext, lastDirectory + 1);
        for (auto granule = std::max(first, gpuNext); granule <= last; ++granule) {
            const auto address = static_cast<std::uintptr_t>(granule * granularity);
            if (address < start || address + granularity > range.end || !largePage(address)) ++gpu;
        }
        gpuNext = std::max(gpuNext, last + 1);
    }
    *cpuEntries = cpu;
    *gpuEntries = gpu;
}

bool QueryDirectMapping(std::uintptr_t address, std::uintptr_t* start, std::uintptr_t* end, std::uint64_t* offset, int* memoryType) {
    std::uint64_t phys;
    {
        std::lock_guard lock(g_directLock);
        const auto next = g_directMappings.upper_bound(address);
        if (next == g_directMappings.begin()) return false;
        const auto it = std::prev(next);
        if (address >= it->second.end) return false;
        *start = it->first;
        *end = it->second.end;
        *offset = it->second.phys;
        phys = it->second.phys + (address - it->first);
    }
    std::int64_t blockStart = 0;
    std::int64_t blockEnd = 0;
    if (!DirectMemoryFind(static_cast<std::int64_t>(phys), false, &blockStart, &blockEnd, memoryType)) return false;
    const auto behind = phys - static_cast<std::uint64_t>(blockStart);
    const auto ahead = static_cast<std::uint64_t>(blockEnd) - phys;
    if (address - *start > behind) {
        *offset += address - *start - behind;
        *start = address - behind;
    }
    if (*end - address > ahead) *end = address + ahead;
    return true;
}

bool DirectMemoryAliased(std::uintptr_t address, std::size_t bytes) {
    const auto end = address + bytes;
    std::lock_guard lock(g_directLock);
    auto it = g_directMappings.upper_bound(address);
    if (it != g_directMappings.begin()) --it;
    for (; it != g_directMappings.end() && it->first < end; ++it) {
        if (it->second.end <= address) continue;
        const auto first = std::max<std::uintptr_t>(address, it->first);
        const auto last = std::min<std::uintptr_t>(end, it->second.end);
        const auto phys = it->second.phys + (first - it->first);
        if (MappingsSharingPhys(phys, phys + (last - first)).size() > 1) return true;
    }
    return false;
}

std::optional<DirectMemoryView> FirstPhysicalView(std::uint64_t first, std::uint64_t last) {
    std::lock_guard lock(g_directLock);
    auto span = g_physicalSpans.lower_bound(first);
    if (span != g_physicalSpans.begin() && std::prev(span)->second.end > first) --span;
    if (span == g_physicalSpans.end() || span->first >= last) return std::nullopt;
    auto mapping = g_directMappings.find(span->second.bases.front());
    if (mapping == g_directMappings.end()) throw std::logic_error("a physical span lists a direct mapping that does not exist");
    const auto clip = [&](const auto& entry, std::uintptr_t& viewStart, std::uintptr_t& viewEnd) {
        const auto entryLast = entry.second.phys + (entry.second.end - entry.first);
        viewStart = entry.first + (std::max(first, entry.second.phys) - entry.second.phys);
        viewEnd = entry.first + (std::min(last, entryLast) - entry.second.phys);
    };
    std::uintptr_t viewStart = 0;
    std::uintptr_t viewEnd = 0;
    clip(*mapping, viewStart, viewEnd);
    for (auto next = std::next(mapping); viewEnd == mapping->second.end && next != g_directMappings.end() && next->first == viewEnd; mapping = next++) {
        if (next->second.phys < first || next->second.phys >= last) break;
        std::uintptr_t nextStart = 0;
        clip(*next, nextStart, viewEnd);
    }
    return DirectMemoryView{viewStart, viewEnd - viewStart};
}

std::optional<DirectMemoryView> MapperOnlyView(std::uint64_t first, std::uint64_t last) {
    std::lock_guard lock(g_directLock);
    for (const auto base : MappingsSharingPhys(first, last)) {
        const auto& mapping = g_directMappings.at(base);
        const auto low = std::max(first, mapping.phys);
        const auto high = std::min(last, mapping.phys + (mapping.end - base));
        const DirectMemoryView view{base + (low - mapping.phys), static_cast<std::size_t>(high - low)};
        if (low < high && GuestArena::GuestArenaMapperOnly_nid_no_patch(reinterpret_cast<void*>(view.address), view.bytes)) return view;
    }
    return std::nullopt;
}

void UnmapDirectMemoryRange(int64_t start, size_t len) {
    const auto first = static_cast<std::uint64_t>(start);
    const auto last = first + len;
    if (const auto view = MapperOnlyView(first, last)) GuestArena::GuestArenaRequireMapperAccess_nid_no_patch(reinterpret_cast<void*>(view->address), view->bytes);
    GuestAllocations::Mutation mutation;
    for (auto view = FirstPhysicalView(first, last); view;) {
        Trace("unmap released view %p+0x%zx", reinterpret_cast<void*>(view->address), view->bytes);
        UnmapRegistered(mutation, reinterpret_cast<void*>(view->address), view->bytes);
        const auto unmapped = *view;
        view = FirstPhysicalView(first, last);
        if (view && view->address == unmapped.address && view->bytes == unmapped.bytes) throw std::runtime_error("released direct memory view survived its unmap");
    }
}

void DirectMemoryPauseBeforeRetypeForTest(void (*pause)()) {
    g_retypePause.store(pause, std::memory_order_release);
}

bool DirectMemoryReleaseClaimed(std::uint64_t first, std::uint64_t last, std::uint64_t* claimEnd) {
    std::lock_guard lock(g_directLock);
    return ReleasingLocked(first, last, claimEnd);
}

bool DirectMemoryTryAddReleaseClaim(std::uint64_t first, std::uint64_t last) {
    std::lock_guard lock(g_directLock);
    if (MapHeldLocked(first, last)) return false;
    g_releaseClaims.emplace(first, last);
    return true;
}

bool DirectMemoryMapHeld(std::uint64_t first, std::uint64_t last) {
    std::lock_guard lock(g_directLock);
    return MapHeldLocked(first, last);
}

void DirectMemoryRemoveReleaseClaim(std::uint64_t first) {
    std::lock_guard lock(g_directLock);
    g_releaseClaims.erase(first);
}
