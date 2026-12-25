#include "prx/libSceAgcDriver/Execution/include/MetalDevice.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkanObjects.hpp"

#import <QuartzCore/CAMetalLayer.h>
#include <atomic>
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace AgcDriver::Metal {

namespace {

struct Surface {
    CAMetalLayer* layer = nil;
};

struct Swapchain {
    Surface* surface = nullptr;
    std::vector<std::unique_ptr<Image>> images;
    std::uint32_t next = 0;
    VkExtent2D extent{};
};

constexpr std::array<VkSurfaceFormatKHR, 4> SurfaceFormats{{
    {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
    {VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
    {VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
    {VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
}};

std::atomic<std::uint64_t> PresentedCount{0};
std::atomic<std::uint64_t> PresentedExtent{0};

constexpr std::array<VkPresentModeKHR, 2> PresentModes{VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR};

void VKAPI_CALL DestroySurface(VkInstance, VkSurfaceKHR surface, const VkAllocationCallbacks*) {
    delete As<Surface>(surface);
}

VkResult VKAPI_CALL GetSurfaceSupport(VkPhysicalDevice, std::uint32_t family, VkSurfaceKHR, VkBool32* supported) {
    *supported = family == QueueFamily ? VK_TRUE : VK_FALSE;
    return VK_SUCCESS;
}

VkResult VKAPI_CALL GetSurfaceCapabilities(VkPhysicalDevice, VkSurfaceKHR, VkSurfaceCapabilitiesKHR* capabilities) {
    *capabilities = {};
    capabilities->minImageCount = 2;
    capabilities->maxImageCount = 3;
    capabilities->currentExtent = {0xffffffffu, 0xffffffffu};
    capabilities->minImageExtent = {1, 1};
    capabilities->maxImageExtent = {16384, 16384};
    capabilities->maxImageArrayLayers = 1;
    capabilities->supportedTransforms = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    capabilities->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    capabilities->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    capabilities->supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
    return VK_SUCCESS;
}

template <typename Item, std::size_t Count>
VkResult List(const std::array<Item, Count>& available, std::uint32_t* count, Item* items) {
    if (items == nullptr) {
        *count = static_cast<std::uint32_t>(Count);
        return VK_SUCCESS;
    }
    const auto written = std::min<std::uint32_t>(*count, static_cast<std::uint32_t>(Count));
    std::copy_n(available.begin(), written, items);
    *count = written;
    return written < Count ? VK_INCOMPLETE : VK_SUCCESS;
}

VkResult VKAPI_CALL GetSurfaceFormats(VkPhysicalDevice, VkSurfaceKHR, std::uint32_t* count, VkSurfaceFormatKHR* formats) {
    return List(SurfaceFormats, count, formats);
}

VkResult VKAPI_CALL GetSurfacePresentModes(VkPhysicalDevice, VkSurfaceKHR, std::uint32_t* count, VkPresentModeKHR* modes) {
    return List(PresentModes, count, modes);
}

VkResult VKAPI_CALL CreateSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks*, VkSwapchainKHR* result) {
    auto& owner = *As<Device>(device);
    const auto pixel = PixelFormatOf(info->imageFormat);
    if (pixel == MTLPixelFormatInvalid) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    auto swapchain = std::make_unique<Swapchain>();
    swapchain->surface = As<Surface>(info->surface);
    swapchain->extent = info->imageExtent;
    if (CAMetalLayer* layer = swapchain->surface->layer) {
        layer.device = owner.metal;
        layer.pixelFormat = pixel;
        layer.framebufferOnly = NO;
        layer.drawableSize = CGSizeMake(info->imageExtent.width, info->imageExtent.height);
        layer.displaySyncEnabled = info->presentMode == VK_PRESENT_MODE_IMMEDIATE_KHR ? NO : YES;
        layer.maximumDrawableCount = 3;
    }
    const auto count = std::clamp<std::uint32_t>(info->minImageCount, 2u, 3u);
    for (std::uint32_t i = 0; i < count; ++i) {
        auto image = std::make_unique<Image>();
        MTLTextureDescriptor* descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pixel width:info->imageExtent.width height:info->imageExtent.height mipmapped:NO];
        descriptor.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | MTLTextureUsageRenderTarget | MTLTextureUsagePixelFormatView;
        descriptor.storageMode = MTLStorageModePrivate;
        descriptor.hazardTrackingMode = MTLHazardTrackingModeUntracked;
        image->descriptor = descriptor;
        image->texture = [owner.metal newTextureWithDescriptor:descriptor];
        if (image->texture == nil) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        owner.MakeResident(image->texture);
        image->format = info->imageFormat;
        image->extent = {info->imageExtent.width, info->imageExtent.height, 1};
        swapchain->images.push_back(std::move(image));
    }
    if (info->oldSwapchain != VK_NULL_HANDLE) As<Swapchain>(info->oldSwapchain)->surface = nullptr;
    *result = To<VkSwapchainKHR>(swapchain.release());
    return VK_SUCCESS;
}

void VKAPI_CALL DestroySwapchain(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks*) {
    if (swapchain == VK_NULL_HANDLE) return;
    auto* owned = As<Swapchain>(swapchain);
    for (auto& image : owned->images) As<Device>(device)->Evict(image->texture);
    delete owned;
}

VkResult VKAPI_CALL GetSwapchainImages(VkDevice, VkSwapchainKHR swapchain, std::uint32_t* count, VkImage* images) {
    auto& owned = *As<Swapchain>(swapchain);
    if (images == nullptr) {
        *count = static_cast<std::uint32_t>(owned.images.size());
        return VK_SUCCESS;
    }
    const auto written = std::min<std::uint32_t>(*count, static_cast<std::uint32_t>(owned.images.size()));
    for (std::uint32_t i = 0; i < written; ++i) images[i] = To<VkImage>(owned.images[i].get());
    *count = written;
    return written < owned.images.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

VkResult VKAPI_CALL AcquireNextImage(VkDevice device, VkSwapchainKHR swapchain, std::uint64_t, VkSemaphore semaphore, VkFence fence, std::uint32_t* index) {
    const AutoreleaseScope released;
    auto& owned = *As<Swapchain>(swapchain);
    if (owned.surface == nullptr) return VK_ERROR_OUT_OF_DATE_KHR;
    *index = owned.next;
    owned.next = (owned.next + 1) % static_cast<std::uint32_t>(owned.images.size());
    auto& owner = *As<Device>(device);
    if (semaphore != VK_NULL_HANDLE) {
        owner.queue->Drain();
        auto& signaled = *As<Semaphore>(semaphore);
        std::lock_guard resolving(owner.queue->resolveMutex);
        std::lock_guard lock(owner.queue->mutex);
        id<MTLCommandBuffer> commands = [owner.commands commandBuffer];
        [commands encodeSignalEvent:signaled.event value:++signaled.binaryValue];
        owner.queue->Submit({commands, {}, {{&signaled, signaled.binaryValue}}});
    }
    if (fence != VK_NULL_HANDLE) {
        auto* signaled = As<Fence>(fence);
        {
            std::lock_guard lock(signaled->mutex);
            signaled->signaled = true;
        }
        signaled->changed.notify_all();
    }
    return VK_SUCCESS;
}

std::int64_t LayerPictureInterval() {
    static const std::int64_t milliseconds = [] {
        const char* text = std::getenv("APS5_METAL_LAYER_PICTURES_EVERY_MS");
        if (text == nullptr) return 30000ll;
        char* end = nullptr;
        errno = 0;
        const long long value = std::strtoll(text, &end, 10);
        if (errno != 0 || end == text || *end != 0 || value < 1) throw std::runtime_error("APS5_METAL_LAYER_PICTURES_EVERY_MS must be a whole number of milliseconds, at least 1");
        return value;
    }();
    return milliseconds;
}

void WriteLayerPicture(const std::string& path, std::uint32_t width, std::uint32_t height, const void* pixels) {
    const auto bytes = static_cast<std::size_t>(width) * height * 4u;
    std::array<std::uint8_t, 54> header{};
    const auto put = [&](std::size_t at, std::uint32_t value) { std::memcpy(header.data() + at, &value, sizeof(value)); };
    header[0] = 'B';
    header[1] = 'M';
    put(2, static_cast<std::uint32_t>(header.size() + bytes));
    put(10, static_cast<std::uint32_t>(header.size()));
    put(14, 40);
    put(18, width);
    put(22, 0u - height);
    header[26] = 1;
    header[28] = 32;
    put(34, static_cast<std::uint32_t>(bytes));
    std::FILE* file = std::fopen(path.c_str(), "wb");
    bool written = file != nullptr;
    if (file != nullptr) {
        written = std::fwrite(header.data(), 1, header.size(), file) == header.size() && std::fwrite(pixels, 1, bytes, file) == bytes;
        written = std::fclose(file) == 0 && written;
    }
    std::fprintf(stderr, written ? "[metal] layer picture saved: %s\n" : "[metal] the layer picture %s could not be written\n", path.c_str());
}

void SaveLayerPicture(Device& device, id<MTLCommandBuffer> commands, id<MTLBlitCommandEncoder> blit, id<MTLTexture> texture) {
    static const char* directory = std::getenv("APS5_METAL_LAYER_PICTURES");
    if (directory == nullptr || directory[0] == 0) return;
    static std::int64_t savedAt = 0;
    static unsigned serial = 0;
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (savedAt != 0 && now - savedAt < LayerPictureInterval()) return;
    savedAt = now;
    if (texture.pixelFormat != MTLPixelFormatBGRA8Unorm && texture.pixelFormat != MTLPixelFormatBGRA8Unorm_sRGB) {
        std::fprintf(stderr, "[metal] no layer picture: the window's pixel format is %lu, not 8-bit BGRA\n", static_cast<unsigned long>(texture.pixelFormat));
        return;
    }
    const auto width = static_cast<std::uint32_t>(texture.width);
    const auto height = static_cast<std::uint32_t>(texture.height);
    const NSUInteger rowBytes = static_cast<NSUInteger>(width) * 4u;
    id<MTLBuffer> pixels = [device.metal newBufferWithLength:rowBytes * height options:MTLResourceStorageModeShared];
    if (pixels == nil) {
        std::fprintf(stderr, "[metal] no layer picture: no memory for %ux%u pixels\n", width, height);
        return;
    }
    [blit copyFromTexture:texture sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(width, height, 1) toBuffer:pixels destinationOffset:0 destinationBytesPerRow:rowBytes destinationBytesPerImage:rowBytes * height];
    const std::string path = std::string(directory) + "/layer-" + std::to_string(serial++) + ".bmp";
    [commands addCompletedHandler:^(id<MTLCommandBuffer>) {
        WriteLayerPicture(path, width, height, pixels.contents);
    }];
}

VkResult VKAPI_CALL QueuePresent(VkQueue queue, const VkPresentInfoKHR* info) {
    const AutoreleaseScope released;
    auto& owner = *As<Queue>(queue);
    owner.RethrowFailure();
    owner.Drain();
    auto& device = *owner.device;
    std::lock_guard resolving(owner.resolveMutex);
    std::lock_guard lock(owner.mutex);
    VkResult overall = VK_SUCCESS;
    for (std::uint32_t i = 0; i < info->swapchainCount; ++i) {
        auto& swapchain = *As<Swapchain>(info->pSwapchains[i]);
        id<MTLCommandBuffer> commands = [device.commands commandBuffer];
        Submission submission;
        submission.commands = commands;
        if (i == 0) {
            for (std::uint32_t w = 0; w < info->waitSemaphoreCount; ++w) {
                auto& semaphore = *As<Semaphore>(info->pWaitSemaphores[w]);
                [commands encodeWaitForEvent:semaphore.event value:semaphore.binaryValue];
                submission.waits.push_back({&semaphore, semaphore.binaryValue});
            }
        }
        VkResult result = VK_SUCCESS;
        CAMetalLayer* layer = swapchain.surface != nullptr ? swapchain.surface->layer : nil;
        if (swapchain.surface == nullptr) {
            result = VK_ERROR_OUT_OF_DATE_KHR;
        } else if (layer != nil) {
            id<CAMetalDrawable> drawable = [layer nextDrawable];
            if (drawable != nil) {
                id<MTLTexture> source = swapchain.images.at(info->pImageIndices[i])->texture;
                id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
                [blit waitForFence:device.order];
                const auto width = std::min<NSUInteger>(source.width, drawable.texture.width);
                const auto height = std::min<NSUInteger>(source.height, drawable.texture.height);
                [blit copyFromTexture:source sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(width, height, 1) toTexture:drawable.texture destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
                SaveLayerPicture(device, commands, blit, drawable.texture);
                [blit updateFence:device.order];
                [blit endEncoding];
                [commands presentDrawable:drawable];
                PresentedExtent.store(static_cast<std::uint64_t>(drawable.texture.width) << 32u | drawable.texture.height, std::memory_order_relaxed);
                PresentedCount.fetch_add(1, std::memory_order_relaxed);
                if (source.width != drawable.texture.width || source.height != drawable.texture.height) result = VK_SUBOPTIMAL_KHR;
            }
        }
        owner.Submit(std::move(submission));
        if (info->pResults != nullptr) info->pResults[i] = result;
        if (result != VK_SUCCESS && overall == VK_SUCCESS) overall = result;
    }
    return overall;
}

VkResult VKAPI_CALL CreateHeadlessSurface(VkInstance, const VkHeadlessSurfaceCreateInfoEXT*, const VkAllocationCallbacks*, VkSurfaceKHR* surface) {
    *surface = To<VkSurfaceKHR>(new Surface);
    return VK_SUCCESS;
}

VkResult VKAPI_CALL CreateMetalSurface(VkInstance, const VkMetalSurfaceCreateInfoEXT* info, const VkAllocationCallbacks*, VkSurfaceKHR* surface) {
    auto created = std::make_unique<Surface>();
    created->layer = (__bridge CAMetalLayer*)(__bridge void*)info->pLayer;
    *surface = To<VkSurfaceKHR>(created.release());
    return VK_SUCCESS;
}

}

PresentedFrames VulkanOnMetalPresentedFrames() {
    const auto extent = PresentedExtent.load(std::memory_order_relaxed);
    return {PresentedCount.load(std::memory_order_relaxed), static_cast<std::uint32_t>(extent >> 32u), static_cast<std::uint32_t>(extent)};
}

VkSurfaceKHR VulkanOnMetalSurface(VkInstance, void* layer) {
    auto created = std::make_unique<Surface>();
    created->layer = (__bridge CAMetalLayer*)layer;
    return To<VkSurfaceKHR>(created.release());
}

void RegisterPresentFunctions(const Register& use) {
    use("vkDestroySurfaceKHR", reinterpret_cast<PFN_vkVoidFunction>(&DestroySurface));
    use("vkGetPhysicalDeviceSurfaceSupportKHR", reinterpret_cast<PFN_vkVoidFunction>(&GetSurfaceSupport));
    use("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", reinterpret_cast<PFN_vkVoidFunction>(&GetSurfaceCapabilities));
    use("vkGetPhysicalDeviceSurfaceFormatsKHR", reinterpret_cast<PFN_vkVoidFunction>(&GetSurfaceFormats));
    use("vkGetPhysicalDeviceSurfacePresentModesKHR", reinterpret_cast<PFN_vkVoidFunction>(&GetSurfacePresentModes));
    use("vkCreateSwapchainKHR", reinterpret_cast<PFN_vkVoidFunction>(&CreateSwapchain));
    use("vkDestroySwapchainKHR", reinterpret_cast<PFN_vkVoidFunction>(&DestroySwapchain));
    use("vkGetSwapchainImagesKHR", reinterpret_cast<PFN_vkVoidFunction>(&GetSwapchainImages));
    use("vkAcquireNextImageKHR", reinterpret_cast<PFN_vkVoidFunction>(&AcquireNextImage));
    use("vkQueuePresentKHR", reinterpret_cast<PFN_vkVoidFunction>(&QueuePresent));
    use("vkCreateHeadlessSurfaceEXT", reinterpret_cast<PFN_vkVoidFunction>(&CreateHeadlessSurface));
    use("vkCreateMetalSurfaceEXT", reinterpret_cast<PFN_vkVoidFunction>(&CreateMetalSurface));
}

}
