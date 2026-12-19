#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALVULKAN_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALVULKAN_HPP

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <cstdint>
#include <string>
#include <vector>

namespace AgcDriver::Metal {

bool VulkanOnMetalSelected();
PFN_vkGetInstanceProcAddr VulkanOnMetalInstanceProcAddr();
std::vector<std::string> VulkanOnMetalImplementedEntryPoints();
VkSurfaceKHR VulkanOnMetalSurface(VkInstance instance, void* layer);

}

#endif
