#include "prx/libSceAgcDriver/Graphics/include/ImageHandles.hpp"
#include "prx/libSceAgcDriver/Graphics/include/NativeFunctions.hpp"
#include "prx/libSceAgcDriver/Graphics/include/ImageCommands.hpp"
#include "prx/libSceAgcDriver/Execution/include/PresentationUpscaler.hpp"
#include "prx/libSceAgcDriver/Execution/include/AspectFit.hpp"
#include "prx/libSceAgcDriver/Execution/include/PresentationPass.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Recorder.hpp"
#include "prx/libSceAgcDriver/Graphics/include/RenderCommands.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"
#include "prx/libSceAgcDriver/Graphics/shaders/FsrEasuFrag_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/FsrRcasFrag_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/PresentationPassVert_msl.h"
#include <array>
#include <cmath>

namespace AgcDriver {
namespace {

struct EasuParameters {
    float sourceWidth;
    float sourceHeight;
    float outputWidth;
    float outputHeight;
};

struct RcasParameters {
    std::int32_t x;
    std::int32_t y;
    std::int32_t width;
    std::int32_t height;
    float sharpness;
};

constexpr std::array BindingKinds{Graphics::InternalBindingKind::SampledImageWithSampler};

}

PresentationUpscaler::PresentationUpscaler(const Graphics::Context& context, std::size_t slotCount, float sharpness) : context(context), sharpness(sharpness), slots(slotCount) {
    Graphics::Require(slotCount != 0, "presentation upscaler needs at least one slot");
    Graphics::Require(std::isfinite(sharpness) && sharpness >= 0.0f && sharpness <= 2.0f, "FSR sharpness must be from 0.0 to 2.0 stops");
    try {
        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = VK_FILTER_NEAREST;
        samplerInfo.minFilter = VK_FILTER_NEAREST;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler = Graphics::MakeSampler(context, samplerInfo, "vkCreateSampler presentation upscaler");
    } catch (...) {
        release();
        throw;
    }
}

PresentationUpscaler::~PresentationUpscaler() {
    release();
}

void PresentationUpscaler::release() noexcept {
    for (std::size_t i = 0; i < slots.size(); ++i) {
        Release(i);
        releaseSurface(slots[i].stage);
        releaseSurface(slots[i].upscaled);
    }
    pipelines.clear();
    Graphics::DestroySampler(context, sampler);
    sampler = VK_NULL_HANDLE;
}

bool PresentationUpscaler::Upscales(std::uint32_t width, std::uint32_t height, VkExtent2D extent) {
    const auto rect = ComputePresentationRect_nid_postfix(width, height, extent.width, extent.height);
    return rect.width > width || rect.height > height;
}

VkExtent2D PresentationUpscaler::StageExtent(std::uint32_t width, std::uint32_t height, VkExtent2D extent) {
    if (Upscales(width, height, extent)) return {width, height};
    const auto rect = ComputePresentationRect_nid_postfix(width, height, extent.width, extent.height);
    return {rect.width, rect.height};
}

void PresentationUpscaler::Release(std::size_t index) noexcept {
    if (index >= slots.size()) return;
    for (const auto view : slots[index].transient) Graphics::DestroyImageView(context, view);
    slots[index].transient.clear();
}

void PresentationUpscaler::releaseSurface(Surface& surface) noexcept {
    Graphics::DestroyImageView(context, surface.sampled);
    Graphics::DestroyImage(context, surface.image);
    if (surface.memory) NativeFunction<PFN_vkFreeMemory>(context, "vkFreeMemory")(context.device, surface.memory, nullptr);
    surface = Surface{};
}

void PresentationUpscaler::ensureSurface(Surface& surface, VkFormat format, VkExtent2D extent, VkImageUsageFlags usage) {
    if (surface.image != VK_NULL_HANDLE && surface.format == format && surface.extent.width == extent.width && surface.extent.height == extent.height) return;
    releaseSurface(surface);
    VkFormatProperties properties{};
    context.formatProperties(context.physical, format, &properties);
    VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if ((usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) != 0) needed |= VK_FORMAT_FEATURE_BLIT_DST_BIT;
    Graphics::Require((properties.optimalTilingFeatures & needed) == needed, "presentation upscaler format cannot be rendered, sampled and blitted to");
    try {
        VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.format = format;
        imageInfo.extent = {extent.width, extent.height, 1u};
        imageInfo.mipLevels = 1;
        imageInfo.arrayLayers = 1;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = usage;
        imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        surface.image = Graphics::MakeImage(context, imageInfo, "vkCreateImage presentation upscaler");
        const auto requirements = Graphics::ImageRequirements(context, surface.image);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = context.MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        Graphics::Check(NativeFunction<PFN_vkAllocateMemory>(context, "vkAllocateMemory")(context.device, &allocation, nullptr, &surface.memory), "vkAllocateMemory presentation upscaler");
        Graphics::BindImage(context, surface.image, surface.memory, 0, "vkBindImageMemory presentation upscaler");
        surface.sampled = createView(surface.image, format, VK_IMAGE_USAGE_SAMPLED_BIT);
        surface.format = format;
        surface.extent = extent;
    } catch (...) {
        releaseSurface(surface);
        throw;
    }
}

VkImageView PresentationUpscaler::createView(VkImage image, VkFormat format, VkImageUsageFlags usage) const {
    VkImageViewUsageCreateInfo usageInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO};
    usageInfo.usage = usage;
    VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    viewInfo.pNext = &usageInfo;
    viewInfo.image = image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = format;
    viewInfo.components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    const auto view = Graphics::MakeImageView(context, viewInfo, "vkCreateImageView presentation upscaler");
    return view;
}

VkImage PresentationUpscaler::Stage(std::size_t index, VkFormat format, VkExtent2D extent) {
    Graphics::Require(index < slots.size(), "presentation upscaler slot is out of range");
    Graphics::Require(extent.width != 0 && extent.height != 0, "presentation upscaler stage extent must be non-zero");
    auto& slot = slots[index];
    ensureSurface(slot.stage, format, extent, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    return slot.stage.image;
}

void PresentationUpscaler::RecordStageTransferDestination(VkCommandBuffer commands, std::size_t index) {
    Graphics::Require(index < slots.size() && slots[index].stage.image != VK_NULL_HANDLE, "presentation upscaler slot has no stage");
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = slots[index].stage.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    PipelineBarrierFunction(context)(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

void PresentationUpscaler::RecordStageWritten(VkCommandBuffer commands, std::size_t index, VkImageLayout layout, VkPipelineStageFlags stage, VkAccessFlags access) {
    Graphics::Require(index < slots.size() && slots[index].stage.image != VK_NULL_HANDLE, "presentation upscaler slot has no stage");
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = access;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barrier.oldLayout = layout;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = slots[index].stage.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    PipelineBarrierFunction(context)(commands, stage, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

const Graphics::InternalDraw& PresentationUpscaler::pipeline(VkFormat format, Filter filter) {
    const auto key = std::pair{format, filter};
    if (const auto found = pipelines.find(key); found != pipelines.end()) return found->second;
    VkFormatProperties properties{};
    context.formatProperties(context.physical, format, &properties);
    Graphics::Require((properties.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) != 0, "presentation upscaler format is not renderable");
    const bool easu = filter == Filter::Easu;
    const Graphics::InternalDrawProgram program{
        .name = easu ? "presentation upscaler EASU" : "presentation upscaler RCAS",
        .vertex = PRESENTATION_PASS_VERT_MSL,
        .fragment = easu ? FSR_EASU_FRAG_MSL : FSR_RCAS_FRAG_MSL,
        .bindings = BindingKinds,
        .pushBytes = static_cast<std::uint32_t>(easu ? sizeof(EasuParameters) : sizeof(RcasParameters)),
        .color = format,
    };
    return pipelines.try_emplace(key, context, program).first->second;
}

VkImageView PresentationUpscaler::transientView(Slot& slot, VkImage image, VkFormat format, VkImageLayout finalLayout) {
    const auto view = createView(image, format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (finalLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u) | (finalLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ? VK_IMAGE_USAGE_SAMPLED_BIT : 0u));
    slot.transient.push_back(view);
    return view;
}

void PresentationUpscaler::draw(VkCommandBuffer commands, const Graphics::InternalDraw& drawing, VkImageView destination, VkFormat format, VkExtent2D extent, VkImageView source, std::span<const std::byte> parameters) const {
    const Metal::PassTarget color{destination, format, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE};
    Graphics::RecordBeginPass(context, commands, {.width = extent.width, .height = extent.height, .colors = std::span(&color, 1)});
    // Not tracked across passes: suppress = false makes the state emit every command, as before.
    Graphics::CommandState recording;
    recording.Begin(commands, false);
    drawing.BindPipeline(context, recording);
    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, extent};
    recording.SetViewport(context, viewport);
    recording.SetScissor(context, scissor);
    drawing.BindResources(commands, std::array{Graphics::InternalBinding::SampledWith(source, sampler)});
    drawing.Push(commands, parameters);
    Metal::Draw(commands, 3, 1, 0, 0);
    Graphics::RecordEndRenderPass(context, commands);
}

void PresentationUpscaler::RecordUpscale(VkCommandBuffer commands, std::size_t index, VkImage destination, VkExtent2D extent, VkImageLayout finalLayout) {
    Graphics::Require(index < slots.size() && slots[index].stage.image != VK_NULL_HANDLE, "presentation upscaler slot has no stage");
    Graphics::Require(destination != VK_NULL_HANDLE && extent.width != 0 && extent.height != 0, "presentation upscaler destination is unavailable");
    auto& slot = slots[index];
    const auto& drawing = pipeline(slot.stage.format, Filter::Easu);
    const auto view = transientView(slot, destination, slot.stage.format, finalLayout);
    const EasuParameters parameters{static_cast<float>(slot.stage.extent.width), static_cast<float>(slot.stage.extent.height), static_cast<float>(extent.width), static_cast<float>(extent.height)};
    draw(commands, drawing, view, slot.stage.format, extent, slot.stage.sampled, std::as_bytes(std::span(&parameters, 1)));
}

void PresentationUpscaler::RecordPresent(VkCommandBuffer commands, std::size_t index, std::uint32_t width, std::uint32_t height, VkImage destination, VkExtent2D extent, VkImageLayout finalLayout) {
    Graphics::Require(index < slots.size() && slots[index].stage.image != VK_NULL_HANDLE, "presentation upscaler slot has no stage");
    Graphics::Require(destination != VK_NULL_HANDLE && extent.width != 0 && extent.height != 0, "presentation upscaler destination is unavailable");
    auto& slot = slots[index];
    const auto staged = StageExtent(width, height, extent);
    Graphics::Require(slot.stage.extent.width == staged.width && slot.stage.extent.height == staged.height, "presentation upscaler stage does not match the source and destination");
    const auto rect = ComputePresentationRect_nid_postfix(width, height, extent.width, extent.height);
    VkImageView sharpened = slot.stage.sampled;
    if (Upscales(width, height, extent)) {
        const VkExtent2D upscaled{rect.width, rect.height};
        ensureSurface(slot.upscaled, slot.stage.format, upscaled, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        RecordUpscale(commands, index, slot.upscaled.image, upscaled, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        sharpened = slot.upscaled.sampled;
    }
    const auto& drawing = pipeline(slot.stage.format, Filter::Rcas);
    const auto view = transientView(slot, destination, slot.stage.format, finalLayout);
    const RcasParameters parameters{rect.x, rect.y, static_cast<std::int32_t>(rect.width), static_cast<std::int32_t>(rect.height), sharpness};
    draw(commands, drawing, view, slot.stage.format, extent, sharpened, std::as_bytes(std::span(&parameters, 1)));
}

}
