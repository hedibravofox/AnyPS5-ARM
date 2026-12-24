#include "prx/libSceAgcDriver/Execution/include/MetalCompute.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalRender.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"
#include "MslBackend/MslEmitter.hpp"
#include "VulkanTestDevice.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace AgcDriver {

struct VulkanDeviceTestAccess {
    static Graphics::Context ContextOf(const VulkanDevice& device) { return device.graphicsContext(); }
};

}

namespace {

using namespace AgcDriver::Graphics;
using AgcDriver::Metal::PassTarget;
using AgcDriver::Metal::PassTargets;

constexpr std::uint32_t Side = 8;
constexpr std::uint32_t Pixels = Side * Side;

constexpr char CoverSource[] = R"(#include <metal_stdlib>
using namespace metal;

struct Corner {
    float4 position [[position]];
};

vertex Corner cover(uint corner [[vertex_id]]) {
    Corner out;
    out.position = float4(corner == 1u ? 3.0 : -1.0, corner == 2u ? 3.0 : -1.0, 0.0, 1.0);
    return out;
}
)";

constexpr char RedSource[] = R"(#include <metal_stdlib>
using namespace metal;

fragment float4 red() {
    return float4(1.0, 0.0, 0.0, 1.0);
}
)";

constexpr char NothingSource[] = R"(#include <metal_stdlib>
using namespace metal;

fragment void nothing() {
}
)";

VkClearValue Color(float red, float green, float blue, float alpha) {
    VkClearValue value{};
    value.color = {{red, green, blue, alpha}};
    return value;
}

VkClearValue Depth(float depth, std::uint32_t stencil) {
    VkClearValue value{};
    value.depthStencil = {depth, stencil};
    return value;
}

struct Target {
    Target(const Context& context, VkFormat format, VkImageAspectFlags aspect, std::uint32_t samples = 1, std::uint32_t layers = 1) : context(context), format(format), aspect(aspect), samples(samples), layers(layers) {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {Side, Side, 1};
        info.mipLevels = 1;
        info.arrayLayers = layers;
        info.samples = static_cast<VkSampleCountFlagBits>(samples);
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | ((aspect & VK_IMAGE_ASPECT_COLOR_BIT) != 0 ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
        Check(context.Function<PFN_vkCreateImage>("vkCreateImage")(context.device, &info, nullptr, &image), "vkCreateImage pass target");
        VkMemoryRequirements requirements{};
        context.Function<PFN_vkGetImageMemoryRequirements>("vkGetImageMemoryRequirements")(context.device, image, &requirements);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = static_cast<std::uint32_t>(std::countr_zero(requirements.memoryTypeBits));
        Check(context.Function<PFN_vkAllocateMemory>("vkAllocateMemory")(context.device, &allocation, nullptr, &memory), "vkAllocateMemory pass target");
        Check(context.Function<PFN_vkBindImageMemory>("vkBindImageMemory")(context.device, image, memory, 0), "vkBindImageMemory pass target");
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = image;
        viewInfo.viewType = layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = format;
        viewInfo.subresourceRange = {aspect, 0, 1, 0, layers};
        Check(context.Function<PFN_vkCreateImageView>("vkCreateImageView")(context.device, &viewInfo, nullptr, &view), "vkCreateImageView pass target");
    }
    ~Target() {
        context.Function<PFN_vkDestroyImageView>("vkDestroyImageView")(context.device, view, nullptr);
        context.Function<PFN_vkDestroyImage>("vkDestroyImage")(context.device, image, nullptr);
        context.Function<PFN_vkFreeMemory>("vkFreeMemory")(context.device, memory, nullptr);
    }
    Target(const Target&) = delete;
    Target& operator=(const Target&) = delete;

    Context context;
    VkFormat format;
    VkImageAspectFlags aspect;
    std::uint32_t samples;
    std::uint32_t layers;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
};

struct Slot {
    const Target* target = nullptr;
    VkAttachmentLoadOp load = VK_ATTACHMENT_LOAD_OP_LOAD;
    VkAttachmentStoreOp store = VK_ATTACHMENT_STORE_OP_STORE;
    VkClearValue clear{};
    const Target* resolve = nullptr;
};

struct Pass {
    std::vector<Slot> colors;
    Slot depth;
    VkAttachmentLoadOp stencilLoad = VK_ATTACHMENT_LOAD_OP_LOAD;
    std::uint32_t layers = 1;
};

class Route {
public:
    Route(const Context& context, bool described) : context(context), described(described) {
        const VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        Check(context.Function<PFN_vkCreatePipelineLayout>("vkCreatePipelineLayout")(context.device, &info, nullptr, &layout), "vkCreatePipelineLayout pass targets");
    }
    ~Route() {
        for (const auto pipeline : pipelines) context.Function<PFN_vkDestroyPipeline>("vkDestroyPipeline")(context.device, pipeline, nullptr);
        for (const auto framebuffer : framebuffers) context.Function<PFN_vkDestroyFramebuffer>("vkDestroyFramebuffer")(context.device, framebuffer, nullptr);
        for (const auto pass : passes) context.Function<PFN_vkDestroyRenderPass>("vkDestroyRenderPass")(context.device, pass, nullptr);
        context.Function<PFN_vkDestroyPipelineLayout>("vkDestroyPipelineLayout")(context.device, layout, nullptr);
    }
    Route(const Route&) = delete;
    Route& operator=(const Route&) = delete;

    void Begin(VkCommandBuffer commands, const Pass& pass) {
        if (described) {
            std::vector<PassTarget> colors;
            for (const auto& slot : pass.colors) colors.push_back(Described(slot));
            PassTargets targets;
            targets.width = Side;
            targets.height = Side;
            targets.layers = pass.layers;
            targets.samples = SamplesOf(pass);
            targets.colors = colors;
            targets.depth = Described(pass.depth);
            targets.stencilLoad = pass.stencilLoad;
            AgcDriver::Metal::BeginPass(commands, targets, VK_SUBPASS_CONTENTS_INLINE);
            return;
        }
        const auto renderPass = RenderPassOf(pass);
        std::vector<VkImageView> views;
        std::vector<VkClearValue> clears;
        const auto attach = [&](const Slot& slot) {
            if (slot.target == nullptr) return;
            views.push_back(slot.target->view);
            clears.push_back(slot.clear);
            if (slot.resolve == nullptr) return;
            views.push_back(slot.resolve->view);
            clears.push_back({});
        };
        for (const auto& slot : pass.colors) attach(slot);
        attach(pass.depth);
        VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        info.renderPass = renderPass;
        info.attachmentCount = static_cast<std::uint32_t>(views.size());
        info.pAttachments = views.data();
        info.width = Side;
        info.height = Side;
        info.layers = pass.layers;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        Check(context.Function<PFN_vkCreateFramebuffer>("vkCreateFramebuffer")(context.device, &info, nullptr, &framebuffer), "vkCreateFramebuffer pass targets");
        framebuffers.push_back(framebuffer);
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        begin.renderPass = renderPass;
        begin.framebuffer = framebuffer;
        begin.renderArea = {{0, 0}, {Side, Side}};
        begin.clearValueCount = static_cast<std::uint32_t>(clears.size());
        begin.pClearValues = clears.data();
        AgcDriver::Metal::BeginRenderPass(commands, begin, VK_SUBPASS_CONTENTS_INLINE);
    }

    void DrawLeftHalf(VkCommandBuffer commands, const Pass& pass, const char* source, const char* entryPoint, std::uint32_t samples) {
        const std::array words{Module(CoverSource, "cover"), Module(source, entryPoint)};
        std::array<VkShaderModule, 2> modules{};
        for (std::size_t i = 0; i < modules.size(); ++i) {
            VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            info.codeSize = words[i].size() * sizeof(std::uint32_t);
            info.pCode = words[i].data();
            Check(context.Function<PFN_vkCreateShaderModule>("vkCreateShaderModule")(context.device, &info, nullptr, &modules[i]), "vkCreateShaderModule pass targets");
        }
        std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, modules[0], "cover", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, modules[1], entryPoint, nullptr};
        VkPipelineColorBlendAttachmentState written{};
        written.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        const std::vector<VkPipelineColorBlendAttachmentState> blends(pass.colors.size(), written);
        VkPipelineColorBlendStateCreateInfo blending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blending.attachmentCount = static_cast<std::uint32_t>(blends.size());
        blending.pAttachments = blends.data();
        VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples = static_cast<VkSampleCountFlagBits>(samples);
        const VkViewport viewport{0.0f, 0.0f, static_cast<float>(Side), static_cast<float>(Side), 0.0f, 1.0f};
        const VkRect2D scissor{{0, 0}, {Side / 2, Side}};
        VkPipelineViewportStateCreateInfo viewports{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewports.viewportCount = 1;
        viewports.pViewports = &viewport;
        viewports.scissorCount = 1;
        viewports.pScissors = &scissor;
        std::vector<VkFormat> formats;
        for (const auto& slot : pass.colors) formats.push_back(slot.target == nullptr ? VK_FORMAT_UNDEFINED : slot.target->format);
        VkPipelineRenderingCreateInfoKHR rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR};
        rendering.colorAttachmentCount = static_cast<std::uint32_t>(formats.size());
        rendering.pColorAttachmentFormats = formats.data();
        if (pass.depth.target != nullptr) rendering.depthAttachmentFormat = pass.depth.target->format;
        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        if (described) info.pNext = &rendering;
        else info.renderPass = RenderPassOf(pass);
        info.stageCount = static_cast<std::uint32_t>(stages.size());
        info.pStages = stages.data();
        info.pViewportState = &viewports;
        info.pMultisampleState = &multisample;
        info.pColorBlendState = &blending;
        info.layout = layout;
        VkPipeline pipeline = VK_NULL_HANDLE;
        Check(context.Function<PFN_vkCreateGraphicsPipelines>("vkCreateGraphicsPipelines")(context.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline), "vkCreateGraphicsPipelines pass targets");
        pipelines.push_back(pipeline);
        for (const auto module : modules) context.Function<PFN_vkDestroyShaderModule>("vkDestroyShaderModule")(context.device, module, nullptr);
        AgcDriver::Metal::BindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        AgcDriver::Metal::Draw(commands, 3, 1, 0, 0);
    }

private:
    static PassTarget Described(const Slot& slot) {
        if (slot.target == nullptr) return {};
        return {slot.target->view, slot.target->format, slot.load, slot.store, slot.clear, slot.resolve != nullptr ? slot.resolve->view : VK_NULL_HANDLE};
    }

    static std::uint32_t SamplesOf(const Pass& pass) {
        for (const auto& slot : pass.colors) if (slot.target != nullptr) return slot.target->samples;
        return pass.depth.target != nullptr ? pass.depth.target->samples : 1u;
    }

    static std::vector<std::uint32_t> Module(const char* source, const char* entryPoint) {
        ShaderRecompiler::MslProgram program;
        program.source = source;
        program.entryPoint = entryPoint;
        program.storesMemory = false;
        return ShaderRecompiler::PackMslModuleWords(program);
    }

    VkRenderPass RenderPassOf(const Pass& pass) {
        std::vector<VkAttachmentDescription> attachments;
        const auto add = [&](const Slot& slot, const Target& target, VkAttachmentLoadOp load, VkAttachmentStoreOp store) {
            VkAttachmentDescription made{};
            made.format = target.format;
            made.samples = static_cast<VkSampleCountFlagBits>(target.samples);
            made.loadOp = load;
            made.storeOp = store;
            made.stencilLoadOp = &slot == &pass.depth ? pass.stencilLoad : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            made.stencilStoreOp = &slot == &pass.depth ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
            made.initialLayout = VK_IMAGE_LAYOUT_GENERAL;
            made.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
            attachments.push_back(made);
            return VkAttachmentReference{static_cast<std::uint32_t>(attachments.size() - 1), VK_IMAGE_LAYOUT_GENERAL};
        };
        const VkAttachmentReference unused{VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_UNDEFINED};
        std::vector<VkAttachmentReference> colors;
        std::vector<VkAttachmentReference> resolves;
        for (const auto& slot : pass.colors) {
            colors.push_back(slot.target == nullptr ? unused : add(slot, *slot.target, slot.load, slot.store));
            resolves.push_back(slot.resolve == nullptr ? unused : add(slot, *slot.resolve, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE));
        }
        const auto depth = pass.depth.target == nullptr ? unused : add(pass.depth, *pass.depth.target, pass.depth.load, pass.depth.store);
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = static_cast<std::uint32_t>(colors.size());
        subpass.pColorAttachments = colors.data();
        subpass.pResolveAttachments = resolves.data();
        if (pass.depth.target != nullptr) subpass.pDepthStencilAttachment = &depth;
        VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        info.attachmentCount = static_cast<std::uint32_t>(attachments.size());
        info.pAttachments = attachments.data();
        info.subpassCount = 1;
        info.pSubpasses = &subpass;
        VkRenderPass made = VK_NULL_HANDLE;
        Check(context.Function<PFN_vkCreateRenderPass>("vkCreateRenderPass")(context.device, &info, nullptr, &made), "vkCreateRenderPass pass targets");
        passes.push_back(made);
        return made;
    }

    Context context;
    bool described;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    std::vector<VkRenderPass> passes;
    std::vector<VkFramebuffer> framebuffers;
    std::vector<VkPipeline> pipelines;
};

std::vector<std::uint32_t> Read(const Context& context, CommandBatch& batch, Buffer& buffer, const Target& target, VkImageAspectFlags aspect) {
    const std::size_t texel = aspect == VK_IMAGE_ASPECT_STENCIL_BIT ? 1 : 4;
    RecordMemoryBarrier(context, batch.Handle(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource = {aspect, 0, 0, target.layers};
    region.imageExtent = {Side, Side, 1};
    context.Function<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer")(batch.Handle(), target.image, VK_IMAGE_LAYOUT_GENERAL, buffer.Handle(), 1, &region);
    batch.SubmitAndWait();
    buffer.Invalidate();
    std::vector<std::uint32_t> values(static_cast<std::size_t>(Pixels) * target.layers);
    for (std::size_t i = 0; i < values.size(); ++i) std::memcpy(&values[i], buffer.Bytes().data() + i * texel, texel);
    return values;
}

void Uniform(const std::vector<std::uint32_t>& values, std::uint32_t expected, const std::string& what) {
    for (std::size_t i = 0; i < values.size(); ++i) Require(values[i] == expected, what + ": texel " + std::to_string(i) + " is " + std::to_string(values[i]) + ", not " + std::to_string(expected));
}

void Run(const Context& context, bool described) {
    const std::string name = described ? "described pass, " : "render pass object, ";
    constexpr std::uint32_t Red = 0xff0000ffu;
    constexpr std::uint32_t Blue = 0xffff0000u;
    Buffer buffer(context, static_cast<std::size_t>(Pixels) * 2 * sizeof(std::uint32_t), VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    Route route(context, described);
    const auto end = [](const CommandBatch& batch) { AgcDriver::Metal::EndRenderPass(batch.Handle()); };
    {
        const Target target(context, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, 1, 2);
        CommandBatch batch(context);
        route.Begin(batch.Handle(), {{{&target, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, Color(0, 0, 1, 1)}}, {}, VK_ATTACHMENT_LOAD_OP_LOAD, 2});
        end(batch);
        Uniform(Read(context, batch, buffer, target, VK_IMAGE_ASPECT_COLOR_BIT), Blue, name + "clear of two layers");
    }
    {
        const Target target(context, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT);
        CommandBatch batch(context);
        route.Begin(batch.Handle(), {{{&target, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, Color(0, 0, 1, 1)}}});
        end(batch);
        const Pass kept{{{&target}}};
        route.Begin(batch.Handle(), kept);
        route.DrawLeftHalf(batch.Handle(), kept, RedSource, "red", 1);
        end(batch);
        const auto values = Read(context, batch, buffer, target, VK_IMAGE_ASPECT_COLOR_BIT);
        for (std::uint32_t i = 0; i < Pixels; ++i) Require(values[i] == (i % Side < Side / 2 ? Red : Blue), name + "draw over loaded texels: texel " + std::to_string(i) + " is " + std::to_string(values[i]));
    }
    {
        const Target samples(context, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, 4);
        const Target resolved(context, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT);
        CommandBatch batch(context);
        const Pass pass{{{&samples, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE, Color(0, 0, 1, 1), &resolved}}};
        route.Begin(batch.Handle(), pass);
        route.DrawLeftHalf(batch.Handle(), pass, RedSource, "red", 4);
        end(batch);
        const auto values = Read(context, batch, buffer, resolved, VK_IMAGE_ASPECT_COLOR_BIT);
        for (std::uint32_t i = 0; i < Pixels; ++i) Require(values[i] == (i % Side < Side / 2 ? Red : Blue), name + "resolve: texel " + std::to_string(i) + " is " + std::to_string(values[i]));
    }
    {
        const Target target(context, VK_FORMAT_R32_UINT, VK_IMAGE_ASPECT_COLOR_BIT);
        VkClearValue value{};
        value.color.uint32[0] = 0xdeadbeefu;
        CommandBatch batch(context);
        route.Begin(batch.Handle(), {{{}, {&target, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, value}}});
        end(batch);
        Uniform(Read(context, batch, buffer, target, VK_IMAGE_ASPECT_COLOR_BIT), 0xdeadbeefu, name + "integer clear of the second target");
    }
    {
        const Target target(context, VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT);
        CommandBatch batch(context);
        route.Begin(batch.Handle(), {{}, {&target, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, Depth(0.25f, 0)}});
        end(batch);
        Uniform(Read(context, batch, buffer, target, VK_IMAGE_ASPECT_DEPTH_BIT), std::bit_cast<std::uint32_t>(0.25f), name + "depth clear");
    }
    {
        const Target target(context, VK_FORMAT_S8_UINT, VK_IMAGE_ASPECT_STENCIL_BIT);
        CommandBatch batch(context);
        route.Begin(batch.Handle(), {{}, {&target, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, Depth(0.0f, 9)}, VK_ATTACHMENT_LOAD_OP_CLEAR});
        end(batch);
        Uniform(Read(context, batch, buffer, target, VK_IMAGE_ASPECT_STENCIL_BIT), 9u, name + "stencil clear");
    }
    for (const auto aspect : {VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_ASPECT_STENCIL_BIT}) {
        const Target target(context, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
        CommandBatch batch(context);
        route.Begin(batch.Handle(), {{}, {&target, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, Depth(0.5f, 3)}, VK_ATTACHMENT_LOAD_OP_CLEAR});
        end(batch);
        route.Begin(batch.Handle(), {{}, {&target, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE, Depth(0.75f, 7)}, VK_ATTACHMENT_LOAD_OP_CLEAR});
        end(batch);
        const bool depth = aspect == VK_IMAGE_ASPECT_DEPTH_BIT;
        Uniform(Read(context, batch, buffer, target, aspect), depth ? std::bit_cast<std::uint32_t>(0.5f) : 7u, name + (depth ? "depth kept beside a stencil clear" : "stencil clear beside kept depth"));
    }
    {
        CommandBatch batch(context);
        const Pass bare;
        route.Begin(batch.Handle(), bare);
        route.DrawLeftHalf(batch.Handle(), bare, NothingSource, "nothing", 4);
        end(batch);
        batch.SubmitAndWait();
    }
    std::printf("%spassed\n", name.c_str());
}

void Refusals(const Context& context) {
    const Target samples(context, VK_FORMAT_R32_UINT, VK_IMAGE_ASPECT_COLOR_BIT, 4);
    const Target resolved(context, VK_FORMAT_R32_UINT, VK_IMAGE_ASPECT_COLOR_BIT);
    const std::array color{PassTarget{samples.view, samples.format, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, {}, resolved.view}};
    PassTargets targets;
    targets.width = Side;
    targets.height = Side;
    targets.samples = 4;
    targets.colors = color;
    CommandBatch batch(context);
    bool refused = false;
    try {
        AgcDriver::Metal::BeginPass(batch.Handle(), targets, VK_SUBPASS_CONTENTS_INLINE);
    } catch (const std::runtime_error&) {
        refused = true;
    }
    Require(refused, "a described pass resolved an integer target");
    batch.SubmitAndWait();
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (device == nullptr) return VulkanTestSkipped;
        const auto context = AgcDriver::VulkanDeviceTestAccess::ContextOf(*device);
        Run(context, false);
        Run(context, true);
        Refusals(context);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
