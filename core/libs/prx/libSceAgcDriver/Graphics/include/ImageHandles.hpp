#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_IMAGEHANDLES_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_IMAGEHANDLES_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include "prx/libSceAgcDriver/Graphics/include/DeferredDestruction.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalImages.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalTestHooks.hpp"

namespace AgcDriver::Graphics {

inline VkImage MakeImage(const Context& context, const VkImageCreateInfo& info, const char* operation) {
    VkImage image = VK_NULL_HANDLE;
    Check(Metal::MakeImage(context.device, info, image), operation);
    return image;
}

inline VkMemoryRequirements ImageRequirements(const Context& context, VkImage image) {
    return Metal::ImageRequirements(context.device, image);
}

inline void BindImage(const Context& context, VkImage image, VkDeviceMemory memory, VkDeviceSize offset, const char* operation) {
    Check(Metal::BindImage(context.device, image, memory, offset), operation);
}

inline VkImageView MakeImageView(const Context& context, const VkImageViewCreateInfo& info, const char* operation) {
    VkImageView view = VK_NULL_HANDLE;
    Check(Metal::MakeImageView(context.device, info, view), operation);
    return view;
}

inline VkSampler MakeSampler(const Context& context, const VkSamplerCreateInfo& info, const char* operation) {
    VkSampler sampler = VK_NULL_HANDLE;
    Check(Metal::MakeSampler(context.device, info, sampler), operation);
    return sampler;
}

inline void DestroyImage(VkDevice device, VkImage image) {
    if (image == VK_NULL_HANDLE || Metal::Hooked<&Metal::TestHooks::destroyImage>(device, image)) return;
    if (!DeferImageDestruction(device, image)) Metal::DestroyImage(device, image);
}

inline void DestroyImage(const Context& context, VkImage image) {
    DestroyImage(context.device, image);
}

inline void DestroyImageView(VkDevice device, VkImageView view) {
    if (view == VK_NULL_HANDLE || Metal::Hooked<&Metal::TestHooks::destroyImageView>(device, view)) return;
    if (!DeferImageViewDestruction(device, view)) Metal::DestroyImageView(device, view);
}

inline void DestroyImageView(const Context& context, VkImageView view) {
    DestroyImageView(context.device, view);
}

inline void DestroySampler(VkDevice device, VkSampler sampler) {
    if (sampler == VK_NULL_HANDLE || Metal::Hooked<&Metal::TestHooks::destroySampler>(device, sampler)) return;
    if (!DeferSamplerDestruction(device, sampler)) Metal::DestroySampler(device, sampler);
}

inline void DestroySampler(const Context& context, VkSampler sampler) {
    DestroySampler(context.device, sampler);
}

}

#endif
