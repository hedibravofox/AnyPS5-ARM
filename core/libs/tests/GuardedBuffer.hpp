#ifndef CORE_LIBS_TESTS_GUARDEDBUFFER_HPP
#define CORE_LIBS_TESTS_GUARDEDBUFFER_HPP

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <sys/mman.h>
#include <unistd.h>

class GuardedBuffer {
    unsigned char* allocation;
    std::size_t page;

    static void Require(bool condition) {
        if (!condition) {
            std::fputs("GuardedBuffer check failed\n", stderr);
            std::abort();
        }
    }

public:
    GuardedBuffer() {
        const long size = sysconf(_SC_PAGESIZE);
        Require(size > 0);
        page = static_cast<std::size_t>(size);
        allocation = static_cast<unsigned char*>(mmap(nullptr, page * 3, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
        Require(allocation != MAP_FAILED);
        Require(mprotect(allocation + page, page, PROT_READ | PROT_WRITE) == 0);
        std::memset(allocation + page, 0xa5, page);
    }
    ~GuardedBuffer() {
        Require(munmap(allocation, page * 3) == 0);
    }
    GuardedBuffer(const GuardedBuffer&) = delete;
    GuardedBuffer& operator=(const GuardedBuffer&) = delete;
    template<class T = unsigned char>
    T* At(std::size_t count) {
        Require(count <= (page - 32) / sizeof(T));
        return reinterpret_cast<T*>(allocation + page * 2 - (std::max)(count, std::size_t{1}) * sizeof(T));
    }
};

#endif
