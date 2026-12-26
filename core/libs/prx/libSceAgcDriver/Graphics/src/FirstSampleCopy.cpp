#include "prx/libSceAgcDriver/Graphics/include/ImageHandles.hpp"
#include "prx/libSceAgcDriver/Graphics/include/RenderCommands.hpp"
#include "prx/libSceAgcDriver/Graphics/include/FirstSampleCopy.hpp"
#include "prx/libSceAgcDriver/Graphics/include/BufferPool.hpp"
#include "prx/libSceAgcDriver/Graphics/include/MemoryAccounting.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Pipeline.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Recorder.hpp"
#include "prx/libSceAgcDriver/Graphics/shaders/FirstSampleFloat_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/FirstSamplePacked_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/FirstSampleSint_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/FirstSampleUint_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/PresentationPassVert_msl.h"
#include <array>
#include <span>
#include <string_view>

namespace AgcDriver::Graphics {
namespace {

bool sintFormat(VkFormat format) {
    switch (format) {
        case VK_FORMAT_R8_SINT: case VK_FORMAT_R8G8_SINT: case VK_FORMAT_R8G8B8A8_SINT: case VK_FORMAT_B8G8R8A8_SINT:
        case VK_FORMAT_A8B8G8R8_SINT_PACK32: case VK_FORMAT_A2B10G10R10_SINT_PACK32: case VK_FORMAT_R16_SINT: case VK_FORMAT_R16G16_SINT:
        case VK_FORMAT_R16G16B16A16_SINT: case VK_FORMAT_R32_SINT: case VK_FORMAT_R32G32_SINT: case VK_FORMAT_R32G32B32A32_SINT:
            return true;
        default: return false;
    }
}

bool uintFormat(VkFormat format) {
    switch (format) {
        case VK_FORMAT_R8_UINT: case VK_FORMAT_R8G8_UINT: case VK_FORMAT_R8G8B8A8_UINT: case VK_FORMAT_B8G8R8A8_UINT:
        case VK_FORMAT_A8B8G8R8_UINT_PACK32: case VK_FORMAT_A2R10G10B10_UINT_PACK32: case VK_FORMAT_A2B10G10R10_UINT_PACK32: case VK_FORMAT_R16_UINT:
        case VK_FORMAT_R16G16_UINT: case VK_FORMAT_R16G16B16A16_UINT: case VK_FORMAT_R32_UINT: case VK_FORMAT_R32G32_UINT: case VK_FORMAT_R32G32B32A32_UINT:
            return true;
        default: return false;
    }
}

std::string_view fragmentText(VkFormat format, bool averagePacked) {
    if (averagePacked) return FIRST_SAMPLE_PACKED_MSL;
    if (sintFormat(format)) return FIRST_SAMPLE_SINT_MSL;
    if (uintFormat(format)) return FIRST_SAMPLE_UINT_MSL;
    return FIRST_SAMPLE_FLOAT_MSL;
}

constexpr std::array bindingKinds{InternalBindingKind::SampledImageWithSampler};

}

FirstSampleCopy::FirstSampleCopy(const Context& context, VkFormat format, VkExtent2D extent, bool averagePacked) : context(context), format(format), extent(extent) {
    try {
        VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.format = format;
        imageInfo.extent = {extent.width, extent.height, 1};
        imageInfo.mipLevels = 1;
        imageInfo.arrayLayers = 1;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        image = MakeImage(context, imageInfo, "vkCreateImage first sample");
        const auto requirements = ImageRequirements(context, image);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = context.MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        memory = AllocateImageMemory(context, allocation, requirements.memoryTypeBits, "vkAllocateMemory first sample");
        BindImage(context, image, memory, 0, "vkBindImageMemory first sample");
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = image;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = format;
        viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        view = MakeImageView(context, viewInfo, "vkCreateImageView first sample");

        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = VK_FILTER_NEAREST;
        samplerInfo.minFilter = VK_FILTER_NEAREST;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler = MakeSampler(context, samplerInfo, "vkCreateSampler first sample");
        drawing.emplace(context, InternalDrawProgram{.name = "first sample", .vertex = PRESENTATION_PASS_VERT_MSL, .fragment = fragmentText(format, averagePacked), .bindings = bindingKinds, .color = format});
    } catch (...) {
        release();
        throw;
    }
}

FirstSampleCopy::~FirstSampleCopy() {
    release();
}

void FirstSampleCopy::release() noexcept {
    drawing.reset();
    DestroySampler(context, sampler);
    DestroyImageView(context, view);
    DestroyImage(context, image);
    if (memory) MemoryAccounting::Free(context, memory);
    sampler = VK_NULL_HANDLE;
    view = VK_NULL_HANDLE;
    image = VK_NULL_HANDLE;
    memory = VK_NULL_HANDLE;
}

void FirstSampleCopy::Record(Recorder& recorder, VkImageView source) {
    record(&recorder, VK_NULL_HANDLE, source, view);
}

void FirstSampleCopy::RecordInto(VkCommandBuffer commands, Recorder* recorder, VkImageView source, VkImageView destination) {
    record(recorder, commands, source, destination);
}

void FirstSampleCopy::record(Recorder* recorder, VkCommandBuffer batchCommands, VkImageView source, VkImageView target) {
    const auto draw = [&](CommandState& recording) {
        const auto commands = recording.Commands();
        const Metal::PassTarget color{target, format, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE};
        RecordBeginPass(context, commands, {.width = extent.width, .height = extent.height, .colors = std::span(&color, 1)});
        drawing->BindPipeline(context, recording);
        recording.SetViewport(context, {0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f});
        recording.SetScissor(context, {{0, 0}, extent});
        drawing->BindResources(commands, std::array{InternalBinding::SampledWith(source, sampler)});
        RecordDraw(context, commands, 3, 1, 0, 0);
        RecordEndRenderPass(context, commands);
    };
    if (recorder != nullptr) {
        recorder->RecordUncounted(draw);
        return;
    }
    CommandState recording;
    recording.Begin(batchCommands, false);
    draw(recording);
}

}
