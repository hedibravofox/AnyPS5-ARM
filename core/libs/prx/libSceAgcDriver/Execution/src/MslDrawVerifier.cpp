#include "prx/libSceAgcDriver/Execution/include/MslDrawVerifier.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"
#include "prx/libSceAgcDriver/Execution/include/MslReference.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include "prx/libSceAgcDriver/Graphics/include/DrawVerifier.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Pipeline.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"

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

struct Plane {
    VkImage image = VK_NULL_HANDLE;
    VkImageAspectFlagBits aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    std::uint32_t level = 0;
    std::uint32_t layer = 0;
    VkExtent2D extent{};
    VkDeviceSize offset = 0;
    VkDeviceSize bytes = 0;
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

void ToBuffer(const VerifiedDraw& draw, VerifiedRecording& recording, const Copies& copies, const Buffer& buffer) {
    const auto commands = recording.Commands();
    Barrier(draw.context, commands);
    for (const auto& plane : copies.planes) {
        const auto region = Region(plane);
        draw.context.Function<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer")(commands, plane.image, VK_IMAGE_LAYOUT_GENERAL, buffer.Handle(), 1, &region);
    }
    Barrier(draw.context, commands);
}

void FromBuffer(const VerifiedDraw& draw, VerifiedRecording& recording, const Copies& copies, const Buffer& buffer) {
    const auto commands = recording.Commands();
    for (const auto& plane : copies.planes) {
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
    if (draw.samples != 1u) {
        Skip("multisampled");
        return false;
    }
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
    for (const auto attachment : draw.attachments) {
        ViewImage view;
        if (!VulkanOnMetalViewImage(attachment, view)) {
            Skip("attachment without an image");
            return false;
        }
        if (view.samples != 1u) {
            Skip("multisampled");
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
            const auto bytes = AspectBytes(view.image, view.format, aspect);
            if (bytes == 0u) {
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
            plane.bytes = VkDeviceSize{extent.width} * extent.height * bytes;
            total += (plane.bytes + 15u) & ~VkDeviceSize{15u};
            copies->planes.push_back(plane);
        }
    }
    if (copies->planes.empty() || total == 0u) {
        Skip("no attachments");
        return false;
    }
    auto* reference = InstalledReferenceChecker();
    copies->line = reference->Next(ReferenceKind::Draw);
    if (copies->line == nullptr) return false;
    copies->restore = reference->Restore(*copies->line, Targets(*copies));
    const auto usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    copies->pre = std::make_shared<Buffer>(draw.context, static_cast<std::size_t>(total), usage);
    copies->msl = std::make_shared<Buffer>(draw.context, static_cast<std::size_t>(total), usage);
    recording.Keep(copies->pre);
    recording.Keep(copies->msl);
    copies->held = total * (copies->restore.copies.empty() ? 2u : 3u);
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
