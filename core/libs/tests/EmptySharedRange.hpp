#ifndef CORE_LIBS_TESTS_EMPTYSHAREDRANGE_HPP
#define CORE_LIBS_TESTS_EMPTYSHAREDRANGE_HPP

#ifdef __APPLE__

#include "prx/libc/include/HostRegion.hpp"

#include <cstddef>
#include <cstdint>

inline std::uintptr_t FindEmptySharedRange(std::size_t bytes) {
    constexpr std::uintptr_t begin = 0x100000000ull;
    constexpr std::uintptr_t end = 0x1000000000ull;
    HostRegion::Region region;
    for (std::uintptr_t cursor = begin; cursor < end && HostRegion::Query(cursor, region) == KERN_SUCCESS; cursor = region.end) {
        const auto aligned = (region.begin + bytes - 1) & ~(bytes - 1);
        if (aligned + bytes <= region.end && HostRegion::EmptySharedRange(aligned, bytes)) return aligned;
    }
    return 0;
}

#endif

#endif
