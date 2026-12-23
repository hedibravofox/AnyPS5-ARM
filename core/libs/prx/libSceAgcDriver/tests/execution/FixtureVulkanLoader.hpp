#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_TESTS_EXECUTION_FIXTUREVULKANLOADER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_TESTS_EXECUTION_FIXTUREVULKANLOADER_HPP

#include <SDL_loadso.h>
#ifdef __APPLE__
#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"
#else
#include <vulkan/vulkan.h>
#endif

inline PFN_vkGetInstanceProcAddr LoadFixtureVulkan(void*& library) {
#ifdef __APPLE__
    library = nullptr;
    return AgcDriver::Metal::VulkanOnMetalInstanceProcAddr();
#else
    library = SDL_LoadObject("libvulkan.so.1");
    return library != nullptr ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_LoadFunction(library, "vkGetInstanceProcAddr")) : nullptr;
#endif
}

#endif
