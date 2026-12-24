#include "prx/libSceAgcDriver/Execution/include/MetalDevice.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkanObjects.hpp"

#include <algorithm>

namespace AgcDriver::Metal {

bool DepthOrStencil(MTLPixelFormat format) {
    return format == MTLPixelFormatDepth16Unorm || format == MTLPixelFormatDepth32Float || format == MTLPixelFormatStencil8 || format == MTLPixelFormatDepth32Float_Stencil8;
}

namespace {

MTLTextureType TextureTypeOf(VkImageType type, std::uint32_t layers, VkSampleCountFlagBits samples, bool cube) {
    switch (type) {
    case VK_IMAGE_TYPE_1D:
        return layers > 1 ? MTLTextureType2DArray : MTLTextureType2D;
    case VK_IMAGE_TYPE_3D:
        return MTLTextureType3D;
    default:
        if (samples > VK_SAMPLE_COUNT_1_BIT) return layers > 1 ? MTLTextureType2DMultisampleArray : MTLTextureType2DMultisample;
        if (cube && layers == 6) return MTLTextureTypeCube;
        if (cube) return MTLTextureTypeCubeArray;
        return layers > 1 ? MTLTextureType2DArray : MTLTextureType2D;
    }
}

MTLTextureUsage UsageOf(VkImageUsageFlags usage, VkImageCreateFlags flags, MTLPixelFormat pixel) {
    MTLTextureUsage result = MTLTextureUsageShaderRead;
    if ((usage & VK_IMAGE_USAGE_STORAGE_BIT) != 0) result |= MTLTextureUsageShaderWrite;
    if ((usage & VK_IMAGE_USAGE_STORAGE_BIT) != 0 && (pixel == MTLPixelFormatR32Uint || pixel == MTLPixelFormatR32Sint)) result |= MTLTextureUsageShaderAtomic;
    if ((usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)) != 0) result |= MTLTextureUsageRenderTarget;
    if ((flags & (VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT)) != 0 || (usage & (VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT)) != 0) result |= MTLTextureUsagePixelFormatView;
    return result;
}

VkResult VKAPI_CALL CreateImage(VkDevice, const VkImageCreateInfo* info, const VkAllocationCallbacks*, VkImage* result) {
    if ((info->flags & (VK_IMAGE_CREATE_SPARSE_BINDING_BIT | VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT | VK_IMAGE_CREATE_SPARSE_ALIASED_BIT | VK_IMAGE_CREATE_DISJOINT_BIT | VK_IMAGE_CREATE_PROTECTED_BIT)) != 0) return VK_ERROR_FEATURE_NOT_PRESENT;
    if (info->tiling != VK_IMAGE_TILING_OPTIMAL) throw MetalUnsupported("Metal backend: linear or modifier tiled images are not implemented");
    const auto pixel = PixelFormatOf(info->format);
    if (pixel == MTLPixelFormatInvalid || (DepthOrStencil(pixel) && info->imageType == VK_IMAGE_TYPE_3D)) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    auto image = std::make_unique<Image>();
    image->format = info->format;
    image->extent = info->extent;
    image->levels = info->mipLevels;
    image->layers = info->arrayLayers;
    image->type = info->imageType;
    image->tiling = info->tiling;
    MTLTextureDescriptor* descriptor = [MTLTextureDescriptor new];
    descriptor.textureType = TextureTypeOf(info->imageType, info->arrayLayers, info->samples, (info->flags & VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT) != 0 && info->arrayLayers % 6 == 0);
    descriptor.pixelFormat = pixel;
    descriptor.width = info->extent.width;
    descriptor.height = info->extent.height;
    descriptor.depth = info->extent.depth;
    descriptor.mipmapLevelCount = info->mipLevels;
    descriptor.sampleCount = info->samples;
    descriptor.arrayLength = descriptor.textureType == MTLTextureTypeCube || descriptor.textureType == MTLTextureTypeCubeArray ? info->arrayLayers / 6 : info->arrayLayers;
    descriptor.usage = UsageOf(info->usage, info->flags, pixel);
    descriptor.storageMode = MTLStorageModePrivate;
    descriptor.hazardTrackingMode = MTLHazardTrackingModeUntracked;
    image->descriptor = descriptor;
    *result = To<VkImage>(image.release());
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyImage(VkDevice, VkImage image, const VkAllocationCallbacks*) {
    delete As<Image>(image);
}

void Requirements(Device& device, const Image& image, VkMemoryRequirements& requirements) {
    const auto sized = [device.metal heapTextureSizeAndAlignWithDescriptor:image.descriptor];
    requirements.size = sized.size;
    requirements.alignment = std::max<VkDeviceSize>(sized.align, ResourceAlignment);
    requirements.memoryTypeBits = 1u;
}

void VKAPI_CALL GetImageMemoryRequirements(VkDevice device, VkImage image, VkMemoryRequirements* requirements) {
    Requirements(*As<Device>(device), *As<Image>(image), *requirements);
}

void VKAPI_CALL GetImageMemoryRequirements2(VkDevice device, const VkImageMemoryRequirementsInfo2* info, VkMemoryRequirements2* requirements) {
    Requirements(*As<Device>(device), *As<Image>(info->image), requirements->memoryRequirements);
    if (auto* dedicated = FindOut<VkMemoryDedicatedRequirements>(requirements->pNext, VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS)) {
        dedicated->prefersDedicatedAllocation = VK_FALSE;
        dedicated->requiresDedicatedAllocation = VK_FALSE;
    }
}

VkResult VKAPI_CALL BindImageMemory(VkDevice, VkImage image, VkDeviceMemory memory, VkDeviceSize offset) {
    auto* bound = As<Image>(image);
    auto* owned = As<DeviceMemory>(memory);
    if (owned->heap == nil) throw MetalUnsupported("Metal backend: images in host-visible memory are not implemented");
    bound->texture = [owned->heap newTextureWithDescriptor:bound->descriptor offset:static_cast<NSUInteger>(offset)];
    if (bound->texture == nil) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    bound->memory = owned;
    bound->offset = offset;
    return VK_SUCCESS;
}

MTLTextureType ViewTypeOf(VkImageViewType type, const Image& image) {
    const bool multisample = image.descriptor.sampleCount > 1;
    switch (type) {
    case VK_IMAGE_VIEW_TYPE_1D:
        return MTLTextureType2D;
    case VK_IMAGE_VIEW_TYPE_1D_ARRAY:
        return MTLTextureType2DArray;
    case VK_IMAGE_VIEW_TYPE_2D:
        return multisample ? MTLTextureType2DMultisample : MTLTextureType2D;
    case VK_IMAGE_VIEW_TYPE_2D_ARRAY:
        return multisample ? MTLTextureType2DMultisampleArray : MTLTextureType2DArray;
    case VK_IMAGE_VIEW_TYPE_CUBE:
        return MTLTextureTypeCube;
    case VK_IMAGE_VIEW_TYPE_CUBE_ARRAY:
        return MTLTextureTypeCubeArray;
    case VK_IMAGE_VIEW_TYPE_3D:
        return MTLTextureType3D;
    default:
        throw MetalUnsupported("Metal backend: image view type " + std::to_string(static_cast<int>(type)) + " is not implemented");
    }
}

MTLTextureSwizzle SwizzleOf(VkComponentSwizzle swizzle, MTLTextureSwizzle identity) {
    switch (swizzle) {
    case VK_COMPONENT_SWIZZLE_ZERO:
        return MTLTextureSwizzleZero;
    case VK_COMPONENT_SWIZZLE_ONE:
        return MTLTextureSwizzleOne;
    case VK_COMPONENT_SWIZZLE_R:
        return MTLTextureSwizzleRed;
    case VK_COMPONENT_SWIZZLE_G:
        return MTLTextureSwizzleGreen;
    case VK_COMPONENT_SWIZZLE_B:
        return MTLTextureSwizzleBlue;
    case VK_COMPONENT_SWIZZLE_A:
        return MTLTextureSwizzleAlpha;
    default:
        return identity;
    }
}

VkResult VKAPI_CALL CreateImageView(VkDevice, const VkImageViewCreateInfo* info, const VkAllocationCallbacks*, VkImageView* result) {
    auto* image = As<Image>(info->image);
    if (image->texture == nil) throw std::runtime_error("Metal backend: an image view of an image without memory");
    auto pixel = PixelFormatOf(info->format);
    if (pixel == MTLPixelFormatInvalid) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    if (info->subresourceRange.aspectMask == VK_IMAGE_ASPECT_STENCIL_BIT) {
        if (image->texture.pixelFormat == MTLPixelFormatDepth32Float_Stencil8) pixel = MTLPixelFormatX32_Stencil8;
        else if (image->texture.pixelFormat == MTLPixelFormatDepth24Unorm_Stencil8) pixel = MTLPixelFormatX24_Stencil8;
    }
    auto view = std::make_unique<ImageView>();
    view->image = image;
    view->format = info->format;
    view->range = info->subresourceRange;
    const auto levels = info->subresourceRange.levelCount == VK_REMAINING_MIP_LEVELS ? image->levels - info->subresourceRange.baseMipLevel : info->subresourceRange.levelCount;
    const auto layers = info->subresourceRange.layerCount == VK_REMAINING_ARRAY_LAYERS ? image->layers - info->subresourceRange.baseArrayLayer : info->subresourceRange.layerCount;
    view->range.levelCount = levels;
    view->range.layerCount = layers;
    MTLTextureSwizzleChannels swizzle = MTLTextureSwizzleChannelsMake(SwizzleOf(info->components.r, MTLTextureSwizzleRed), SwizzleOf(info->components.g, MTLTextureSwizzleGreen), SwizzleOf(info->components.b, MTLTextureSwizzleBlue), SwizzleOf(info->components.a, MTLTextureSwizzleAlpha));
    if (info->format == VK_FORMAT_B4G4R4A4_UNORM_PACK16) {
        const auto swap = [](MTLTextureSwizzle channel) { return channel == MTLTextureSwizzleRed ? MTLTextureSwizzleBlue : channel == MTLTextureSwizzleBlue ? MTLTextureSwizzleRed : channel; };
        swizzle = MTLTextureSwizzleChannelsMake(swap(swizzle.red), swap(swizzle.green), swap(swizzle.blue), swap(swizzle.alpha));
    }
    const bool depthView = info->subresourceRange.aspectMask != VK_IMAGE_ASPECT_STENCIL_BIT && (pixel == MTLPixelFormatDepth16Unorm || pixel == MTLPixelFormatDepth32Float || pixel == MTLPixelFormatDepth24Unorm_Stencil8 || pixel == MTLPixelFormatDepth32Float_Stencil8);
    if (depthView) {
        const auto depthOnly = [](MTLTextureSwizzle channel) { return channel == MTLTextureSwizzleGreen || channel == MTLTextureSwizzleBlue ? MTLTextureSwizzleZero : channel == MTLTextureSwizzleAlpha ? MTLTextureSwizzleOne : channel; };
        swizzle = MTLTextureSwizzleChannelsMake(depthOnly(swizzle.red), depthOnly(swizzle.green), depthOnly(swizzle.blue), depthOnly(swizzle.alpha));
    }
    const auto sliceCount = image->type == VK_IMAGE_TYPE_3D ? 1u : layers;
    const auto viewType = image->type == VK_IMAGE_TYPE_3D ? MTLTextureType3D : ViewTypeOf(info->viewType, *image);
    view->texture = [image->texture newTextureViewWithPixelFormat:pixel textureType:viewType levels:NSMakeRange(info->subresourceRange.baseMipLevel, levels) slices:NSMakeRange(image->type == VK_IMAGE_TYPE_3D ? 0 : info->subresourceRange.baseArrayLayer, sliceCount) swizzle:swizzle];
    view->attachment = view->texture;
    const bool swizzled = swizzle.red != MTLTextureSwizzleRed || swizzle.green != MTLTextureSwizzleGreen || swizzle.blue != MTLTextureSwizzleBlue || swizzle.alpha != MTLTextureSwizzleAlpha;
    if (swizzled && (image->texture.usage & MTLTextureUsageRenderTarget) != 0) {
        view->attachment = [image->texture newTextureViewWithPixelFormat:pixel textureType:viewType levels:NSMakeRange(info->subresourceRange.baseMipLevel, levels) slices:NSMakeRange(image->type == VK_IMAGE_TYPE_3D ? 0 : info->subresourceRange.baseArrayLayer, sliceCount)];
    }
    if (pixel != image->texture.pixelFormat && (pixel == MTLPixelFormatX32_Stencil8 || pixel == MTLPixelFormatX24_Stencil8)) {
        view->attachment = [image->texture newTextureViewWithPixelFormat:image->texture.pixelFormat textureType:viewType levels:NSMakeRange(info->subresourceRange.baseMipLevel, levels) slices:NSMakeRange(info->subresourceRange.baseArrayLayer, sliceCount)];
    }
    if (view->texture == nil) return VK_ERROR_OUT_OF_HOST_MEMORY;
    *result = To<VkImageView>(view.release());
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyImageView(VkDevice, VkImageView view, const VkAllocationCallbacks*) {
    delete As<ImageView>(view);
}

MTLSamplerAddressMode AddressOf(VkSamplerAddressMode mode) {
    switch (mode) {
    case VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT:
        return MTLSamplerAddressModeMirrorRepeat;
    case VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE:
        return MTLSamplerAddressModeClampToEdge;
    case VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER:
        return MTLSamplerAddressModeClampToBorderColor;
    case VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE:
        return MTLSamplerAddressModeMirrorClampToEdge;
    default:
        return MTLSamplerAddressModeRepeat;
    }
}

MTLCompareFunction CompareOf(VkCompareOp op) {
    switch (op) {
    case VK_COMPARE_OP_NEVER:
        return MTLCompareFunctionNever;
    case VK_COMPARE_OP_LESS:
        return MTLCompareFunctionLess;
    case VK_COMPARE_OP_EQUAL:
        return MTLCompareFunctionEqual;
    case VK_COMPARE_OP_LESS_OR_EQUAL:
        return MTLCompareFunctionLessEqual;
    case VK_COMPARE_OP_GREATER:
        return MTLCompareFunctionGreater;
    case VK_COMPARE_OP_NOT_EQUAL:
        return MTLCompareFunctionNotEqual;
    case VK_COMPARE_OP_GREATER_OR_EQUAL:
        return MTLCompareFunctionGreaterEqual;
    default:
        return MTLCompareFunctionAlways;
    }
}

VkResult VKAPI_CALL CreateSampler(VkDevice device, const VkSamplerCreateInfo* info, const VkAllocationCallbacks*, VkSampler* result) {
    if (FindIn<VkSamplerCustomBorderColorCreateInfoEXT>(info->pNext, VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT) != nullptr) throw MetalUnsupported("Metal backend: custom border colors are not implemented");
    MTLSamplerDescriptor* descriptor = [MTLSamplerDescriptor new];
    if (const auto* reduction = FindIn<VkSamplerReductionModeCreateInfo>(info->pNext, VK_STRUCTURE_TYPE_SAMPLER_REDUCTION_MODE_CREATE_INFO); reduction != nullptr && reduction->reductionMode != VK_SAMPLER_REDUCTION_MODE_WEIGHTED_AVERAGE) {
        if (@available(macOS 26.0, *)) {
            descriptor.reductionMode = reduction->reductionMode == VK_SAMPLER_REDUCTION_MODE_MIN ? MTLSamplerReductionModeMinimum : MTLSamplerReductionModeMaximum;
        } else {
            throw MetalUnsupported("Metal backend: sampler reduction modes need macOS 26");
        }
    }
    if (info->mipLodBias != 0.0f) {
        if (@available(macOS 26.0, *)) {
            descriptor.lodBias = info->mipLodBias;
        } else {
            throw MetalUnsupported("Metal backend: sampler LOD bias needs macOS 26");
        }
    }
    descriptor.minFilter = info->minFilter == VK_FILTER_LINEAR ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    descriptor.magFilter = info->magFilter == VK_FILTER_LINEAR ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    descriptor.mipFilter = info->unnormalizedCoordinates ? MTLSamplerMipFilterNotMipmapped : info->mipmapMode == VK_SAMPLER_MIPMAP_MODE_LINEAR ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNearest;
    descriptor.sAddressMode = AddressOf(info->addressModeU);
    descriptor.tAddressMode = AddressOf(info->addressModeV);
    descriptor.rAddressMode = AddressOf(info->addressModeW);
    const auto lodClamp = [&](float lod) {
        constexpr float smallestNonZeroLod = 1.0f / 64.0f;
        return info->mipmapMode == VK_SAMPLER_MIPMAP_MODE_NEAREST && lod > 0.0f && lod < smallestNonZeroLod ? smallestNonZeroLod : lod;
    };
    descriptor.lodMinClamp = lodClamp(info->minLod);
    descriptor.lodMaxClamp = lodClamp(info->maxLod);
    descriptor.maxAnisotropy = info->anisotropyEnable ? static_cast<NSUInteger>(std::clamp(info->maxAnisotropy, 1.0f, 16.0f)) : 1u;
    descriptor.normalizedCoordinates = info->unnormalizedCoordinates ? NO : YES;
    descriptor.compareFunction = info->compareEnable ? CompareOf(info->compareOp) : MTLCompareFunctionNever;
    switch (info->borderColor) {
    case VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK:
    case VK_BORDER_COLOR_INT_OPAQUE_BLACK:
        descriptor.borderColor = MTLSamplerBorderColorOpaqueBlack;
        break;
    case VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE:
    case VK_BORDER_COLOR_INT_OPAQUE_WHITE:
        descriptor.borderColor = MTLSamplerBorderColorOpaqueWhite;
        break;
    default:
        descriptor.borderColor = MTLSamplerBorderColorTransparentBlack;
        break;
    }
    descriptor.supportArgumentBuffers = YES;
    auto sampler = std::make_unique<Sampler>();
    sampler->state = [As<Device>(device)->metal newSamplerStateWithDescriptor:descriptor];
    if (sampler->state == nil) return VK_ERROR_OUT_OF_HOST_MEMORY;
    *result = To<VkSampler>(sampler.release());
    return VK_SUCCESS;
}

void VKAPI_CALL DestroySampler(VkDevice, VkSampler sampler, const VkAllocationCallbacks*) {
    delete As<Sampler>(sampler);
}

VkResult VKAPI_CALL GetPhysicalDeviceImageFormatProperties(VkPhysicalDevice physical, VkFormat format, VkImageType type, VkImageTiling tiling, VkImageUsageFlags, VkImageCreateFlags flags, VkImageFormatProperties* properties) {
    const auto pixel = PixelFormatOf(format);
    if (pixel == MTLPixelFormatInvalid || tiling != VK_IMAGE_TILING_OPTIMAL || (DepthOrStencil(pixel) && type == VK_IMAGE_TYPE_3D)) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    if ((flags & (VK_IMAGE_CREATE_SPARSE_BINDING_BIT | VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT)) != 0) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    properties->maxExtent = type == VK_IMAGE_TYPE_3D ? VkExtent3D{2048, 2048, 2048} : VkExtent3D{16384, type == VK_IMAGE_TYPE_1D ? 1u : 16384u, 1};
    properties->maxMipLevels = 15;
    properties->maxArrayLayers = type == VK_IMAGE_TYPE_3D ? 1 : 2048;
    properties->sampleCounts = type == VK_IMAGE_TYPE_2D ? reinterpret_cast<PhysicalDevice*>(physical)->sampleCounts : VK_SAMPLE_COUNT_1_BIT;
    properties->maxResourceSize = 1ull << 34u;
    return VK_SUCCESS;
}

}

std::uint64_t TextureDescriptor(VkImageView view) {
    return view == VK_NULL_HANDLE ? 0 : As<ImageView>(view)->texture.gpuResourceID._impl;
}

bool VulkanOnMetalViewImage(VkImageView view, ViewImage& found) {
    if (view == VK_NULL_HANDLE) return false;
    const auto* object = As<ImageView>(view);
    if (object->image == nullptr) return false;
    found.image = To<VkImage>(object->image);
    found.format = object->format;
    found.range = object->range;
    found.extent = object->image->extent;
    found.samples = object->image->texture != nil ? static_cast<std::uint32_t>(object->image->texture.sampleCount) : 1u;
    return true;
}

std::uint64_t SamplerDescriptor(VkSampler sampler) {
    return sampler == VK_NULL_HANDLE ? 0 : As<Sampler>(sampler)->state.gpuResourceID._impl;
}

void RegisterImageFunctions(const Register& use) {
    use("vkCreateImage", reinterpret_cast<PFN_vkVoidFunction>(&CreateImage));
    use("vkDestroyImage", reinterpret_cast<PFN_vkVoidFunction>(&DestroyImage));
    use("vkGetImageMemoryRequirements", reinterpret_cast<PFN_vkVoidFunction>(&GetImageMemoryRequirements));
    use("vkGetImageMemoryRequirements2", reinterpret_cast<PFN_vkVoidFunction>(&GetImageMemoryRequirements2));
    use("vkBindImageMemory", reinterpret_cast<PFN_vkVoidFunction>(&BindImageMemory));
    use("vkCreateImageView", reinterpret_cast<PFN_vkVoidFunction>(&CreateImageView));
    use("vkDestroyImageView", reinterpret_cast<PFN_vkVoidFunction>(&DestroyImageView));
    use("vkCreateSampler", reinterpret_cast<PFN_vkVoidFunction>(&CreateSampler));
    use("vkDestroySampler", reinterpret_cast<PFN_vkVoidFunction>(&DestroySampler));
    use("vkGetPhysicalDeviceImageFormatProperties", reinterpret_cast<PFN_vkVoidFunction>(&GetPhysicalDeviceImageFormatProperties));
}

}
