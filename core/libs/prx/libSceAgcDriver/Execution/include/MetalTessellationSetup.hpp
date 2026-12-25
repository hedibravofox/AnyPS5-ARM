#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALTESSELLATIONSETUP_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALTESSELLATIONSETUP_HPP

#include <cstdint>

namespace AgcDriver::Metal {

struct DirectTessellationSizes {
    std::uint64_t instancePatches;
    std::uint64_t patches;
    std::uint64_t points;
    std::uint64_t controlThreads;
};

constexpr DirectTessellationSizes DirectTessellation(std::uint32_t count, std::uint32_t instances, std::uint32_t inputPoints, std::uint32_t outputPoints) {
    const std::uint64_t instancePatches = std::uint64_t{count} / inputPoints;
    return {instancePatches, instancePatches * instances, std::uint64_t{count} * instances, instancePatches * outputPoints};
}

}

#endif
