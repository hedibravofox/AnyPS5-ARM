#include "prx/libSceAgcDriver/Execution/include/MslDrawVerifier.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include "prx/libSceAgcDriver/Graphics/include/DrawVerifier.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Recorder.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"

#include <algorithm>
#include <array>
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
using Graphics::Recorder;
using Graphics::VerifiedDraw;

struct Counts {
    std::mutex mutex;
    std::uint64_t pipelines = 0;
    std::uint64_t verified = 0;
    std::uint64_t equal = 0;
    std::uint64_t differing = 0;
    std::uint64_t printed = 0;
    std::map<std::string, std::uint64_t> skipped;
    std::map<std::string, std::uint64_t> refusedTwins;
    std::uint64_t pixelPipelines = 0;
    std::set<std::uint64_t> programs;
    std::set<std::uint64_t> differingPrograms;
    std::chrono::steady_clock::time_point lastReport = std::chrono::steady_clock::now();
};

Counts& DrawCounts() {
    static auto& counts = *new Counts;
    return counts;
}

void Print(Counts& counts) {
    std::string skipped;
    for (const auto& [reason, count] : counts.skipped) skipped += " " + reason + " " + std::to_string(count) + ",";
    if (!skipped.empty()) skipped.pop_back();
    std::string refused;
    for (const auto& [reason, count] : counts.refusedTwins) refused += " " + reason + " " + std::to_string(count) + ",";
    if (!refused.empty()) refused.pop_back();
    std::fprintf(stderr, "[msl-verify] %llu draws of %zu programs compared: %llu equal, %llu differing (%zu programs); not compared:%s; %llu pipelines with an MSL twin (%llu with an MSL pixel function), twins not built:%s\n", static_cast<unsigned long long>(counts.verified), counts.programs.size(), static_cast<unsigned long long>(counts.equal), static_cast<unsigned long long>(counts.differing), counts.differingPrograms.size(), skipped.empty() ? " none" : skipped.c_str(), static_cast<unsigned long long>(counts.pipelines), static_cast<unsigned long long>(counts.pixelPipelines), refused.empty() ? " none" : refused.c_str());
}

void Report(Counts& counts) {
    const auto now = std::chrono::steady_clock::now();
    if (now - counts.lastReport < std::chrono::seconds(5)) return;
    counts.lastReport = now;
    Print(counts);
}

void Skip(const char* reason) {
    auto& counts = DrawCounts();
    std::lock_guard lock(counts.mutex);
    ++counts.skipped[reason];
    Report(counts);
}

void RefuseTwin(const std::string& reason) {
    auto& counts = DrawCounts();
    std::lock_guard lock(counts.mutex);
    ++counts.refusedTwins[reason];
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
    std::size_t attachment = 0;
    VkImage image = VK_NULL_HANDLE;
    VkImageAspectFlagBits aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    std::uint32_t level = 0;
    std::uint32_t layer = 0;
    VkExtent2D extent{};
    std::uint32_t texelBytes = 0;
    VkDeviceSize offset = 0;
    VkDeviceSize bytes = 0;
};

struct Copies {
    std::vector<Plane> planes;
    std::shared_ptr<Buffer> pre;
    std::shared_ptr<Buffer> twin;
    std::shared_ptr<Buffer> kept;
    std::uint64_t program = 0;
    std::vector<std::uint64_t> variants;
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

void ToBuffer(const VerifiedDraw& draw, Recorder& recorder, const Copies& copies, const Buffer& buffer) {
    const auto commands = recorder.Commands();
    Barrier(draw.context, commands);
    for (const auto& plane : copies.planes) {
        const auto region = Region(plane);
        draw.context.Function<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer")(commands, plane.image, VK_IMAGE_LAYOUT_GENERAL, buffer.Handle(), 1, &region);
    }
    Barrier(draw.context, commands);
}

void FromBuffer(const VerifiedDraw& draw, Recorder& recorder, const Copies& copies, const Buffer& buffer) {
    const auto commands = recorder.Commands();
    for (const auto& plane : copies.planes) {
        const auto region = Region(plane);
        draw.context.Function<PFN_vkCmdCopyBufferToImage>("vkCmdCopyBufferToImage")(commands, buffer.Handle(), plane.image, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
    }
    Barrier(draw.context, commands);
}

const CompiledShader* MslStage(std::span<const CompiledShader> shaders, ShaderRecompiler::ShaderStage stage) {
    for (const auto& shader : shaders) {
        if (shader.stage == stage && shader.program != nullptr && !shader.program->msl.empty()) return &shader;
    }
    return nullptr;
}

bool AnyWritten(const ShaderRecompiler::ElementFlags& written, std::uint32_t count) {
    for (std::uint32_t element = 0; element < count; ++element) {
        if (element >= written.size() || written[element]) return true;
    }
    return false;
}

bool MayWriteMemory(const CompiledShader& shader) {
    if (shader.program == nullptr) return false;
    if (shader.program->bdaWrites) return true;
    return std::ranges::any_of(shader.program->bindings, [](const ShaderRecompiler::DescriptorBinding& binding) {
        if (binding.readOnly) return false;
        switch (binding.kind) {
        case ShaderRecompiler::DescriptorKind::StorageImage:
            return AnyWritten(binding.imageWritten, binding.count);
        case ShaderRecompiler::DescriptorKind::StorageBuffer:
        case ShaderRecompiler::DescriptorKind::StorageTexelBuffer:
            return AnyWritten(binding.bufferWritten, binding.count);
        default:
            return false;
        }
    });
}

VkPipeline Twin(const Context& context, VkPipelineCache cache, const VkGraphicsPipelineCreateInfo& info, std::span<const CompiledShader> shaders) {
    const std::array<std::pair<VkShaderStageFlagBits, const CompiledShader*>, 2> replaced{{{VK_SHADER_STAGE_VERTEX_BIT, MslStage(shaders, ShaderRecompiler::ShaderStage::Vertex)}, {VK_SHADER_STAGE_FRAGMENT_BIT, MslStage(shaders, ShaderRecompiler::ShaderStage::Fragment)}}};
    if (replaced[0].second == nullptr && replaced[1].second == nullptr) return VK_NULL_HANDLE;
    const bool tessellated = info.pTessellationState != nullptr || std::any_of(info.pStages, info.pStages + info.stageCount, [](const VkPipelineShaderStageCreateInfo& stage) { return (stage.stage & (VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT | VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT)) != 0; });
    if (tessellated) {
        RefuseTwin("tessellated");
        return VK_NULL_HANDLE;
    }
    if (std::ranges::any_of(shaders, MayWriteMemory)) {
        RefuseTwin("a stage may write memory");
        return VK_NULL_HANDLE;
    }
    std::vector<VkPipelineShaderStageCreateInfo> stages(info.pStages, info.pStages + info.stageCount);
    std::vector<VkShaderModule> modules;
    const auto destroy = [&] {
        for (const auto module : modules) context.Function<PFN_vkDestroyShaderModule>("vkDestroyShaderModule")(context.device, module, nullptr);
    };
    std::string names;
    for (const auto& [bit, shader] : replaced) {
        if (shader == nullptr) continue;
        const auto found = std::ranges::find_if(stages, [bit](const VkPipelineShaderStageCreateInfo& stage) { return stage.stage == bit; });
        if (found == stages.end()) {
            destroy();
            RefuseTwin(bit == VK_SHADER_STAGE_VERTEX_BIT ? "no vertex stage" : "no fragment stage");
            return VK_NULL_HANDLE;
        }
        const auto words = shader->program->msl.Words();
        const VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, words.size() * sizeof(std::uint32_t), words.data()};
        VkShaderModule module = VK_NULL_HANDLE;
        if (context.Function<PFN_vkCreateShaderModule>("vkCreateShaderModule")(context.device, &moduleInfo, nullptr, &module) != VK_SUCCESS) {
            destroy();
            RefuseTwin("module");
            return VK_NULL_HANDLE;
        }
        modules.push_back(module);
        found->module = module;
        char name[64];
        std::snprintf(name, sizeof(name), "%s%s program 0x%llx", names.empty() ? "" : " and ", bit == VK_SHADER_STAGE_VERTEX_BIT ? "vertex" : "pixel", static_cast<unsigned long long>(shader->program->variantId));
        names += name;
    }
    auto twinInfo = info;
    twinInfo.stageCount = static_cast<std::uint32_t>(stages.size());
    twinInfo.pStages = stages.data();
    VkPipeline pipeline = VK_NULL_HANDLE;
    try {
        if (context.Function<PFN_vkCreateGraphicsPipelines>("vkCreateGraphicsPipelines")(context.device, cache, 1, &twinInfo, nullptr, &pipeline) != VK_SUCCESS) {
            pipeline = VK_NULL_HANDLE;
            RefuseTwin("pipeline creation failed");
        }
    } catch (const std::exception& error) {
        pipeline = VK_NULL_HANDLE;
        RefuseTwin("pipeline creation failed");
        auto& counts = DrawCounts();
        std::lock_guard lock(counts.mutex);
        if (counts.printed < 20u) {
            ++counts.printed;
            std::fprintf(stderr, "[msl-verify] %s: the MSL twin pipeline was not built: %s\n", names.c_str(), error.what());
        }
    }
    destroy();
    if (pipeline != VK_NULL_HANDLE) {
        auto& counts = DrawCounts();
        std::lock_guard lock(counts.mutex);
        ++counts.pipelines;
        if (replaced[1].second != nullptr) ++counts.pixelPipelines;
    }
    return pipeline;
}

bool Before(VerifiedDraw& draw, Recorder& recorder) {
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
    for (std::size_t index = 0; index < draw.attachments.size(); ++index) {
        ViewImage view;
        if (!VulkanOnMetalViewImage(draw.attachments[index], view)) {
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
            plane.attachment = index;
            plane.image = view.image;
            plane.aspect = aspect;
            plane.level = view.range.baseMipLevel;
            plane.layer = view.range.baseArrayLayer;
            plane.extent = extent;
            plane.texelBytes = bytes;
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
    const auto usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    copies->pre = std::make_shared<Buffer>(draw.context, static_cast<std::size_t>(total), usage);
    copies->twin = std::make_shared<Buffer>(draw.context, static_cast<std::size_t>(total), usage);
    copies->kept = std::make_shared<Buffer>(draw.context, static_cast<std::size_t>(total), usage);
    recorder.Keep(copies->pre);
    recorder.Keep(copies->twin);
    recorder.Keep(copies->kept);
    copies->variants = draw.variants;
    copies->program = draw.variants.empty() ? 0u : draw.variants.front();
    ToBuffer(draw, recorder, *copies, *copies->pre);
    draw.state = copies;
    return true;
}

void Between(VerifiedDraw& draw, Recorder& recorder) {
    auto& copies = *static_cast<Copies*>(draw.state.get());
    ToBuffer(draw, recorder, copies, *copies.twin);
    FromBuffer(draw, recorder, copies, *copies.pre);
}

void Compare(const std::shared_ptr<Copies>& copies) {
    copies->twin->Invalidate();
    copies->kept->Invalidate();
    const auto twin = copies->twin->Bytes();
    const auto kept = copies->kept->Bytes();
    struct Difference {
        const Plane* plane;
        std::uint64_t texels;
        std::uint64_t first;
    };
    std::vector<Difference> differences;
    for (const auto& plane : copies->planes) {
        const auto a = twin.subspan(static_cast<std::size_t>(plane.offset), static_cast<std::size_t>(plane.bytes));
        const auto b = kept.subspan(static_cast<std::size_t>(plane.offset), static_cast<std::size_t>(plane.bytes));
        if (std::memcmp(a.data(), b.data(), a.size()) == 0) continue;
        std::uint64_t texels = 0;
        std::uint64_t first = ~std::uint64_t{0};
        for (std::size_t texel = 0; texel * plane.texelBytes < a.size(); ++texel) {
            if (std::memcmp(a.data() + texel * plane.texelBytes, b.data() + texel * plane.texelBytes, plane.texelBytes) == 0) continue;
            ++texels;
            if (first == ~std::uint64_t{0}) first = texel;
        }
        differences.push_back({&plane, texels, first});
    }
    auto& counts = DrawCounts();
    std::lock_guard lock(counts.mutex);
    ++counts.verified;
    counts.programs.insert(copies->program);
    if (differences.empty()) {
        ++counts.equal;
    } else {
        ++counts.differing;
        counts.differingPrograms.insert(copies->program);
        for (const auto& difference : differences) {
            if (counts.printed >= 20u) break;
            ++counts.printed;
            const auto& plane = *difference.plane;
            const auto x = static_cast<std::uint32_t>(difference.first % plane.extent.width);
            const auto y = static_cast<std::uint32_t>(difference.first / plane.extent.width);
            std::uint32_t spirv = 0;
            std::uint32_t msl = 0;
            const auto at = static_cast<std::size_t>(plane.offset + difference.first * plane.texelBytes);
            std::memcpy(&spirv, kept.data() + at, std::min<std::size_t>(plane.texelBytes, sizeof(spirv)));
            std::memcpy(&msl, twin.data() + at, std::min<std::size_t>(plane.texelBytes, sizeof(msl)));
            const char* aspect = plane.aspect == VK_IMAGE_ASPECT_DEPTH_BIT ? "depth" : plane.aspect == VK_IMAGE_ASPECT_STENCIL_BIT ? "stencil" : "colour";
            std::string programs;
            for (const auto variant : copies->variants) {
                char text[24];
                std::snprintf(text, sizeof(text), "%s0x%llx", programs.empty() ? "" : ", ", static_cast<unsigned long long>(variant));
                programs += text;
            }
            std::fprintf(stderr, "[msl-verify] draw of programs %s: attachment %zu (%s, %ux%u) differs in %llu texels; first at (%u, %u): SPIR-V 0x%08x, MSL 0x%08x\n", programs.c_str(), plane.attachment, aspect, plane.extent.width, plane.extent.height, static_cast<unsigned long long>(difference.texels), x, y, spirv, msl);
        }
    }
    Report(counts);
}

void After(VerifiedDraw& draw, Recorder& recorder) {
    auto copies = std::static_pointer_cast<Copies>(draw.state);
    ToBuffer(draw, recorder, *copies, *copies->kept);
    recorder.OnComplete([copies] { Compare(copies); });
}

constexpr DrawVerifier Verifier{&Twin, &Before, &Between, &After, &Skip};

}

void InstallMslDrawVerifier() noexcept {
    if (Graphics::InstalledDrawVerifier() != nullptr) return;
    static const bool registered = [] {
        std::atexit([] {
            auto& counts = DrawCounts();
            std::lock_guard lock(counts.mutex);
            Print(counts);
        });
        return true;
    }();
    static_cast<void>(registered);
    Graphics::InstallDrawVerifier(&Verifier);
}

}
