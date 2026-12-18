#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <sys/mman.h>

static void Check(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "WTFGetBacktrace guest pointer check failed at line %d\n", line);
        std::abort();
    }
}
#define Require(value) Check((value), __LINE__)

template <typename TAction>
static bool Rejected(TAction action) {
    errno = 71;
    bool rejected = false;
    try {
        action();
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    return rejected && errno == 71;
}

static unsigned char* MapReadOnlyPage(int value) {
    void* mapped = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    Require(mapped != MAP_FAILED);
    auto* page = static_cast<unsigned char*>(mapped);
    std::memcpy(page, &value, sizeof(value));
    Require(mprotect(page, 4096, PROT_READ) == 0);
    return page;
}

static void UnmapPage(unsigned char* page) {
    Require(munmap(page, 4096) == 0);
}

int main() {
    void* stack[8] {};
    auto* unmappedSize = reinterpret_cast<int*>(std::uintptr_t{0x10});
    auto** unmappedStack = reinterpret_cast<void**>(std::uintptr_t{0x10});

    Require(Rejected([&] { WTFGetBacktrace(stack, unmappedSize); }));

    unsigned char* sizePage = MapReadOnlyPage(4);
    auto* readOnlySize = reinterpret_cast<int*>(sizePage);
    Require(Rejected([&] { WTFGetBacktrace(stack, readOnlySize); }));
    Require(*readOnlySize == 4);
    UnmapPage(sizePage);

    int size = 4;
    WTFGetBacktrace(unmappedStack, &size);
    Require(size == 0);

    size = 0;
    WTFGetBacktrace(unmappedStack, &size);
    Require(size == 0);
    size = -1;
    WTFGetBacktrace(unmappedStack, &size);
    Require(size == -1);
    WTFGetBacktrace(nullptr, &size);
    WTFGetBacktrace(stack, nullptr);

    std::puts("WTFGetBacktrace guest pointer tests passed");
}
