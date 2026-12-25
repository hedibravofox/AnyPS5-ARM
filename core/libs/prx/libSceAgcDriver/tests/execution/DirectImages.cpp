#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Graphics/include/ImageHandles.hpp"
#include "prx/libSceAgcDriver/Graphics/include/ImageMemory.hpp"
#include "VulkanTestDevice.hpp"
#include <chrono>
#include <functional>
#include <iostream>
#include <mutex>
#include <string>

namespace AgcDriver {

struct VulkanDeviceTestAccess {
    static Graphics::Context ContextOf(const VulkanDevice& device) { return device.graphicsContext(); }
};

}

namespace {

using namespace AgcDriver::Graphics;

constexpr VkImageUsageFlags SampledCopy = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

VkImageCreateInfo ImageInfo(VkFormat format, VkImageUsageFlags usage) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {16, 16, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    return info;
}

VkImageViewCreateInfo ViewInfo(VkImage image, VkFormat format) {
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = image;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = format;
    info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return info;
}

VkSamplerCreateInfo SamplerInfo() {
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.maxLod = 1.0f;
    return info;
}

void Refuses(const std::string& reason, const std::function<void()>& call) {
    std::string message;
    try {
        call();
    } catch (const std::exception& error) {
        message = error.what();
    }
    Require(message.find(reason) != std::string::npos, "direct images: expected a refusal with \"" + reason + "\", got \"" + message + "\"");
}

void RefusedImages(const Context& context) {
    const auto refuses = [&](const std::string& reason, const VkImageCreateInfo& info) {
        Refuses(reason, [&] { DestroyImage(context, MakeImage(context, info, "refused image")); });
    };
    refuses("no Metal texture format for VkFormat 106", ImageInfo(VK_FORMAT_R32G32B32_SFLOAT, SampledCopy));
    refuses("VkFormat 43 has no storage usage", ImageInfo(VK_FORMAT_R8G8B8A8_SRGB, SampledCopy | VK_IMAGE_USAGE_STORAGE_BIT));
    refuses("VkFormat 126 has no color attachment usage", ImageInfo(VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT));
    refuses("VkFormat 37 has no depth stencil attachment usage", ImageInfo(VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT));
    refuses("usage bits 128 are not implemented", ImageInfo(VK_FORMAT_R8G8B8A8_UNORM, SampledCopy | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT));
    auto info = ImageInfo(VK_FORMAT_R8G8B8A8_UNORM, SampledCopy);
    info.tiling = VK_IMAGE_TILING_LINEAR;
    refuses("linear or modifier tiling", info);
    info = ImageInfo(VK_FORMAT_R8G8B8A8_UNORM, SampledCopy);
    info.flags = VK_IMAGE_CREATE_SPARSE_BINDING_BIT;
    refuses("create flags 1 are not implemented", info);
    info = ImageInfo(VK_FORMAT_D32_SFLOAT, SampledCopy);
    info.imageType = VK_IMAGE_TYPE_3D;
    refuses("no 3D texture", info);
    info = ImageInfo(VK_FORMAT_R8G8B8A8_UNORM, SampledCopy);
    info.samples = VK_SAMPLE_COUNT_64_BIT;
    refuses("64 samples are not supported", info);
    if ((context.limits.framebufferColorSampleCounts & VK_SAMPLE_COUNT_4_BIT) != 0) {
        info.samples = VK_SAMPLE_COUNT_4_BIT;
        info.mipLevels = 2;
        refuses("several samples need a 2D image with one level", info);
    }
}

void RefusedViews(const Context& context, VkImage image) {
    const auto refuses = [&](const std::string& reason, const VkImageViewCreateInfo& info) {
        Refuses(reason, [&] { DestroyImageView(context, MakeImageView(context, info, "refused view")); });
    };
    refuses("no Metal texture format for VkFormat 106", ViewInfo(image, VK_FORMAT_R32G32B32_SFLOAT));
    VkImageViewUsageCreateInfo usage{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO};
    usage.usage = VK_IMAGE_USAGE_STORAGE_BIT;
    auto info = ViewInfo(image, VK_FORMAT_R8G8B8A8_SRGB);
    info.pNext = &usage;
    refuses("VkFormat 43 has no storage usage", info);
    VkImageViewMinLodCreateInfoEXT clamp{VK_STRUCTURE_TYPE_IMAGE_VIEW_MIN_LOD_CREATE_INFO_EXT};
    clamp.minLod = 0.5f;
    info = ViewInfo(image, VK_FORMAT_R8G8B8A8_UNORM);
    info.pNext = &clamp;
    refuses("minimum LOD", info);
}

void RefusedSamplers(const Context& context) {
    const auto refuses = [&](const std::string& reason, const VkSamplerCreateInfo& info) {
        Refuses(reason, [&] { DestroySampler(context, MakeSampler(context, info, "refused sampler")); });
    };
    auto info = SamplerInfo();
    info.flags = VK_SAMPLER_CREATE_NON_SEAMLESS_CUBE_MAP_BIT_EXT;
    refuses("create flags 4 are not implemented", info);
    info = SamplerInfo();
    info.magFilter = VK_FILTER_CUBIC_EXT;
    refuses("VkFilter 1000015000 is not implemented", info);
}

void DrainDeferred(const Context& context) {
    DestroyDeferredAtIdle(context, std::chrono::steady_clock::now() + std::chrono::seconds(2));
}

void MadeAndFreed(const Context& context) {
    auto info = ImageInfo(VK_FORMAT_R8G8B8A8_UNORM, SampledCopy);
    info.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    const auto image = MakeImage(context, info, "direct image");
    const auto requirements = ImageRequirements(context, image);
    Require(requirements.size >= 16u * 16u * 4u && requirements.alignment != 0 && requirements.memoryTypeBits != 0, "direct images: the memory requirements are empty");
    auto allocation = AllocateImageMemory(context, image, info, "direct image memory");
    BindImage(context, image, allocation.Memory(), allocation.Offset(), "direct image binding");
    RefusedViews(context, image);
    const auto view = MakeImageView(context, ViewInfo(image, VK_FORMAT_R8G8B8A8_SRGB), "direct image view");
    const auto sampler = MakeSampler(context, SamplerInfo(), "direct sampler");
    Require(view != VK_NULL_HANDLE && sampler != VK_NULL_HANDLE, "direct images: a view or sampler is empty");
    DrainDeferred(context);
    Require(DeferredObjects(context.device) == 0, "direct images: objects were waiting before the first one was freed");
    DestroyImageView(context, view);
    DestroySampler(context, sampler);
    DestroyImage(context, image);
    DestroyImage(context, VK_NULL_HANDLE);
    const bool deferring = std::getenv("APS5_NO_DEFERRED_DESTRUCTION") == nullptr;
    Require(DeferredObjects(context.device) == (deferring ? 3u : 0u), "direct images: a freed view, sampler or image did not wait for the queue");
    DrainDeferred(context);
    Require(DeferredObjects(context.device) == 0, "direct images: freed objects stayed after the queue was idle");
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        const auto context = AgcDriver::VulkanDeviceTestAccess::ContextOf(*device);
        device->WaitIdle();
        {
            std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
            RefusedImages(context);
            RefusedSamplers(context);
            MadeAndFreed(context);
        }
        std::puts("direct image tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
