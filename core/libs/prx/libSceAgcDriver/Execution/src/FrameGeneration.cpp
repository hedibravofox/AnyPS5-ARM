#include "prx/libSceAgcDriver/Graphics/include/SyncObjects.hpp"
#include "prx/libSceAgcDriver/Graphics/include/NativeFunctions.hpp"
#include "prx/libSceAgcDriver/Graphics/include/ImageCommands.hpp"
#include "prx/libSceAgcDriver/Graphics/include/BufferCommands.hpp"
#include "prx/libSceAgcDriver/Execution/include/FrameGeneration.hpp"
#include "prx/libSceAgcDriver/Graphics/include/BufferPool.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"
#include "prx/libSceAgcDriver/Graphics/shaders/FrameGenCoarse_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/FrameGenFine_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/FrameGenInterpolate_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/FrameGenLuma_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/FrameGenSmooth_msl.h"
#include <limits>
#include <stdexcept>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace AgcDriver {

namespace {

// Each level a quarter of the one above it, and the block sizes the motion is searched in: 4
// coarse texels (64 pixels) within 6 texels (96 pixels), then 8 texels (32 pixels) of the finer
// level refined within 2 (8 pixels).
constexpr std::uint32_t LevelFactor = 4;
constexpr std::int32_t CoarseBlock = 4;
constexpr std::int32_t CoarseRadius = 6;
constexpr std::int32_t FineBlock = 8;
constexpr std::int32_t FineRadius = 2;
// Neighbouring blocks this many pixels of motion apart count as the same object when steadied.
constexpr float SmoothWithin = 6.0f;

struct PassConstants {
    std::array<std::int32_t, 8> integers;
    std::array<float, 4> floats;
};
static_assert(sizeof(PassConstants) == 48);

constexpr std::array<Graphics::InternalBindingKind, 4> Bindings{Graphics::InternalBindingKind::SampledImageWithSampler, Graphics::InternalBindingKind::SampledImageWithSampler,
                                                                Graphics::InternalBindingKind::SampledImageWithSampler, Graphics::InternalBindingKind::StorageImage};

std::uint32_t divideUp(std::uint32_t value, std::uint32_t by) {
    return (value + by - 1) / by;
}

VkExtent2D divideUp(VkExtent2D extent, std::uint32_t by) {
    return {divideUp(extent.width, by), divideUp(extent.height, by)};
}

void check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string("frame generation: ") + operation + " failed (" + std::to_string(static_cast<int>(result)) + ")");
}

}

bool FrameGenerationRequested(const char* value) {
    const std::string_view text = value != nullptr ? value : "";
    if (text.empty() || text == "0") return false;
    if (text == "1") return true;
    throw std::runtime_error("ANYPS5_FRAME_GEN must be 1 or 0, not '" + std::string(text) + "'");
}

void FrameGenerationGovernor::begin(bool on, Clock::duration length, Clock::time_point now) {
    generating = on;
    phaseStart = now;
    phaseLength = length;
    counted = 0;
    checkStart = now + Settle;
    checked = 0;
}

// Generation pays where the frames shown grow by a quarter and the game keeps nine in ten of its own.
bool FrameGenerationGovernor::better() const {
    if (!rates[0] || !rates[1]) return rates[1].has_value();
    return *rates[1] >= 0.9 * *rates[0] && 2.0 * *rates[1] >= 1.25 * *rates[0];
}

bool FrameGenerationGovernor::Generate(Clock::time_point now) {
    if (!started) {
        started = true;
        begin(true, Probe, now);
        return generating;
    }
    const auto elapsed = now - phaseStart;
    // Frames in the first moments of a phase still follow the last one.
    if (elapsed >= Settle) {
        ++counted;
        ++checked;
    }
    if (!probing && now - checkStart >= Check) {
        const double rate = static_cast<double>(checked) / std::chrono::duration<double>(now - checkStart).count();
        checkStart = now;
        checked = 0;
        const auto& chosen = rates[generating ? 1 : 0];
        if (chosen && rate < Fall * *chosen) {
            // The scene or the display changed: both are measured again, the other first.
            rates[generating ? 1 : 0] = rate;
            probing = true;
            rates[generating ? 0 : 1].reset();
            begin(!generating, Probe, now);
            return generating;
        }
    }
    if (elapsed < phaseLength) return generating;
    const double seconds = std::chrono::duration<double>(elapsed - Settle).count();
    rates[generating ? 1 : 0] = seconds > 0 ? static_cast<double>(counted) / seconds : 0.0;
    if (probing && !rates[generating ? 0 : 1]) {
        begin(!generating, Probe, now);
    } else if (probing) {
        probing = false;
        begin(better(), Hold, now);
    } else {
        // After holding a choice, the other one is measured again, briefly.
        probing = true;
        begin(!generating, Probe, now);
    }
    return generating;
}

FrameGenerator::FrameGenerator(const Graphics::Context& context, VkFormat format, VkExtent2D extent) : context(context), format(format), extent(extent) {
    if (extent.width < 64 || extent.height < 64) throw std::runtime_error("frame generation: the window is too small");
    const auto supports = [&](VkFormat candidate, VkFormatFeatureFlags features) {
        VkFormatProperties properties{};
        context.formatProperties(context.physical, candidate, &properties);
        return (properties.optimalTilingFeatures & features) == features;
    };
    if (!supports(format, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT) ||
        !supports(VK_FORMAT_R16_SFLOAT, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) ||
        !supports(VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) ||
        !supports(VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT)) {
        throw std::runtime_error("frame generation: the device lacks the image formats it needs");
    }
    level1 = divideUp(extent, LevelFactor);
    level2 = divideUp(level1, LevelFactor);
    coarseBlocks = divideUp(level2, CoarseBlock);
    fineBlocks = divideUp(level1, FineBlock);
    try {
        constexpr VkImageUsageFlags work = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        for (auto& frame : history) frame = makeImage(format, extent, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        previousL1 = makeImage(VK_FORMAT_R16_SFLOAT, level1, work);
        currentL1 = makeImage(VK_FORMAT_R16_SFLOAT, level1, work);
        previousL2 = makeImage(VK_FORMAT_R16_SFLOAT, level2, work);
        currentL2 = makeImage(VK_FORMAT_R16_SFLOAT, level2, work);
        coarse = makeImage(VK_FORMAT_R16G16_SFLOAT, coarseBlocks, work);
        fine = makeImage(VK_FORMAT_R16G16_SFLOAT, fineBlocks, work);
        smooth = makeImage(VK_FORMAT_R16G16_SFLOAT, fineBlocks, work);
        output = makeImage(VK_FORMAT_R16G16B16A16_SFLOAT, extent, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);

        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = VK_FILTER_LINEAR;
        samplerInfo.minFilter = VK_FILTER_LINEAR;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.maxLod = 0.0f;
        check(NativeFunction<PFN_vkCreateSampler>(context, "vkCreateSampler")(context.device, &samplerInfo, nullptr, &sampler), "vkCreateSampler");

        const std::array<std::pair<std::string_view, std::string_view>, 5> programs{{
            {"frame generation luma", FRAME_GEN_LUMA_MSL}, {"frame generation coarse", FRAME_GEN_COARSE_MSL}, {"frame generation fine", FRAME_GEN_FINE_MSL},
            {"frame generation smooth", FRAME_GEN_SMOOTH_MSL}, {"frame generation interpolate", FRAME_GEN_INTERPOLATE_MSL}}};
        passes.reserve(programs.size());
        for (const auto& [name, msl] : programs) passes.emplace_back(context, Graphics::InternalComputeProgram{name, msl, {8, 8, 1}, Bindings, sizeof(PassConstants), {}});

        VkCommandPoolCreateInfo commandPoolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        commandPoolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        commandPoolInfo.queueFamilyIndex = context.queueFamily;
        check(NativeFunction<PFN_vkCreateCommandPool>(context, "vkCreateCommandPool")(context.device, &commandPoolInfo, nullptr, &commandPool), "vkCreateCommandPool");
        VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        commandInfo.commandPool = commandPool;
        commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        commandInfo.commandBufferCount = Ring;
        check(NativeFunction<PFN_vkAllocateCommandBuffers>(context, "vkAllocateCommandBuffers")(context.device, &commandInfo, commandBuffers.data()), "vkAllocateCommandBuffers");
        for (auto& fence : fences) {
            check(CreateFence(context, false, fence), "vkCreateFence");
        }
    } catch (...) {
        release();
        throw;
    }
}

FrameGenerator::~FrameGenerator() {
    release();
}

FrameGenerator::Image FrameGenerator::makeImage(VkFormat imageFormat, VkExtent2D imageExtent, VkImageUsageFlags usage) {
    Image made;
    made.extent = imageExtent;
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = imageFormat;
    info.extent = {imageExtent.width, imageExtent.height, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    check(NativeFunction<PFN_vkCreateImage>(context, "vkCreateImage")(context.device, &info, nullptr, &made.image), "vkCreateImage");
    try {
        VkMemoryRequirements requirements{};
        NativeFunction<PFN_vkGetImageMemoryRequirements>(context, "vkGetImageMemoryRequirements")(context.device, made.image, &requirements);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = context.MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        made.memory = Graphics::AllocateImageMemory(context, allocation, requirements.memoryTypeBits, "vkAllocateMemory frame generation", &made.memoryType);
        made.bytes = allocation.allocationSize;
        check(NativeFunction<PFN_vkBindImageMemory>(context, "vkBindImageMemory")(context.device, made.image, made.memory, 0), "vkBindImageMemory");
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = made.image;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = imageFormat;
        viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        check(NativeFunction<PFN_vkCreateImageView>(context, "vkCreateImageView")(context.device, &viewInfo, nullptr, &made.view), "vkCreateImageView");
    } catch (...) {
        destroy(made);
        throw;
    }
    return made;
}

void FrameGenerator::destroy(Image& image) noexcept {
    if (image.view != VK_NULL_HANDLE) NativeFunction<PFN_vkDestroyImageView>(context, "vkDestroyImageView")(context.device, image.view, nullptr);
    if (image.image != VK_NULL_HANDLE) NativeFunction<PFN_vkDestroyImage>(context, "vkDestroyImage")(context.device, image.image, nullptr);
    Graphics::ReleaseImageMemory(context, image.memory, image.bytes, image.memoryType);
    image = Image{};
}

void FrameGenerator::release() noexcept {
    for (std::size_t slot = 0; slot < Ring; ++slot) {
        if (submitted[slot] && fences[slot] != VK_NULL_HANDLE) WaitForFence(context, fences[slot]);
        submitted[slot] = false;
    }
    for (auto& fence : fences) {
        if (fence != VK_NULL_HANDLE) DestroyFence(context, fence);
        fence = VK_NULL_HANDLE;
    }
    if (commandPool != VK_NULL_HANDLE) NativeFunction<PFN_vkDestroyCommandPool>(context, "vkDestroyCommandPool")(context.device, commandPool, nullptr);
    commandPool = VK_NULL_HANDLE;
    commandBuffers = {};
    passes.clear();
    if (sampler != VK_NULL_HANDLE) NativeFunction<PFN_vkDestroySampler>(context, "vkDestroySampler")(context.device, sampler, nullptr);
    sampler = VK_NULL_HANDLE;
    for (auto& frame : history) destroy(frame);
    for (Image* image : {&previousL1, &currentL1, &previousL2, &currentL2, &coarse, &fine, &smooth, &output}) destroy(*image);
}

void FrameGenerator::transition(VkCommandBuffer commands, Image& image, VkImageLayout layout, VkPipelineStageFlags from, VkAccessFlags fromAccess, VkPipelineStageFlags to, VkAccessFlags toAccess) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = fromAccess;
    barrier.dstAccessMask = toAccess;
    barrier.oldLayout = image.layout;
    barrier.newLayout = layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    PipelineBarrierFunction(context)(commands, from, to, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    image.layout = layout;
}

void FrameGenerator::computeBarrier(VkCommandBuffer commands) {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    PipelineBarrier(context, commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, std::span<const VkMemoryBarrier>(&barrier, 1), {}, true);
}

void FrameGenerator::dispatch(VkCommandBuffer commands, Pass pass, const std::array<VkImageView, 3>& inputs, const Image& target, const std::array<std::int32_t, 8>& integers, float t) const {
    const PassConstants constants{integers, {t, 0.0f, 0.0f, 0.0f}};
    passes[pass].Bind(commands, std::array{Graphics::InternalBinding::SampledWith(inputs[0], sampler), Graphics::InternalBinding::SampledWith(inputs[1], sampler),
                                           Graphics::InternalBinding::SampledWith(inputs[2], sampler), Graphics::InternalBinding::StorageTexture(target.view)});
    passes[pass].Dispatch(commands, std::as_bytes(std::span(&constants, 1)), divideUp(target.extent.width, 8), divideUp(target.extent.height, 8), 1);
}

void FrameGenerator::RecordCapture(VkCommandBuffer commands, VkImage image) {
    const auto barrier = PipelineBarrierFunction(context);
    const std::uint32_t slot = newest ^ 1u;
    auto& frame = history[slot];
    VkImageMemoryBarrier source{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    source.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    source.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    source.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    source.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    source.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    source.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    source.image = image;
    source.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &source);
    // The generation that read this frame last ran before this command buffer on the same queue.
    transition(commands, frame, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT,
               VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageCopy copy{};
    copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.extent = {extent.width, extent.height, 1};
    CopyImage(context, commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, frame.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    source.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    source.dstAccessMask = 0;
    source.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    source.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &source);
    transition(commands, frame, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT);
    newest = slot;
    if (kept < 2) ++kept;
}

void FrameGenerator::RecordBetween(VkCommandBuffer commands, VkImage target) {
    if (kept < 2) throw std::logic_error("frame generation: a frame between needs two kept");
    for (Image* image : {&previousL1, &currentL1, &previousL2, &currentL2, &coarse, &fine, &smooth, &output}) {
        if (image->layout != VK_IMAGE_LAYOUT_GENERAL) {
            transition(commands, *image, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT,
                       VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT);
        }
    }
    // The last generation's reads of the work images ran before this one on the same queue.
    VkMemoryBarrier start{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    start.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    start.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    PipelineBarrier(context, commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, std::span<const VkMemoryBarrier>(&start, 1), {}, true);
    const auto previous = history[newest ^ 1u].view, current = history[newest].view;
    const auto w = static_cast<std::int32_t>(extent.width), h = static_cast<std::int32_t>(extent.height);
    const auto w1 = static_cast<std::int32_t>(level1.width), h1 = static_cast<std::int32_t>(level1.height);
    const auto w2 = static_cast<std::int32_t>(level2.width), h2 = static_cast<std::int32_t>(level2.height);
    const auto factor = static_cast<std::int32_t>(LevelFactor);
    dispatch(commands, Luma, {previous, previous, previous}, previousL1, {w1, h1, w, h, factor, 0, 0, 0}, 0.0f);
    dispatch(commands, Luma, {current, current, current}, currentL1, {w1, h1, w, h, factor, 0, 0, 0}, 0.0f);
    computeBarrier(commands);
    dispatch(commands, Luma, {previousL1.view, previousL1.view, previousL1.view}, previousL2, {w2, h2, w1, h1, factor, 0, 0, 0}, 0.0f);
    dispatch(commands, Luma, {currentL1.view, currentL1.view, currentL1.view}, currentL2, {w2, h2, w1, h1, factor, 0, 0, 0}, 0.0f);
    computeBarrier(commands);
    dispatch(commands, Coarse, {previousL2.view, currentL2.view, currentL2.view}, coarse, {static_cast<std::int32_t>(coarseBlocks.width), static_cast<std::int32_t>(coarseBlocks.height), w2, h2, CoarseBlock, CoarseRadius, 0, 0}, 0.0f);
    computeBarrier(commands);
    // A fine block covers FineBlock / LevelFactor coarse texels; CoarseBlock of those make a coarse block.
    const std::int32_t perCoarse = CoarseBlock * factor / FineBlock;
    dispatch(commands, Fine, {previousL1.view, currentL1.view, coarse.view}, fine, {static_cast<std::int32_t>(fineBlocks.width), static_cast<std::int32_t>(fineBlocks.height), w1, h1, FineBlock, FineRadius, factor, perCoarse}, static_cast<float>(LevelFactor));
    computeBarrier(commands);
    dispatch(commands, Smooth, {fine.view, fine.view, fine.view}, smooth, {static_cast<std::int32_t>(fineBlocks.width), static_cast<std::int32_t>(fineBlocks.height), 0, 0, 0, 0, 0, 0}, SmoothWithin);
    computeBarrier(commands);
    dispatch(commands, Interpolate, {previous, current, smooth.view}, output, {w, h, FineBlock * factor, 0, 0, 0, 0, 0}, 0.5f);
    transition(commands, output, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    Image swapchain{target, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED, extent, 0, 0};
    transition(commands, swapchain, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[1] = {w, h, 1};
    blit.dstOffsets[1] = {w, h, 1};
    BlitImage(context, commands, output.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
    transition(commands, swapchain, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0);
}

void FrameGenerator::recordNewest(VkCommandBuffer commands, VkImage target) {
    Image swapchain{target, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED, extent, 0, 0};
    transition(commands, swapchain, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    if (kept == 0) {
        const VkClearColorValue black{{0.0f, 0.0f, 0.0f, 1.0f}};
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        ClearColorImage(context, commands, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
    } else {
        auto& frame = history[newest];
        transition(commands, frame, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        VkImageCopy copy{};
        copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.extent = {extent.width, extent.height, 1};
        CopyImage(context, commands, frame.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        transition(commands, frame, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT);
    }
    transition(commands, swapchain, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0);
}

void FrameGenerator::SubmitNewest(VkQueue queue, VkImage target, VkSemaphore done) {
    const auto slot = cursor;
    cursor = (cursor + 1) % Ring;
    if (submitted[slot]) {
        check(WaitForFence(context, fences[slot]), "vkWaitForFences");
        submitted[slot] = false;
    }
    check(ResetFence(context, fences[slot]), "vkResetFences");
    auto commands = commandBuffers[slot];
    check(NativeFunction<PFN_vkResetCommandBuffer>(context, "vkResetCommandBuffer")(commands, 0), "vkResetCommandBuffer");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(NativeFunction<PFN_vkBeginCommandBuffer>(context, "vkBeginCommandBuffer")(commands, &begin), "vkBeginCommandBuffer");
    recordNewest(commands, target);
    check(NativeFunction<PFN_vkEndCommandBuffer>(context, "vkEndCommandBuffer")(commands), "vkEndCommandBuffer");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &commands;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &done;
    check(NativeFunction<PFN_vkQueueSubmit>(context, "vkQueueSubmit")(queue, 1, &submit, fences[slot]), "vkQueueSubmit");
    submitted[slot] = true;
}

}
