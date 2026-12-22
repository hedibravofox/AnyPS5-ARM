#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALVULKAN_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALVULKAN_HPP

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <cstdint>
#include <string>
#include <vector>

namespace AgcDriver::Metal {

PFN_vkGetInstanceProcAddr VulkanOnMetalInstanceProcAddr();
std::vector<std::string> VulkanOnMetalImplementedEntryPoints();
VkSurfaceKHR VulkanOnMetalSurface(VkInstance instance, void* layer);

struct PresentedFrames {
    std::uint64_t count = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

PresentedFrames VulkanOnMetalPresentedFrames();

struct FanDraws {
    std::uint64_t byCount = 0;
    std::uint64_t indexed = 0;
    std::uint64_t indirect = 0;
};

FanDraws VulkanOnMetalFanDraws();

struct ImageShape {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageType type = VK_IMAGE_TYPE_2D;
    VkExtent3D extent{};
    std::uint32_t levels = 1;
    std::uint32_t layers = 1;
    std::uint32_t texelBytes = 0;
};

bool VulkanOnMetalImageShape(VkImage image, ImageShape& shape);

struct ViewImage {
    VkImage image = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageSubresourceRange range{};
    VkExtent3D extent{};
    std::uint32_t samples = 1;
};

bool VulkanOnMetalViewImage(VkImageView view, ViewImage& found);

}

#endif
