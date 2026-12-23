#include "prx/libc/include/GuestWriteWatch.hpp"
#include "prx/libc/include/FatalLine.hpp"
#include <algorithm>
#include <array>
#include <string>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <type_traits>
#include <utility>
#include <thread>
#include <vector>
#include <chrono>
#include <csignal>
#include <cstring>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <mach/semaphore.h>
#include <memory>
#include <os/lock.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/ucontext.h>
#include <unistd.h>

namespace GuestWriteWatch {
namespace {

extern "C" {
std::size_t GuestFaultCopyBytes(void* destination, const void* source, std::size_t bytes);
extern const char GuestFaultCopyBytewise[];
extern const char GuestFaultCopyResume[];
}

__asm__(
    ".text\n"
    ".p2align 4\n"
    ".private_extern _GuestFaultCopyBytes\n"
    "_GuestFaultCopyBytes:\n"
    "    cmp x2, #16\n"
    "    b.lo 2f\n"
    "1:\n"
    "    ldp x3, x4, [x1]\n"
    "    stp x3, x4, [x0]\n"
    "    add x1, x1, #16\n"
    "    add x0, x0, #16\n"
    "    sub x2, x2, #16\n"
    "    cmp x2, #16\n"
    "    b.hs 1b\n"
    "2:\n"
    "    cbz x2, 4f\n"
    ".private_extern _GuestFaultCopyBytewise\n"
    ".alt_entry _GuestFaultCopyBytewise\n"
    "_GuestFaultCopyBytewise:\n"
    "3:\n"
    "    ldrb w3, [x1]\n"
    "    strb w3, [x0]\n"
    "    add x1, x1, #1\n"
    "    add x0, x0, #1\n"
    "    subs x2, x2, #1\n"
    "    b.ne 3b\n"
    ".private_extern _GuestFaultCopyResume\n"
    ".alt_entry _GuestFaultCopyResume\n"
    "_GuestFaultCopyResume:\n"
    "4:\n"
    "    mov x0, x2\n"
    "    ret\n");

bool ResumeFaultCopy(const siginfo_t* info, void* context) {
    if (info == nullptr || context == nullptr || info->si_code <= 0 || info->si_code >= SI_USER) return false;
    auto* state = static_cast<ucontext_t*>(context)->uc_mcontext;
    if (state == nullptr) return false;
    const auto pc = static_cast<std::uintptr_t>(arm_thread_state64_get_pc(state->__ss));
    if (pc < reinterpret_cast<std::uintptr_t>(&GuestFaultCopyBytes) || pc >= reinterpret_cast<std::uintptr_t>(GuestFaultCopyResume)) return false;
    const char* resume = pc < reinterpret_cast<std::uintptr_t>(GuestFaultCopyBytewise) ? GuestFaultCopyBytewise : GuestFaultCopyResume;
    arm_thread_state64_set_pc_fptr(state->__ss, reinterpret_cast<void*>(const_cast<char*>(resume)));
    return true;
}

class Watch {
public:
    struct Link {
        std::uintptr_t begin;
        std::uintptr_t end;
        std::uintptr_t other;
    };

    static Watch& Get() {
        static auto* watch = new Watch;
        return *watch;
    }

    bool Available() const {
        return _available;
    }

    void Register(std::uintptr_t begin, std::uintptr_t end) {
        if (!_available || end <= begin) return;
        begin = pageStart(begin);
        end = pageEnd(end);
        if (end <= begin) return;
        std::vector<std::uint8_t> pages((end - begin) / _page, Written | Fresh);
        std::vector<bool> queried(pages.size(), false);
        const Lock lock(_lock, SiteRegister);
        struct HoldTimer {
            Watch& watch;
            std::uintptr_t bytes;
            std::chrono::steady_clock::time_point start;
            ~HoldTimer() {
                if (!watch._lock.profiled) return;
                const auto us = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
                watch._collectStats.registers.fetch_add(1, std::memory_order_relaxed);
                watch._collectStats.registerUs.fetch_add(us, std::memory_order_relaxed);
                for (auto seen = watch._collectStats.registerMaxUs.load(); us > seen && !watch._collectStats.registerMaxUs.compare_exchange_weak(seen, us);) {
                }
                for (auto seen = watch._collectStats.registerMaxBytes.load(); bytes > seen && !watch._collectStats.registerMaxBytes.compare_exchange_weak(seen, bytes);) {
                }
            }
        } holdTimer{*this, end - begin, _lock.profiled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{}};
        const auto phaseStart = holdTimer.start;
        std::uint64_t regionQueries = 0;
        const auto phaseUs = [&](std::chrono::steady_clock::time_point& from) {
            const auto now = std::chrono::steady_clock::now();
            const auto us = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(now - from).count());
            from = now;
            return us;
        };
        auto phaseAt = phaseStart;
        std::array<std::uint64_t, 4> phases{};
        for (auto cursor = begin; cursor < end;) {
            ++regionQueries;
            mach_vm_address_t address = cursor;
            mach_vm_size_t size = 0;
            vm_region_basic_info_data_64_t info{};
            mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
            mach_port_t object = MACH_PORT_NULL;
            if (mach_vm_region(mach_task_self(), &address, &size, VM_REGION_BASIC_INFO_64, reinterpret_cast<vm_region_info_t>(&info), &count, &object) != KERN_SUCCESS || address >= end) break;
            const auto first = std::max<std::uintptr_t>(cursor, address);
            const auto last = std::min<std::uintptr_t>(end, address + size);
            const std::uint8_t protection = ((info.protection & VM_PROT_READ) ? PROT_READ : 0) | ((info.protection & VM_PROT_WRITE) ? PROT_WRITE : 0) | ((info.protection & VM_PROT_EXECUTE) ? PROT_EXEC : 0);
            for (auto page = first; page < last; page += _page) {
                pages[(page - begin) / _page] = Written | Fresh | protection;
                queried[(page - begin) / _page] = true;
            }
            cursor = last;
        }
        if (_lock.profiled) phases[0] = phaseUs(phaseAt);
        forEachPage(begin, end, [&](std::uintptr_t page, std::uint8_t& state) {
            auto& entry = pages[(page - begin) / _page];
            const std::uint8_t recorded = state & ProtectionMask;
            const bool armed = (state & Protected) != 0 && (entry & ProtectionMask) == (recorded & ~PROT_WRITE);
            if (armed || (state & ReadTrapped) != 0 || !queried[(page - begin) / _page]) entry = static_cast<std::uint8_t>(Written | Fresh | recorded);
            else state = static_cast<std::uint8_t>(state & ~Protected);
        });
        dropTraps(begin, end);
        dropOpened(begin, end);
        if (_lock.profiled) phases[1] = phaseUs(phaseAt);
        // Inside one registered range (the arena's, registered whole): its states are reset in place, as
        // erase and a new range would leave them. Splitting it copied all of its page states, ~128 MB each
        // for the arena's, and held the lock ~20-130 ms per registration.
        // APS5_SPLIT_WATCH_REGISTER=1 splits as before.
        static const bool split = std::getenv("APS5_SPLIT_WATCH_REGISTER") != nullptr;
        if (auto host = _ranges.upper_bound(begin); !split && host != _ranges.begin() && std::prev(host)->second.end >= end) {
            --host;
            auto& range = host->second;
            for (auto page = begin; page < end; page += _page) {
                const auto index = (page - host->first) / _page;
                auto& state = range.pages[index];
                if ((state & (Protected | ReadTrapped)) != 0) ::mprotect(reinterpret_cast<void*>(page), _page, state & ProtectionMask);
                state = pages[(page - begin) / _page];
                range.chunks[index / ChunkPages] = 1;
            }
            if (_lock.profiled) phases[2] = phaseUs(phaseAt);
            return;
        }
        erase(begin, end);
        if (_lock.profiled) phases[2] = phaseUs(phaseAt);
        _ranges.emplace(begin, Range{end, std::move(pages)});
        publishCoverage();
        if (_lock.profiled) {
            phases[3] = phaseUs(phaseAt);
            const auto total = phases[0] + phases[1] + phases[2] + phases[3];
            if (total > 20000) std::fprintf(stderr, "[watch] register 0x%llx+0x%llx held the lock %.1f ms: %llu region queries %.1f ms, reconcile %.1f ms, erase %.1f ms, publish %.1f ms (%zu ranges)\n", static_cast<unsigned long long>(begin), static_cast<unsigned long long>(end - begin), total / 1000.0, static_cast<unsigned long long>(regionQueries), phases[0] / 1000.0, phases[1] / 1000.0, phases[2] / 1000.0, phases[3] / 1000.0, _ranges.size());
        }
    }

    bool Unregister(std::uintptr_t begin, std::uintptr_t end) {
        if (!_available || end <= begin) return false;
        begin = pageStart(begin);
        end = pageEnd(end);
        if (end <= begin) return false;
        const Lock lock(_lock, SiteUnregister);
        dropTraps(begin, end);
        dropOpened(begin, end);
        const bool removed = erase(begin, end);
        if (removed) publishCoverage();
        return removed;
    }

    bool Alias(std::uintptr_t first, std::uintptr_t second, std::uintptr_t bytes) {
        if (!_available || bytes == 0 || first == second || (first | second | bytes) % _page != 0) return false;
        const Lock lock(_lock, SiteTraps);
        if (!covers(first, first + bytes) || !covers(second, second + bytes) || trapCovers(first, first + bytes) || trapCovers(second, second + bytes)) return false;
        for (const auto& link : {Link{first, first + bytes, second}, Link{second, second + bytes, first}})
            _links.insert(std::ranges::upper_bound(_links, link.begin, {}, &Link::begin), link);
        _longestLink = std::max(_longestLink, bytes);
        return true;
    }

    // Answered without the lock from a coalesced copy of the ranges, published under the lock by every
    // change: the draw committer asks per storage layer and per clear, and queued behind faults and
    // collections (which hold the lock over page compares and mprotect) it spent ~7% of its time here.
    // APS5_LOCKED_WATCH_COVERS=1 answers under the lock as before.
    bool Covers(std::uintptr_t begin, std::uintptr_t end) {
        if (!_available) return false;
        static const bool locked = std::getenv("APS5_LOCKED_WATCH_COVERS") != nullptr;
        if (locked) {
            const Lock lock(_lock, SiteCovers);
            return covers(begin, end);
        }
        const auto coverage = std::atomic_load_explicit(&_coverage, std::memory_order_acquire);
        if (coverage == nullptr) return false;
        auto it = std::upper_bound(coverage->begin(), coverage->end(), begin, [](std::uintptr_t address, const auto& run) { return address < run.first; });
        if (it == coverage->begin()) return false;
        --it;
        return begin < it->second && end <= it->second;
    }

    // Answered without the lock from the same coalesced copy as Covers (the driver asks per stored block);
    // APS5_LOCKED_WATCH_COVERS=1 answers under the lock as well.
    bool Overlaps(std::uintptr_t begin, std::uintptr_t end) {
        if (!_available) return false;
        static const bool locked = std::getenv("APS5_LOCKED_WATCH_COVERS") != nullptr;
        if (locked) {
            const Lock lock(_lock, SiteOverlaps);
            const auto next = _ranges.upper_bound(begin);
            return (next != _ranges.begin() && std::prev(next)->second.end > begin) || (next != _ranges.end() && next->first < end);
        }
        const auto coverage = std::atomic_load_explicit(&_coverage, std::memory_order_acquire);
        if (coverage == nullptr) return false;
        const auto next = std::upper_bound(coverage->begin(), coverage->end(), begin, [](std::uintptr_t address, const auto& run) { return address < run.first; });
        return (next != coverage->begin() && std::prev(next)->second > begin) || (next != coverage->end() && next->first < end);
    }

    bool HandleFault(std::uintptr_t address) {
        if (!_available) return false;
        if (readTrapped(address)) return resolveTrap(address, false);
        return record(address);
    }

    // Fresh pages were never collected since they were registered: Take::Fresh reports and arms only them,
    // Take::Armed leaves them for the caller that tracks them separately.
    enum class Take { All, Armed, Fresh };

    bool Collect(std::uintptr_t begin, std::uintptr_t end, void (*written)(void*, std::uintptr_t, std::uintptr_t), void* context, Take take = Take::All) {
        if (!_available) return false;
        static const bool profiled = std::getenv("APS5_PROFILE_DRAW") != nullptr;
        if (profiled) countCollect(begin, end);
        begin = pageStart(begin);
        end = pageEnd(end);
        if (end <= begin) return true;
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> runs;
        std::vector<std::uintptr_t> aliased;
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> aliasRuns;
        {
            const Lock lock(_lock, SiteCollect);
            if (take != Take::Fresh && !covers(begin, end)) return false;
            std::vector<Link> links;
            anyLink(begin, end, [&](const Link& link) {
                links.push_back(link);
                return false;
            });
            const auto wanted = [&](std::uint8_t state) {
                if ((state & Written) == 0) return false;
                const bool fresh = (state & Fresh) != 0;
                return !((take == Take::Armed && fresh) || (take == Take::Fresh && !fresh));
            };
            const auto consume = [&](std::uintptr_t page, std::uint8_t& state) {
                state &= static_cast<std::uint8_t>(~Fresh);
                if (inHostWrite(page)) return;
                state &= static_cast<std::uint8_t>(~Written);
                if ((state & PROT_WRITE) != 0) state |= Protected;
            };
            std::vector<std::pair<std::uintptr_t, std::uint8_t*>> views;
            forEachMarkedPage(begin, end, [&](std::uintptr_t page, std::uint8_t& state) {
                views.clear();
                for (const auto& link : links)
                    if (page >= link.begin && page < link.end)
                        if (auto* other = pageState(link.other + (page - link.begin))) views.emplace_back(link.other + (page - link.begin), other);
                if (!views.empty()) {
                    const bool own = wanted(state);
                    if (!own && std::none_of(views.begin(), views.end(), [&](const auto& view) { return wanted(*view.second); })) return;
                    if (!runs.empty() && runs.back().second == page) runs.back().second = page + _page;
                    else runs.emplace_back(page, page + _page);
                    if (own) consume(page, state);
                    for (auto& [other, otherState] : views) {
                        aliased.push_back(other);
                        if (wanted(*otherState)) consume(other, *otherState);
                    }
                    return;
                }
                const bool fresh = (state & Fresh) != 0;
                if ((take == Take::Armed && fresh) || (take == Take::Fresh && !fresh)) return;
                if ((state & Written) == 0) return;
                state &= static_cast<std::uint8_t>(~Fresh);
                if (!runs.empty() && runs.back().second == page) runs.back().second = page + _page;
                else runs.emplace_back(page, page + _page);
                if (inHostWrite(page)) return;
                state &= static_cast<std::uint8_t>(~Written);
                if ((state & PROT_WRITE) != 0) state |= Protected;
            });
            std::sort(aliased.begin(), aliased.end());
            aliased.erase(std::unique(aliased.begin(), aliased.end()), aliased.end());
            for (const auto page : aliased) {
                if (!aliasRuns.empty() && aliasRuns.back().second == page) aliasRuns.back().second = page + _page;
                else aliasRuns.emplace_back(page, page + _page);
            }
            for (const auto& [first, last] : runs) protect(first, last);
            for (const auto& [first, last] : aliasRuns) protect(first, last);
        }
        for (const auto& [first, last] : runs) written(context, first, last);
        for (const auto& [first, last] : aliasRuns) written(context, first, last);
        return true;
    }

    // The guest's own SIGSEGV or SIGBUS disposition: faults the watch does not own go to it instead of
    // replacing the watch's handler, which would leave every watched page faulting forever.
    bool ChainSignal(int signal, void (*handler)(int)) {
        if (!_available || (signal != SIGSEGV && signal != SIGBUS)) return false;
        struct sigaction chained {};
        chained.sa_handler = handler;
        sigemptyset(&chained.sa_mask);
        (signal == SIGBUS ? _previousBus : _previousSegv) = chained;
        return true;
    }

    void ProtectionChanged(std::uintptr_t begin, std::uintptr_t end, int protection) {
        if (!_available || end <= begin) return;
        begin = pageStart(begin);
        end = pageEnd(end);
        if (end <= begin) return;
        withoutTraps(begin, end, false, SiteProtectionChanged, [&] {
            forEachPage(begin, end, [&](std::uintptr_t, std::uint8_t& state) {
                state = static_cast<std::uint8_t>(Written | (state & Fresh) | (protection & ProtectionMask));
            });
        });
    }

    int Protect(std::uintptr_t begin, std::uintptr_t end, int protection) {
        if (!_available) return ::mprotect(reinterpret_cast<void*>(begin), end - begin, protection) == 0 ? 0 : errno;
        const auto first = pageStart(begin);
        const auto last = pageEnd(end);
        return withoutTraps(first, last, true, SiteProtectionChanged, [&] {
            if (::mprotect(reinterpret_cast<void*>(begin), end - begin, protection) != 0) return errno;
            if (first < last) {
                forEachPage(first, last, [&](std::uintptr_t, std::uint8_t& state) {
                    state = static_cast<std::uint8_t>(Written | (state & Fresh) | (protection & ProtectionMask));
                });
            }
            return 0;
        });
    }

    void BeginHostWrite(std::uintptr_t begin, std::uintptr_t end) {
        if (!_available || end <= begin) return;
        begin = pageStart(begin);
        end = pageEnd(end);
        if (end <= begin || !Overlaps(begin, end)) return;
        withoutTraps(begin, end, true, SiteBeginHost, [&] { openHostWrite(begin, end); });
    }

    bool TryBeginHostWrite(std::uintptr_t begin, std::uintptr_t end) {
        if (!_available || end <= begin) return true;
        begin = pageStart(begin);
        end = pageEnd(end);
        if (end <= begin || !Overlaps(begin, end)) return true;
        std::vector<std::uintptr_t> trapped;
        {
            const Lock lock(_lock, SiteBeginHost);
            if (!trapCovers(begin, end) && !resolvingCovers(begin, end, Owner::Others)) {
                untrap(begin, end);
                openHostWrite(begin, end);
                return true;
            }
            for (const auto& [first, last] : _traps)
                if (first < end && begin < last) trapped.push_back(pageStart(std::max(first, begin)));
        }
        for (const auto page : trapped)
            if (!resolveDetached(page)) break;
        return false;
    }

    void openHostWrite(std::uintptr_t begin, std::uintptr_t end) {
        _hostWrites.emplace_back(begin, end);
        _openHostWrites.fetch_add(1, std::memory_order_release);
        std::uintptr_t runBegin = 0;
        std::uintptr_t runEnd = 0;
        int runProtection = 0;
        const auto openRun = [&] {
            if (runEnd != runBegin && ::mprotect(reinterpret_cast<void*>(runBegin), runEnd - runBegin, runProtection) != 0)
                for (auto page = runBegin; page < runEnd; page += _page) ::mprotect(reinterpret_cast<void*>(page), _page, runProtection);
            runBegin = runEnd = 0;
        };
        forEachPage(begin, end, [&](std::uintptr_t page, std::uint8_t& state) {
            if ((state & PROT_WRITE) == 0) return;
            if ((state & Protected) != 0) {
                const int protection = state & ProtectionMask;
                if (page != runEnd || protection != runProtection) {
                    openRun();
                    runBegin = page;
                    runProtection = protection;
                }
                runEnd = page + _page;
            }
            state = static_cast<std::uint8_t>((state & (ProtectionMask | Fresh)) | Written);
        });
        openRun();
    }

    void EndHostWrite(std::uintptr_t begin, std::uintptr_t end) {
        if (!_available || end <= begin) return;
        begin = pageStart(begin);
        end = pageEnd(end);
        if (end <= begin || _openHostWrites.load(std::memory_order_acquire) == 0) return;
        const Lock lock(_lock, SiteEndHost);
        const auto found = std::find(_hostWrites.begin(), _hostWrites.end(), std::pair{begin, end});
        if (found == _hostWrites.end()) return;
        _hostWrites.erase(found);
        _openHostWrites.fetch_sub(1, std::memory_order_release);
    }

    bool BeginUntrapped(std::uintptr_t begin, std::uintptr_t end) {
        if (!_available || end <= begin) return true;
        begin = pageStart(begin);
        end = pageEnd(end);
        if (end <= begin) return true;
        std::vector<std::uintptr_t> trapped;
        {
            const Lock lock(_lock, SiteTraps);
            if (!trapCovers(begin, end) && !resolvingCovers(begin, end, Owner::Any)) {
                _untrapped.emplace_back(begin, end);
                return true;
            }
            for (const auto& [first, last] : _traps)
                if (first < end && begin < last) trapped.push_back(pageStart(std::max(first, begin)));
        }
        for (const auto page : trapped)
            if (!resolveDetached(page)) break;
        return false;
    }

    void EndUntrapped(std::uintptr_t begin, std::uintptr_t end) {
        if (!_available || end <= begin) return;
        begin = pageStart(begin);
        end = pageEnd(end);
        if (end <= begin) return;
        const Lock lock(_lock, SiteTraps);
        const auto found = std::find(_untrapped.begin(), _untrapped.end(), std::pair{begin, end});
        if (found != _untrapped.end()) _untrapped.erase(found);
    }

    void OpenImport(std::uintptr_t begin, std::uintptr_t end) {
        begin = pageStart(begin);
        end = pageEnd(end);
        if (!_available || end <= begin) return;
        withoutTraps(begin, end, true, SiteOpenImport, [&] {
            forEachPage(begin, end, [&](std::uintptr_t page, std::uint8_t& state) {
                if ((state & Protected) == 0) return;
                ::mprotect(reinterpret_cast<void*>(page), _page, state & ProtectionMask);
                state = static_cast<std::uint8_t>(state & ~Protected);
                markOpened(page);
            });
        });
    }

    void CloseImport(std::uintptr_t begin, std::uintptr_t end) {
        begin = pageStart(begin);
        end = pageEnd(end);
        if (!_available || end <= begin) return;
        const Lock lock(_lock, SiteCloseImport);
        for (const auto& [first, last] : dropOpened(begin, end)) {
            forEachPage(first, last, [&](std::uintptr_t, std::uint8_t& state) {
                if ((state & (Written | PROT_WRITE)) == PROT_WRITE) state |= Protected;
            });
        }
        protect(begin, end);
    }

    void BeginOwnStore(std::uintptr_t begin, std::uintptr_t end) {
        if (!_available || end <= begin) return;
        begin = pageStart(begin);
        end = pageEnd(end);
        if (end <= begin) return;
        const Lock lock(_lock, SiteBeginHost);
        _ownStores.emplace_back(begin, end);
    }

    void EndOwnStore(std::uintptr_t begin, std::uintptr_t end) {
        if (!_available || end <= begin) return;
        begin = pageStart(begin);
        end = pageEnd(end);
        if (end <= begin) return;
        const Lock lock(_lock, SiteEndHost);
        const auto found = std::find(_ownStores.begin(), _ownStores.end(), std::pair{begin, end});
        if (found != _ownStores.end()) _ownStores.erase(found);
    }

    int Protection(std::uintptr_t address, std::uintptr_t limit, std::uintptr_t* runEnd) {
        const auto page = pageStart(address);
        const Lock lock(_lock, SiteProtection);
        auto it = _ranges.upper_bound(page);
        if (_available && it != _ranges.begin() && page < std::prev(it)->second.end) {
            --it;
            const auto& pages = it->second.pages;
            const std::uint8_t protection = pages[(page - it->first) / _page] & ProtectionMask;
            auto end = page + _page;
            while (end < it->second.end && end < limit && (pages[(end - it->first) / _page] & ProtectionMask) == protection) end += _page;
            *runEnd = std::min(end, limit);
            return protection;
        }
        *runEnd = it != _ranges.end() ? std::min(it->first, limit) : limit;
        return -1;
    }

    int ReadTrappedProtection(std::uintptr_t address, std::uintptr_t limit, std::uintptr_t* runEnd) {
        const auto page = pageStart(address);
        const Lock lock(_lock, SiteProtection);
        auto it = _ranges.upper_bound(page);
        if (_available && it != _ranges.begin() && page < std::prev(it)->second.end) {
            --it;
            const auto& pages = it->second.pages;
            const std::uint8_t state = pages[(page - it->first) / _page] & (ProtectionMask | ReadTrapped);
            auto end = page + _page;
            while (end < it->second.end && end < limit && (pages[(end - it->first) / _page] & (ProtectionMask | ReadTrapped)) == state) end += _page;
            *runEnd = std::min(end, limit);
            return (state & ReadTrapped) != 0 ? state & ProtectionMask : -1;
        }
        *runEnd = it != _ranges.end() ? std::min(it->first, limit) : limit;
        return -1;
    }

    void StopResolver() {
        _resolverStopped.store(true, std::memory_order_seq_cst);
        while (_resolverCalls.load(std::memory_order_seq_cst) != 0) std::this_thread::yield();
    }

    void callResolver(std::uintptr_t begin, std::uintptr_t end) {
        _resolverCalls.fetch_add(1, std::memory_order_seq_cst);
        if (!_resolverStopped.load(std::memory_order_seq_cst)) _resolver.load(std::memory_order_acquire)(begin, end);
        _resolverCalls.fetch_sub(1, std::memory_order_seq_cst);
    }

    bool SetReadTrapResolver(void (*resolver)(std::uintptr_t, std::uintptr_t)) {
        if (!_available || resolver == nullptr) return false;
        std::call_once(_resolverStarted, [this] { startResolver(); });
        if (!_resolverRunning.load(std::memory_order_acquire)) return false;
        _resolver.store(resolver, std::memory_order_release);
        return true;
    }

    void SetReadTrapBypass(bool (*bypass)()) {
        _bypass.store(bypass, std::memory_order_release);
    }

    bool TrapReads(std::uintptr_t begin, std::uintptr_t end) {
        if (!_available || end <= begin || _resolver.load(std::memory_order_acquire) == nullptr) return false;
        const auto first = pageStart(begin);
        const auto last = pageEnd(end);
        const Lock lock(_lock, SiteTraps);
        if (!covers(first, last) || linked(first, last)) return false;
        const auto [same, other] = _traps.equal_range(begin);
        if (std::any_of(same, other, [&](const auto& trap) { return trap.second == end; })) return closeHeldOpens(first, last);
        for (const auto& [hostBegin, hostEnd] : _hostWrites)
            if (hostBegin < last && first < hostEnd) return false;
        for (const auto& [untrappedBegin, untrappedEnd] : _untrapped)
            if (untrappedBegin < last && first < untrappedEnd) return false;
        if (::mprotect(reinterpret_cast<void*>(first), last - first, PROT_NONE) != 0) return false;
        _traps.emplace(begin, end);
        forEachPage(first, last, [](std::uintptr_t, std::uint8_t& state) { state |= ReadTrapped; });
        _trapping.store(true, std::memory_order_release);
        return true;
    }

    void ReadTraps(std::uintptr_t begin, std::uintptr_t end, void (*trapped)(void*, std::uintptr_t, std::uintptr_t), void* context) {
        if (!_available || end <= begin || !_trapping.load(std::memory_order_acquire)) return;
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> runs;
        {
            const Lock lock(_lock, SiteTraps);
            forEachPage(pageStart(begin), pageEnd(end), [&](std::uintptr_t page, std::uint8_t& state) {
                if ((state & ReadTrapped) == 0) return;
                if (!runs.empty() && runs.back().second == page) runs.back().second = page + _page;
                else runs.emplace_back(page, page + _page);
            });
        }
        for (const auto& [runBegin, runEnd] : runs) trapped(context, runBegin, runEnd);
    }

    void CloseHeldOpens() {
        if (!_heldOpen.load(std::memory_order_acquire)) return;
        const Lock lock(_lock, SiteTraps);
        if (_heldOpenCount > _heldOpenPages.size()) {
            for (const auto& [begin, end] : _traps) closeHeldOpens(pageStart(begin), pageEnd(end));
        } else {
            for (std::size_t index = 0; index < _heldOpenCount; ++index) closeHeldOpens(_heldOpenPages[index], _heldOpenPages[index] + _page);
        }
        _heldOpenCount = 0;
        _heldOpen.store(false, std::memory_order_release);
    }

    std::uint64_t TrapDrops() const {
        return _trapDrops.load(std::memory_order_acquire);
    }

    void ReleaseReads(std::uintptr_t begin, std::uintptr_t end) {
        if (!_available || end <= begin) return;
        const Lock lock(_lock, SiteTraps);
        const auto [first, last] = _traps.equal_range(begin);
        const auto found = std::find_if(first, last, [&](const auto& trap) { return trap.second == end; });
        if (found == last) return;
        _traps.erase(found);
        _trapDrops.fetch_add(1, std::memory_order_release);
        untrap(begin, end);
    }

private:
    static constexpr std::uint8_t ProtectionMask = PROT_READ | PROT_WRITE | PROT_EXEC;
    static constexpr std::uint8_t Written = 0x10;
    static constexpr std::uint8_t Protected = 0x20;
    static constexpr std::uint8_t Fresh = 0x40;
    static constexpr std::uintptr_t FaultAheadBlock = 65536;
    static constexpr std::uint8_t ReadTrapped = 0x80;
    static constexpr std::size_t ResolveSlots = 32;
    static constexpr std::size_t DetachedSlots = ResolveSlots / 2;
    static constexpr std::size_t ResolvingCapacity = 4096;
    static constexpr std::size_t RetrySlots = 64;
    static constexpr unsigned UntrappedRetries = 16;
    static constexpr unsigned GenerationRetries = RetrySlots * UntrappedRetries;

    enum SlotState : unsigned { Free, Claimed, Queued, Running, Done };
    enum class Owner { Any, Self, Others };

    struct Slot {
        std::atomic<unsigned> state{Free};
        std::uintptr_t page = 0;
        bool detached = false;
        semaphore_t done = MACH_PORT_NULL;
    };

    struct Resolving {
        std::uintptr_t begin;
        std::uintptr_t end;
        pthread_t owner;
    };

    struct Retry {
        std::uintptr_t page = 0;
        pthread_t thread = nullptr;
        std::uint64_t generation = 0;
        std::uint64_t used = 0;
        unsigned count = 0;
    };

    static constexpr std::size_t ChunkPages = 64;

    struct Range {
        std::uintptr_t end;
        std::vector<std::uint8_t> pages;
        std::vector<std::uint8_t> chunks = std::vector<std::uint8_t>((pages.size() + ChunkPages - 1) / ChunkPages, 1);
    };

    // Who holds the lock when another thread has to wait (APS5_PROFILE_DRAW, the [watch] line).
    enum Site : std::uint8_t { SiteRegister, SiteUnregister, SiteCollect, SiteProtectionChanged, SiteBeginHost, SiteEndHost, SiteOpenImport, SiteCloseImport, SiteProtection, SiteFault, SiteCovers, SiteOverlaps, SiteTraps, SiteResolve, SiteCount };
    static constexpr const char* SiteNames[SiteCount] = {"register", "unregister", "collect", "protection change", "host write begin", "host write end", "import open", "import close", "protection query", "fault", "covers", "overlaps", "read traps", "read trap resolve"};

    struct Mutex {
        os_unfair_lock word = OS_UNFAIR_LOCK_INIT;
        bool profiled = false;
        std::atomic<std::uint8_t> holder{SiteCount};
        std::array<std::atomic<std::uint64_t>, SiteCount> waitsBehind{};
        std::array<std::atomic<std::uint64_t>, SiteCount> waitedNsBehind{};
    };

    struct Lock {
        explicit Lock(Mutex& mutex, Site site) : _mutex(mutex) {
            if (!_mutex.profiled) {
                os_unfair_lock_lock_with_flags(&_mutex.word, OS_UNFAIR_LOCK_FLAG_ADAPTIVE_SPIN);
                return;
            }
            if (!os_unfair_lock_trylock(&_mutex.word)) {
                const auto behind = _mutex.holder.load(std::memory_order_relaxed);
                const auto start = std::chrono::steady_clock::now();
                os_unfair_lock_lock_with_flags(&_mutex.word, OS_UNFAIR_LOCK_FLAG_ADAPTIVE_SPIN);
                if (behind < SiteCount) {
                    _mutex.waitsBehind[behind].fetch_add(1, std::memory_order_relaxed);
                    _mutex.waitedNsBehind[behind].fetch_add(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count()), std::memory_order_relaxed);
                }
            }
            _mutex.holder.store(site, std::memory_order_relaxed);
        }
        ~Lock() {
            os_unfair_lock_unlock(&_mutex.word);
        }
        Lock(const Lock&) = delete;
        Lock& operator=(const Lock&) = delete;
        Mutex& _mutex;
    };

    Watch() {
        _lock.profiled = std::getenv("APS5_PROFILE_DRAW") != nullptr;
        if (const char* ahead = std::getenv("APS5_WRITE_WATCH_FAULT_AHEAD")) _faultAhead = static_cast<std::size_t>(std::strtoul(ahead, nullptr, 0));
        for (const int signal : {SIGTRAP, SIGILL}) {
            struct sigaction current {};
            if (sigaction(signal, nullptr, &current) != 0 || (current.sa_flags & SA_SIGINFO) != 0 || current.sa_handler != SIG_DFL) continue;
            struct sigaction last {};
            last.sa_sigaction = &Watch::lastLine;
            last.sa_flags = SA_SIGINFO;
            sigemptyset(&last.sa_mask);
            sigaction(signal, &last, nullptr);
        }
        if (std::getenv("APS5_NO_WRITE_WATCH") != nullptr) return;
        struct sigaction action {};
        action.sa_sigaction = &Watch::fault;
        action.sa_flags = SA_SIGINFO | SA_RESTART;
        sigemptyset(&action.sa_mask);
        if (sigaction(SIGBUS, &action, &_previousBus) != 0 || sigaction(SIGSEGV, &action, &_previousSegv) != 0) {
            std::fprintf(stderr, "[memory] write watch: cannot install the fault handler (%s); guest buffers are fully re-read every use\n", std::strerror(errno));
            return;
        }
        _available = true;
    }

    static bool isWriteFault(const siginfo_t* info, void* context) {
        if (info->si_code <= 0 || info->si_code >= SI_USER || context == nullptr) return false;
        const auto state = static_cast<ucontext_t*>(context)->uc_mcontext;
        if (state == nullptr) return false;
        constexpr unsigned DataAbort = 0x24;
        constexpr unsigned ExceptionClassShift = 26;
        constexpr unsigned WriteAccess = 1u << 6;
        return (state->__es.__esr >> ExceptionClassShift) == DataAbort && (state->__es.__esr & WriteAccess) != 0;
    }

public:
    // The faults the watch owns: a host read probe's, a read trap's and a write to a watched page.
    // libkernel's exception delivery (Exception.cpp) offers a fault here before a guest handler.
    static bool claim(siginfo_t* info, void* context) {
        auto& watch = Get();
        const bool write = isWriteFault(info, context);
        if (info->si_code > 0 && info->si_code < SI_USER && watch.resolveTrap(reinterpret_cast<std::uintptr_t>(info->si_addr), write)) return true;
        if (write && watch.record(reinterpret_cast<std::uintptr_t>(info->si_addr))) return true;
        // After the watch's own: a checked guest copy into a watched page is recorded and retried.
        return ResumeFaultCopy(info, context);
    }

private:
    static void lastLine(int signal, siginfo_t* info, void* context) {
        FatalLine::Write(signal, info, context);
        ::signal(signal, SIG_DFL);
        ::raise(signal);
    }

    static void fault(int signal, siginfo_t* info, void* context) {
        if (claim(info, context)) return;
        auto& watch = Get();
        const auto& previous = signal == SIGBUS ? watch._previousBus : watch._previousSegv;
        if ((previous.sa_flags & SA_SIGINFO) != 0 && previous.sa_sigaction != nullptr) {
            previous.sa_sigaction(signal, info, context);
            return;
        }
        if (previous.sa_handler != SIG_DFL && previous.sa_handler != SIG_IGN && previous.sa_handler != nullptr) {
            previous.sa_handler(signal);
            return;
        }
        FatalLine::Write(signal, info, context);
        ::signal(signal, SIG_DFL);
        if (previous.sa_handler == SIG_DFL) ::raise(signal);
    }

    bool record(std::uintptr_t address) {
        const auto page = pageStart(address);
        _collectStats.faults.fetch_add(1, std::memory_order_relaxed);
        const Lock lock(_lock, SiteFault);
        auto it = _ranges.upper_bound(page);
        if (it == _ranges.begin()) return false;
        --it;
        if (page >= it->second.end) return false;
        auto& pages = it->second.pages;
        const auto index = static_cast<std::size_t>((page - it->first) / _page);
        auto& state = pages[index];
        if ((state & Protected) != 0) {
            const auto protection = state & ProtectionMask;
            const auto writtenOpen = [&](std::size_t at) { return (pages[at] & (Written | Protected)) == Written && (pages[at] & ProtectionMask) == protection; };
            std::size_t count = 1;
            if (_faultAhead > 1 && index >= 2 && writtenOpen(index - 1) && writtenOpen(index - 2)) {
                const auto blockPages = static_cast<std::size_t>(((page | (FaultAheadBlock - 1)) + 1 - page) / _page);
                auto limit = std::min({_faultAhead, blockPages, pages.size() - index});
                for (const auto& [ownBegin, ownEnd] : _ownStores)
                    if (page >= ownBegin && page < ownEnd) limit = std::min(limit, static_cast<std::size_t>((ownEnd - page) / _page));
                while (count < limit && (pages[index + count] & (Protected | ReadTrapped)) == Protected && (pages[index + count] & ProtectionMask) == protection) ++count;
            }
            if (::mprotect(reinterpret_cast<void*>(page), count * _page, protection) != 0) return false;
            for (std::size_t at = index; at < index + count; ++at) {
                pages[at] = static_cast<std::uint8_t>((pages[at] & (ProtectionMask | Fresh)) | Written);
                it->second.chunks[at / ChunkPages] = 1;
            }
            return true;
        }
        if ((state & PROT_WRITE) == 0) return false;
        std::uint8_t value = 0;
        mach_vm_size_t copied = 0;
        return mach_vm_read_overwrite(mach_task_self(), address, sizeof(value), reinterpret_cast<mach_vm_address_t>(&value), &copied) == KERN_SUCCESS && copied == sizeof(value);
    }

    bool readTrapped(std::uintptr_t address) {
        if (!_trapping.load(std::memory_order_acquire)) return false;
        const Lock lock(_lock, SiteFault);
        const auto* state = pageState(pageStart(address));
        return state != nullptr && (*state & ReadTrapped) != 0;
    }

    bool resolveTrap(std::uintptr_t address, bool write) {
        if (!_trapping.load(std::memory_order_acquire)) return false;
        const auto page = pageStart(address);
        {
            const Lock lock(_lock, SiteFault);
            auto* state = pageState(page);
            if (state == nullptr) return false;
            if ((*state & ReadTrapped) == 0) return retryUntrapped(page, *state, write);
            const bool own = resolvingCovers(page, page + _page, Owner::Self) || pthread_equal(pthread_self(), _resolverThread);
            const auto bypass = _bypass.load(std::memory_order_acquire);
            const bool trapped = trapCovers(page, page + _page);
            const bool held = !own && bypass != nullptr && bypass();
            if (own || held || (!trapped && !resolvingCovers(page, page + _page, Owner::Any))) {
                if (own) deferCovering(page);
                if (held && trapped) noteHeldOpen(page);
                *state = static_cast<std::uint8_t>(*state & ~ReadTrapped);
                ++_untrapGeneration;
                return ::mprotect(reinterpret_cast<void*>(page), _page, untrappedProtection(*state)) == 0;
            }
        }
        Slot* slot = nullptr;
        while (slot == nullptr) {
            for (auto& candidate : _slots) {
                unsigned expected = Free;
                if (candidate.state.compare_exchange_strong(expected, Claimed, std::memory_order_acq_rel)) {
                    slot = &candidate;
                    break;
                }
            }
            if (slot == nullptr) sched_yield();
        }
        slot->page = page;
        slot->state.store(Queued, std::memory_order_release);
        semaphore_signal(_wake);
        while (semaphore_wait(slot->done) == KERN_ABORTED) {}
        slot->state.store(Free, std::memory_order_release);
        return true;
    }

    bool resolveDetached(std::uintptr_t page) {
        if (!_resolverRunning.load(std::memory_order_acquire)) return false;
        if (std::any_of(_slots.begin(), _slots.end(), [&](const Slot& slot) { return slot.state.load(std::memory_order_acquire) == Queued && slot.page == page; })) return true;
        for (std::size_t index = 0; index < DetachedSlots; ++index) {
            auto& slot = _slots[index];
            unsigned expected = Free;
            if (!slot.state.compare_exchange_strong(expected, Claimed, std::memory_order_acq_rel)) continue;
            slot.page = page;
            slot.detached = true;
            slot.state.store(Queued, std::memory_order_release);
            semaphore_signal(_wake);
            return true;
        }
        return false;
    }

    void startResolver() {
        _resolving.reserve(ResolvingCapacity);
        _deferred.reserve(ResolvingCapacity);
        if (semaphore_create(mach_task_self(), &_wake, SYNC_POLICY_FIFO, 0) != KERN_SUCCESS) return;
        for (auto& slot : _slots)
            if (semaphore_create(mach_task_self(), &slot.done, SYNC_POLICY_FIFO, 0) != KERN_SUCCESS) return;
        pthread_attr_t attributes;
        pthread_attr_init(&attributes);
        pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
        const bool created = pthread_create(&_resolverThread, &attributes, [](void* watch) -> void* {
            static_cast<Watch*>(watch)->resolveLoop();
            return nullptr;
        }, this) == 0;
        pthread_attr_destroy(&attributes);
        _resolverRunning.store(created, std::memory_order_release);
    }

    void resolveLoop() {
        pthread_setname_np("write watch read traps");
        for (;;) {
            if (semaphore_wait(_wake) != KERN_SUCCESS) continue;
            for (auto& slot : _slots) {
                unsigned expected = Queued;
                if (!slot.state.compare_exchange_strong(expected, Running, std::memory_order_acq_rel)) continue;
                const auto page = slot.page;
                waitForResolving(page, page + _page);
                resolve(page, page + _page);
                {
                    const Lock lock(_lock, SiteResolve);
                    untrap(page, page + _page);
                }
                if (slot.detached) {
                    slot.detached = false;
                    slot.state.store(Free, std::memory_order_release);
                    continue;
                }
                slot.state.store(Done, std::memory_order_release);
                semaphore_signal(slot.done);
            }
        }
    }

    void resolve(std::uintptr_t begin, std::uintptr_t end) {
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> taken;
        const auto self = pthread_self();
        {
            const Lock lock(_lock, SiteResolve);
            taken = takeTraps(begin, end);
            for (const auto& [first, last] : taken) _resolving.push_back({first, last, self});
        }
        if (taken.empty()) return;
        for (const auto& [first, last] : taken) callResolver(first, last);
        for (;;) {
            std::pair<std::uintptr_t, std::uintptr_t> deferred;
            {
                const Lock lock(_lock, SiteResolve);
                const auto found = std::find_if(_deferred.begin(), _deferred.end(), [&](const Resolving& entry) { return pthread_equal(entry.owner, self); });
                if (found == _deferred.end()) break;
                deferred = {found->begin, found->end};
                _deferred.erase(found);
                auto [first, last] = _traps.equal_range(deferred.first);
                while (first != last && first->second != deferred.second) ++first;
                if (first == last) {
                    const auto entry = std::find_if(_resolving.begin(), _resolving.end(), [&](const Resolving& resolving) { return resolving.begin == deferred.first && resolving.end == deferred.second && pthread_equal(resolving.owner, self); });
                    if (entry != _resolving.end()) _resolving.erase(entry);
                    continue;
                }
                _traps.erase(first);
                _trapDrops.fetch_add(1, std::memory_order_release);
            }
            taken.push_back(deferred);
            callResolver(deferred.first, deferred.second);
        }
        const Lock lock(_lock, SiteResolve);
        for (const auto& [first, last] : taken) {
            const auto found = std::find_if(_resolving.begin(), _resolving.end(), [&](const Resolving& entry) { return entry.begin == first && entry.end == last && pthread_equal(entry.owner, self); });
            if (found != _resolving.end()) _resolving.erase(found);
        }
        for (const auto& [first, last] : taken) untrap(first, last);
    }

    void deferCovering(std::uintptr_t page) {
        const auto self = pthread_self();
        for (auto it = _traps.begin(); it != _traps.end() && it->first < page + _page; ++it) {
            if (it->second <= page || _deferred.size() == _deferred.capacity() || _resolving.size() == _resolving.capacity()) continue;
            if (std::any_of(_deferred.begin(), _deferred.end(), [&](const Resolving& entry) { return entry.begin == it->first && entry.end == it->second; })) continue;
            _resolving.push_back({it->first, it->second, self});
            _deferred.push_back({it->first, it->second, self});
        }
    }

    void waitForResolving(std::uintptr_t begin, std::uintptr_t end) {
        for (;;) {
            {
                const Lock lock(_lock, SiteResolve);
                if (!resolvingCovers(begin, end, Owner::Others)) return;
            }
            sched_yield();
        }
    }

    bool resolvingCovers(std::uintptr_t begin, std::uintptr_t end, Owner owner) const {
        const auto self = pthread_self();
        return std::any_of(_resolving.begin(), _resolving.end(), [&](const Resolving& entry) {
            if (pageStart(entry.begin) >= end || begin >= pageEnd(entry.end)) return false;
            return owner == Owner::Any || (pthread_equal(entry.owner, self) != 0) == (owner == Owner::Self);
        });
    }

    bool retryUntrapped(std::uintptr_t page, std::uint8_t state, bool write) {
        if ((untrappedProtection(state) & (write ? PROT_WRITE : PROT_READ)) == 0) return false;
        if (_retryGeneration != _untrapGeneration) {
            _retryGeneration = _untrapGeneration;
            _generationRetries = 0;
        }
        if (++_generationRetries > GenerationRetries) return false;
        const auto thread = pthread_self();
        auto found = std::find_if(_retries.begin(), _retries.end(), [&](const Retry& retry) { return retry.used != 0 && retry.page == page && pthread_equal(retry.thread, thread); });
        if (found == _retries.end()) found = std::min_element(_retries.begin(), _retries.end(), [](const Retry& left, const Retry& right) { return left.used < right.used; });
        if (found->used == 0 || found->page != page || !pthread_equal(found->thread, thread) || found->generation != _untrapGeneration) *found = {page, thread, _untrapGeneration, 0, 0};
        found->used = ++_retryUses;
        return ++found->count <= UntrappedRetries;
    }

    template <typename TFunction>
    std::invoke_result_t<TFunction> withoutTraps(std::uintptr_t begin, std::uintptr_t end, bool restore, Site site, TFunction function) {
        for (;;) {
            const auto bypass = _bypass.load(std::memory_order_acquire);
            const bool bypassed = bypass != nullptr && bypass();
            if (_trapping.load(std::memory_order_acquire)) {
                if (!bypassed) waitForResolving(begin, end);
                resolve(begin, end);
            }
            const Lock lock(_lock, site);
            if (trapCovers(pageStart(begin), pageEnd(end))) continue;
            if (resolvingCovers(pageStart(begin), pageEnd(end), Owner::Others)) {
                if (!bypassed) continue;
                forEachPage(pageStart(begin), pageEnd(end), [&](std::uintptr_t page, std::uint8_t& state) {
                    if ((state & ReadTrapped) == 0) return;
                    state = static_cast<std::uint8_t>(state & ~ReadTrapped);
                    if (restore) ::mprotect(reinterpret_cast<void*>(page), _page, untrappedProtection(state));
                    ++_untrapGeneration;
                });
            }
            if (restore) untrap(begin, end);
            else forEachPage(pageStart(begin), pageEnd(end), [](std::uintptr_t, std::uint8_t& state) { state = static_cast<std::uint8_t>(state & ~ReadTrapped); });
            return function();
        }
    }

    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> takeTraps(std::uintptr_t begin, std::uintptr_t end) {
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> taken;
        const auto first = pageStart(begin);
        const auto last = pageEnd(end);
        for (auto it = _traps.begin(); it != _traps.end();) {
            if (it->first >= last || it->second <= first) {
                ++it;
                continue;
            }
            taken.emplace_back(*it);
            it = _traps.erase(it);
            _trapDrops.fetch_add(1, std::memory_order_release);
        }
        return taken;
    }

    void dropTraps(std::uintptr_t begin, std::uintptr_t end) {
        for (const auto& [first, last] : takeTraps(begin, end)) untrap(first, last);
        untrap(begin, end);
    }

    void noteHeldOpen(std::uintptr_t page) {
        if (_heldOpenCount < _heldOpenPages.size()) _heldOpenPages[_heldOpenCount] = page;
        if (_heldOpenCount <= _heldOpenPages.size()) ++_heldOpenCount;
        _heldOpen.store(true, std::memory_order_release);
        _trapDrops.fetch_add(1, std::memory_order_release);
    }

    bool closeHeldOpens(std::uintptr_t begin, std::uintptr_t end) {
        bool closed = true;
        forEachPage(begin, end, [&](std::uintptr_t page, std::uint8_t& state) {
            if ((state & ReadTrapped) != 0 || !trapCovers(page, page + _page) || resolvingCovers(page, page + _page, Owner::Any)) return;
            const auto overlaps = [&](const auto& range) { return range.first < page + _page && page < range.second; };
            if (std::ranges::any_of(_hostWrites, overlaps) || std::ranges::any_of(_ownStores, overlaps) || std::ranges::any_of(_untrapped, overlaps) || ::mprotect(reinterpret_cast<void*>(page), _page, PROT_NONE) != 0) {
                closed = false;
                return;
            }
            state |= ReadTrapped;
        });
        return closed;
    }

    bool trapCovers(std::uintptr_t begin, std::uintptr_t end) const {
        return std::any_of(_traps.begin(), _traps.end(), [&](const auto& trap) { return trap.first < end && begin < trap.second; });
    }

    void untrap(std::uintptr_t begin, std::uintptr_t end) {
        const auto first = pageStart(begin);
        const auto last = pageEnd(end);
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> remaining;
        for (const auto& trap : _traps)
            if (trap.first < last && first < trap.second) remaining.push_back(trap);
        forEachPage(first, last, [&](std::uintptr_t page, std::uint8_t& state) {
            if ((state & ReadTrapped) == 0) return;
            if (std::any_of(remaining.begin(), remaining.end(), [&](const auto& trap) { return trap.first < page + _page && page < trap.second; })) return;
            if (resolvingCovers(page, page + _page, Owner::Others)) return;
            state = static_cast<std::uint8_t>(state & ~ReadTrapped);
            ::mprotect(reinterpret_cast<void*>(page), _page, untrappedProtection(state));
            ++_untrapGeneration;
        });
    }

    static int untrappedProtection(std::uint8_t state) {
        return (state & Protected) != 0 ? (state & ProtectionMask & ~PROT_WRITE) : (state & ProtectionMask);
    }

    std::uint8_t* pageState(std::uintptr_t page) {
        auto it = _ranges.upper_bound(page);
        if (it == _ranges.begin()) return nullptr;
        --it;
        if (page >= it->second.end) return nullptr;
        return &it->second.pages[(page - it->first) / _page];
    }

    bool inHostWrite(std::uintptr_t page) const {
        return std::any_of(_hostWrites.begin(), _hostWrites.end(), [&](const auto& range) { return page >= range.first && page < range.second; });
    }

    // APS5_PROFILE_DRAW: what collections walk ([watch] line every 10 s).
    struct CollectStats {
        std::atomic<std::uint64_t> calls{0}, pages{0}, faults{0}, registers{0}, registerUs{0}, registerMaxUs{0}, registerMaxBytes{0};
        std::atomic<std::int64_t> last{0};
    };
    CollectStats _collectStats;

    void countCollect(std::uintptr_t begin, std::uintptr_t end) {
        auto& stats = _collectStats;
        stats.calls.fetch_add(1, std::memory_order_relaxed);
        stats.pages.fetch_add((pageEnd(end) - pageStart(begin)) / _page, std::memory_order_relaxed);
        const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        auto last = stats.last.load(std::memory_order_relaxed);
        if (last == 0) stats.last.compare_exchange_strong(last, now);
        else if (now - last >= 10 && stats.last.compare_exchange_strong(last, now)) {
            std::string behind;
            for (std::size_t site = 0; site < SiteCount; ++site) {
                const auto waits = _lock.waitsBehind[site].exchange(0, std::memory_order_relaxed);
                const auto waitedNs = _lock.waitedNsBehind[site].exchange(0, std::memory_order_relaxed);
                if (waits == 0) continue;
                char item[64];
                std::snprintf(item, sizeof(item), " %s %llu/%.1f", SiteNames[site], static_cast<unsigned long long>(waits), static_cast<double>(waitedNs) / 1e6);
                behind += item;
            }
            std::fprintf(stderr, "[watch] collections (10 s): %llu walks over %llu pages, %llu faults recorded; %llu registers held the lock %.1f ms (longest %.1f ms, largest 0x%llx bytes); lock waits behind (waits/ms):%s\n", static_cast<unsigned long long>(stats.calls.exchange(0)), static_cast<unsigned long long>(stats.pages.exchange(0)), static_cast<unsigned long long>(stats.faults.exchange(0)), static_cast<unsigned long long>(stats.registers.exchange(0)), static_cast<double>(stats.registerUs.exchange(0)) / 1000.0, static_cast<double>(stats.registerMaxUs.exchange(0)) / 1000.0, static_cast<unsigned long long>(stats.registerMaxBytes.exchange(0)), behind.c_str());
        }
    }

    // Rebuilds Covers' and Overlaps' copy of the ranges (under the lock, after a change to them).
    void publishCoverage() {
        auto built = std::make_shared<std::vector<std::pair<std::uintptr_t, std::uintptr_t>>>();
        built->reserve(_ranges.size());
        for (const auto& [first, range] : _ranges) {
            if (!built->empty() && first <= built->back().second) built->back().second = std::max(built->back().second, range.end);
            else built->emplace_back(first, range.end);
        }
        std::atomic_store_explicit(&_coverage, std::shared_ptr<const std::vector<std::pair<std::uintptr_t, std::uintptr_t>>>(std::move(built)), std::memory_order_release);
    }

    // Pages OpenImport unprotected, as runs: CloseImport protects them again unless written.
    void markOpened(std::uintptr_t page) {
        auto next = _opened.upper_bound(page);
        if (next != _opened.begin() && std::prev(next)->second >= page) {
            auto run = std::prev(next);
            run->second = std::max(run->second, page + _page);
            if (next != _opened.end() && next->first <= run->second) {
                run->second = std::max(run->second, next->second);
                _opened.erase(next);
            }
            return;
        }
        auto run = _opened.emplace_hint(next, page, page + _page);
        if (next != _opened.end() && next->first <= run->second) {
            run->second = std::max(run->second, next->second);
            _opened.erase(next);
        }
    }

    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> dropOpened(std::uintptr_t begin, std::uintptr_t end) {
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> dropped;
        auto it = _opened.upper_bound(begin);
        if (it != _opened.begin()) --it;
        while (it != _opened.end() && it->first < end) {
            const auto [first, last] = *it;
            if (last <= begin) {
                ++it;
                continue;
            }
            it = _opened.erase(it);
            dropped.emplace_back(std::max(first, begin), std::min(last, end));
            if (first < begin) _opened.emplace(first, begin);
            if (end < last) it = _opened.emplace(end, last).first;
        }
        return dropped;
    }

    std::uintptr_t pageStart(std::uintptr_t address) const {
        return address & ~(_page - 1);
    }

    std::uintptr_t pageEnd(std::uintptr_t address) const {
        return (address + _page - 1) & ~(_page - 1);
    }

    template <typename TFunction>
    void forEachPage(std::uintptr_t begin, std::uintptr_t end, TFunction function) {
        auto it = _ranges.upper_bound(begin);
        if (it != _ranges.begin()) --it;
        for (; it != _ranges.end() && it->first < end; ++it) {
            const auto first = std::max(begin, it->first);
            const auto last = std::min(end, it->second.end);
            for (auto page = first; page < last; page += _page) visitPage(it->second, page, (page - it->first) / _page, function);
        }
    }

    template <typename TFunction>
    void visitPage(Range& range, std::uintptr_t page, std::size_t index, TFunction& function) {
        auto& state = range.pages[index];
        function(page, state);
        if ((state & Written) != 0) range.chunks[index / ChunkPages] = 1;
    }

    template <typename TFunction>
    void forEachMarkedPage(std::uintptr_t begin, std::uintptr_t end, TFunction function) {
        static const bool every = std::getenv("APS5_NO_WATCH_CHUNK_SKIP") != nullptr;
        if (every) return forEachPage(begin, end, function);
        auto it = _ranges.upper_bound(begin);
        if (it != _ranges.begin()) --it;
        for (; it != _ranges.end() && it->first < end; ++it) {
            auto& range = it->second;
            const auto first = std::max(begin, it->first);
            const auto last = std::min(end, range.end);
            if (first >= last) continue;
            const auto from = static_cast<std::size_t>((first - it->first) / _page);
            const auto to = static_cast<std::size_t>((last - it->first) / _page);
            for (auto chunk = from / ChunkPages; chunk * ChunkPages < to; ++chunk) {
                const auto chunkAddress = it->first + chunk * ChunkPages * _page;
                if (range.chunks[chunk] == 0 && !linked(chunkAddress, chunkAddress + ChunkPages * _page)) continue;
                range.chunks[chunk] = 0;
                const auto chunkBegin = chunk * ChunkPages;
                const auto chunkEnd = std::min(chunkBegin + ChunkPages, range.pages.size());
                const auto visitBegin = std::max(from, chunkBegin);
                const auto visitEnd = std::min(to, chunkEnd);
                for (auto index = visitBegin; index < visitEnd; ++index) visitPage(range, it->first + index * _page, index, function);
                const auto outside = [&](std::size_t index) { return (range.pages[index] & Written) != 0; };
                for (auto index = chunkBegin; index < visitBegin && range.chunks[chunk] == 0; ++index)
                    if (outside(index)) range.chunks[chunk] = 1;
                for (auto index = visitEnd; index < chunkEnd && range.chunks[chunk] == 0; ++index)
                    if (outside(index)) range.chunks[chunk] = 1;
            }
        }
    }

    void protect(std::uintptr_t begin, std::uintptr_t end) {
        std::uintptr_t runStart = 0;
        std::uintptr_t previous = begin;
        int runProtection = -1;
        const auto flush = [&](std::uintptr_t runEnd) {
            if (runProtection >= 0) ::mprotect(reinterpret_cast<void*>(runStart), runEnd - runStart, runProtection);
            runProtection = -1;
        };
        forEachPage(begin, end, [&](std::uintptr_t page, std::uint8_t& state) {
            const int wanted = (state & ReadTrapped) != 0 ? PROT_NONE : (state & Protected) != 0 ? (state & ProtectionMask & ~PROT_WRITE) : -1;
            if (wanted != runProtection || page != previous) {
                flush(previous);
                runStart = page;
                runProtection = wanted;
            }
            previous = page + _page;
        });
        flush(previous);
    }

    bool covers(std::uintptr_t begin, std::uintptr_t end) const {
        auto it = _ranges.upper_bound(begin);
        if (it == _ranges.begin()) return false;
        --it;
        auto cursor = begin;
        for (; it != _ranges.end() && it->first <= cursor; ++it) {
            if (it->second.end > cursor) cursor = it->second.end;
            if (cursor >= end) return true;
        }
        return false;
    }

    template <typename TFunction>
    bool anyLink(std::uintptr_t begin, std::uintptr_t end, TFunction function) const {
        const auto from = begin > _longestLink ? begin - _longestLink : 0;
        for (auto it = std::ranges::lower_bound(_links, from, {}, &Link::begin); it != _links.end() && it->begin < end; ++it)
            if (begin < it->end && function(*it)) return true;
        return false;
    }

    bool linked(std::uintptr_t begin, std::uintptr_t end) const {
        return anyLink(begin, end, [](const Link&) { return true; });
    }

    void cutLinks(std::uintptr_t begin, std::uintptr_t end) {
        std::vector<Link> kept;
        std::vector<Link> cut;
        for (const auto& link : _links) {
            if (link.end <= begin || end <= link.begin) {
                kept.push_back(link);
                continue;
            }
            if (link.begin < begin) kept.push_back({link.begin, begin, link.other});
            if (end < link.end) kept.push_back({end, link.end, link.other + (end - link.begin)});
            const auto low = std::max(begin, link.begin);
            cut.push_back({link.other + (low - link.begin), link.other + (std::min(end, link.end) - link.begin), low});
        }
        _links = std::move(kept);
        for (const auto& removed : cut) {
            std::vector<Link> next;
            for (const auto& link : _links) {
                const auto low = std::max(removed.begin, link.begin);
                const auto high = std::min(removed.end, link.end);
                if (high <= low || link.other + (low - link.begin) != removed.other + (low - removed.begin)) {
                    next.push_back(link);
                    continue;
                }
                if (link.begin < low) next.push_back({link.begin, low, link.other});
                if (high < link.end) next.push_back({high, link.end, link.other + (high - link.begin)});
            }
            _links = std::move(next);
        }
        std::ranges::sort(_links, {}, &Link::begin);
        _longestLink = 0;
        for (const auto& link : _links) _longestLink = std::max(_longestLink, link.end - link.begin);
    }

    bool erase(std::uintptr_t begin, std::uintptr_t end) {
        if (!_links.empty()) cutLinks(begin, end);
        bool removed = false;
        auto it = _ranges.upper_bound(begin);
        if (it != _ranges.begin()) --it;
        while (it != _ranges.end() && it->first < end) {
            const auto rangeBegin = it->first;
            const auto rangeEnd = it->second.end;
            if (rangeEnd <= begin) {
                ++it;
                continue;
            }
            removed = true;
            auto pages = std::move(it->second.pages);
            it = _ranges.erase(it);
            const auto cutBegin = std::max(begin, rangeBegin);
            const auto cutEnd = std::min(end, rangeEnd);
            for (auto page = cutBegin; page < cutEnd; page += _page) {
                const auto state = pages[(page - rangeBegin) / _page];
                if ((state & (Protected | ReadTrapped)) != 0) ::mprotect(reinterpret_cast<void*>(page), _page, state & ProtectionMask);
            }
            const auto head = static_cast<std::size_t>((cutBegin - rangeBegin) / _page);
            const auto tail = static_cast<std::ptrdiff_t>((cutEnd - rangeBegin) / _page);
            // The tail is copied out and the head keeps the range's own vectors (cut, not copied).
            std::vector<std::uint8_t> tailPages;
            if (cutEnd < rangeEnd) tailPages.assign(pages.begin() + tail, pages.end());
            if (rangeBegin < cutBegin) {
                pages.resize(head);
                if (head * 4 < pages.capacity()) pages.shrink_to_fit();
                _ranges.emplace(rangeBegin, Range{cutBegin, std::move(pages)});
            }
            if (cutEnd < rangeEnd) it = _ranges.emplace(cutEnd, Range{rangeEnd, std::move(tailPages)}).first;
        }
        return removed;
    }

    const std::uintptr_t _page = static_cast<std::uintptr_t>(::getpagesize());
    std::size_t _faultAhead = 32;
    // APS5_WRITE_WATCH_NO_HOT: every written page is protected again at collection, never left open as hot.
    bool _available = false;
    Mutex _lock;
    std::map<std::uintptr_t, Range> _ranges;
    std::vector<Link> _links;
    std::uintptr_t _longestLink = 0;
    // Covers' copy of the ranges, coalesced and sorted.
    std::shared_ptr<const std::vector<std::pair<std::uintptr_t, std::uintptr_t>>> _coverage;
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> _hostWrites;
    // The entries of _hostWrites, read without the lock: EndHostWrite takes the lock only when one is open.
    std::atomic<std::size_t> _openHostWrites{0};
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> _untrapped;
    std::map<std::uintptr_t, std::uintptr_t> _opened;
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> _ownStores;
    std::multimap<std::uintptr_t, std::uintptr_t> _traps;
    std::vector<Resolving> _resolving;
    std::vector<Resolving> _deferred;
    std::array<Retry, RetrySlots> _retries{};
    std::uint64_t _retryUses = 0;
    std::uint64_t _retryGeneration = 0;
    unsigned _generationRetries = 0;
    std::uint64_t _untrapGeneration = 0;
    std::atomic<std::uint64_t> _trapDrops{0};
    std::array<std::uintptr_t, 256> _heldOpenPages{};
    std::size_t _heldOpenCount = 0;
    std::atomic<bool> _heldOpen{false};
    std::atomic<bool> _trapping{false};
    std::atomic<void (*)(std::uintptr_t, std::uintptr_t)> _resolver{nullptr};
    std::atomic<bool> _resolverStopped{false};
    std::atomic<std::uint64_t> _resolverCalls{0};
    std::atomic<bool (*)()> _bypass{nullptr};
    std::once_flag _resolverStarted;
    std::atomic<bool> _resolverRunning{false};
    pthread_t _resolverThread{};
    semaphore_t _wake = MACH_PORT_NULL;
    std::array<Slot, ResolveSlots> _slots;
    struct sigaction _previousBus {};
    struct sigaction _previousSegv {};
};

const bool g_opened = (Watch::Get(), true);

}

bool GuestWriteWatchAvailable_nid_postfix() {
    return Watch::Get().Available();
}

const char* GuestWriteWatchUnavailableReason_nid_postfix() {
    return "";
}

void GuestWriteWatchRegister_nid_postfix(const void* pointer, std::size_t bytes) {
    const auto begin = reinterpret_cast<std::uintptr_t>(pointer);
    Watch::Get().Register(begin, begin + bytes);
}

bool GuestWriteWatchUnregister_nid_postfix(const void* pointer, std::size_t bytes) {
    const auto begin = reinterpret_cast<std::uintptr_t>(pointer);
    return Watch::Get().Unregister(begin, begin + bytes);
}

bool GuestWriteWatchAlias_nid_postfix(const void* first, const void* second, std::size_t bytes) {
    return Watch::Get().Alias(reinterpret_cast<std::uintptr_t>(first), reinterpret_cast<std::uintptr_t>(second), bytes);
}

bool GuestWriteWatchCovers_nid_postfix(std::uintptr_t address, std::size_t bytes) {
    return bytes != 0 && address + bytes > address && Watch::Get().Covers(address, address + bytes);
}

bool GuestWriteWatchOverlaps_nid_postfix(std::uintptr_t address, std::size_t bytes) {
    return bytes != 0 && address + bytes > address && Watch::Get().Overlaps(address, address + bytes);
}

bool GuestWriteWatchHandleFault_nid_postfix(std::uintptr_t address) {
    return Watch::Get().HandleFault(address);
}

int GuestWriteWatchFaultCopy_nid_no_patch(void* destination, const void* source, std::size_t bytes) {
    static const bool enabled = std::getenv("APS5_GUEST_COPY_SYSCALL") == nullptr;
    if (!enabled || !Watch::Get().Available()) return -1;
    return GuestFaultCopyBytes(destination, source, bytes) == 0 ? 1 : 0;
}

bool GuestWriteWatchClaimFault_nid_postfix(void* info, void* context) {
    return Watch::Get().Available() && Watch::claim(static_cast<siginfo_t*>(info), context);
}

bool GuestWriteWatchCollect_nid_postfix(std::uintptr_t address, std::size_t bytes, void (*written)(void* context, std::uintptr_t begin, std::uintptr_t end), void* context) {
    if (bytes == 0 || address + bytes < address) return false;
    return Watch::Get().Collect(address, address + bytes, written, context);
}

void GuestWriteWatchBeginHostWrite_nid_postfix(const void* pointer, std::size_t bytes) {
    const auto begin = reinterpret_cast<std::uintptr_t>(pointer);
    Watch::Get().BeginHostWrite(begin, begin + bytes);
}

void GuestWriteWatchOpenImport_nid_postfix(const void* pointer, std::size_t bytes) {
    const auto begin = reinterpret_cast<std::uintptr_t>(pointer);
    Watch::Get().OpenImport(begin, begin + bytes);
}

void GuestWriteWatchCloseImport_nid_postfix(const void* pointer, std::size_t bytes) {
    const auto begin = reinterpret_cast<std::uintptr_t>(pointer);
    Watch::Get().CloseImport(begin, begin + bytes);
}

bool GuestWriteWatchTryBeginHostWrite_nid_postfix(const void* pointer, std::size_t bytes) {
    const auto begin = reinterpret_cast<std::uintptr_t>(pointer);
    return Watch::Get().TryBeginHostWrite(begin, begin + bytes);
}

void GuestWriteWatchEndHostWrite_nid_postfix(const void* pointer, std::size_t bytes) {
    const auto begin = reinterpret_cast<std::uintptr_t>(pointer);
    Watch::Get().EndHostWrite(begin, begin + bytes);
}

bool GuestWriteWatchChainSignal_nid_postfix(int signal, void (*handler)(int)) {
    return Watch::Get().ChainSignal(signal, handler);
}

void GuestWriteWatchBeginOwnStore_nid_postfix(std::uintptr_t address, std::size_t bytes) {
    Watch::Get().BeginOwnStore(address, address + bytes);
}

void GuestWriteWatchEndOwnStore_nid_postfix(std::uintptr_t address, std::size_t bytes) {
    Watch::Get().EndOwnStore(address, address + bytes);
}

void GuestWriteWatchProtectionChanged_nid_postfix(const void* pointer, std::size_t bytes, int protection) {
    const auto begin = reinterpret_cast<std::uintptr_t>(pointer);
    Watch::Get().ProtectionChanged(begin, begin + bytes, protection);
}

int GuestWriteWatchProtect_nid_postfix(void* pointer, std::size_t bytes, int protection) {
    const auto begin = reinterpret_cast<std::uintptr_t>(pointer);
    return Watch::Get().Protect(begin, begin + bytes, protection);
}

int GuestWriteWatchReadTrappedProtection_nid_no_patch(std::uintptr_t address, std::uintptr_t limit, std::uintptr_t* runEnd) {
    return Watch::Get().ReadTrappedProtection(address, limit, runEnd);
}

int GuestWriteWatchProtection_nid_postfix(std::uintptr_t address, std::uintptr_t limit, std::uintptr_t* runEnd) {
    return Watch::Get().Protection(address, limit, runEnd);
}

bool GuestWriteWatchCollectFresh_nid_postfix(std::uintptr_t address, std::size_t bytes, void (*written)(void* context, std::uintptr_t begin, std::uintptr_t end), void* context) {
    if (bytes == 0 || address + bytes < address) return false;
    return Watch::Get().Collect(address, address + bytes, written, context, Watch::Take::Fresh);
}

bool GuestWriteWatchCollectArmed_nid_postfix(std::uintptr_t address, std::size_t bytes, void (*written)(void* context, std::uintptr_t begin, std::uintptr_t end), void* context) {
    if (bytes == 0 || address + bytes < address) return false;
    return Watch::Get().Collect(address, address + bytes, written, context, Watch::Take::Armed);
}

bool GuestWriteWatchSetReadTrapResolver_nid_postfix(void (*resolve)(std::uintptr_t begin, std::uintptr_t end)) {
    return Watch::Get().SetReadTrapResolver(resolve);
}

void GuestWriteWatchStopReadTrapResolver_nid_postfix() {
    Watch::Get().StopResolver();
}

void GuestWriteWatchSetReadTrapBypass_nid_postfix(bool (*bypass)()) {
    Watch::Get().SetReadTrapBypass(bypass);
}

bool GuestWriteWatchTrapReads_nid_postfix(std::uintptr_t address, std::size_t bytes) {
    return bytes != 0 && address + bytes > address && Watch::Get().TrapReads(address, address + bytes);
}

void GuestWriteWatchReadTraps_nid_postfix(std::uintptr_t address, std::size_t bytes, void (*trapped)(void* context, std::uintptr_t begin, std::uintptr_t end), void* context) {
    if (bytes != 0 && address + bytes > address) Watch::Get().ReadTraps(address, address + bytes, trapped, context);
}

void GuestWriteWatchReleaseReads_nid_postfix(std::uintptr_t address, std::size_t bytes) {
    if (bytes != 0 && address + bytes > address) Watch::Get().ReleaseReads(address, address + bytes);
}

void GuestWriteWatchCloseHeldOpens_nid_postfix() {
    Watch::Get().CloseHeldOpens();
}

std::uint64_t GuestWriteWatchReadTrapGeneration_nid_postfix() {
    return Watch::Get().TrapDrops();
}

bool GuestWriteWatchBeginUntrappedAccess_nid_postfix(const void* pointer, std::size_t bytes) {
    const auto begin = reinterpret_cast<std::uintptr_t>(pointer);
    return bytes == 0 || begin + bytes < begin || Watch::Get().BeginUntrapped(begin, begin + bytes);
}

void GuestWriteWatchEndUntrappedAccess_nid_postfix(const void* pointer, std::size_t bytes) {
    const auto begin = reinterpret_cast<std::uintptr_t>(pointer);
    if (bytes != 0 && begin + bytes > begin) Watch::Get().EndUntrapped(begin, begin + bytes);
}

bool GuestWriteWatchAwaitsReadTrap_nid_postfix(std::uint64_t thread) {
    static_cast<void>(thread);
    return false;
}

}
