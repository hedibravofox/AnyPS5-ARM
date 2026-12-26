#include "prx/libSceAgcDriver/Graphics/include/ImageHandles.hpp"
#include "prx/libSceAgcDriver/Graphics/include/ImageCommands.hpp"
#include "prx/libSceAgcDriver/Graphics/include/MemoryAccounting.hpp"
#include "prx/libSceAgcDriver/Execution/include/PresentationPass.hpp"
#include "prx/libSceAgcDriver/Execution/include/AspectFit.hpp"
#include "prx/libSceAgcDriver/Execution/include/DisplayFormat.hpp"
#include "prx/libSceAgcDriver/Execution/include/PqToSdr.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Recorder.hpp"
#include "prx/libSceAgcDriver/Graphics/include/RenderCommands.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"
#include "prx/libSceAgcDriver/Graphics/shaders/PresentationPassFrag_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/PresentationPassVert_msl.h"
#include <array>
#include <bit>
#include <cmath>
#include <cstring>

namespace AgcDriver {
namespace {

constexpr std::uint32_t ModeTenBit = 1;
constexpr std::uint32_t ModeRedLow = 2;
constexpr std::uint32_t ModeKeepTenBit = 4;
constexpr std::uint32_t ModeSubsample = 8;
constexpr std::uint32_t ModePq = 16;

constexpr std::array BindingKinds{Graphics::InternalBindingKind::SampledImageWithSampler, Graphics::InternalBindingKind::StorageBuffer};

}

PresentationPass::PresentationPass(const Graphics::Context& context, std::size_t slotCount) : context(context), slots(slotCount) {
    Graphics::Require(slotCount != 0, "presentation pass needs at least one slot");
    try {
        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = VK_FILTER_NEAREST;
        samplerInfo.minFilter = VK_FILTER_NEAREST;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler = Graphics::MakeSampler(context, samplerInfo, "vkCreateSampler presentation pass");
        const auto& luminance = PqEotfNits();
        pqNits = std::make_unique<Graphics::Buffer>(context, sizeof(luminance), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        std::memcpy(pqNits->Bytes().data(), luminance.data(), sizeof(luminance));
    } catch (...) {
        release();
        throw;
    }
}

PresentationPass::~PresentationPass() {
    release();
}

void PresentationPass::release() noexcept {
    for (std::size_t i = 0; i < slots.size(); ++i) {
        Release(i);
        releaseDumpTarget(slots[i]);
        releaseUploadImage(slots[i]);
    }
    pipelines.clear();
    Graphics::DestroySampler(context, sampler);
    pqNits.reset();
    sampler = VK_NULL_HANDLE;
}

bool PresentationPass::TenBitFormat(VkFormat format) {
    return format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || format == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
}

VkExtent2D PresentationPass::DumpExtent(std::uint32_t width, std::uint32_t height, std::uint32_t stride) {
    Graphics::Require(stride != 0, "presentation dump stride must be non-zero");
    return {(width + stride - 1) / stride, (height + stride - 1) / stride};
}

void PresentationPass::Release(std::size_t index) noexcept {
    if (index >= slots.size()) return;
    auto& slot = slots[index];
    for (const auto view : slot.transient) Graphics::DestroyImageView(context, view);
    slot.transient.clear();
    Graphics::DestroyImageView(context, slot.source);
    slot.source = VK_NULL_HANDLE;
}

VkImageView PresentationPass::createView(VkImage image, VkFormat format, VkImageUsageFlags usage, std::uint32_t layer) const {
    VkImageViewUsageCreateInfo usageInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO};
    usageInfo.usage = usage;
    VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    viewInfo.pNext = &usageInfo;
    viewInfo.image = image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = format;
    viewInfo.components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1};
    const auto view = Graphics::MakeImageView(context, viewInfo, "vkCreateImageView presentation pass");
    return view;
}

const Graphics::InternalDraw& PresentationPass::pipeline(VkFormat format, bool blended) {
    const auto key = std::pair{format, blended};
    if (const auto found = pipelines.find(key); found != pipelines.end()) return found->second;
    VkFormatProperties properties{};
    context.formatProperties(context.physical, format, &properties);
    Graphics::Require((properties.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) != 0, "presentation pass format is not renderable");
    Graphics::Require(!blended || (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT) != 0, "presentation pass cannot blend an overlay into this format");
    Graphics::InternalDrawProgram program{
        .name = "presentation pass",
        .vertex = PRESENTATION_PASS_VERT_MSL,
        .fragment = PRESENTATION_PASS_FRAG_MSL,
        .bindings = BindingKinds,
        .pushBytes = 9 * sizeof(std::int32_t),
        .color = format,
    };
    if (blended) {
        VkPipelineColorBlendAttachmentState blend{};
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.colorBlendOp = VK_BLEND_OP_ADD;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.alphaBlendOp = VK_BLEND_OP_ADD;
        blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
        program.blend = blend;
    }
    return pipelines.try_emplace(key, context, program).first->second;
}

void PresentationPass::Bind(std::size_t index, VkImage image, std::uint32_t width, std::uint32_t height, std::uint64_t pixelFormat, float whiteNits, std::uint32_t layer) {
    Graphics::Require(index < slots.size(), "presentation pass slot is out of range");
    Graphics::Require(image != VK_NULL_HANDLE && width != 0 && height != 0, "presentation pass source is unavailable");
    Graphics::Require(!DisplayHalfFloat(pixelFormat), "presentation pass does not decode 16-bit float display buffers");
    Graphics::Require(std::isfinite(whiteNits) && whiteNits >= 1.0f, "presentation pass white level must be at least 1 nit");
    Release(index);
    auto& slot = slots[index];
    slot.source = createView(image, VK_FORMAT_R32_UINT, VK_IMAGE_USAGE_SAMPLED_BIT, layer);
    slot.width = width;
    slot.height = height;
    slot.mode = (DisplayTenBit(pixelFormat) ? ModeTenBit : 0u) | (DisplayRedLow(pixelFormat) ? ModeRedLow : 0u) | (DisplayPq(pixelFormat) ? ModePq : 0u);
    slot.whiteNits = whiteNits;
}

void PresentationPass::releaseUploadImage(Slot& slot) noexcept {
    Graphics::DestroyImage(context, slot.uploadImage);
    if (slot.uploadMemory) Graphics::MemoryAccounting::Free(context, slot.uploadMemory);
    slot.uploadImage = VK_NULL_HANDLE;
    slot.uploadMemory = VK_NULL_HANDLE;
    slot.uploadExtent = {};
    slot.uploadTexels.reset();
}

void PresentationPass::ensureUploadImage(Slot& slot, VkExtent2D extent) {
    if (slot.uploadImage != VK_NULL_HANDLE && slot.uploadExtent.width == extent.width && slot.uploadExtent.height == extent.height) return;
    releaseUploadImage(slot);
    try {
        VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.format = VK_FORMAT_R32_UINT;
        imageInfo.extent = {extent.width, extent.height, 1u};
        imageInfo.mipLevels = 1;
        imageInfo.arrayLayers = 1;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        slot.uploadImage = Graphics::MakeImage(context, imageInfo, "vkCreateImage presentation upload");
        const auto requirements = Graphics::ImageRequirements(context, slot.uploadImage);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = context.MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        Graphics::Check(Graphics::MemoryAccounting::Allocate(context, allocation, "presentation upload", &slot.uploadMemory), "vkAllocateMemory presentation upload");
        Graphics::BindImage(context, slot.uploadImage, slot.uploadMemory, 0, "vkBindImageMemory presentation upload");
        slot.uploadTexels = std::make_unique<Graphics::Buffer>(context, static_cast<std::size_t>(extent.width) * extent.height * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        slot.uploadExtent = extent;
    } catch (...) {
        releaseUploadImage(slot);
        throw;
    }
}

void PresentationPass::BindTexels(std::size_t index, VkCommandBuffer commands, std::span<const std::byte> texels, std::uint32_t width, std::uint32_t height, std::uint64_t pixelFormat, float whiteNits) {
    Graphics::Require(index < slots.size(), "presentation pass slot is out of range");
    Graphics::Require(width != 0 && height != 0 && texels.size() == static_cast<std::size_t>(width) * height * 4, "presentation pass texels do not cover their extent");
    auto& slot = slots[index];
    ensureUploadImage(slot, {width, height});
    std::memcpy(slot.uploadTexels->Bytes().data(), texels.data(), texels.size());
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = slot.uploadImage;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    const auto pipelineBarrier = PipelineBarrierFunction(context);
    pipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {width, height, 1u};
    CopyBufferToImage(context, commands, slot.uploadTexels->Handle(), slot.uploadImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    pipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    Bind(index, slot.uploadImage, width, height, pixelFormat, whiteNits);
}

void PresentationPass::draw(VkCommandBuffer commands, const Slot& slot, VkImageView destination, VkFormat format, bool blended, VkExtent2D extent, VkRect2D scissor, const std::int32_t (&parameters)[9]) {
    const auto& drawing = pipeline(format, blended);
    const Metal::PassTarget color{destination, format, blended ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE};
    Graphics::RecordBeginPass(context, commands, {.width = extent.width, .height = extent.height, .colors = std::span(&color, 1)});
    Graphics::CommandState state;
    state.Begin(commands, false);
    drawing.BindPipeline(context, state);
    state.SetViewport(context, {0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f});
    state.SetScissor(context, scissor);
    drawing.BindResources(commands, std::array{Graphics::InternalBinding::SampledWith(slot.source, sampler), Graphics::InternalBinding::Storage(pqNits->Handle(), 0, pqNits->Bytes().size())});
    drawing.Push(commands, std::as_bytes(std::span(parameters)));
    Metal::Draw(commands, 3, 1, 0, 0);
    Graphics::RecordEndRenderPass(context, commands);
}

VkImageView PresentationPass::destinationView(Slot& slot, VkImage destination, VkFormat format, VkImageLayout initialLayout, VkImageLayout finalLayout) {
    VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    for (const auto layout : {initialLayout, finalLayout}) {
        if (layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    }
    const auto view = createView(destination, format, usage);
    slot.transient.push_back(view);
    return view;
}

void PresentationPass::RecordPresent(VkCommandBuffer commands, std::size_t index, VkImage destination, VkFormat format, VkColorSpaceKHR colorSpace, VkExtent2D extent, VkImageLayout finalLayout) {
    Graphics::Require(index < slots.size() && slots[index].source != VK_NULL_HANDLE, "presentation pass slot has no source");
    Graphics::Require(destination != VK_NULL_HANDLE && extent.width != 0 && extent.height != 0, "presentation pass destination is unavailable");
    recordInto(commands, index, destination, format, colorSpace, extent, finalLayout, ComputePresentationRect_nid_postfix(slots[index].width, slots[index].height, extent.width, extent.height));
}

void PresentationPass::RecordStage(VkCommandBuffer commands, std::size_t index, VkImage destination, VkFormat format, VkColorSpaceKHR colorSpace, VkExtent2D extent, VkImageLayout finalLayout) {
    Graphics::Require(index < slots.size() && slots[index].source != VK_NULL_HANDLE, "presentation pass slot has no source");
    Graphics::Require(destination != VK_NULL_HANDLE && extent.width != 0 && extent.height != 0, "presentation pass destination is unavailable");
    recordInto(commands, index, destination, format, colorSpace, extent, finalLayout, AspectFitRect{0, 0, extent.width, extent.height});
}

void PresentationPass::recordInto(VkCommandBuffer commands, std::size_t index, VkImage destination, VkFormat format, VkColorSpaceKHR colorSpace, VkExtent2D extent, VkImageLayout finalLayout, const AspectFitRect& rect) {
    auto& slot = slots[index];
    const auto view = destinationView(slot, destination, format, VK_IMAGE_LAYOUT_UNDEFINED, finalLayout);
    const bool hdr10 = colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT;
    Graphics::Require(colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR || (hdr10 && (slot.mode & ModePq) != 0 && TenBitFormat(format)), "presentation pass presents only PQ display buffers to a 10-bit HDR10 destination");
    const std::uint32_t mode = (hdr10 ? slot.mode & ~ModePq : slot.mode) | (TenBitFormat(format) ? ModeKeepTenBit : 0u);
    const std::int32_t parameters[9] = {rect.x, rect.y, static_cast<std::int32_t>(rect.width), static_cast<std::int32_t>(rect.height), static_cast<std::int32_t>(slot.width), static_cast<std::int32_t>(slot.height), 1, static_cast<std::int32_t>(mode), std::bit_cast<std::int32_t>(slot.whiteNits)};
    draw(commands, slot, view, format, false, extent, {{0, 0}, extent}, parameters);
}

void PresentationPass::RecordOverlay(VkCommandBuffer commands, std::size_t index, VkImage destination, VkFormat format, VkColorSpaceKHR colorSpace, VkExtent2D extent, VkImageLayout initialLayout, VkImageLayout finalLayout, bool capture) {
    Graphics::Require(index < slots.size() && slots[index].source != VK_NULL_HANDLE, "presentation pass slot has no source");
    Graphics::Require(destination != VK_NULL_HANDLE && extent.width != 0 && extent.height != 0, "presentation pass destination is unavailable");
    Graphics::Require(initialLayout != VK_IMAGE_LAYOUT_UNDEFINED, "an overlay is blended over a destination whose contents are kept");
    auto& slot = slots[index];
    Graphics::Require((slot.mode & (ModeTenBit | ModePq)) == 0, "an overlay plane is blended only from an 8-bit SDR display buffer");
    Graphics::Require(colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, "an overlay plane is blended only into an SDR destination");
    const auto view = destinationView(slot, destination, format, initialLayout, finalLayout);
    const auto rect = capture ? ComputeContainRect_nid_postfix(slot.width, slot.height, extent.width, extent.height) : ComputePresentationRect_nid_postfix(slot.width, slot.height, extent.width, extent.height);
    const std::int32_t parameters[9] = {rect.x, rect.y, static_cast<std::int32_t>(rect.width), static_cast<std::int32_t>(rect.height), static_cast<std::int32_t>(slot.width), static_cast<std::int32_t>(slot.height), 1, static_cast<std::int32_t>(slot.mode), std::bit_cast<std::int32_t>(slot.whiteNits)};
    draw(commands, slot, view, format, true, extent, {{rect.x, rect.y}, {rect.width, rect.height}}, parameters);
}

void PresentationPass::releaseDumpTarget(Slot& slot) noexcept {
    Graphics::DestroyImageView(context, slot.dumpView);
    Graphics::DestroyImage(context, slot.dumpImage);
    if (slot.dumpMemory) Graphics::MemoryAccounting::Free(context, slot.dumpMemory);
    slot.dumpView = VK_NULL_HANDLE;
    slot.dumpImage = VK_NULL_HANDLE;
    slot.dumpMemory = VK_NULL_HANDLE;
    slot.dumpExtent = {};
}

void PresentationPass::ensureDumpTarget(Slot& slot, VkExtent2D extent) {
    if (slot.dumpImage != VK_NULL_HANDLE && slot.dumpExtent.width == extent.width && slot.dumpExtent.height == extent.height) return;
    releaseDumpTarget(slot);
    try {
        VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
        imageInfo.extent = {extent.width, extent.height, 1u};
        imageInfo.mipLevels = 1;
        imageInfo.arrayLayers = 1;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        slot.dumpImage = Graphics::MakeImage(context, imageInfo, "vkCreateImage presentation dump");
        const auto requirements = Graphics::ImageRequirements(context, slot.dumpImage);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = context.MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        Graphics::Check(Graphics::MemoryAccounting::Allocate(context, allocation, "presentation dump", &slot.dumpMemory), "vkAllocateMemory presentation dump");
        Graphics::BindImage(context, slot.dumpImage, slot.dumpMemory, 0, "vkBindImageMemory presentation dump");
        slot.dumpView = createView(slot.dumpImage, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        slot.dumpExtent = extent;
    } catch (...) {
        releaseDumpTarget(slot);
        throw;
    }
}

void PresentationPass::RecordDump(VkCommandBuffer commands, std::size_t index, std::uint32_t stride, VkBuffer destination) {
    RecordDumpImage(commands, index, stride);
    RecordDumpReadback(commands, index, destination);
}

void PresentationPass::RecordDumpImage(VkCommandBuffer commands, std::size_t index, std::uint32_t stride) {
    Graphics::Require(index < slots.size() && slots[index].source != VK_NULL_HANDLE, "presentation pass slot has no source");
    auto& slot = slots[index];
    const auto extent = DumpExtent(slot.width, slot.height, stride);
    ensureDumpTarget(slot, extent);
    const std::int32_t parameters[9] = {0, 0, static_cast<std::int32_t>(extent.width), static_cast<std::int32_t>(extent.height), static_cast<std::int32_t>(slot.width), static_cast<std::int32_t>(slot.height), static_cast<std::int32_t>(stride), static_cast<std::int32_t>(slot.mode | ModeSubsample), std::bit_cast<std::int32_t>(slot.whiteNits)};
    draw(commands, slot, slot.dumpView, VK_FORMAT_B8G8R8A8_UNORM, false, extent, {{0, 0}, extent}, parameters);
}

VkImage PresentationPass::DumpImage(std::size_t index) const {
    Graphics::Require(index < slots.size() && slots[index].dumpImage != VK_NULL_HANDLE, "presentation pass slot has no dump image");
    return slots[index].dumpImage;
}

VkExtent2D PresentationPass::DumpImageExtent(std::size_t index) const {
    Graphics::Require(index < slots.size() && slots[index].dumpImage != VK_NULL_HANDLE, "presentation pass slot has no dump image");
    return slots[index].dumpExtent;
}

void PresentationPass::RecordDumpReadback(VkCommandBuffer commands, std::size_t index, VkBuffer destination) {
    Graphics::Require(destination != VK_NULL_HANDLE, "presentation dump buffer is unavailable");
    const auto image = DumpImage(index);
    const auto extent = DumpImageExtent(index);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {extent.width, extent.height, 1u};
    CopyImageToBuffer(context, commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination, 1, &copy);
    Graphics::RecordMemoryBarrier(context, commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
}

}
