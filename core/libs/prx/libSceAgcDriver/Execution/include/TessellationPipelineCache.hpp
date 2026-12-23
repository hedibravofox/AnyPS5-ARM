#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_TESSELLATIONPIPELINECACHE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_TESSELLATIONPIPELINECACHE_HPP

#include "prx/libSceAgcDriver/Execution/include/MetalDriver.hpp"
#include <vulkan/vulkan.h>

namespace AgcDriver {

inline bool TessellationPipelineCacheUsable(VkDriverId driver) {
    return !MetalBackedDriver(driver);
}

}

#endif
