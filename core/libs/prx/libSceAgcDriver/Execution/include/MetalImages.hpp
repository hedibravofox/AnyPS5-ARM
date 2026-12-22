#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALIMAGES_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALIMAGES_HPP

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <span>

namespace AgcDriver::Metal {

void CopyBufferToImage(VkCommandBuffer commands, VkBuffer source, VkImage destination, std::span<const VkBufferImageCopy> regions);
void CopyImageToBuffer(VkCommandBuffer commands, VkImage source, VkBuffer destination, std::span<const VkBufferImageCopy> regions);
void CopyImage(VkCommandBuffer commands, VkImage source, VkImage destination, std::span<const VkImageCopy> regions);
void BlitImage(VkCommandBuffer commands, VkImage source, VkImage destination, std::span<const VkImageBlit> regions, VkFilter filter);
void ResolveImage(VkCommandBuffer commands, VkImage source, VkImage destination, std::span<const VkImageResolve> regions);
void ClearColorImage(VkCommandBuffer commands, VkImage image, const VkClearColorValue& color, std::span<const VkImageSubresourceRange> ranges);
void ClearDepthStencilImage(VkCommandBuffer commands, VkImage image, const VkClearDepthStencilValue& value, std::span<const VkImageSubresourceRange> ranges);

}

#endif
