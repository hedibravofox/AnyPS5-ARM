#include "prx/libc/include/General.hpp"
#include "prx/libc/include/HostRegion.hpp"
#include "tests/EmptySharedRange.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static void Check(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "HostRegionQueries check failed at line %d\n", line);
        std::abort();
    }
}
#define Require(value) Check((value), __LINE__)

constexpr std::size_t Bytes = 65536;
int main() {
    const auto empty = FindEmptySharedRange(Bytes);
    if (empty == 0) {
        std::puts("skipped: this host keeps no empty range in its shared region");
        return 77;
    }
    auto* const pointer = reinterpret_cast<void*>(empty);
    std::uint64_t word = 0x1122334455667788ull;
    Require(!GuestReadable_nid_no_patch(pointer, sizeof(word)));
    Require(!GuestWritable_nid_no_patch(pointer, sizeof(word)));
    Require(!GuestExecutableAddress_nid_no_patch(empty));
    Require(!GuestCopyOut_nid_no_patch(pointer, &word, sizeof(word)));

    Require(HostRegion::MapUnused(empty, Bytes, PROT_READ | PROT_WRITE) == pointer);
    Require(GuestReadable_nid_no_patch(pointer, Bytes) && GuestWritable_nid_no_patch(pointer, Bytes));
    Require(GuestCopyOut_nid_no_patch(pointer, &word, sizeof(word)));
    std::uint64_t read = 0;
    std::memcpy(&read, pointer, sizeof(read));
    Require(read == word);
    errno = 0;
    Require(HostRegion::MapUnused(empty, Bytes, PROT_READ | PROT_WRITE) == MAP_FAILED && errno == EEXIST);
    std::memcpy(&read, pointer, sizeof(read));
    Require(read == word);
    Require(munmap(pointer, Bytes) == 0);
    Require(!GuestReadable_nid_no_patch(pointer, sizeof(word)));

    const auto library = reinterpret_cast<std::uintptr_t>(&std::strlen) & ~(Bytes - 1);
    Require(GuestReadable_nid_no_patch(reinterpret_cast<const void*>(library), sizeof(word)));
    Require(HostRegion::MapUnused(library, Bytes, PROT_READ) == MAP_FAILED);
    std::puts("host region queries passed");
    return 0;
}
