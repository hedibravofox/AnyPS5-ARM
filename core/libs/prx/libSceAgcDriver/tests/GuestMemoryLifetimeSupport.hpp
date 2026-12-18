#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_TESTS_GUESTMEMORYLIFETIMESUPPORT_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_TESTS_GUESTMEMORYLIFETIMESUPPORT_HPP

#include <vulkan/vulkan.h>
#include <cstdio>
#include <cstdlib>

static inline bool GuestMemoryLifetimeHasHostImports(PFN_vkGetDeviceProcAddr deviceProc, VkDevice device) {
    if (std::getenv("APS5_NO_HOST_IMPORT") != nullptr) {
        std::puts("skipped, host imports are disabled by APS5_NO_HOST_IMPORT");
        return false;
    }
    if (deviceProc(device, "vkGetMemoryHostPointerPropertiesEXT") == nullptr) {
        std::puts("skipped, the device has no VK_EXT_external_memory_host");
        return false;
    }
    return true;
}

#endif
