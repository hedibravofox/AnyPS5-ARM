#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_FRAGMENTBARYCENTRIC_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_FRAGMENTBARYCENTRIC_HPP

#include "prx/libSceAgcDriver/Execution/include/MetalDriver.hpp"
#include <vulkan/vulkan.h>

namespace AgcDriver {

inline bool FragmentShaderBarycentricUsable(VkDriverId driver, bool reported) {
    return reported && !MetalBackedDriver(driver);
}

inline bool HostInterpolationPreferred(VkDriverId driver) {
    return driver == VK_DRIVER_ID_MESA_RADV;
}

}

#endif
