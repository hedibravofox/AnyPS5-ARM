#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_TESTS_EXECUTION_FIXTUREVULKANLOADER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_TESTS_EXECUTION_FIXTUREVULKANLOADER_HPP

#include <SDL_loadso.h>
#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"

inline PFN_vkGetInstanceProcAddr LoadFixtureVulkan(void*& library) {
    library = nullptr;
    return AgcDriver::Metal::VulkanOnMetalInstanceProcAddr();
}

#endif
