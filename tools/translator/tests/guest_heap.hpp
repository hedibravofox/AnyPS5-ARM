#ifndef TOOLS_TRANSLATOR_TESTS_GUEST_HEAP_HPP
#define TOOLS_TRANSLATOR_TESTS_GUEST_HEAP_HPP

#include <stdint.h>

struct HeapReplacement {
    uint64_t size, version;
    void (*functions[13])();
};

struct LibcParameters {
    uint64_t size, reserved[5];
    const HeapReplacement* replacement;
};

struct ProcessParameters {
    uint64_t size;
    uint32_t magic, version;
    uint64_t reserved[5];
    const LibcParameters* libc;
};

static_assert(sizeof(HeapReplacement) == 0x78 && sizeof(LibcParameters) == 0x38 && sizeof(ProcessParameters) == 0x40);

static HeapReplacement heapReplacement = {0x78, 2, {}};
static LibcParameters libcParameters = {0x38, {}, &heapReplacement};
[[gnu::used]] static ProcessParameters processParameters = {0x40, 0x4942524f, 0, {}, &libcParameters};

#endif
