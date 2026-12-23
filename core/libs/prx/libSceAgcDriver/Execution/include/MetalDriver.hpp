#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALDRIVER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALDRIVER_HPP

#include <vulkan/vulkan.h>

namespace AgcDriver {

inline constexpr auto MetalDriverId = static_cast<VkDriverId>(0x41505335);

inline constexpr bool MetalBackedDriver(VkDriverId driver) {
    return driver == MetalDriverId || driver == VK_DRIVER_ID_MOLTENVK;
}

}

#endif
