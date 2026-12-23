#include "prx/libSceAgcDriver/Graphics/include/InternalShader.hpp"
#include "prx/libSceAgcDriver/Graphics/include/RenderCommands.hpp"
#include "prx/libSceAgcDriver/Graphics/include/ComputeCommands.hpp"
#include "prx/libSceAgcDriver/Graphics/include/NativeFunctions.hpp"
#include "prx/libSceAgcDriver/Graphics/include/FirstSampleCopy.hpp"
#include "prx/libSceAgcDriver/Graphics/include/BufferPool.hpp"
#include "prx/libSceAgcDriver/Graphics/include/MemoryAccounting.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Pipeline.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Recorder.hpp"
#include "prx/libSceAgcDriver/Graphics/shaders/FirstSampleFloat_spv.h"
#include "prx/libSceAgcDriver/Graphics/shaders/FirstSamplePacked_spv.h"
#include "prx/libSceAgcDriver/Graphics/shaders/FirstSampleSint_spv.h"
#include "prx/libSceAgcDriver/Graphics/shaders/FirstSampleUint_spv.h"
#include "prx/libSceAgcDriver/Graphics/shaders/FirstSampleFloat_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/FirstSamplePacked_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/FirstSampleSint_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/FirstSampleUint_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/PresentationPassVert_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/PresentationPassVert_spv.h"
#include <array>
#include <memory>
#include <span>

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

VkShaderModule fragmentModule(const Context& context, VkFormat format, bool averagePacked) {
    constexpr auto operation = "vkCreateShaderModule first sample fragment";
    if (averagePacked) return CreateInternalShader(context, FIRST_SAMPLE_PACKED_MSL, {1, 1, 1}, FIRST_SAMPLE_PACKED_SPV, operation, false);
    if (sintFormat(format)) return CreateInternalShader(context, FIRST_SAMPLE_SINT_MSL, {1, 1, 1}, FIRST_SAMPLE_SINT_SPV, operation, false);
    if (uintFormat(format)) return CreateInternalShader(context, FIRST_SAMPLE_UINT_MSL, {1, 1, 1}, FIRST_SAMPLE_UINT_SPV, operation, false);
    return CreateInternalShader(context, FIRST_SAMPLE_FLOAT_MSL, {1, 1, 1}, FIRST_SAMPLE_FLOAT_SPV, operation, false);
}

struct DescriptorPool {
    DescriptorPool(const Context& context, VkDescriptorPool pool) : context(context), pool(pool) {}
    ~DescriptorPool() { NativeFunction<PFN_vkDestroyDescriptorPool>(context, "vkDestroyDescriptorPool")(context.device, pool, nullptr); }
    DescriptorPool(const DescriptorPool&) = delete;
    DescriptorPool& operator=(const DescriptorPool&) = delete;
    Context context;
    VkDescriptorPool pool;
};

}

FirstSampleCopy::FirstSampleCopy(const Context& context, VkFormat format, VkExtent2D extent, bool averagePacked) : context(context), extent(extent) {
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
        Check(NativeFunction<PFN_vkCreateImage>(context, "vkCreateImage")(context.device, &imageInfo, nullptr, &image), "vkCreateImage first sample");
        VkMemoryRequirements requirements{};
        NativeFunction<PFN_vkGetImageMemoryRequirements>(context, "vkGetImageMemoryRequirements")(context.device, image, &requirements);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = context.MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        memory = AllocateImageMemory(context, allocation, requirements.memoryTypeBits, "vkAllocateMemory first sample");
        Check(NativeFunction<PFN_vkBindImageMemory>(context, "vkBindImageMemory")(context.device, image, memory, 0), "vkBindImageMemory first sample");
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = image;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = format;
        viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        Check(NativeFunction<PFN_vkCreateImageView>(context, "vkCreateImageView")(context.device, &viewInfo, nullptr, &view), "vkCreateImageView first sample");

        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = VK_FILTER_NEAREST;
        samplerInfo.minFilter = VK_FILTER_NEAREST;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        Check(NativeFunction<PFN_vkCreateSampler>(context, "vkCreateSampler")(context.device, &samplerInfo, nullptr, &sampler), "vkCreateSampler first sample");
        VkDescriptorSetLayoutBinding binding{};
        binding.binding = 0;
        binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount = 1;
        binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        binding.pImmutableSamplers = &sampler;
        VkDescriptorSetLayoutCreateInfo descriptorInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        descriptorInfo.bindingCount = 1;
        descriptorInfo.pBindings = &binding;
        Check(NativeFunction<PFN_vkCreateDescriptorSetLayout>(context, "vkCreateDescriptorSetLayout")(context.device, &descriptorInfo, nullptr, &descriptorLayout), "vkCreateDescriptorSetLayout first sample");
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &descriptorLayout;
        Check(NativeFunction<PFN_vkCreatePipelineLayout>(context, "vkCreatePipelineLayout")(context.device, &layoutInfo, nullptr, &pipelineLayout), "vkCreatePipelineLayout first sample");

        VkAttachmentDescription attachment{};
        attachment.format = format;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
        const VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_GENERAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &reference;
        const VkSubpassDependency dependencies[2] = {
            {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
            {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 0},
        };
        VkRenderPassCreateInfo renderPassInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        renderPassInfo.attachmentCount = 1;
        renderPassInfo.pAttachments = &attachment;
        renderPassInfo.subpassCount = 1;
        renderPassInfo.pSubpasses = &subpass;
        renderPassInfo.dependencyCount = 2;
        renderPassInfo.pDependencies = dependencies;
        Check(NativeFunction<PFN_vkCreateRenderPass>(context, "vkCreateRenderPass")(context.device, &renderPassInfo, nullptr, &renderPass), "vkCreateRenderPass first sample");
        VkFramebufferCreateInfo framebufferInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        framebufferInfo.renderPass = renderPass;
        framebufferInfo.attachmentCount = 1;
        framebufferInfo.pAttachments = &view;
        framebufferInfo.width = extent.width;
        framebufferInfo.height = extent.height;
        framebufferInfo.layers = 1;
        Check(NativeFunction<PFN_vkCreateFramebuffer>(context, "vkCreateFramebuffer")(context.device, &framebufferInfo, nullptr, &framebuffer), "vkCreateFramebuffer first sample");

        vertex = CreateInternalShader(context, PRESENTATION_PASS_VERT_MSL, {1, 1, 1}, PRESENTATION_PASS_VERT_SPV, "vkCreateShaderModule first sample vertex", false);
        fragment = fragmentModule(context, format, averagePacked);
        VkPipelineShaderStageCreateInfo stages[2]{{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vertex;
        stages[0].pName = "main";
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fragment;
        stages[1].pName = "main";
        VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        const VkViewport viewportRect{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
        const VkRect2D scissor{{0, 0}, extent};
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = 1;
        viewport.pViewports = &viewportRect;
        viewport.scissorCount = 1;
        viewport.pScissors = &scissor;
        VkPipelineRasterizationStateCreateInfo rasterization{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rasterization.polygonMode = VK_POLYGON_MODE_FILL;
        rasterization.cullMode = VK_CULL_MODE_NONE;
        rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rasterization.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState blendAttachment{};
        blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount = 1;
        blend.pAttachments = &blendAttachment;
        VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInput;
        pipelineInfo.pInputAssemblyState = &assembly;
        pipelineInfo.pViewportState = &viewport;
        pipelineInfo.pRasterizationState = &rasterization;
        pipelineInfo.pMultisampleState = &multisample;
        pipelineInfo.pColorBlendState = &blend;
        pipelineInfo.layout = pipelineLayout;
        pipelineInfo.renderPass = renderPass;
        Check(NativeFunction<PFN_vkCreateGraphicsPipelines>(context, "vkCreateGraphicsPipelines")(context.device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline), "vkCreateGraphicsPipelines first sample");
    } catch (...) {
        release();
        throw;
    }
}

FirstSampleCopy::~FirstSampleCopy() {
    release();
}

void FirstSampleCopy::release() noexcept {
    if (pipeline) NativeFunction<PFN_vkDestroyPipeline>(context, "vkDestroyPipeline")(context.device, pipeline, nullptr);
    if (fragment) NativeFunction<PFN_vkDestroyShaderModule>(context, "vkDestroyShaderModule")(context.device, fragment, nullptr);
    if (vertex) NativeFunction<PFN_vkDestroyShaderModule>(context, "vkDestroyShaderModule")(context.device, vertex, nullptr);
    if (framebuffer) NativeFunction<PFN_vkDestroyFramebuffer>(context, "vkDestroyFramebuffer")(context.device, framebuffer, nullptr);
    if (renderPass) NativeFunction<PFN_vkDestroyRenderPass>(context, "vkDestroyRenderPass")(context.device, renderPass, nullptr);
    if (pipelineLayout) NativeFunction<PFN_vkDestroyPipelineLayout>(context, "vkDestroyPipelineLayout")(context.device, pipelineLayout, nullptr);
    if (descriptorLayout) NativeFunction<PFN_vkDestroyDescriptorSetLayout>(context, "vkDestroyDescriptorSetLayout")(context.device, descriptorLayout, nullptr);
    if (sampler) NativeFunction<PFN_vkDestroySampler>(context, "vkDestroySampler")(context.device, sampler, nullptr);
    if (view) NativeFunction<PFN_vkDestroyImageView>(context, "vkDestroyImageView")(context.device, view, nullptr);
    if (image) NativeFunction<PFN_vkDestroyImage>(context, "vkDestroyImage")(context.device, image, nullptr);
    if (memory) MemoryAccounting::Free(context, memory);
    pipeline = VK_NULL_HANDLE;
    fragment = vertex = VK_NULL_HANDLE;
    framebuffer = VK_NULL_HANDLE;
    renderPass = VK_NULL_HANDLE;
    pipelineLayout = VK_NULL_HANDLE;
    descriptorLayout = VK_NULL_HANDLE;
    sampler = VK_NULL_HANDLE;
    view = VK_NULL_HANDLE;
    image = VK_NULL_HANDLE;
    memory = VK_NULL_HANDLE;
}

void FirstSampleCopy::Record(Recorder& recorder, VkImageView source, VkImageLayout layout) {
    record(&recorder, VK_NULL_HANDLE, source, layout, framebuffer);
}

std::shared_ptr<void> FirstSampleCopy::RecordInto(VkCommandBuffer commands, Recorder* recorder, VkImageView source, VkImageLayout layout, VkImageView destination) {
    const std::array<VkImageView, 1> views{destination};
    auto target = std::make_shared<Framebuffer>(context, renderPass, views, extent);
    auto pool = record(recorder, commands, source, layout, target->Handle());
    auto kept = std::make_shared<std::pair<std::shared_ptr<void>, std::shared_ptr<Framebuffer>>>(std::move(pool), std::move(target));
    if (recorder != nullptr) recorder->Keep(kept);
    return kept;
}

std::shared_ptr<void> FirstSampleCopy::record(Recorder* recorder, VkCommandBuffer batchCommands, VkImageView source, VkImageLayout layout, VkFramebuffer target) {
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &size;
    VkDescriptorPool created = VK_NULL_HANDLE;
    Check(NativeFunction<PFN_vkCreateDescriptorPool>(context, "vkCreateDescriptorPool")(context.device, &poolInfo, nullptr, &created), "vkCreateDescriptorPool first sample");
    const auto pool = std::make_shared<DescriptorPool>(context, created);
    VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocation.descriptorPool = pool->pool;
    allocation.descriptorSetCount = 1;
    allocation.pSetLayouts = &descriptorLayout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    Check(NativeFunction<PFN_vkAllocateDescriptorSets>(context, "vkAllocateDescriptorSets")(context.device, &allocation, &set), "vkAllocateDescriptorSets first sample");
    const VkDescriptorImageInfo imageInfo{VK_NULL_HANDLE, source, layout};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &imageInfo;
    NativeFunction<PFN_vkUpdateDescriptorSets>(context, "vkUpdateDescriptorSets")(context.device, 1, &write, 0, nullptr);
    const auto draw = [&](CommandState& recording) {
        const auto commands = recording.Commands();
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        begin.renderPass = renderPass;
        begin.framebuffer = target;
        begin.renderArea = {{0, 0}, extent};
        RecordBeginRenderPass(context, commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
        recording.BindPipeline(context, pipeline, 0);
        RecordBindDescriptorSets(context, commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &set, 0, nullptr);
        RecordDraw(context, commands, 3, 1, 0, 0);
        RecordEndRenderPass(context, commands);
    };
    if (recorder != nullptr) {
        recorder->Keep(pool);
        recorder->RecordUncounted(draw);
    } else {
        CommandState recording;
        recording.Begin(batchCommands, false);
        draw(recording);
    }
    return pool;
}

}
