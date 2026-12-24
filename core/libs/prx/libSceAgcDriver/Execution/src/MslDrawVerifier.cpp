#include "prx/libSceAgcDriver/Execution/include/MslDrawVerifier.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"
#include "prx/libSceAgcDriver/Execution/include/MslReference.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include "prx/libSceAgcDriver/Graphics/include/DrawVerifier.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Pipeline.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"
#include "prx/libSceAgcDriver/Graphics/include/BufferPool.hpp"
#include "prx/libSceAgcDriver/Graphics/include/MemoryAccounting.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureDetiler.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace AgcDriver::Metal {

namespace {

using Graphics::Buffer;
using Graphics::CompiledShader;
using Graphics::Context;
using Graphics::DrawVerifier;
using Graphics::VerifiedRecording;
using Graphics::VerifiedDraw;

void Skip(const char* reason) {
    SkipReference(ReferenceKind::Draw, reason);
}

std::uint32_t AspectBytes(VkImage image, VkFormat format, VkImageAspectFlagBits aspect) {
    if (aspect == VK_IMAGE_ASPECT_STENCIL_BIT) return 1u;
    if (aspect == VK_IMAGE_ASPECT_DEPTH_BIT) return format == VK_FORMAT_D16_UNORM || format == VK_FORMAT_D16_UNORM_S8_UINT ? 2u : 4u;
    ImageShape shape;
    if (!VulkanOnMetalImageShape(image, shape)) return 0u;
    return shape.texelBytes;
}

bool HasDepth(VkFormat format) {
    return format == VK_FORMAT_D16_UNORM || format == VK_FORMAT_D32_SFLOAT || format == VK_FORMAT_D32_SFLOAT_S8_UINT || format == VK_FORMAT_X8_D24_UNORM_PACK32 || format == VK_FORMAT_D24_UNORM_S8_UINT || format == VK_FORMAT_D16_UNORM_S8_UINT;
}

bool HasStencilAspect(VkFormat format) {
    return format == VK_FORMAT_D32_SFLOAT_S8_UINT || format == VK_FORMAT_D24_UNORM_S8_UINT || format == VK_FORMAT_D16_UNORM_S8_UINT || format == VK_FORMAT_S8_UINT;
}

class SampleImage {
public:
    SampleImage(const Context& context, VkFormat format, VkExtent3D extent, std::uint32_t samples) : context(context) {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {extent.width, extent.height, 1u};
        info.mipLevels = 1u;
        info.arrayLayers = 1u;
        info.samples = static_cast<VkSampleCountFlagBits>(samples);
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        try {
            Graphics::Check(context.Function<PFN_vkCreateImage>("vkCreateImage")(context.device, &info, nullptr, &image), "vkCreateImage checked samples");
            VkMemoryRequirements requirements{};
            context.Function<PFN_vkGetImageMemoryRequirements>("vkGetImageMemoryRequirements")(context.device, image, &requirements);
            VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocation.allocationSize = requirements.size;
            allocation.memoryTypeIndex = context.MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            memory = Graphics::AllocateImageMemory(context, allocation, requirements.memoryTypeBits, "vkAllocateMemory checked samples");
            bytes = requirements.size;
            Graphics::Check(context.Function<PFN_vkBindImageMemory>("vkBindImageMemory")(context.device, image, memory, 0u), "vkBindImageMemory checked samples");
        } catch (...) {
            release();
            throw;
        }
    }
    ~SampleImage() { release(); }
    SampleImage(const SampleImage&) = delete;
    SampleImage& operator=(const SampleImage&) = delete;

    [[nodiscard]] VkImage Image() const { return image; }
    [[nodiscard]] std::uint64_t Bytes() const { return bytes; }

    [[nodiscard]] VkImageView View(VkFormat format, VkImageAspectFlagBits aspect) {
        views.reserve(views.size() + 1u);
        VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        info.image = image;
        info.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        info.format = format;
        info.subresourceRange = {static_cast<VkImageAspectFlags>(aspect), 0u, 1u, 0u, 1u};
        VkImageView view = VK_NULL_HANDLE;
        Graphics::Check(context.Function<PFN_vkCreateImageView>("vkCreateImageView")(context.device, &info, nullptr, &view), "vkCreateImageView checked samples");
        views.push_back(view);
        return view;
    }

private:
    void release() noexcept {
        for (const auto view : views) context.Function<PFN_vkDestroyImageView>("vkDestroyImageView")(context.device, view, nullptr);
        if (image != VK_NULL_HANDLE) context.Function<PFN_vkDestroyImage>("vkDestroyImage")(context.device, image, nullptr);
        if (memory != VK_NULL_HANDLE) Graphics::MemoryAccounting::Free(context, memory);
    }

    Context context;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    std::uint64_t bytes = 0;
    std::vector<VkImageView> views;
};

struct SampledAttachment {
    VkImageView view = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;
    VkImageAspectFlags aspects = 0;
    std::uint32_t layer = 0;
    VkExtent3D extent{};
    std::shared_ptr<SampleImage> before;
    std::shared_ptr<SampleImage> after;
};

struct Plane {
    VkImage image = VK_NULL_HANDLE;
    VkImageAspectFlagBits aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    std::uint32_t level = 0;
    std::uint32_t layer = 0;
    VkExtent2D extent{};
    VkDeviceSize offset = 0;
    VkDeviceSize bytes = 0;
    std::uint32_t samples = 1;
    VkFormat sampleFormat = VK_FORMAT_UNDEFINED;
    VkImageView beforeView = VK_NULL_HANDLE;
    VkImageView afterView = VK_NULL_HANDLE;
};

constexpr std::uint64_t HeldCopyLimit = std::uint64_t{4} << 30u;
std::atomic<std::uint64_t> heldCopyBytes{0};

struct Copies {
    Copies() = default;
    Copies(const Copies&) = delete;
    Copies& operator=(const Copies&) = delete;
    ~Copies() { heldCopyBytes.fetch_sub(held, std::memory_order_relaxed); }

    std::uint64_t held = 0;
    std::vector<Plane> planes;
    std::vector<SampledAttachment> sampled;
    std::shared_ptr<Buffer> pre;
    std::shared_ptr<const ReferenceLine> line;
    ReferenceRestore restore;
    std::shared_ptr<Buffer> msl;
    std::vector<std::uint64_t> modules;
};

void Barrier(const Context& context, VkCommandBuffer commands) {
    const VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
    context.Function<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier")(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
}

VkBufferImageCopy Region(const Plane& plane) {
    VkBufferImageCopy region{};
    region.bufferOffset = plane.offset;
    region.imageSubresource = {static_cast<VkImageAspectFlags>(plane.aspect), plane.level, plane.layer, 1};
    region.imageExtent = {plane.extent.width, plane.extent.height, 1};
    return region;
}

void CopySamples(const Context& context, VkCommandBuffer commands, VkImage source, std::uint32_t sourceLayer, VkImage destination, std::uint32_t destinationLayer, const SampledAttachment& attachment) {
    VkImageCopy region{};
    region.srcSubresource = {attachment.aspects, 0u, sourceLayer, 1u};
    region.dstSubresource = {attachment.aspects, 0u, destinationLayer, 1u};
    region.extent = {attachment.extent.width, attachment.extent.height, 1u};
    context.Function<PFN_vkCmdCopyImage>("vkCmdCopyImage")(commands, source, VK_IMAGE_LAYOUT_GENERAL, destination, VK_IMAGE_LAYOUT_GENERAL, 1u, &region);
}

void ToBuffer(const VerifiedDraw& draw, VerifiedRecording& recording, const Copies& copies, const Buffer& buffer) {
    const auto commands = recording.Commands();
    const bool first = &buffer == copies.pre.get();
    Barrier(draw.context, commands);
    for (const auto& attachment : copies.sampled) CopySamples(draw.context, commands, attachment.image, attachment.layer, (first ? attachment.before : attachment.after)->Image(), 0u, attachment);
    if (!copies.sampled.empty()) Barrier(draw.context, commands);
    for (const auto& plane : copies.planes) {
        if (plane.samples != 1u) {
            const auto elements = plane.extent.width * plane.extent.height * plane.samples;
            draw.context.detiler->DispatchMultisampleReadback(commands, plane.sampleFormat, buffer.Handle(), plane.offset, (plane.bytes + 3u) & ~VkDeviceSize{3u}, first ? plane.beforeView : plane.afterView, plane.extent.width, plane.extent.height, 1u, plane.samples, 0u, elements);
            continue;
        }
        const auto region = Region(plane);
        draw.context.Function<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer")(commands, plane.image, VK_IMAGE_LAYOUT_GENERAL, buffer.Handle(), 1, &region);
    }
    Barrier(draw.context, commands);
}

void FromBuffer(const VerifiedDraw& draw, VerifiedRecording& recording, const Copies& copies, const Buffer& buffer) {
    const auto commands = recording.Commands();
    for (const auto& attachment : copies.sampled) CopySamples(draw.context, commands, attachment.before->Image(), 0u, attachment.image, attachment.layer, attachment);
    for (const auto& plane : copies.planes) {
        if (plane.samples != 1u) continue;
        const auto region = Region(plane);
        draw.context.Function<PFN_vkCmdCopyBufferToImage>("vkCmdCopyBufferToImage")(commands, buffer.Handle(), plane.image, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
    }
    Barrier(draw.context, commands);
}

std::vector<ReferenceTarget> Targets(const Copies& copies) {
    std::vector<ReferenceTarget> targets;
    for (const auto& plane : copies.planes) targets.push_back({static_cast<std::size_t>(plane.offset), static_cast<std::size_t>(plane.bytes)});
    return targets;
}

bool Before(VerifiedDraw& draw, VerifiedRecording& recording) {
    if (!draw.writes.empty() || !draw.storageImages.empty()) {
        Skip("memory writes");
        return false;
    }
    if (draw.layers != 1u) {
        Skip("layers");
        return false;
    }
    auto copies = std::make_shared<Copies>();
    VkDeviceSize total = 0;
    for (const auto target : draw.attachments) {
        ViewImage view;
        if (!VulkanOnMetalViewImage(target, view)) {
            Skip("attachment without an image");
            return false;
        }
        const bool sampled = view.samples != 1u;
        ImageShape shape;
        if (sampled && ((view.samples != 2u && view.samples != 4u && view.samples != 8u) || view.range.baseMipLevel != 0u || draw.context.detiler == nullptr || !VulkanOnMetalImageShape(view.image, shape))) {
            Skip("sample count");
            return false;
        }
        const VkExtent2D extent{std::min(draw.extent.width, view.extent.width), std::min(draw.extent.height, view.extent.height)};
        std::vector<VkImageAspectFlagBits> aspects;
        if (HasDepth(view.format) || HasStencilAspect(view.format)) {
            if (HasDepth(view.format)) aspects.push_back(VK_IMAGE_ASPECT_DEPTH_BIT);
            if (HasStencilAspect(view.format)) aspects.push_back(VK_IMAGE_ASPECT_STENCIL_BIT);
        } else {
            aspects.push_back(VK_IMAGE_ASPECT_COLOR_BIT);
        }
        for (const auto aspect : aspects) {
            const auto bytes = sampled && aspect == VK_IMAGE_ASPECT_DEPTH_BIT ? 4u : AspectBytes(view.image, view.format, aspect);
            if (bytes == 0u || (sampled && Graphics::TextureDetiler::ImageElementFormat(bytes) == VK_FORMAT_UNDEFINED)) {
                Skip("attachment format");
                return false;
            }
            Plane plane;
            plane.image = view.image;
            plane.aspect = aspect;
            plane.level = view.range.baseMipLevel;
            plane.layer = view.range.baseArrayLayer;
            plane.extent = extent;
            plane.offset = total;
            plane.samples = view.samples;
            plane.bytes = VkDeviceSize{extent.width} * extent.height * view.samples * bytes;
            if (sampled) plane.sampleFormat = aspect == VK_IMAGE_ASPECT_DEPTH_BIT ? VK_FORMAT_D32_SFLOAT : Graphics::TextureDetiler::ImageElementFormat(bytes);
            total += (plane.bytes + 15u) & ~VkDeviceSize{15u};
            copies->planes.push_back(plane);
        }
        if (sampled) {
            SampledAttachment attachment;
            attachment.view = target;
            attachment.image = view.image;
            for (const auto aspect : aspects) attachment.aspects |= static_cast<VkImageAspectFlags>(aspect);
            attachment.layer = view.range.baseArrayLayer;
            attachment.extent = view.extent;
            copies->sampled.push_back(attachment);
        }
    }
    if (copies->planes.empty() || total == 0u) {
        Skip("no attachments");
        return false;
    }
    auto* reference = InstalledReferenceChecker();
    copies->line = reference->Next(ReferenceKind::Draw);
    if (copies->line == nullptr) return false;
    if (copies->sampled.empty()) copies->restore = reference->Restore(*copies->line, Targets(*copies));
    if (total > draw.context.limits.maxStorageBufferRange && !copies->sampled.empty()) throw std::runtime_error("the samples of a checked draw do not fit into one buffer");
    std::uint64_t sampleBytes = 0;
    for (auto& attachment : copies->sampled) {
        ImageShape shape;
        ViewImage view;
        if (!VulkanOnMetalImageShape(attachment.image, shape) || !VulkanOnMetalViewImage(attachment.view, view)) throw std::runtime_error("the image of a checked draw is gone");
        attachment.before = std::make_shared<SampleImage>(draw.context, shape.format, attachment.extent, view.samples);
        attachment.after = std::make_shared<SampleImage>(draw.context, shape.format, attachment.extent, view.samples);
        recording.Keep(attachment.before);
        recording.Keep(attachment.after);
        sampleBytes += attachment.before->Bytes() + attachment.after->Bytes();
        for (auto& candidate : copies->planes) {
            if (candidate.image != attachment.image || candidate.layer != attachment.layer) continue;
            const auto format = candidate.aspect == VK_IMAGE_ASPECT_COLOR_BIT ? candidate.sampleFormat : shape.format;
            candidate.beforeView = attachment.before->View(format, candidate.aspect);
            candidate.afterView = attachment.after->View(format, candidate.aspect);
        }
    }
    const auto usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | (copies->sampled.empty() ? 0u : VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    copies->pre = std::make_shared<Buffer>(draw.context, static_cast<std::size_t>(total), usage);
    copies->msl = std::make_shared<Buffer>(draw.context, static_cast<std::size_t>(total), usage);
    recording.Keep(copies->pre);
    recording.Keep(copies->msl);
    copies->held = total * (copies->restore.copies.empty() ? 2u : 3u) + sampleBytes;
    heldCopyBytes.fetch_add(copies->held, std::memory_order_relaxed);
    copies->modules = draw.modules;
    ToBuffer(draw, recording, *copies, *copies->pre);
    draw.state = copies;
    return true;
}

void CheckAgainstReference(const Copies& copies) {
    copies.pre->Invalidate();
    copies.msl->Invalidate();
    ReferenceRun run;
    run.kind = ReferenceKind::Draw;
    run.number = copies.line->number;
    run.modules = copies.modules;
    run.before = copies.pre->Bytes();
    run.metal = copies.msl->Bytes();
    run.targets = Targets(copies);
    InstalledReferenceChecker()->Check(*copies.line, run);
}

void After(VerifiedDraw& draw, VerifiedRecording& recording) {
    auto copies = std::static_pointer_cast<Copies>(draw.state);
    ToBuffer(draw, recording, *copies, *copies->msl);
    if (!copies->restore.copies.empty()) {
        const auto patched = RecordReferenceRestore(draw.context, recording.Commands(), copies->restore, *copies->pre, [&](std::shared_ptr<Buffer> buffer) { recording.Keep(std::move(buffer)); });
        Barrier(draw.context, recording.Commands());
        FromBuffer(draw, recording, *copies, *patched);
        copies->restore = {};
    }
    recording.OnComplete([copies] { CheckAgainstReference(*copies); });
}

bool Full() {
    return heldCopyBytes.load(std::memory_order_relaxed) >= HeldCopyLimit;
}

constexpr DrawVerifier Checker{&Before, &After, &Skip, &Full};

}

std::shared_ptr<Graphics::Buffer> RecordReferenceRestore(const Graphics::Context& context, VkCommandBuffer commands, const ReferenceRestore& restore, const Graphics::Buffer& before, const std::function<void(std::shared_ptr<Graphics::Buffer>)>& keep) {
    const auto usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    auto kept = std::make_shared<Graphics::Buffer>(context, restore.bytes.size(), usage);
    std::memcpy(kept->Bytes().data(), restore.bytes.data(), restore.bytes.size());
    auto patched = std::make_shared<Graphics::Buffer>(context, before.Size(), usage);
    const auto copy = context.Function<PFN_vkCmdCopyBuffer>("vkCmdCopyBuffer");
    const VkBufferCopy whole{0, 0, before.Size()};
    copy(commands, before.Handle(), patched->Handle(), 1, &whole);
    Barrier(context, commands);
    std::vector<VkBufferCopy> regions;
    for (const auto& part : restore.copies) regions.push_back({part.source, part.destination, part.bytes});
    copy(commands, kept->Handle(), patched->Handle(), static_cast<std::uint32_t>(regions.size()), regions.data());
    keep(kept);
    keep(patched);
    return patched;
}

void InstallMslDrawChecker() noexcept {
    Graphics::InstallDrawVerifier(&Checker);
}

}
