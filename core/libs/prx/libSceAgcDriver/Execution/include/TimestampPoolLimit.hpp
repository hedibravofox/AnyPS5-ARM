#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_TIMESTAMPPOOLLIMIT_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_TIMESTAMPPOOLLIMIT_HPP

#include "prx/libSceAgcDriver/Execution/include/MetalDriver.hpp"
#include <cstdint>
#include <vulkan/vulkan.h>

namespace AgcDriver {

inline std::uint32_t TimestampPoolLimit(VkDriverId driver) {
    return MetalBackedDriver(driver) ? 32u : 0u;
}

}

#endif
