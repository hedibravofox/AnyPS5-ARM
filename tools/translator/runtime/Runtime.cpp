#include "GuestState.hpp"

#include <algorithm>
#include <atomic>
#include <execinfo.h>
#include <libkern/OSCacheControl.h>
#include <mutex>
#include <pthread.h>
#include <chrono>
#include <thread>
#include <cinttypes>
#include <condition_variable>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cxxabi.h>
#include <typeinfo>
#include <dlfcn.h>
#include <unordered_map>
#include <vector>
#include <string>
#include <strings.h>
#include <sys/mman.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <unistd.h>
#include <sys/ucontext.h>

// Emitted by the translator: the guest image (its lowest segment at offset 0), its size, the table
// of translated functions sorted by guest offset, the guest entry point and the PT_TLS layout.
struct TranslatedFunction {
    std::uint64_t offset;
    void (*code)(GuestState*);
};

// The System V va_list the guest's variadic calls are read through (SceTypes.hpp VaList).
struct GuestVaList {
    std::uint32_t gpOffset;
    std::uint32_t fpOffset;
    void* overflowArea;
    void* registerSaveArea;
};

// What aps5_enter saves from a host call: the AAPCS argument registers. On return x[0], x[1], q[0]
// and q[1] hold the results.
struct EnterFrame {
    std::uint64_t x[8];
    std::uint8_t q[8][16];
};

extern "C" {
extern std::uint8_t aps5_guest_image[];
extern const std::uint64_t aps5_guest_image_size;
__attribute__((weak)) extern const std::uint64_t aps5_guest_zero_tail;
__attribute__((weak)) extern const std::uint64_t aps5_guest_writable_start;
extern const TranslatedFunction aps5_guest_functions[];
extern const std::uint64_t aps5_guest_function_count;
extern const std::uint64_t aps5_guest_entry;
extern const std::uint64_t aps5_guest_tls[4]; // image offset, file size, block size, alignment

struct GuestFixup {
    std::uint64_t offset;
    const void* value;
};
[[gnu::weak]] extern const GuestFixup aps5_guest_fixups[1] = {};
[[gnu::weak]] extern const std::uint64_t aps5_guest_fixup_count = 0;

struct GuestModule {
    std::uint8_t* image;
    std::uint64_t size;
    const TranslatedFunction* functions;
    std::uint64_t count;
    const std::uint64_t* initializers;
    std::uint64_t initializerCount;
    void* tls;
    const GuestFixup* fixups;
    std::uint64_t fixupCount;
};
__attribute__((weak)) extern const GuestModule* const aps5_guest_modules[1] = {nullptr};
__attribute__((weak)) extern const std::uint64_t aps5_guest_module_count = 0;

struct GuestDependencies {
    const char* fileName;
    const char* const* needed;
    std::uint64_t neededCount;
    std::uint64_t hasEntry;
};
[[gnu::weak]] extern const GuestDependencies* const aps5_guest_module_dependencies[1] = {nullptr};
[[gnu::weak]] extern const GuestDependencies* const aps5_guest_program_dependencies = nullptr;

void aps5_host_bridge(GuestState* state, std::uint64_t target);
void aps5_host_bridge_stack(GuestState* state, std::uint64_t target, const void* stack, std::uint64_t bytes);
void aps5_host_bridge_result(GuestState* state, std::uint64_t target);

struct Aps5HostFrame {
    std::uint64_t x[9];
    std::uint64_t padding;
    std::uint8_t v[8][16];
    std::uint64_t stackBytes;
    std::uint64_t guestResult;
    std::uint8_t stack[512];
    std::uint8_t scratch[1024];
};

struct Aps5AbiExport {
    const char* nid;
    void (*marshal)(const GuestState* state, Aps5HostFrame* frame);
    void (*result)(GuestState* state, const Aps5HostFrame* frame);
};

struct Aps5VariadicExport {
    const char* nid;
    unsigned fixedGp;
    unsigned fixedFp;
};

struct GuestContext {
    std::uint64_t gpr[16];
    std::uint64_t rip;
    std::uint64_t rflags;
    alignas(16) std::uint8_t fxsave[512];
};

static_assert(offsetof(GuestContext, rip) == 128 && offsetof(GuestContext, fxsave) == 144 && sizeof(GuestContext) == 656);

void aps5_host_call_frame(Aps5HostFrame* frame, std::uint64_t target);
void aps5_enter();
void aps5_set_mxcsr(std::uint32_t mxcsr);
std::uint32_t aps5_get_mxcsr(std::uint32_t stored);
double aps5_x87_load80(const std::uint8_t* memory);
void aps5_x87_store80(std::uint8_t* memory, double value);
void aps5_fxsave_slot(std::uint8_t* memory, double value, std::uint8_t mmx);
void aps5_fxrstor_slot(const std::uint8_t* memory, double* value, std::uint8_t* mmx);
}

namespace {

constexpr std::size_t GuestStackBytes = 8u << 20;
constexpr std::size_t GuestStackPage = 0x4000;
constexpr std::size_t TcbBytes = 0x100;
constexpr std::uint64_t StackGuard = 0x5a17c0de2b6e4d91ull;

thread_local GuestState* threadState = nullptr;
thread_local GuestState* ownState = nullptr;
thread_local std::uint64_t ownStackLow = 0;
thread_local std::uint64_t ownStackBytes = 0;
// The state of the guest call into the host that is running on this thread, for variadic exports.
thread_local GuestState* bridgedState = nullptr;
thread_local std::uint64_t hostCallBoundary = 0;
thread_local volatile std::uint64_t leavingTo = 0;
thread_local volatile bool runningTranslated = false;
thread_local void (*volatile pendingInterrupt)(GuestContext*) = nullptr;

std::atomic<void (*)(const GuestContext*)> contextJump {nullptr};

constexpr std::uint64_t VariadicCallMark = 0x4150533556415247ull;

struct VariadicCall {
    const GuestState* state;
    unsigned fixedGp;
    unsigned fixedFp;
};

thread_local const VariadicCall* variadicCall = nullptr;

struct sigaction previousBus {}, previousSegv {};
// APS5_NATIVE_TRACE: report each redirected host call into guest code.
bool tracing = false;

std::uint64_t ImageBase() {
    return reinterpret_cast<std::uint64_t>(aps5_guest_image);
}

std::uint64_t ModuleCount() {
    return aps5_guest_module_count;
}

const TranslatedFunction* FindIn(std::uint64_t address, std::uint64_t base, std::uint64_t size, const TranslatedFunction* begin, std::uint64_t count) {
    if (address < base || address - base >= size) return nullptr;
    const auto offset = address - base;
    const auto* end = begin + count;
    const auto* found = std::lower_bound(begin, end, offset, [](const TranslatedFunction& function, std::uint64_t value) { return function.offset < value; });
    return found != end && found->offset == offset ? found : nullptr;
}

const TranslatedFunction* Find(std::uint64_t address) {
    if (const auto* found = FindIn(address, ImageBase(), aps5_guest_image_size, aps5_guest_functions, aps5_guest_function_count)) return found;
    for (std::uint64_t i = 0; i < ModuleCount(); ++i) {
        const auto* module = aps5_guest_modules[i];
        if (const auto* found = FindIn(address, reinterpret_cast<std::uint64_t>(module->image), module->size, module->functions, module->count)) return found;
    }
    return nullptr;
}

bool InGuestImage(std::uint64_t address) {
    if (address >= ImageBase() && address - ImageBase() < aps5_guest_image_size) return true;
    for (std::uint64_t i = 0; i < ModuleCount(); ++i) {
        const auto base = reinterpret_cast<std::uint64_t>(aps5_guest_modules[i]->image);
        if (address >= base && address - base < aps5_guest_modules[i]->size) return true;
    }
    return false;
}

[[noreturn]] void Fail(const char* what, std::uint64_t address) {
    std::fprintf(stderr, "[translator] %s 0x%" PRIx64 " (guest offset 0x%" PRIx64 ")\n", what, address, address - ImageBase());
    std::abort();
}

// FreeBSD TLS variant II, as the PS5 lays it out: the executable's block ends at the thread pointer,
// and the thread control block at the thread pointer starts with a pointer to itself; the stack
// guard is at fs:0x28.
std::uint64_t NewThreadPointer() {
    const auto offset = aps5_guest_tls[0], fileSize = aps5_guest_tls[1], blockSize = aps5_guest_tls[2];
    const auto alignment = std::max<std::uint64_t>(aps5_guest_tls[3], 16);
    const auto staticSize = (blockSize + alignment - 1) / alignment * alignment;
    auto* block = static_cast<std::uint8_t*>(std::aligned_alloc(alignment, staticSize + TcbBytes));
    if (block == nullptr) Fail("cannot allocate guest TLS of", staticSize);
    std::memset(block, 0, staticSize + TcbBytes);
    const auto segmentAlignment = std::max<std::uint64_t>(aps5_guest_tls[3], 1);
    const auto imageStart = staticSize - (blockSize + segmentAlignment - 1) / segmentAlignment * segmentAlignment;
    if (fileSize != 0) std::memcpy(block + imageStart, aps5_guest_image + offset, fileSize);
    const auto threadPointer = reinterpret_cast<std::uint64_t>(block + staticSize);
    std::memcpy(block + staticSize, &threadPointer, 8);
    std::memcpy(block + staticSize + 0x28, &StackGuard, 8);
    return threadPointer;
}

GuestState* NewState(std::size_t stackBytes) {
    auto* state = static_cast<GuestState*>(std::aligned_alloc(alignof(GuestState), sizeof(GuestState)));
    std::memset(state, 0, sizeof(*state));
    state->mxcsr = 0x1f80;
    state->fcw = 0x37f;
    const auto mapped = GuestStackPage + (stackBytes + GuestStackPage - 1) / GuestStackPage * GuestStackPage;
    void* stack = mmap(nullptr, mapped, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (stack == MAP_FAILED) Fail("cannot map a guest stack of", stackBytes);
    if (mprotect(stack, GuestStackPage, PROT_NONE) != 0) Fail("cannot protect the guard of the guest stack at", reinterpret_cast<std::uint64_t>(stack));
    ownStackLow = reinterpret_cast<std::uint64_t>(stack) + GuestStackPage;
    ownStackBytes = stackBytes;
    state->gpr[Rsp] = ((ownStackLow + stackBytes) & ~std::uint64_t(15)) - 64;
    state->fsBase = NewThreadPointer();
    return state;
}

GuestState* ThreadState() {
    if (threadState == nullptr) threadState = ownState = NewState(GuestStackBytes);
    return threadState;
}

GuestState* OwnState() {
    ThreadState();
    return ownState;
}

// Host code calling a guest function pointer executes the guest image, which is not executable.
// The fault is redirected to aps5_enter with the translated function in x16, so every host callback
// site (thread entries, atexit, module init, library callbacks) runs translated code unchanged.
bool EmulateOrderedAccess(__darwin_arm_thread_state64& state) {
    std::uint32_t word = 0;
    std::memcpy(&word, reinterpret_cast<const void*>(state.__pc), 4);
    const unsigned size = 1u << (word >> 30);
    const unsigned rt = word & 31, rn = (word >> 5) & 31;
    std::int64_t displacement = 0;
    bool load = false, extend = false, extendTo32 = false;
    if ((word & 0x3FFFFC00u) == 0x089FFC00u) {
    } else if ((word & 0x3FFFFC00u) == 0x08DFFC00u || (word & 0x3FFFFC00u) == 0x38BFC000u) {
        load = true;
    } else if ((word & 0x3F200C00u) == 0x19000000u) {
        const unsigned opc = (word >> 22) & 3;
        load = opc != 0;
        extend = opc >= 2;
        extendTo32 = opc == 3;
        displacement = static_cast<std::int64_t>(static_cast<std::int32_t>(word << 11) >> 23);
    } else {
        return false;
    }
    const auto base = rn == 31 ? static_cast<std::uint64_t>(state.__sp) : static_cast<std::uint64_t>(state.__x[rn]);
    const auto address = base + static_cast<std::uint64_t>(displacement);
    if ((address & 15) + size <= 16) return false;
    auto* memory = reinterpret_cast<void*>(address);
    if (load) {
        std::uint64_t value = 0;
        std::memcpy(&value, memory, size);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (extend) {
            const unsigned shift = 64 - 8 * size;
            value = static_cast<std::uint64_t>(static_cast<std::int64_t>(value << shift) >> shift);
            if (extendTo32) value &= 0xFFFFFFFFull;
        }
        if (rt != 31) state.__x[rt] = value;
    } else {
        const std::uint64_t value = rt == 31 ? 0 : static_cast<std::uint64_t>(state.__x[rt]);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        std::memcpy(memory, &value, size);
        std::atomic_thread_fence(std::memory_order_seq_cst);
    }
    state.__pc += 4;
    return true;
}

constexpr std::size_t RedirectSlots = 4096;
std::atomic<std::uint64_t> redirectKeys[RedirectSlots];
std::atomic<std::uint64_t> redirectCounts[RedirectSlots];
bool countingRedirects = false;

void CountRedirect(std::uint64_t offset) {
    auto slot = (offset * 0x9E3779B97F4A7C15ull) >> 52;
    for (std::size_t probe = 0; probe < 64; ++probe, slot = (slot + 1) % RedirectSlots) {
        auto key = redirectKeys[slot].load(std::memory_order_relaxed);
        if (key == 0 && redirectKeys[slot].compare_exchange_strong(key, offset + 1)) key = offset + 1;
        if (key == offset + 1) {
            redirectCounts[slot].fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }
}

void ReportRedirects() {
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(10));
        std::vector<std::pair<std::uint64_t, std::uint64_t>> counts;
        std::uint64_t total = 0;
        for (std::size_t slot = 0; slot < RedirectSlots; ++slot) {
            const auto key = redirectKeys[slot].load(std::memory_order_relaxed);
            if (key == 0) continue;
            const auto count = redirectCounts[slot].exchange(0, std::memory_order_relaxed);
            total += count;
            if (count != 0) counts.emplace_back(count, key - 1);
        }
        std::sort(counts.rbegin(), counts.rend());
        std::fprintf(stderr, "[translator] host calls into guest code in the last 10 s: %llu\n", static_cast<unsigned long long>(total));
        for (std::size_t i = 0; i < counts.size() && i < 8; ++i)
            std::fprintf(stderr, "[translator]   %llu into guest offset 0x%llx\n", static_cast<unsigned long long>(counts[i].first), static_cast<unsigned long long>(counts[i].second));
    }
}

std::atomic<std::uint64_t> orderedEmulations{0}, faultRedirects{0};
std::atomic<std::uint64_t> orderedPcs[RedirectSlots];
std::atomic<std::uint64_t> orderedPcCounts[RedirectSlots];
std::atomic<std::uint64_t> hostKeys[RedirectSlots];
std::uint64_t siteTarget = 0;
std::atomic<std::uint64_t> siteKeys[RedirectSlots];
std::atomic<std::uint64_t> siteCounts[RedirectSlots];

void CountSlot(std::atomic<std::uint64_t>* keys, std::atomic<std::uint64_t>* counts, std::uint64_t key) {
    auto slot = (key * 0x9E3779B97F4A7C15ull) >> 52;
    for (std::size_t probe = 0; probe < 64; ++probe, slot = (slot + 1) % RedirectSlots) {
        auto current = keys[slot].load(std::memory_order_relaxed);
        if (current == 0 && keys[slot].compare_exchange_strong(current, key)) current = key;
        if (current == key) {
            counts[slot].fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }
}
std::atomic<std::uint64_t> hostCounts[RedirectSlots];
bool countingHostCalls = false;


struct CallLogTarget {
    bool logged = false;
    std::uint64_t count = 0;
    const char* library = "?";
    const char* name = "?";
};
std::FILE* callLog = nullptr;
double callLogStart = 0, callLogEnd = 0;
std::uint64_t callLogCap = 400;
std::vector<std::string> callLogLibraries;
std::chrono::steady_clock::time_point callLogOrigin;
std::mutex callLogLock;
std::unordered_map<std::uint64_t, CallLogTarget> callLogTargets;

void OpenCallLog() {
    const char* path = std::getenv("APS5_NATIVE_CALL_LOG");
    const char* window = std::getenv("APS5_NATIVE_CALL_LOG_WINDOW");
    if (path == nullptr || window == nullptr || std::sscanf(window, "%lf:%lf", &callLogStart, &callLogEnd) != 2) return;
    callLogEnd += callLogStart;
    if (const char* cap = std::getenv("APS5_NATIVE_CALL_LOG_CAP")) callLogCap = std::strtoull(cap, nullptr, 10);
    if (const char* libraries = std::getenv("APS5_NATIVE_CALL_LOG_LIBS")) {
        std::string list(libraries);
        std::size_t at = 0;
        while (at <= list.size()) {
            const auto comma = list.find(',', at);
            const auto item = list.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
            if (!item.empty()) callLogLibraries.push_back(item);
            if (comma == std::string::npos) break;
            at = comma + 1;
        }
    }
    callLogOrigin = std::chrono::steady_clock::now();
    callLog = std::fopen(path, "w");
}


std::string CallLogText(std::uint64_t address) {
    if (address < 0x10000 || address > 0x0000ffffffffffffull) return {};
    char bytes[160] = {};
    mach_vm_size_t got = 0;
    if (mach_vm_read_overwrite(mach_task_self(), address, sizeof(bytes) - 1, reinterpret_cast<mach_vm_address_t>(bytes), &got) != KERN_SUCCESS || got == 0) {
        got = 0;
        if (mach_vm_read_overwrite(mach_task_self(), address, 32, reinterpret_cast<mach_vm_address_t>(bytes), &got) != KERN_SUCCESS) return {};
    }
    std::size_t length = 0;
    while (length < got && bytes[length] >= 0x20 && bytes[length] < 0x7f) ++length;
    if (length < 4 || (length < got && bytes[length] != 0)) return {};
    return std::string(bytes, length);
}

void LogCall(const GuestState* state, std::uint64_t target, std::uint64_t returnAddress, const std::uint64_t* arguments) {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - callLogOrigin).count();
    if (now < callLogStart || now >= callLogEnd) return;
    std::lock_guard<std::mutex> guard(callLogLock);
    auto [entry, fresh] = callLogTargets.try_emplace(target);
    auto& info = entry->second;
    if (fresh) {
        Dl_info found {};
        if (dladdr(reinterpret_cast<void*>(target), &found) != 0) {
            if (found.dli_fname != nullptr) info.library = std::strrchr(found.dli_fname, '/') != nullptr ? std::strrchr(found.dli_fname, '/') + 1 : found.dli_fname;
            if (found.dli_sname != nullptr) info.name = found.dli_sname;
        }
        info.logged = callLogLibraries.empty() || std::any_of(callLogLibraries.begin(), callLogLibraries.end(), [&](const std::string& item) { return std::strstr(info.library, item.c_str()) != nullptr; });
    }
    if (!info.logged || ++info.count > callLogCap) return;
    std::fprintf(callLog, "%.6f %llx %s %s ret=%llx from=%llx args=%llx,%llx,%llx,%llx,%llx,%llx\n", now, static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(pthread_self())), info.library, info.name,
                 static_cast<unsigned long long>(state->gpr[Rax]), static_cast<unsigned long long>(returnAddress),
                 static_cast<unsigned long long>(arguments[0]), static_cast<unsigned long long>(arguments[1]), static_cast<unsigned long long>(arguments[2]), static_cast<unsigned long long>(arguments[3]), static_cast<unsigned long long>(arguments[4]), static_cast<unsigned long long>(arguments[5]));
    for (unsigned i = 0; i < 6; ++i) {
        const auto text = CallLogText(arguments[i]);
        if (!text.empty()) std::fprintf(callLog, "    arg%u \"%s\"\n", i, text.c_str());
    }
    if (info.count == callLogCap) std::fprintf(callLog, "%.6f cap reached for %s %s\n", now, info.library, info.name);
}


extern "C" void aps5_probe(GuestState* state, std::uint64_t offset) {
    static std::FILE* log = [] {
        const char* path = std::getenv("APS5_NATIVE_PROBE_LOG");
        return path != nullptr ? std::fopen(path, "w") : nullptr;
    }();
    static const auto origin = std::chrono::steady_clock::now();
    static std::mutex lock;
    if (log == nullptr) return;
    static constexpr unsigned registers[] = {Rdi, Rsi, Rdx, Rcx, R8, R9};
    std::lock_guard<std::mutex> guard(lock);
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - origin).count();
    std::fprintf(log, "%.6f %llx probe 0x%llx ret=%llx", now, static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(pthread_self())), static_cast<unsigned long long>(offset), static_cast<unsigned long long>(*reinterpret_cast<const std::uint64_t*>(state->gpr[Rsp]) - ImageBase()));
    for (const auto index : registers) std::fprintf(log, " %llx", static_cast<unsigned long long>(state->gpr[index]));
    std::fprintf(log, "\n");
    for (unsigned i = 0; i < 6; ++i) {
        const auto value = state->gpr[registers[i]];
        const auto text = CallLogText(value);
        if (!text.empty()) std::fprintf(log, "    arg%u \"%s\"\n", i, text.c_str());
        std::uint64_t pointed = 0;
        mach_vm_size_t got = 0;
        if (value > 0x10000 && mach_vm_read_overwrite(mach_task_self(), value, 8, reinterpret_cast<mach_vm_address_t>(&pointed), &got) == KERN_SUCCESS && got == 8) {
            std::fprintf(log, "    *arg%u = %llx\n", i, static_cast<unsigned long long>(pointed));
            const auto inner = CallLogText(pointed);
            if (!inner.empty()) std::fprintf(log, "    **arg%u \"%s\"\n", i, inner.c_str());
        }
    }
    if (const char* globals = std::getenv("APS5_NATIVE_PROBE_STRINGS")) {
        std::string list(globals);
        std::size_t at = 0;
        while (at < list.size()) {
            const auto comma = list.find(',', at);
            const auto address = ImageBase() + std::stoull(list.substr(at, comma == std::string::npos ? std::string::npos : comma - at), nullptr, 16);
            char bytes[64] = {};
            mach_vm_size_t got = 0;
            mach_vm_read_overwrite(mach_task_self(), address, 63, reinterpret_cast<mach_vm_address_t>(bytes), &got);
            std::fprintf(log, "    global %s = \"%s\"\n", list.substr(at, comma == std::string::npos ? std::string::npos : comma - at).c_str(), bytes);
            if (comma == std::string::npos) break;
            at = comma + 1;
        }
    }
    std::fflush(log);
}

void CountHostCall(std::uint64_t target) {
    auto slot = (target * 0x9E3779B97F4A7C15ull) >> 52;
    for (std::size_t probe = 0; probe < 64; ++probe, slot = (slot + 1) % RedirectSlots) {
        auto key = hostKeys[slot].load(std::memory_order_relaxed);
        if (key == 0 && hostKeys[slot].compare_exchange_strong(key, target)) key = target;
        if (key == target) {
            hostCounts[slot].fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }
}

void ReportHostCalls() {
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(10));
        std::vector<std::pair<std::uint64_t, std::uint64_t>> counts;
        std::uint64_t total = 0;
        for (std::size_t slot = 0; slot < RedirectSlots; ++slot) {
            const auto key = hostKeys[slot].load(std::memory_order_relaxed);
            if (key == 0) continue;
            const auto count = hostCounts[slot].exchange(0, std::memory_order_relaxed);
            total += count;
            if (count != 0) counts.emplace_back(count, key);
        }
        std::sort(counts.rbegin(), counts.rend());
        std::fprintf(stderr, "[host-calls] last 10 s: %llu calls to %zu functions; %llu ordered accesses emulated, %llu host calls into guest code by fault\n",
                     static_cast<unsigned long long>(total), counts.size(), static_cast<unsigned long long>(orderedEmulations.exchange(0)), static_cast<unsigned long long>(faultRedirects.exchange(0)));
        std::vector<std::pair<std::uint64_t, std::uint64_t>> pcs;
        for (std::size_t slot = 0; slot < RedirectSlots; ++slot) {
            const auto key = orderedPcs[slot].load(std::memory_order_relaxed);
            const auto count = key == 0 ? 0 : orderedPcCounts[slot].exchange(0, std::memory_order_relaxed);
            if (count != 0) pcs.emplace_back(count, key);
        }
        std::sort(pcs.rbegin(), pcs.rend());
        if (siteTarget != 0) {
            std::vector<std::pair<std::uint64_t, std::uint64_t>> sites;
            for (std::size_t slot = 0; slot < RedirectSlots; ++slot) {
                const auto key = siteKeys[slot].load(std::memory_order_relaxed);
                const auto count = key == 0 ? 0 : siteCounts[slot].exchange(0, std::memory_order_relaxed);
                if (count != 0) sites.emplace_back(count, key);
            }
            std::sort(sites.rbegin(), sites.rend());
            for (std::size_t i = 0; i < sites.size() && i < 16; ++i)
                std::fprintf(stderr, "[host-calls]   site %llu from guest 0x%llx argument %llu\n", static_cast<unsigned long long>(sites[i].first),
                             static_cast<unsigned long long>((sites[i].second >> 24) - ImageBase()), static_cast<unsigned long long>(sites[i].second & 0xFFFFFF));
        }
        for (std::size_t i = 0; i < pcs.size() && i < 8; ++i) {
            Dl_info where {};
            const bool named = dladdr(reinterpret_cast<void*>(pcs[i].second), &where) != 0;
            std::fprintf(stderr, "[host-calls]   ordered %llu at %s+0x%llx (image+0x%llx)\n", static_cast<unsigned long long>(pcs[i].first), named && where.dli_sname ? where.dli_sname : "?",
                         static_cast<unsigned long long>(named && where.dli_saddr ? pcs[i].second - reinterpret_cast<std::uint64_t>(where.dli_saddr) : 0),
                         static_cast<unsigned long long>(named ? pcs[i].second - reinterpret_cast<std::uint64_t>(where.dli_fbase) : 0));
        }
        for (const auto& [count, target] : counts) {
            Dl_info where {};
            const bool named = dladdr(reinterpret_cast<void*>(target), &where) != 0 && where.dli_sname != nullptr;
            std::fprintf(stderr, "[host-calls]   %llu %s\n", static_cast<unsigned long long>(count), named ? where.dli_sname : "?");
        }
    }
}

bool ClaimFault(int signal, void* context) {
    auto* machine = static_cast<ucontext_t*>(context)->uc_mcontext;
    const auto pc = static_cast<std::uint64_t>(machine->__ss.__pc);
    const auto faultPc = static_cast<std::uint64_t>(machine->__ss.__pc);
    if (signal == SIGBUS && EmulateOrderedAccess(machine->__ss)) {
        if (countingHostCalls) {
            orderedEmulations.fetch_add(1, std::memory_order_relaxed);
            auto slot = (faultPc * 0x9E3779B97F4A7C15ull) >> 52;
            for (std::size_t probe = 0; probe < 64; ++probe, slot = (slot + 1) % RedirectSlots) {
                auto key = orderedPcs[slot].load(std::memory_order_relaxed);
                if (key == 0 && orderedPcs[slot].compare_exchange_strong(key, faultPc)) key = faultPc;
                if (key == faultPc) {
                    orderedPcCounts[slot].fetch_add(1, std::memory_order_relaxed);
                    break;
                }
            }
        }
        return true;
    }
    if (const auto* function = Find(pc)) {
        machine->__ss.__x[16] = reinterpret_cast<std::uint64_t>(function->code);
        machine->__ss.__pc = reinterpret_cast<std::uint64_t>(&aps5_enter);
        if (countingHostCalls) faultRedirects.fetch_add(1, std::memory_order_relaxed);
        if (tracing) std::fprintf(stderr, "[translator] host call into guest offset 0x%" PRIx64 "\n", pc - ImageBase());
        if (countingRedirects) CountRedirect(pc - ImageBase());
        return true;
    }
    return false;
}

void Redirect(int signal, siginfo_t* info, void* context) {
    if (ClaimFault(signal, context)) return;
    auto* machine = static_cast<ucontext_t*>(context)->uc_mcontext;
    const auto pc = static_cast<std::uint64_t>(machine->__ss.__pc);
    const auto& previous = signal == SIGBUS ? previousBus : previousSegv;
    if ((previous.sa_flags & SA_SIGINFO) != 0 && previous.sa_sigaction != nullptr) {
        previous.sa_sigaction(signal, info, context);
        return;
    }
    if (previous.sa_handler != SIG_DFL && previous.sa_handler != SIG_IGN) {
        previous.sa_handler(signal);
        return;
    }
    if (InGuestImage(pc)) Fail("host call into untranslated guest code at", pc);
    // The process dies on the re-raised fault; say where it was first.
    Dl_info where {};
    const bool named = dladdr(reinterpret_cast<void*>(pc), &where) != 0;
    std::fprintf(stderr, "[translator] signal %d at pc 0x%" PRIx64 " (%s+0x%" PRIx64 "), address %p, lr 0x%" PRIx64 "\n", signal, pc,
                 named && where.dli_sname ? where.dli_sname : "?", named && where.dli_saddr ? pc - reinterpret_cast<std::uint64_t>(where.dli_saddr) : 0,
                 info->si_addr, static_cast<std::uint64_t>(machine->__ss.__lr));
    // Re-raise with the default action.
    struct sigaction fallback {};
    fallback.sa_handler = SIG_DFL;
    sigaction(signal, &fallback, nullptr);
}

void AbortBacktrace(int signal) {
    static const char header[] = "[translator] SIGABRT, backtrace:\n";
    write(2, header, sizeof(header) - 1);
    if (leavingTo != 0) {
        char text[96];
        const int length = std::snprintf(text, sizeof(text), "[translator] no frame resumes at guest address 0x%" PRIx64 "\n", static_cast<std::uint64_t>(leavingTo));
        write(2, text, static_cast<std::size_t>(length));
    }
    void* frames[64];
    const int count = backtrace(frames, 64);
    backtrace_symbols_fd(frames, count, 2);
    struct sigaction fallback {};
    fallback.sa_handler = SIG_DFL;
    sigaction(signal, &fallback, nullptr);
    raise(signal);
}

void InstallRedirect() {
    {
        struct sigaction abortAction {};
        abortAction.sa_handler = AbortBacktrace;
        sigemptyset(&abortAction.sa_mask);
        sigaction(SIGABRT, &abortAction, nullptr);
    }
    tracing = std::getenv("APS5_NATIVE_TRACE") != nullptr;
    countingRedirects = std::getenv("APS5_NATIVE_REDIRECT_STATS") != nullptr;
    if (countingRedirects) std::thread(ReportRedirects).detach();
    countingHostCalls = std::getenv("APS5_NATIVE_HOST_CALL_STATS") != nullptr;
    OpenCallLog();
    if (const char* name = std::getenv("APS5_NATIVE_CALL_SITES_OF")) siteTarget = reinterpret_cast<std::uint64_t>(dlsym(RTLD_DEFAULT, name));
    if (countingHostCalls) std::thread(ReportHostCalls).detach();
    struct sigaction action {};
    action.sa_sigaction = Redirect;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    sigemptyset(&action.sa_mask);
    sigaction(SIGBUS, &action, &previousBus);
    sigaction(SIGSEGV, &action, &previousSegv);
}

}

extern "C" {

// A guest call or jump whose target the translator could not resolve statically. The caller has
// pushed the guest return address; a translated callee pops it with its ret, a host callee does not.
struct WideExport {
    const char* nid;
    std::uint8_t sizes[16];
    std::uint8_t count;
};

constexpr WideExport WideExports[] = {
#include "WideExports.inc"
};

static_assert(offsetof(Aps5HostFrame, v) == 80 && offsetof(Aps5HostFrame, stackBytes) == 208 && offsetof(Aps5HostFrame, stack) == 224);

struct HostLayout {
    const WideExport* wide = nullptr;
    bool hiddenResult = false;
    const Aps5AbiExport* plan = nullptr;
    const Aps5VariadicExport* variadic = nullptr;
};

const HostLayout* FindHostLayout(std::uint64_t target) {
    static const auto layouts = [] {
        auto* map = new std::unordered_map<std::uint64_t, HostLayout>();
        for (const auto& row : WideExports) {
            if (void* address = dlsym(RTLD_DEFAULT, row.nid)) (*map)[reinterpret_cast<std::uint64_t>(address)].wide = &row;
        }
        const auto* table = static_cast<const char* const*>(dlsym(RTLD_MAIN_ONLY, "aps5_hidden_result_exports"));
        for (const char* const* nid = table; nid != nullptr && *nid != nullptr; ++nid) {
            if (void* address = dlsym(RTLD_DEFAULT, *nid)) (*map)[reinterpret_cast<std::uint64_t>(address)].hiddenResult = true;
        }
        const auto* plans = static_cast<const Aps5AbiExport*>(dlsym(RTLD_MAIN_ONLY, "aps5_abi_exports"));
        for (const auto* plan = plans; plan != nullptr && plan->nid != nullptr; ++plan) {
            if (void* address = dlsym(RTLD_DEFAULT, plan->nid)) (*map)[reinterpret_cast<std::uint64_t>(address)].plan = plan;
        }
        const auto* variadic = static_cast<const Aps5VariadicExport*>(dlsym(RTLD_MAIN_ONLY, "aps5_variadic_exports"));
        for (const auto* row = variadic; row != nullptr && row->nid != nullptr; ++row) {
            if (void* address = dlsym(RTLD_DEFAULT, row->nid)) (*map)[reinterpret_cast<std::uint64_t>(address)].variadic = row;
        }
        return map;
    }();
    const auto found = layouts->find(target);
    return found == layouts->end() ? nullptr : &found->second;
}

void BridgeWide(GuestState* state, std::uint64_t target, const WideExport& layout) {
    alignas(16) std::uint8_t packed[128] = {};
    std::uint64_t offset = 0;
    const auto* slots = reinterpret_cast<const std::uint64_t*>(state->gpr[Rsp] + 8);
    for (std::uint8_t i = 0; i < layout.count; ++i) {
        const auto size = layout.sizes[i];
        offset = (offset + size - 1) / size * size;
        if (offset + size > sizeof(packed)) Fail("too many stack arguments for", target);
        std::memcpy(packed + offset, &slots[2 + i], size);
        offset += size;
    }
    aps5_host_bridge_stack(state, target, packed, (offset + 15) & ~std::uint64_t(15));
}

void BridgeVariadic(GuestState* state, std::uint64_t target, const Aps5VariadicExport& layout) {
    const VariadicCall call {state, layout.fixedGp, layout.fixedFp};
    struct Restore {
        const VariadicCall* outer;
        ~Restore() { variadicCall = outer; }
    } restore {variadicCall};
    variadicCall = &call;
    alignas(16) const std::uint64_t marked[2] = {VariadicCallMark, reinterpret_cast<std::uint64_t>(&call)};
    aps5_host_bridge_stack(state, target, marked, sizeof(marked));
}

void* aps5_host_callable(const void* pointer) {
    const auto* function = Find(reinterpret_cast<std::uint64_t>(pointer));
    if (function == nullptr) return const_cast<void*>(pointer);
    static std::mutex lock;
    static std::unordered_map<const TranslatedFunction*, void*> made;
    static std::uint8_t* page = nullptr;
    static std::size_t used = 0;
    constexpr std::size_t PageBytes = 0x10000, TrampolineBytes = 32;
    std::lock_guard<std::mutex> guard(lock);
    if (const auto found = made.find(function); found != made.end()) return found->second;
    if (page == nullptr || used + TrampolineBytes > PageBytes) {
        void* fresh = mmap(nullptr, PageBytes, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_JIT, -1, 0);
        if (fresh == MAP_FAILED) return const_cast<void*>(pointer);
        page = static_cast<std::uint8_t*>(fresh);
        used = 0;
    }
    auto* trampoline = page + used;
    used += TrampolineBytes;
    const std::uint32_t code[4] = {0x58000090u, 0x580000B1u, 0xD61F0220u, 0xD503201Fu};
    const auto translated = reinterpret_cast<std::uint64_t>(function->code);
    const auto enter = reinterpret_cast<std::uint64_t>(&aps5_enter);
    pthread_jit_write_protect_np(0);
    std::memcpy(trampoline, code, sizeof(code));
    std::memcpy(trampoline + 16, &translated, 8);
    std::memcpy(trampoline + 24, &enter, 8);
    pthread_jit_write_protect_np(1);
    sys_icache_invalidate(trampoline, TrampolineBytes);
    made.emplace(function, trampoline);
    return trampoline;
}

void DeliverInterrupt(GuestState* state, std::uint64_t pc);

void aps5_call(GuestState* state, std::uint64_t target) {
    if (const auto* function = Find(target)) {
        function->code(state);
        return;
    }
    if (InGuestImage(target)) {
        Dl_info self {};
        dladdr(reinterpret_cast<void*>(&aps5_call), &self);
        std::fprintf(stderr, "[translator] from translated code at %p (executable offset 0x%llx)\n", __builtin_return_address(0),
                     static_cast<unsigned long long>(reinterpret_cast<std::uint64_t>(__builtin_return_address(0)) - reinterpret_cast<std::uint64_t>(self.dli_fbase)));
        Fail("call into untranslated guest code at", target);
    }
    if (countingHostCalls) {
        CountHostCall(target);
        if (target == siteTarget) {
            const auto returnAddress = *reinterpret_cast<const std::uint64_t*>(state->gpr[Rsp]);
            CountSlot(siteKeys, siteCounts, ((returnAddress) << 24) | std::min<std::uint64_t>(state->gpr[Rdi], 0xFFFFFF));
        }
    }
    std::uint64_t callArguments[6] = {};
    std::uint64_t callReturn = 0;
    if (callLog != nullptr) {
        static constexpr unsigned registers[] = {Rdi, Rsi, Rdx, Rcx, R8, R9};
        for (unsigned i = 0; i < 6; ++i) callArguments[i] = state->gpr[registers[i]];
        callReturn = *reinterpret_cast<const std::uint64_t*>(state->gpr[Rsp]);
    }
    struct Bridged {
        GuestState* outer;
        std::uint64_t outerBoundary;
        ~Bridged() {
            runningTranslated = true;
            bridgedState = outer;
            hostCallBoundary = outerBoundary;
        }
    } bridged {bridgedState, hostCallBoundary};
    bridgedState = state;
    hostCallBoundary = reinterpret_cast<std::uint64_t>(__builtin_frame_address(0));
    runningTranslated = false;
    if (pendingInterrupt != nullptr) DeliverInterrupt(state, 0);
    const auto* layout = FindHostLayout(target);
    if (layout == nullptr) aps5_host_bridge(state, target);
    else if (layout->variadic != nullptr) BridgeVariadic(state, target, *layout->variadic);
    else if (layout->plan != nullptr) {
        Aps5HostFrame frame {};
        layout->plan->marshal(state, &frame);
        aps5_host_call_frame(&frame, target);
        layout->plan->result(state, &frame);
    }
    else if (layout->hiddenResult && layout->wide != nullptr) Fail("hidden result with stack arguments past the eighth for", target);
    else if (layout->hiddenResult) aps5_host_bridge_result(state, target);
    else BridgeWide(state, target, *layout->wide);
    if (callLog != nullptr) LogCall(state, target, callReturn, callArguments);
    state->gpr[Rsp] += 8;
}

constexpr std::uint64_t HostFrameReturn = 0xfffffffffffff000;

// Called by aps5_enter: runs a translated function for a host caller on this thread's guest state.
// A host function that guest code called keeps the guest's callee-saved registers and rsp, because
// the nested guest function preserves them like any System V callee.
void aps5_enter_guest(EnterFrame* frame, void (*code)(GuestState*)) {
    auto* state = ThreadState();
    struct Running {
        bool outer;
        ~Running() { runningTranslated = outer; }
    };
    if (!runningTranslated && pendingInterrupt != nullptr) DeliverInterrupt(state, 0);
    static constexpr unsigned arguments[] = {Rdi, Rsi, Rdx, Rcx, R8, R9};
    for (unsigned i = 0; i < 6; ++i) state->gpr[arguments[i]] = frame->x[i];
    for (unsigned i = 0; i < 8; ++i) {
        std::memcpy(state->ymm[i], frame->q[i], 16);
        std::memset(state->ymm[i] + 16, 0, 16);
    }
    const auto saved = state->gpr[Rsp];
    auto rsp = ((saved - 128) & ~std::uint64_t(15)) - 32;
    std::memcpy(reinterpret_cast<void*>(rsp), &frame->x[6], 16);
    std::memcpy(reinterpret_cast<void*>(rsp + 16), &saved, 8);
    rsp -= 8;
    const std::uint64_t returnAddress = bridgedState == state ? HostFrameReturn : 0;
    std::memcpy(reinterpret_cast<void*>(rsp), &returnAddress, 8);
    state->gpr[Rsp] = rsp;
    {
        const Running running {runningTranslated};
        runningTranslated = true;
        code(state);
        state->gpr[Rsp] = saved;
    }
    frame->x[0] = state->gpr[Rax];
    frame->x[1] = state->gpr[Rdx];
    std::memcpy(frame->q[0], state->ymm[0], 16);
    std::memcpy(frame->q[1], state->ymm[1], 16);
    if (!runningTranslated && pendingInterrupt != nullptr) DeliverInterrupt(state, 0);
}

struct GuestUnwind {
    std::uint64_t rsp;
    std::uint64_t pc;
};

constexpr unsigned DwarfRegisters[16] = {Rax, Rdx, Rcx, Rbx, Rsi, Rdi, Rbp, Rsp, R8, R9, R10, R11, R12, R13, R14, R15};

std::uint64_t aps5_host_call_boundary() {
    return hostCallBoundary;
}

bool aps5_guest_unwind_capture(std::uint64_t* registers) {
    const auto* state = bridgedState;
    if (state == nullptr) return false;
    for (unsigned i = 0; i < 16; ++i) registers[i] = state->gpr[DwarfRegisters[i]];
    const auto rsp = state->gpr[Rsp];
    std::memcpy(&registers[16], reinterpret_cast<const void*>(rsp), 8);
    registers[7] = rsp + 8;
    return true;
}

bool aps5_guest_unwind_host_frame(std::uint64_t* registers) {
    if (registers[16] != HostFrameReturn) return true;
    std::uint64_t saved = 0;
    std::memcpy(&saved, reinterpret_cast<const void*>(registers[7] + 16), 8);
    std::memcpy(&registers[16], reinterpret_cast<const void*>(saved), 8);
    registers[7] = saved + 8;
    return registers[16] != 0;
}

static void JumpToContext(const GuestState& state, std::uint64_t target);

void aps5_guest_context_jump_handler(void (*handler)(const GuestContext*)) {
    contextJump.store(handler);
}

[[noreturn]] void aps5_guest_unwind_resume(const std::uint64_t* registers) {
    auto* state = bridgedState;
    if (state == nullptr) Fail("guest unwind resume with no guest call running, to", registers[16]);
    for (unsigned i = 0; i < 16; ++i) state->gpr[DwarfRegisters[i]] = registers[i];
    JumpToContext(*state, registers[16]);
    throw GuestUnwind {registers[7], registers[16]};
}

void aps5_guest_leave(GuestState* state, std::uint64_t target) {
    JumpToContext(*state, target);
    leavingTo = target;
    throw GuestUnwind {state->gpr[Rsp], target};
}

void aps5_guest_jump(GuestState* state, std::uint64_t target) {
    if (Find(target) != nullptr || !InGuestImage(target)) {
        aps5_call(state, target);
        return;
    }
    aps5_guest_leave(state, target);
}

void aps5_guest_return(GuestState* state, std::uint64_t target) {
    if (!InGuestImage(target)) Fail("guest code returned on another stack to", target);
    aps5_guest_jump(state, target);
}

std::uint64_t aps5_guest_unwind_catch(void* exception, std::uint64_t rsp, std::uint64_t frameTop) {
    const auto* thrown = static_cast<const GuestUnwind*>(abi::__cxa_begin_catch(exception));
    const auto* type = abi::__cxa_current_exception_type();
    if (type == nullptr || *type != typeid(GuestUnwind) || thrown->rsp < rsp || thrown->rsp >= frameTop) abi::__cxa_rethrow();
    const auto pc = thrown->pc;
    leavingTo = 0;
    abi::__cxa_end_catch();
    return pc;
}

void aps5_guest_thread_stack(std::size_t requestedBytes, std::uintptr_t* low, std::size_t* bytes) {
    if (threadState == nullptr && requestedBytes != 0) threadState = ownState = NewState(requestedBytes);
    ThreadState();
    *low = ownStackLow;
    *bytes = ownStackBytes;
}

void aps5_guest_fp_control(std::uint32_t* mxcsr, std::uint16_t* fcw) {
    const auto* state = bridgedState != nullptr ? bridgedState : ThreadState();
    *mxcsr = state->mxcsr;
    *fcw = state->fcw;
}

void aps5_guest_set_fp_control(std::uint32_t mxcsr, std::uint16_t fcw) {
    auto* state = bridgedState != nullptr ? bridgedState : ThreadState();
    state->mxcsr = mxcsr;
    state->fcw = fcw;
    aps5_set_mxcsr(mxcsr);
}

void aps5_guest_fp_state(std::uint32_t* mxcsr, std::uint16_t* fcw, std::uint16_t* fsw) {
    const auto* state = bridgedState != nullptr ? bridgedState : ThreadState();
    *mxcsr = aps5_get_mxcsr(state->mxcsr);
    *fcw = state->fcw;
    *fsw = static_cast<std::uint16_t>((state->fsw & ~0x3800u) | (state->x87Top & 7) << 11);
}

void aps5_guest_set_fp_state(std::uint32_t mxcsr, std::uint16_t fcw, std::uint16_t fsw) {
    auto* state = bridgedState != nullptr ? bridgedState : ThreadState();
    state->mxcsr = mxcsr;
    aps5_set_mxcsr(mxcsr);
    state->fcw = fcw;
    state->fsw = fsw;
    state->x87Top = (fsw >> 11) & 7;
}

void aps5_guest_fiber_start(void** handle, std::uint64_t stackTop) {
    const auto* current = ThreadState();
    const auto* own = OwnState();
    auto* state = static_cast<GuestState*>(*handle);
    if (state == nullptr) {
        state = static_cast<GuestState*>(std::aligned_alloc(alignof(GuestState), sizeof(GuestState)));
        if (state == nullptr) Fail("cannot allocate a guest fiber state of", sizeof(GuestState));
        *handle = state;
    }
    const auto mxcsr = current->mxcsr;
    const auto fcw = current->fcw;
    std::memset(state, 0, sizeof(*state));
    state->mxcsr = mxcsr;
    state->fcw = fcw;
    state->fsBase = own->fsBase;
    state->gsBase = own->gsBase;
    state->gpr[Rsp] = stackTop != 0 ? stackTop : ((own->gpr[Rsp] - 256) & ~std::uint64_t(15));
    threadState = state;
    bridgedState = nullptr;
}

void aps5_guest_fiber_resume(void* handle) {
    auto* own = OwnState();
    auto* state = handle != nullptr ? static_cast<GuestState*>(handle) : own;
    state->fsBase = own->fsBase;
    state->gsBase = own->gsBase;
    threadState = state;
    bridgedState = state;
}

void aps5_guest_fiber_destroy(void* handle) {
    if (handle == threadState) Fail("destroying the running guest fiber state at", reinterpret_cast<std::uint64_t>(handle));
    std::free(handle);
}

constexpr std::uint64_t ReservedFlag = 0x2, InterruptFlag = 0x200;

std::uint64_t PackFlags(const GuestState& state) {
    return ReservedFlag | InterruptFlag | std::uint64_t(state.cf & 1) | std::uint64_t(state.pf & 1) << 2 | std::uint64_t(state.af & 1) << 4 |
           std::uint64_t(state.zf & 1) << 6 | std::uint64_t(state.sf & 1) << 7 | std::uint64_t(state.df & 1) << 10 | std::uint64_t(state.of & 1) << 11;
}

void UnpackFlags(GuestState& state, std::uint64_t flags) {
    state.cf = flags & 1;
    state.pf = (flags >> 2) & 1;
    state.af = (flags >> 4) & 1;
    state.zf = (flags >> 6) & 1;
    state.sf = (flags >> 7) & 1;
    state.df = (flags >> 10) & 1;
    state.of = (flags >> 11) & 1;
}

void SaveFloatingPoint(const GuestState& state, std::uint8_t* area) {
    std::memset(area, 0, 512);
    const std::uint16_t fsw = static_cast<std::uint16_t>((state.fsw & ~0x3800u) | (state.x87Top & 7) << 11);
    const std::uint32_t mask = 0xFFFF;
    std::memcpy(area, &state.fcw, 2);
    std::memcpy(area + 2, &fsw, 2);
    area[4] = 0xFF;
    std::memcpy(area + 24, &state.mxcsr, 4);
    std::memcpy(area + 28, &mask, 4);
    for (unsigned i = 0; i < 8; ++i) {
        const auto physical = (state.x87Top + i) & 7;
        aps5_fxsave_slot(area + 32 + 16 * i, state.st[physical], state.mmx[physical]);
    }
    for (unsigned i = 0; i < 16; ++i) std::memcpy(area + 160 + 16 * i, state.ymm[i], 16);
}

void LoadFloatingPoint(GuestState& state, const std::uint8_t* area) {
    std::uint16_t fsw = 0;
    std::uint32_t mxcsr = 0;
    std::memcpy(&state.fcw, area, 2);
    std::memcpy(&fsw, area + 2, 2);
    std::memcpy(&mxcsr, area + 24, 4);
    state.fsw = fsw;
    state.x87Top = (fsw >> 11) & 7;
    state.mxcsr = mxcsr;
    aps5_set_mxcsr(mxcsr);
    for (unsigned i = 0; i < 8; ++i) {
        const auto physical = (state.x87Top + i) & 7;
        aps5_fxrstor_slot(area + 32 + 16 * i, &state.st[physical], &state.mmx[physical]);
    }
    for (unsigned i = 0; i < 16; ++i) std::memcpy(state.ymm[i], area + 160 + 16 * i, 16);
}

static void JumpToContext(const GuestState& state, std::uint64_t target) {
    const auto handler = contextJump.load();
    if (handler == nullptr) return;
    GuestContext context {};
    for (unsigned i = 0; i < 16; ++i) context.gpr[i] = state.gpr[i];
    context.rip = target;
    context.rflags = PackFlags(state);
    SaveFloatingPoint(state, context.fxsave);
    handler(&context);
}

void LoadContext(GuestState& state, const GuestContext& context) {
    for (unsigned i = 0; i < 16; ++i) state.gpr[i] = context.gpr[i];
    state.rip = context.rip;
    UnpackFlags(state, context.rflags);
    LoadFloatingPoint(state, context.fxsave);
}

bool aps5_guest_context_capture(GuestContext* context) {
    const auto* state = bridgedState;
    if (state == nullptr) return false;
    for (unsigned i = 0; i < 16; ++i) context->gpr[i] = state->gpr[i];
    const auto rsp = state->gpr[Rsp];
    std::memcpy(&context->rip, reinterpret_cast<const void*>(rsp), 8);
    context->gpr[Rsp] = rsp + 8;
    context->rflags = PackFlags(*state);
    SaveFloatingPoint(*state, context->fxsave);
    return true;
}

[[noreturn]] void aps5_guest_context_resume(const GuestContext* context) {
    auto* state = bridgedState;
    if (state == nullptr) Fail("guest context resume with no guest call running, to", context->rip);
    LoadContext(*state, *context);
    throw GuestUnwind {context->gpr[Rsp], context->rip};
}

void DeliverInterrupt(GuestState* state, std::uint64_t pc) {
    state->interrupt = 0;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    const auto handler = pendingInterrupt;
    pendingInterrupt = nullptr;
    if (handler == nullptr) return;
    struct Interrupted {
        GuestState* outer = bridgedState;
        std::uint64_t outerBoundary = hostCallBoundary;
        bool translated = runningTranslated;
        ~Interrupted() {
            runningTranslated = translated;
            hostCallBoundary = outerBoundary;
            bridgedState = outer;
        }
    } interrupted;
    state->mxcsr = aps5_get_mxcsr(state->mxcsr);
    const GuestState saved = *state;
    GuestContext before {};
    std::memcpy(before.gpr, state->gpr, sizeof(before.gpr));
    before.rflags = PackFlags(*state);
    SaveFloatingPoint(*state, before.fxsave);
    if (pc != 0) {
        before.rip = pc;
        const auto rsp = ((state->gpr[Rsp] - 128) & ~std::uint64_t(15)) - 8;
        std::memcpy(reinterpret_cast<void*>(rsp), &pc, 8);
        state->gpr[Rsp] = rsp;
    } else if (interrupted.outer == state) {
        std::memcpy(&before.rip, reinterpret_cast<const void*>(state->gpr[Rsp]), 8);
        before.gpr[Rsp] += 8;
    }
    bridgedState = state;
    hostCallBoundary = reinterpret_cast<std::uint64_t>(__builtin_frame_address(0));
    runningTranslated = false;
    GuestContext after = before;
    handler(&after);
    std::memcpy(state, &saved, offsetof(GuestState, interrupt));
    if (after.rip != before.rip || after.gpr[Rsp] != before.gpr[Rsp]) Fail("an exception handler moved the interrupted guest code to", after.rip);
    std::memcpy(state->gpr, after.gpr, sizeof(after.gpr));
    state->gpr[Rsp] = saved.gpr[Rsp];
    if (std::memcmp(after.fxsave, before.fxsave, sizeof(after.fxsave)) != 0) LoadFloatingPoint(*state, after.fxsave);
    else aps5_set_mxcsr(state->mxcsr);
}

void aps5_guest_poll(GuestState* state, std::uint64_t pc) {
    DeliverInterrupt(state, pc);
}

bool aps5_guest_claim_fault(int signal, void* context) {
    return ClaimFault(signal, context);
}

void aps5_guest_interrupt(void* context, void (*handler)(GuestContext*)) {
    pendingInterrupt = handler;
    auto* state = threadState;
    if (state == nullptr || runningTranslated) {
        if (state != nullptr) state->interrupt = 1;
        return;
    }
    auto& host = static_cast<ucontext_t*>(context)->uc_mcontext->__ns;
    std::uint64_t fpcr = host.__fpcr, fpsr = host.__fpsr;
    asm volatile("msr fpcr, %0\n msr fpsr, %1" : : "r"(fpcr), "r"(fpsr));
    DeliverInterrupt(state, 0);
    asm volatile("mrs %0, fpcr\n mrs %1, fpsr" : "=r"(fpcr), "=r"(fpsr));
    host.__fpcr = static_cast<std::uint32_t>(fpcr);
    host.__fpsr = static_cast<std::uint32_t>(fpsr);
}

int aps5_guest_code_kind(std::uint64_t address) {
    if (Find(address) != nullptr) return 1;
    return InGuestImage(address) ? 2 : 0;
}

[[noreturn]] void aps5_guest_context_start(const GuestContext* context) {
    auto* state = ThreadState();
    LoadContext(*state, *context);
    if (const auto* function = Find(context->rip)) {
        bridgedState = nullptr;
        runningTranslated = true;
        function->code(state);
        std::uint64_t returnAddress = 0;
        std::memcpy(&returnAddress, reinterpret_cast<const void*>(state->gpr[Rsp] - 8), 8);
        Fail("a guest context's function returned, to", returnAddress);
    }
    if (InGuestImage(context->rip)) Fail("a guest context starts inside a guest function, at", context->rip);
    bridgedState = state;
    using HostEntry = void (*)(std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t);
    reinterpret_cast<HostEntry>(context->rip)(state->gpr[Rdi], state->gpr[Rsi], state->gpr[Rdx], state->gpr[Rcx], state->gpr[R8], state->gpr[R9]);
    Fail("a guest context's host function returned, from", context->rip);
}

// For the host libraries' variadic exports: a System V va_list over the arguments of the guest call
// running on this thread, after fixedGp integer and fixedFp vector named arguments. saveArea is 176
// bytes the caller keeps alive while it reads the list.
namespace {

void FillGuestVaList(const GuestState* state, GuestVaList* list, void* saveArea, unsigned fixedGp, unsigned fixedFp) {
    static constexpr unsigned arguments[] = {Rdi, Rsi, Rdx, Rcx, R8, R9};
    auto* area = static_cast<std::uint8_t*>(saveArea);
    for (unsigned i = 0; i < 6; ++i) std::memcpy(area + i * 8, &state->gpr[arguments[i]], 8);
    for (unsigned i = 0; i < 8; ++i) std::memcpy(area + 48 + i * 16, state->ymm[i], 16);
    list->gpOffset = fixedGp * 8;
    list->fpOffset = 48 + fixedFp * 16;
    list->overflowArea = reinterpret_cast<void*>(state->gpr[Rsp] + 8);
    list->registerSaveArea = area;
}

}

int aps5_guest_va_start(GuestVaList* list, void* saveArea, unsigned fixedGp, unsigned fixedFp) {
    const auto* state = bridgedState;
    if (state == nullptr) return -1;
    FillGuestVaList(state, list, saveArea, fixedGp, fixedFp);
    return 0;
}

int aps5_guest_va_list(const void* hostArguments, GuestVaList* list, void* saveArea) {
    const auto* call = variadicCall;
    if (call == nullptr || hostArguments == nullptr) return -1;
    std::uint64_t marked[2];
    std::memcpy(marked, hostArguments, sizeof(marked));
    if (marked[0] != VariadicCallMark || marked[1] != reinterpret_cast<std::uint64_t>(call)) return -1;
    FillGuestVaList(call->state, list, saveArea, call->fixedGp, call->fixedFp);
    return 0;
}

void aps5_cpuid(GuestState* state) {
    struct Leaf {
        std::uint32_t leaf, subleaf, eax, ebx, ecx, edx;
    };
    static constexpr Leaf Leaves[] = {
    {0x00000000, 0x0, 0x0000000d, 0x756e6547, 0x6c65746e, 0x49656e69},
    {0x00000001, 0x0, 0x000206c0, 0x00010800, 0x1a98220f, 0x0f8b8b15},
    {0x00000002, 0x0, 0x00ffff01, 0x00ffffff, 0x00ffffff, 0x00ffffff},
    {0x00000003, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x00000004, 0x0, 0x00000121, 0x01c0003f, 0x000000ff, 0x00000001},
    {0x00000004, 0x1, 0x00000122, 0x01c0003f, 0x000000ff, 0x00000001},
    {0x00000004, 0x2, 0x0c00c143, 0x03c0003f, 0x00001fff, 0x00000001},
    {0x00000004, 0x3, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x00000005, 0x0, 0x00000040, 0x00000040, 0x00000000, 0x00000000},
    {0x00000006, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x00000007, 0x0, 0x00000000, 0x00000128, 0x00000000, 0x00000000},
    {0x00000007, 0x1, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x00000007, 0x2, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x00000007, 0x3, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x00000008, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x00000009, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x0000000a, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x0000000b, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x0000000b, 0x1, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x0000000b, 0x2, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x0000000b, 0x3, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x0000000c, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x0000000d, 0x0, 0x00000007, 0x00000340, 0x00000340, 0x00000000},
    {0x0000000d, 0x1, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x0000000d, 0x2, 0x00000100, 0x00000240, 0x00000000, 0x00000000},
    {0x0000000d, 0x3, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x80000000, 0x0, 0x80000008, 0x00000000, 0x00000000, 0x00000000},
    {0x80000001, 0x0, 0x00000000, 0x00000000, 0x00000021, 0x28100800},
    {0x80000002, 0x0, 0x74726956, 0x416c6175, 0x656c7070, 0x32204020},
    {0x80000003, 0x0, 0x4730352e, 0x00007a48, 0x00000000, 0x00000000},
    {0x80000004, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x80000005, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x80000006, 0x0, 0x00000000, 0x00000000, 0x20008040, 0x00000000},
    {0x80000007, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000100},
    {0x80000008, 0x0, 0x00003028, 0x00000000, 0x00000000, 0x00000000},
    };
    auto leaf = static_cast<std::uint32_t>(state->gpr[Rax]);
    const auto subleaf = static_cast<std::uint32_t>(state->gpr[Rcx]);
    bool known = false;
    for (const auto& row : Leaves) known = known || row.leaf == leaf;
    if (!known) leaf = Leaves[0].eax;
    Leaf found{leaf, subleaf, 0, 0, 0, 0};
    for (const auto& row : Leaves) {
        if (row.leaf == leaf && (row.subleaf == subleaf || row.subleaf == 0)) {
            found = row;
            if (row.subleaf == subleaf) break;
        }
    }
    state->gpr[Rax] = found.eax;
    state->gpr[Rbx] = found.ebx;
    state->gpr[Rcx] = found.ecx;
    state->gpr[Rdx] = found.edx;
}

constexpr std::uint32_t MxcsrFlagOfFpsrBit[5] = {0x01, 0x04, 0x08, 0x10, 0x20};

void aps5_set_mxcsr(std::uint32_t mxcsr) {
    std::uint64_t fpcr = 0;
    asm volatile("mrs %0, fpcr" : "=r"(fpcr));
    static constexpr std::uint64_t RoundingOf[4] = {0, 2, 1, 3};
    fpcr &= ~((3ull << 22) | (1ull << 24));
    fpcr |= RoundingOf[(mxcsr >> 13) & 3] << 22;
    if ((mxcsr & 0x8040) != 0) fpcr |= 1ull << 24;
    asm volatile("msr fpcr, %0" : : "r"(fpcr));
    std::uint64_t fpsr = 0;
    asm volatile("mrs %0, fpsr" : "=r"(fpsr));
    fpsr &= ~0x9full;
    for (unsigned bit = 0; bit < 5; ++bit) {
        if ((mxcsr & MxcsrFlagOfFpsrBit[bit]) != 0) fpsr |= 1ull << bit;
    }
    asm volatile("msr fpsr, %0" : : "r"(fpsr));
}

std::uint32_t aps5_get_mxcsr(std::uint32_t stored) {
    std::uint64_t fpsr = 0;
    asm volatile("mrs %0, fpsr" : "=r"(fpsr));
    std::uint32_t flags = (fpsr & 0x80) != 0 ? 0x02u : 0u;
    for (unsigned bit = 0; bit < 5; ++bit) {
        if ((fpsr & 1ull << bit) != 0) flags |= MxcsrFlagOfFpsrBit[bit];
    }
    return (stored & ~0x3du) | flags;
}

std::uint64_t aps5_random64() {
    std::uint64_t value = 0;
    arc4random_buf(&value, sizeof value);
    return value;
}

void aps5_split_lock(std::uint32_t enter) {
    static std::atomic<bool> held{false};
    if (enter == 0) {
        held.store(false, std::memory_order_release);
        return;
    }
    while (held.exchange(true, std::memory_order_acquire)) std::this_thread::yield();
}

double aps5_x87_load80(const std::uint8_t* memory) {
    std::uint64_t mantissa = 0;
    std::uint16_t signExponent = 0;
    std::memcpy(&mantissa, memory, 8);
    std::memcpy(&signExponent, memory + 8, 2);
    const double sign = (signExponent & 0x8000) != 0 ? -1.0 : 1.0;
    const int exponent = signExponent & 0x7FFF;
    if (exponent == 0x7FFF) return (mantissa << 1) == 0 ? sign * HUGE_VAL : std::copysign(std::nan(""), sign);
    if (exponent == 0) return sign * std::ldexp(static_cast<double>(mantissa), -16382 - 63);
    return sign * std::ldexp(static_cast<double>(mantissa), exponent - 16383 - 63);
}

void aps5_x87_store80(std::uint8_t* memory, double value) {
    std::uint64_t mantissa = 0;
    std::uint16_t signExponent = std::signbit(value) ? 0x8000 : 0;
    if (std::isnan(value)) {
        signExponent |= 0x7FFF;
        mantissa = 0xC000000000000000ull;
    } else if (std::isinf(value)) {
        signExponent |= 0x7FFF;
        mantissa = 0x8000000000000000ull;
    } else if (value != 0.0) {
        int exponent = 0;
        const double fraction = std::frexp(std::fabs(value), &exponent);
        mantissa = static_cast<std::uint64_t>(std::ldexp(fraction, 64));
        signExponent |= static_cast<std::uint16_t>(exponent - 1 + 16383);
    }
    std::memcpy(memory, &mantissa, 8);
    std::memcpy(memory + 8, &signExponent, 2);
}

std::uint64_t aps5_x87_mantissa(std::uint64_t bits) {
    double value = 0;
    std::memcpy(&value, &bits, 8);
    std::uint8_t extended[10];
    aps5_x87_store80(extended, value);
    std::uint64_t mantissa = 0;
    std::memcpy(&mantissa, extended, 8);
    return mantissa;
}

void aps5_fxsave_slot(std::uint8_t* memory, double value, std::uint8_t mmx) {
    if (mmx == 0) {
        aps5_x87_store80(memory, value);
        return;
    }
    constexpr std::uint16_t signExponent = 0xFFFF;
    std::memcpy(memory, &value, 8);
    std::memcpy(memory + 8, &signExponent, 2);
}

void aps5_fxrstor_slot(const std::uint8_t* memory, double* value, std::uint8_t* mmx) {
    std::uint64_t mantissa = 0;
    std::uint16_t signExponent = 0;
    std::memcpy(&mantissa, memory, 8);
    std::memcpy(&signExponent, memory + 8, 2);
    const bool x87 = signExponent != 0xFFFF || mantissa == 0x8000000000000000ull || mantissa == 0xC000000000000000ull;
    *mmx = x87 ? 0 : 1;
    if (x87) *value = aps5_x87_load80(memory);
    else std::memcpy(value, &mantissa, 8);
}

double aps5_x87_prem(double dividend, double divisor, std::uint32_t ieee, std::uint32_t* quotient) {
    if (ieee != 0) {
        int bits = 0;
        const double result = std::remquo(dividend, divisor, &bits);
        *quotient = static_cast<std::uint32_t>(bits < 0 ? -bits : bits) & 7;
        return result;
    }
    const double result = std::fmod(dividend, divisor);
    const double whole = std::trunc((dividend - result) / divisor);
    *quotient = std::isfinite(whole) ? static_cast<std::uint32_t>(std::fmod(std::fabs(whole), 8.0)) : 0;
    return result;
}

std::uint32_t aps5_pcmpstr(const std::uint8_t* a, const std::uint8_t* b, std::uint32_t control, std::int64_t explicitA, std::int64_t explicitB, std::uint8_t* mask) {
    const bool words = (control & 1) != 0, isSigned = (control & 2) != 0;
    const unsigned aggregation = (control >> 2) & 3, polarity = (control >> 4) & 3;
    const bool mostSignificant = (control & 0x40) != 0, explicitLength = (control & 0x100) != 0;
    const unsigned count = words ? 8 : 16;
    auto element = [&](const std::uint8_t* vector, unsigned index) -> std::int64_t {
        if (words) {
            std::uint16_t value = 0;
            std::memcpy(&value, vector + index * 2, 2);
            return isSigned ? static_cast<std::int16_t>(value) : value;
        }
        return isSigned ? static_cast<std::int8_t>(vector[index]) : vector[index];
    };
    auto length = [&](const std::uint8_t* vector, std::int64_t given) -> unsigned {
        if (explicitLength) {
            const auto magnitude = given < 0 ? (given == INT64_MIN ? INT64_MAX : -given) : given;
            return magnitude > static_cast<std::int64_t>(count) ? count : static_cast<unsigned>(magnitude);
        }
        for (unsigned i = 0; i < count; ++i) {
            if (element(vector, i) == 0) return i;
        }
        return count;
    };
    const unsigned la = length(a, explicitA), lb = length(b, explicitB);
    auto boolean = [&](unsigned i, unsigned j) -> bool {
        const bool validA = i < la, validB = j < lb;
        switch (aggregation) {
        case 0: return validA && validB && element(a, i) == element(b, j);
        case 1:
            if (!validA || !validB) return false;
            return (i & 1) == 0 ? element(b, j) >= element(a, i) : element(b, j) <= element(a, i);
        case 2:
            if (!validA && !validB) return true;
            return validA && validB && element(a, i) == element(b, j);
        default:
            if (!validA) return true;
            return validB && element(a, i) == element(b, j);
        }
    };
    std::uint32_t first = 0;
    for (unsigned j = 0; j < count; ++j) {
        bool bit = false;
        switch (aggregation) {
        case 0:
            for (unsigned i = 0; i < count && !bit; ++i) bit = boolean(i, j);
            break;
        case 1:
            for (unsigned i = 0; i + 1 < count && !bit; i += 2) bit = boolean(i, j) && boolean(i + 1, j);
            break;
        case 2:
            bit = boolean(j, j);
            break;
        default:
            bit = true;
            for (unsigned i = 0; i < count - j && bit; ++i) bit = boolean(i, j + i);
            break;
        }
        if (bit) first |= 1u << j;
    }
    std::uint32_t second = first;
    if (polarity == 1) second = ~first & ((1u << count) - 1);
    if (polarity == 3) second = first ^ ((1u << lb) - 1);
    std::uint32_t index = count;
    if (second != 0) index = mostSignificant ? 31 - static_cast<std::uint32_t>(__builtin_clz(second)) : static_cast<std::uint32_t>(__builtin_ctz(second));
    std::memset(mask, 0, 16);
    if ((control & 0x40) == 0) {
        std::memcpy(mask, &second, 2);
    } else {
        for (unsigned j = 0; j < count; ++j) {
            if ((second >> j) & 1) std::memset(mask + j * (words ? 2 : 1), 0xFF, words ? 2 : 1);
        }
    }
    std::uint32_t result = index;
    if (second != 0) result |= 1u << 8;
    if (lb < count) result |= 1u << 9;
    if (la < count) result |= 1u << 10;
    if (second & 1) result |= 1u << 11;
    return result;
}

[[noreturn]] void aps5_trap(GuestState* state, std::uint64_t address) {
    static_cast<void>(state);
    Fail("guest trap (ud2/int3) at", address);
}

[[noreturn]] void aps5_unsupported(GuestState* state, std::uint64_t address) {
    static_cast<void>(state);
    Fail("untranslated instruction at", address);
}

}

void RemapZeroTail() {
    if (&aps5_guest_zero_tail == nullptr || std::getenv("APS5_TRANSLATOR_KEEP_IMAGE_TAIL") != nullptr) return;
    const auto page = static_cast<std::uint64_t>(getpagesize());
    const auto base = ImageBase();
    const auto begin = (base + aps5_guest_zero_tail + page - 1) / page * page;
    const auto end = (base + aps5_guest_image_size) / page * page;
    if (end <= begin) return;
    if (mmap(reinterpret_cast<void*>(begin), end - begin, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED) Fail("cannot remap the guest image's zero tail at", begin);
    if (&aps5_guest_writable_start == nullptr) return;
    const auto copyBegin = (base + aps5_guest_writable_start + page - 1) / page * page;
    if (copyBegin >= begin) return;
    const auto bytes = begin - copyBegin;
    void* saved = std::malloc(bytes);
    if (saved == nullptr) Fail("cannot save the guest image's writable data at", copyBegin);
    std::memcpy(saved, reinterpret_cast<void*>(copyBegin), bytes);
    if (mmap(reinterpret_cast<void*>(copyBegin), bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED) Fail("cannot remap the guest image's writable data at", copyBegin);
    std::memcpy(reinterpret_cast<void*>(copyBegin), saved, bytes);
    std::free(saved);
}

void ApplyFixups(std::uint8_t* image, const GuestFixup* fixups, std::uint64_t count) {
    for (std::uint64_t i = 0; i < count; ++i) std::memcpy(image + fixups[i].offset, &fixups[i].value, sizeof(fixups[i].value));
}

void ApplyAllFixups() {
    ApplyFixups(aps5_guest_image, aps5_guest_fixups, aps5_guest_fixup_count);
    for (std::uint64_t i = 0; i < ModuleCount(); ++i) ApplyFixups(aps5_guest_modules[i]->image, aps5_guest_modules[i]->fixups, aps5_guest_modules[i]->fixupCount);
}

enum class ModuleStart { Waiting, Running, Done, Failed };

struct ModuleStarts {
    std::mutex lock;
    std::condition_variable changed;
    std::vector<ModuleStart> state = std::vector<ModuleStart>(ModuleCount(), ModuleStart::Waiting);
    std::vector<std::thread::id> owner = std::vector<std::thread::id>(ModuleCount());
};

ModuleStarts& Starts() {
    static auto* starts = new ModuleStarts;
    return *starts;
}

int FindModule(const char* fileName) {
    for (std::uint64_t i = 0; i < ModuleCount(); ++i) {
        const char* name = aps5_guest_module_dependencies[i]->fileName;
        if (*name != '\0' && strcasecmp(name, fileName) == 0) return static_cast<int>(i);
    }
    return -1;
}

int StartModule(int index, std::size_t bytes, const void* argument);

void StartNeeded(const GuestDependencies& dependencies) {
    for (std::uint64_t i = 0; i < dependencies.neededCount; ++i) {
        if (const int needed = FindModule(dependencies.needed[i]); needed >= 0) StartModule(needed, 0, nullptr);
    }
}

void FinishStart(int index, ModuleStart state) {
    auto& starts = Starts();
    {
        const std::lock_guard lock(starts.lock);
        starts.state[index] = state;
        starts.owner[index] = {};
    }
    starts.changed.notify_all();
}

int StartModule(int index, std::size_t bytes, const void* argument) {
    using Entry = int (*)(std::size_t, const void*, void*);
    auto& starts = Starts();
    {
        std::unique_lock lock(starts.lock);
        while (starts.state[index] == ModuleStart::Running) {
            if (starts.owner[index] == std::this_thread::get_id()) return 0;
            starts.changed.wait(lock);
        }
        if (starts.state[index] == ModuleStart::Done) return 0;
        if (starts.state[index] == ModuleStart::Failed) Fail("an earlier start failed for the guest module at", reinterpret_cast<std::uint64_t>(aps5_guest_modules[index]->image));
        starts.state[index] = ModuleStart::Running;
        starts.owner[index] = std::this_thread::get_id();
    }
    const auto* module = aps5_guest_modules[index];
    const auto& dependencies = *aps5_guest_module_dependencies[index];
    int result = 0;
    try {
        StartNeeded(dependencies);
        for (std::uint64_t k = 0; k < module->initializerCount; ++k) {
            const auto entry = reinterpret_cast<Entry>(module->image + module->initializers[k]);
            if (k == 0 && dependencies.hasEntry != 0) result = entry(bytes, argument, nullptr);
            else entry(0, nullptr, nullptr);
        }
    } catch (...) {
        FinishStart(index, ModuleStart::Failed);
        throw;
    }
    FinishStart(index, ModuleStart::Done);
    return result;
}

void InitializeModules() {
    using Register = void (*)(void*);
    for (std::uint64_t i = 0; i < ModuleCount(); ++i) {
        const auto* module = aps5_guest_modules[i];
        if (module->tls != nullptr) {
            auto* registerTls = reinterpret_cast<Register>(dlsym(RTLD_DEFAULT, "Aps5GuestTlsRegister_nid_no_patch"));
            if (registerTls == nullptr) Fail("no Aps5GuestTlsRegister for the guest module at", reinterpret_cast<std::uint64_t>(module->image));
            registerTls(module->tls);
        }
    }
    if (aps5_guest_program_dependencies != nullptr) StartNeeded(*aps5_guest_program_dependencies);
}

extern "C" {

int aps5_guest_module_find(const char* fileName) {
    return FindModule(fileName);
}

bool aps5_guest_module_started(int index) {
    auto& starts = Starts();
    const std::lock_guard lock(starts.lock);
    return starts.state[index] == ModuleStart::Running || starts.state[index] == ModuleStart::Done;
}

int aps5_guest_module_start(int index, std::size_t bytes, const void* argument) {
    return StartModule(index, bytes, argument);
}

}

int main(int argc, char** argv, char** envp) {
    RemapZeroTail();
    ApplyAllFixups();
    InstallRedirect();
    InitializeModules();
    // The FreeBSD start block the guest entry receives: argc, argv[], NULL, envp[], NULL.
    int envc = 0;
    while (envp != nullptr && envp[envc] != nullptr) ++envc;
    auto* block = static_cast<std::uint64_t*>(std::calloc(static_cast<std::size_t>(argc + envc) + 3, sizeof(std::uint64_t)));
    block[0] = static_cast<std::uint64_t>(argc);
    for (int i = 0; i < argc; ++i) block[1 + i] = reinterpret_cast<std::uint64_t>(argv[i]);
    for (int i = 0; i < envc; ++i) block[2 + argc + i] = reinterpret_cast<std::uint64_t>(envp[i]);
    const auto entryAddress = ImageBase() + aps5_guest_entry;
    if (Find(entryAddress) == nullptr) Fail("no translated guest entry at", entryAddress);
    auto* entry = reinterpret_cast<int (*)(void*, void*)>(entryAddress);
    // With libkernel, the guest runs on its own thread while the main thread serves AppKit.
    using StartGuest = void (*)(void (*)(void*, void*), void*);
    if (auto* start = reinterpret_cast<StartGuest>(dlsym(RTLD_DEFAULT, "Aps5StartGuest_nid_no_patch"))) {
        start(reinterpret_cast<void (*)(void*, void*)>(entryAddress), block);
    }
    return entry(block, nullptr);
}
