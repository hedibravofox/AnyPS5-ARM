#include "prx/libkernel/include/Api.hpp"
#include "prx/libc/include/Api.hpp"
#include "SceTypes.hpp"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <sys/mman.h>
#else
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static constexpr int SCE_OK = 0;
static constexpr std::uintptr_t Page = 0x4000;
static constexpr std::size_t GuardBytes = 0x10000;
static constexpr std::size_t HostBytes = 0x40000;

#define Require(value) do { if (!(value)) { std::fprintf(stderr, "GuestKernelStackProtect failed at line %d\n", __LINE__); std::abort(); } } while (false)

struct PageState {
    bool mapped;
    bool writable;
    std::uint64_t raw;
};

static PageState QueryPage(std::uintptr_t address) {
#if defined(__APPLE__)
    mach_vm_address_t region = address;
    mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t info{};
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    if (mach_vm_region(mach_task_self(), &region, &size, VM_REGION_BASIC_INFO_64, reinterpret_cast<vm_region_info_t>(&info), &count, &object) != KERN_SUCCESS || region > address) return {false, false, 0};
    const bool readable = (info.protection & VM_PROT_READ) != 0;
    const bool writable = (info.protection & VM_PROT_WRITE) != 0;
    return {true, readable && writable, 1ull | (readable ? 2ull : 0) | (writable ? 4ull : 0) | ((info.protection & VM_PROT_EXECUTE) != 0 ? 8ull : 0)};
#else
    std::FILE* maps = std::fopen("/proc/self/maps", "r");
    Require(maps != nullptr);
    PageState state{false, false, 0};
    char line[512];
    while (std::fgets(line, sizeof(line), maps) != nullptr) {
        unsigned long long low = 0;
        unsigned long long high = 0;
        char permissions[5] = {};
        if (std::sscanf(line, "%llx-%llx %4s", &low, &high, permissions) != 3 || address < low || address >= high) continue;
        state = {true, permissions[0] == 'r' && permissions[1] == 'w', 1ull | (permissions[0] == 'r' ? 2ull : 0) | (permissions[1] == 'w' ? 4ull : 0) | (permissions[2] == 'x' ? 8ull : 0)};
        break;
    }
    std::fclose(maps);
    return state;
#endif
}

static void* MapHostPages() {
    void* mapped = mmap(nullptr, HostBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return mapped == MAP_FAILED ? nullptr : mapped;
}

static void UnmapHostPages(void* pages) {
    Require(munmap(pages, HostBytes) == 0);
}


static void* APS5_VABI Worker(void* arg) {
    auto& passed = *static_cast<std::atomic<bool>*>(arg);
    int local = 0;
    void* start = nullptr;
    void* end = nullptr;
    Require(sceKernelIsStack(&local, &start, &end) == SCE_OK);
    const auto low = (reinterpret_cast<std::uintptr_t>(start) + Page - 1) & ~(Page - 1);
    Require(low + GuardBytes + Page < reinterpret_cast<std::uintptr_t>(&local));
#ifdef __linux__
    std::uintptr_t hostGuard = 0;
    for (auto cursor = low; cursor >= Page && low - cursor <= 4 * 1024 * 1024; cursor -= Page) {
        const auto page = QueryPage(cursor);
        if (!page.mapped) break;
        if (!page.writable) { hostGuard = cursor; break; }
    }
    Require(hostGuard != 0);
    const auto hostGuardBefore = QueryPage(hostGuard).raw;
    Require(mprotect_nid_postfix(reinterpret_cast<void*>(hostGuard), Page, 3) == -1);
    Require(QueryPage(hostGuard).raw == hostGuardBefore);
#endif
    auto* guard = reinterpret_cast<volatile unsigned char*>(low);
    Require(mprotect_nid_postfix(const_cast<unsigned char*>(guard), GuardBytes, 0) == 0);
    Require(mprotect_nid_postfix(const_cast<unsigned char*>(guard), GuardBytes, 3) == 0);
    guard[0] = 1;
    guard[GuardBytes - 1] = 2;
    Require(guard[0] == 1 && guard[GuardBytes - 1] == 2);
    const auto below = reinterpret_cast<std::uintptr_t>(start) - 1;
    const auto belowBefore = QueryPage(below).raw;
    Require(mprotect_nid_postfix(start, GuardBytes, 0) == 0);
    Require(QueryPage(below).raw == belowBefore);
    Require(mprotect_nid_postfix(start, GuardBytes, 3) == 0);
    Require(QueryPage(below).raw == belowBefore);
    static_cast<volatile unsigned char*>(start)[0] = 3;
    const auto outside = reinterpret_cast<std::uintptr_t>(start) & ~(Page - 1);
    if (outside >= Page) {
        const int straddle = mprotect_nid_postfix(reinterpret_cast<void*>(outside - Page), 2 * Page, 3);
        Require(QueryPage(below).raw == belowBefore);
#ifndef __linux__
        Require(straddle == 0);
#else
        (void)straddle;
#endif
    }
    const auto stackBytes = reinterpret_cast<std::uintptr_t>(end) - reinterpret_cast<std::uintptr_t>(start);
    Require(mprotect_nid_postfix(start, stackBytes, 0xc2) == 0);
    Require(QueryPage(low).writable);
    static_cast<volatile unsigned char*>(start)[0] = 4;
    Require(mprotect_nid_postfix(start, stackBytes, 3) == 0);
    void* host = MapHostPages();
    Require(host != nullptr);
    Require(mprotect_nid_postfix(host, HostBytes, 1) == 0);
    Require(QueryPage(reinterpret_cast<std::uintptr_t>(host)).writable);
    static_cast<volatile unsigned char*>(host)[HostBytes - 1] = 5;
    UnmapHostPages(host);
    passed.store(true);
    return nullptr;
}

enum class GuardMode { Protect, Remap, Split };

struct GuardContext {
    GuardMode mode;
    PthreadKey key = -1;
    std::uintptr_t low = 0;
    std::atomic<unsigned> calls{0};
};

static void APS5_VABI CheckRestoredGuard(void* arg) {
    auto& context = *static_cast<GuardContext*>(arg);
    Require(context.low != 0);
    auto* const bytes = reinterpret_cast<volatile unsigned char*>(context.low);
    for (std::uintptr_t offset = 0; offset < GuardBytes; offset += Page) {
        Require(QueryPage(context.low + offset).writable);
        bytes[offset] = 4;
        bytes[offset + Page - 1] = 5;
        Require(bytes[offset] == 4 && bytes[offset + Page - 1] == 5);
    }
    context.calls.fetch_add(1);
}

static void* APS5_VABI LeaveGuard(void* arg) {
    auto& context = *static_cast<GuardContext*>(arg);
    int local = 0;
    void* start = nullptr;
    void* end = nullptr;
    Require(sceKernelIsStack(&local, &start, &end) == SCE_OK);
    const auto low = (reinterpret_cast<std::uintptr_t>(start) + Page - 1) & ~(Page - 1);
    Require(low + GuardBytes + Page < reinterpret_cast<std::uintptr_t>(&local));
    context.low = low;
    Require(scePthreadSetspecific(context.key, &context) == SCE_OK);
    const auto mode = context.mode;
    if (mode == GuardMode::Remap) {
        Require(mmap_nid_postfix(reinterpret_cast<void*>(low), Page, 0, 0x1012, -1, 0) == reinterpret_cast<void*>(low));
    } else {
        Require(mprotect_nid_postfix(reinterpret_cast<void*>(low), GuardBytes, 0) == 0);
        if (mode == GuardMode::Split) {
            const auto leftBefore = QueryPage(low).raw;
            const auto rightBefore = QueryPage(low + 2 * Page).raw;
            const auto rightEndBefore = QueryPage(low + 3 * Page).raw;
            auto* const middle = reinterpret_cast<void*>(low + Page);
            Require(mmap_nid_postfix(middle, Page, 3, 0x1012, -1, 0) == middle);
            Require(QueryPage(low + Page).writable);
            Require(QueryPage(low).raw == leftBefore);
            Require(QueryPage(low + 2 * Page).raw == rightBefore);
            Require(QueryPage(low + 3 * Page).raw == rightEndBefore);
        }
    }
    return nullptr;
}

static void CheckGuardCleanup(GuardMode mode) {
    GuardContext context{mode};
    Require(scePthreadKeyCreate(&context.key, reinterpret_cast<pthread_key_destructor_func_t>(CheckRestoredGuard)) == SCE_OK);
    Pthread thread = nullptr;
    Require(scePthreadCreate(&thread, nullptr, LeaveGuard, &context, nullptr) == SCE_OK);
    Require(scePthreadJoin(thread, nullptr) == SCE_OK);
    Require(context.calls.load() == 1);
    Require(scePthreadKeyDelete(context.key) == SCE_OK);
}


static void ProtectStack(std::uintptr_t skippedBytes) {
    int local = 0;
    void* start = nullptr;
    void* end = nullptr;
    Require(sceKernelIsStack(&local, &start, &end) == SCE_OK);
    const auto low = reinterpret_cast<std::uintptr_t>(start) + skippedBytes;
    const auto high = reinterpret_cast<std::uintptr_t>(end);
    Require(mprotect_nid_postfix(reinterpret_cast<void*>(low), high - low, 0xc2) == 0);
    Require(QueryPage(low).writable);
    reinterpret_cast<volatile unsigned char*>(low)[0] = 6;
}

#if defined(__linux__)
static int ProtectUnlimitedStack() {
    int local = 0;
    void* start = nullptr;
    void* end = nullptr;
    Require(sceKernelIsStack(&local, &start, &end) == SCE_OK);
    const auto low = (reinterpret_cast<std::uintptr_t>(start) + Page - 1) & ~(Page - 1);
    const auto high = reinterpret_cast<std::uintptr_t>(end);
    if (high - low < (std::uintptr_t{1} << 40)) {
        std::puts("skipped the unlimited main stack check, the reported stack is smaller than 1 TiB");
        return 0;
    }
    alarm(5);
    Require(mprotect_nid_postfix(reinterpret_cast<void*>(low), high - low, 3) == 0);
    reinterpret_cast<volatile unsigned char*>(low)[0] = 9;
    return 0;
}

static int ProtectMainStackBottom(std::initializer_list<int> protections, std::uint64_t raw) {
    int local = 0;
    void* start = nullptr;
    void* end = nullptr;
    Require(sceKernelIsStack(&local, &start, &end) == SCE_OK);
    const auto low = (reinterpret_cast<std::uintptr_t>(start) + Page - 1) & ~(Page - 1);
    if (QueryPage(low + GuardBytes + 0x100000).mapped) {
        std::puts("skipped the main stack bottom checks, the stack is mapped within 1 MiB of its bottom");
        return 0;
    }
    for (const int protection : protections) {
        Require(mprotect_nid_postfix(reinterpret_cast<void*>(low), GuardBytes, protection) == 0);
        void* startAfter = nullptr;
        void* endAfter = nullptr;
        Require(sceKernelIsStack(&local, &startAfter, &endAfter) == SCE_OK && startAfter == start && endAfter == end);
    }
    for (const auto offset : {GuardBytes, GuardBytes + 0x40000}) reinterpret_cast<volatile unsigned char*>(low + offset)[0] = 8;
    Require(QueryPage(low).raw == raw);
    return 0;
}

static bool OvercommitStrict() {
    std::FILE* setting = std::fopen("/proc/sys/vm/overcommit_memory", "r");
    if (setting == nullptr) return false;
    const bool strict = std::fgetc(setting) == '2';
    std::fclose(setting);
    return strict;
}

static bool ChildPasses(const char* mode, bool unlimitedStack) {
    const pid_t child = fork();
    Require(child >= 0);
    if (child == 0) {
        rlimit limit{};
        if (unlimitedStack && getrlimit(RLIMIT_STACK, &limit) == 0) limit.rlim_cur = RLIM_INFINITY;
        if (!unlimitedStack || setrlimit(RLIMIT_STACK, &limit) == 0) execl("/proc/self/exe", "/proc/self/exe", mode, static_cast<char*>(nullptr));
        std::_Exit(127);
    }
    int status = 0;
    Require(waitpid(child, &status, 0) == child);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static void ProtectMainStacks() {
    for (const char* mode : {"--read-only-bottom", "--reprotect-bottom"}) Require(ChildPasses(mode, false));
    rlimit limit{};
    Require(getrlimit(RLIMIT_STACK, &limit) == 0);
    if (limit.rlim_max != RLIM_INFINITY || OvercommitStrict()) {
        std::puts("skipped the unlimited main stack check, the stack limit cannot be raised or overcommit is strict");
        return;
    }
    Require(ChildPasses("--unlimited-stack", true));
}
#endif

int main(int argc, char** argv) {
#if defined(__linux__)
    if (argc > 1 && std::strcmp(argv[1], "--unlimited-stack") == 0) return ProtectUnlimitedStack();
    if (argc > 1 && std::strcmp(argv[1], "--read-only-bottom") == 0) return ProtectMainStackBottom({1}, 3);
    if (argc > 1 && std::strcmp(argv[1], "--reprotect-bottom") == 0) return ProtectMainStackBottom({0, 3}, 7);
    ProtectMainStacks();
    ProtectStack(0);
#else
    (void)argc;
    (void)argv;
    ProtectStack(0);
#endif
    std::atomic<bool> passed{false};
    Pthread thread = nullptr;
    Require(scePthreadCreate(&thread, nullptr, Worker, &passed, nullptr) == SCE_OK);
    Require(scePthreadJoin(thread, nullptr) == SCE_OK);
    Require(passed.load());
    CheckGuardCleanup(GuardMode::Protect);
}
