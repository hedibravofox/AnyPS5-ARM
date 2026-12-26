#include "prx/libSceAgcDriver/Graphics/include/InternalDraw.hpp"
#include "prx/libSceAgcDriver/Graphics/include/InternalShader.hpp"
#include "prx/libSceAgcDriver/Graphics/include/NativeFunctions.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Pipeline.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Recorder.hpp"
#include <array>
#include <vector>

namespace AgcDriver::Graphics {

InternalDraw::InternalDraw(const Context& context, const InternalDrawProgram& program) : InternalPass(context, program.name, VK_PIPELINE_BIND_POINT_GRAPHICS, program.bindings, program.pushBytes) {
    const bool colored = program.color != VK_FORMAT_UNDEFINED;
    const bool deep = program.depth != VK_FORMAT_UNDEFINED;
    Require(colored || deep, "internal pass " + name + " draws into neither a color nor a depth target");
    Require(deep == (program.depthWrite != InternalDepthWrite::None), "internal pass " + name + " has a depth target it does not write, or writes one it does not have");
    Require(colored || !program.blend.has_value(), "internal pass " + name + " blends without a color target");
    Require((program.instanceBytes != 0) == !program.instanceAttributes.empty(), "internal pass " + name + " has instance data without attributes, or attributes without a size");
    std::vector<VkSpecializationMapEntry> entries;
    entries.reserve(program.fragmentConstants.size());
    for (std::uint32_t i = 0; i < program.fragmentConstants.size(); ++i) entries.push_back({i, static_cast<std::uint32_t>(i * sizeof(std::uint32_t)), sizeof(std::uint32_t)});
    const VkSpecializationInfo specialization{static_cast<std::uint32_t>(entries.size()), entries.data(), program.fragmentConstants.size_bytes(), program.fragmentConstants.data()};
    const InternalShader vertex(context, program.vertex, {1, 1, 1}, "vkCreateShaderModule " + name + " vertex", false);
    const InternalShader fragment(context, program.fragment, {1, 1, 1}, "vkCreateShaderModule " + name + " fragment", false);
    const std::array<VkPipelineShaderStageCreateInfo, 2> stages{{
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertex.Module(), "main", nullptr},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragment.Module(), "main", entries.empty() ? nullptr : &specialization},
    }};
    const VkVertexInputBindingDescription instances{0, program.instanceBytes, VK_VERTEX_INPUT_RATE_INSTANCE};
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    input.vertexBindingDescriptionCount = program.instanceBytes != 0 ? 1 : 0;
    input.pVertexBindingDescriptions = &instances;
    input.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(program.instanceAttributes.size());
    input.pVertexAttributeDescriptions = program.instanceAttributes.data();
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = program.topology;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rasterization{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rasterization.polygonMode = VK_POLYGON_MODE_FILL;
    rasterization.cullMode = VK_CULL_MODE_NONE;
    rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterization.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = static_cast<VkSampleCountFlagBits>(program.samples);
    multisample.sampleShadingEnable = program.perSample ? VK_TRUE : VK_FALSE;
    multisample.minSampleShading = program.perSample ? 1.0f : 0.0f;
    const VkStencilOpState replace{VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_REPLACE, VK_COMPARE_OP_ALWAYS, 0xffu, 0xffu, 0u};
    VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depthStencil.depthTestEnable = program.depthWrite == InternalDepthWrite::Depth ? VK_TRUE : VK_FALSE;
    depthStencil.depthWriteEnable = depthStencil.depthTestEnable;
    depthStencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    depthStencil.stencilTestEnable = program.depthWrite == InternalDepthWrite::Stencil ? VK_TRUE : VK_FALSE;
    depthStencil.front = replace;
    depthStencil.back = replace;
    VkPipelineColorBlendAttachmentState opaque{};
    opaque.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    const auto attachment = program.blend.value_or(opaque);
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &attachment;
    std::vector<VkDynamicState> dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    if (deep) dynamicStates.push_back(VK_DYNAMIC_STATE_STENCIL_REFERENCE);
    dynamicSlots = CommandState::DynamicSlots(dynamicStates);
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = static_cast<std::uint32_t>(dynamicStates.size());
    dynamic.pDynamicStates = dynamicStates.data();
    VkPipelineRenderingCreateInfoKHR targets{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR};
    targets.colorAttachmentCount = colored ? 1 : 0;
    targets.pColorAttachmentFormats = &program.color;
    targets.depthAttachmentFormat = program.depth;
    if (deep && HasStencil(program.depth)) targets.stencilAttachmentFormat = program.depth;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &targets;
    info.stageCount = static_cast<std::uint32_t>(stages.size());
    info.pStages = stages.data();
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &rasterization;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = deep ? &depthStencil : nullptr;
    info.pColorBlendState = colored ? &blend : nullptr;
    info.pDynamicState = &dynamic;
    info.layout = layout;
    Check(NativeFunction<PFN_vkCreateGraphicsPipelines>(context, "vkCreateGraphicsPipelines")(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline), ("vkCreateGraphicsPipelines " + name).c_str());
}

void InternalDraw::BindPipeline(const Context& context, CommandState& recording) const {
    recording.BindPipeline(context, pipeline, dynamicSlots);
}

void InternalDraw::BindResources(VkCommandBuffer commands, std::span<const InternalBinding> bindings) const {
    checkResources(bindings);
    bindResources(commands, bindings);
}

void InternalDraw::Push(VkCommandBuffer commands, std::span<const std::byte> bytes) const {
    push(commands, bytes);
}

}
