#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_BDAATOMICS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_BDAATOMICS_HPP

#include "prx/libSceAgcDriver/Execution/include/MetalDriver.hpp"
#include <vulkan/vulkan.h>

namespace AgcDriver {

inline bool BdaAtomicsUsable(VkDriverId driver) {
    return !MetalBackedDriver(driver);
}

}

#endif
