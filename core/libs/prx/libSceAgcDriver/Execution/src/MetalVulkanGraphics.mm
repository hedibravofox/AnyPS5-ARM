#include "prx/libSceAgcDriver/Execution/include/MetalDevice.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalMslModule.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkanObjects.hpp"
#include "MslBackend/MslEmitter.hpp"

#include <unordered_map>
#include <spirv/unified1/spirv.hpp>

#include <algorithm>

namespace AgcDriver::Metal {

namespace {

VkResult VKAPI_CALL CreateRenderPass(VkDevice, const VkRenderPassCreateInfo* info, const VkAllocationCallbacks*, VkRenderPass* result) {
    if (info->subpassCount != 1) throw MetalUnsupported("Metal backend: render passes with several subpasses are not implemented");
    const auto& subpass = info->pSubpasses[0];
    if (subpass.inputAttachmentCount != 0) throw MetalUnsupported("Metal backend: input attachments are not implemented");
    auto pass = std::make_unique<RenderPass>();
    pass->attachments.assign(info->pAttachments, info->pAttachments + info->attachmentCount);
    for (std::uint32_t i = 0; i < subpass.colorAttachmentCount; ++i) {
        pass->colors.push_back(subpass.pColorAttachments[i].attachment);
        const auto resolve = subpass.pResolveAttachments != nullptr ? subpass.pResolveAttachments[i].attachment : VK_ATTACHMENT_UNUSED;
        if (resolve != VK_ATTACHMENT_UNUSED && IntegerFormat(info->pAttachments[resolve].format)) throw MetalUnsupported("Metal backend: resolving integer color attachments is not implemented");
        pass->resolves.push_back(resolve);
    }
    if (subpass.pDepthStencilAttachment != nullptr) pass->depth = subpass.pDepthStencilAttachment->attachment;
    *result = To<VkRenderPass>(pass.release());
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyRenderPass(VkDevice, VkRenderPass pass, const VkAllocationCallbacks*) {
    delete As<RenderPass>(pass);
}

VkResult VKAPI_CALL CreateFramebuffer(VkDevice, const VkFramebufferCreateInfo* info, const VkAllocationCallbacks*, VkFramebuffer* result) {
    if ((info->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT) != 0) throw MetalUnsupported("Metal backend: imageless framebuffers are not implemented");
    auto framebuffer = std::make_unique<Framebuffer>();
    framebuffer->views.assign(info->pAttachments, info->pAttachments + info->attachmentCount);
    framebuffer->width = info->width;
    framebuffer->height = info->height;
    framebuffer->layers = info->layers;
    *result = To<VkFramebuffer>(framebuffer.release());
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyFramebuffer(VkDevice, VkFramebuffer framebuffer, const VkAllocationCallbacks*) {
    delete As<Framebuffer>(framebuffer);
}

MTLVertexFormat VertexFormatOf(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R8_UNORM: return MTLVertexFormatUCharNormalized;
    case VK_FORMAT_R8_SNORM: return MTLVertexFormatCharNormalized;
    case VK_FORMAT_R8_UINT: return MTLVertexFormatUChar;
    case VK_FORMAT_R8_SINT: return MTLVertexFormatChar;
    case VK_FORMAT_R8G8_UNORM: return MTLVertexFormatUChar2Normalized;
    case VK_FORMAT_R8G8_SNORM: return MTLVertexFormatChar2Normalized;
    case VK_FORMAT_R8G8_UINT: return MTLVertexFormatUChar2;
    case VK_FORMAT_R8G8_SINT: return MTLVertexFormatChar2;
    case VK_FORMAT_R8G8B8A8_UNORM: return MTLVertexFormatUChar4Normalized;
    case VK_FORMAT_R8G8B8A8_SNORM: return MTLVertexFormatChar4Normalized;
    case VK_FORMAT_R8G8B8A8_UINT: return MTLVertexFormatUChar4;
    case VK_FORMAT_R8G8B8A8_SINT: return MTLVertexFormatChar4;
    case VK_FORMAT_B8G8R8A8_UNORM: return MTLVertexFormatUChar4Normalized_BGRA;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return MTLVertexFormatUInt1010102Normalized;
    case VK_FORMAT_A2B10G10R10_SNORM_PACK32: return MTLVertexFormatInt1010102Normalized;
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32: return MTLVertexFormatFloatRG11B10;
    case VK_FORMAT_E5B9G9R9_UFLOAT_PACK32: return MTLVertexFormatFloatRGB9E5;
    case VK_FORMAT_R16_UNORM: return MTLVertexFormatUShortNormalized;
    case VK_FORMAT_R16_SNORM: return MTLVertexFormatShortNormalized;
    case VK_FORMAT_R16_UINT: return MTLVertexFormatUShort;
    case VK_FORMAT_R16_SINT: return MTLVertexFormatShort;
    case VK_FORMAT_R16_SFLOAT: return MTLVertexFormatHalf;
    case VK_FORMAT_R16G16_UNORM: return MTLVertexFormatUShort2Normalized;
    case VK_FORMAT_R16G16_SNORM: return MTLVertexFormatShort2Normalized;
    case VK_FORMAT_R16G16_UINT: return MTLVertexFormatUShort2;
    case VK_FORMAT_R16G16_SINT: return MTLVertexFormatShort2;
    case VK_FORMAT_R16G16_SFLOAT: return MTLVertexFormatHalf2;
    case VK_FORMAT_R16G16B16A16_UNORM: return MTLVertexFormatUShort4Normalized;
    case VK_FORMAT_R16G16B16A16_SNORM: return MTLVertexFormatShort4Normalized;
    case VK_FORMAT_R16G16B16A16_UINT: return MTLVertexFormatUShort4;
    case VK_FORMAT_R16G16B16A16_SINT: return MTLVertexFormatShort4;
    case VK_FORMAT_R16G16B16A16_SFLOAT: return MTLVertexFormatHalf4;
    case VK_FORMAT_R32_UINT: return MTLVertexFormatUInt;
    case VK_FORMAT_R32_SINT: return MTLVertexFormatInt;
    case VK_FORMAT_R32_SFLOAT: return MTLVertexFormatFloat;
    case VK_FORMAT_R32G32_UINT: return MTLVertexFormatUInt2;
    case VK_FORMAT_R32G32_SINT: return MTLVertexFormatInt2;
    case VK_FORMAT_R32G32_SFLOAT: return MTLVertexFormatFloat2;
    case VK_FORMAT_R32G32B32_UINT: return MTLVertexFormatUInt3;
    case VK_FORMAT_R32G32B32_SINT: return MTLVertexFormatInt3;
    case VK_FORMAT_R32G32B32_SFLOAT: return MTLVertexFormatFloat3;
    case VK_FORMAT_R32G32B32A32_UINT: return MTLVertexFormatUInt4;
    case VK_FORMAT_R32G32B32A32_SINT: return MTLVertexFormatInt4;
    case VK_FORMAT_R32G32B32A32_SFLOAT: return MTLVertexFormatFloat4;
    default:
        throw MetalUnsupported("Metal backend: vertex format " + std::to_string(static_cast<int>(format)) + " is not implemented");
    }
}

MTLBlendFactor FactorOf(VkBlendFactor factor) {
    switch (factor) {
    case VK_BLEND_FACTOR_ZERO: return MTLBlendFactorZero;
    case VK_BLEND_FACTOR_ONE: return MTLBlendFactorOne;
    case VK_BLEND_FACTOR_SRC_COLOR: return MTLBlendFactorSourceColor;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR: return MTLBlendFactorOneMinusSourceColor;
    case VK_BLEND_FACTOR_DST_COLOR: return MTLBlendFactorDestinationColor;
    case VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR: return MTLBlendFactorOneMinusDestinationColor;
    case VK_BLEND_FACTOR_SRC_ALPHA: return MTLBlendFactorSourceAlpha;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA: return MTLBlendFactorOneMinusSourceAlpha;
    case VK_BLEND_FACTOR_DST_ALPHA: return MTLBlendFactorDestinationAlpha;
    case VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA: return MTLBlendFactorOneMinusDestinationAlpha;
    case VK_BLEND_FACTOR_CONSTANT_COLOR: return MTLBlendFactorBlendColor;
    case VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR: return MTLBlendFactorOneMinusBlendColor;
    case VK_BLEND_FACTOR_CONSTANT_ALPHA: return MTLBlendFactorBlendAlpha;
    case VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA: return MTLBlendFactorOneMinusBlendAlpha;
    case VK_BLEND_FACTOR_SRC_ALPHA_SATURATE: return MTLBlendFactorSourceAlphaSaturated;
    case VK_BLEND_FACTOR_SRC1_COLOR: return MTLBlendFactorSource1Color;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR: return MTLBlendFactorOneMinusSource1Color;
    case VK_BLEND_FACTOR_SRC1_ALPHA: return MTLBlendFactorSource1Alpha;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA: return MTLBlendFactorOneMinusSource1Alpha;
    default:
        throw MetalUnsupported("Metal backend: blend factor " + std::to_string(static_cast<int>(factor)) + " is not implemented");
    }
}

MTLBlendOperation OperationOf(VkBlendOp op) {
    switch (op) {
    case VK_BLEND_OP_ADD: return MTLBlendOperationAdd;
    case VK_BLEND_OP_SUBTRACT: return MTLBlendOperationSubtract;
    case VK_BLEND_OP_REVERSE_SUBTRACT: return MTLBlendOperationReverseSubtract;
    case VK_BLEND_OP_MIN: return MTLBlendOperationMin;
    case VK_BLEND_OP_MAX: return MTLBlendOperationMax;
    default:
        throw MetalUnsupported("Metal backend: blend operation " + std::to_string(static_cast<int>(op)) + " is not implemented");
    }
}

MTLColorWriteMask WriteMaskOf(VkColorComponentFlags mask) {
    MTLColorWriteMask result = MTLColorWriteMaskNone;
    if ((mask & VK_COLOR_COMPONENT_R_BIT) != 0) result |= MTLColorWriteMaskRed;
    if ((mask & VK_COLOR_COMPONENT_G_BIT) != 0) result |= MTLColorWriteMaskGreen;
    if ((mask & VK_COLOR_COMPONENT_B_BIT) != 0) result |= MTLColorWriteMaskBlue;
    if ((mask & VK_COLOR_COMPONENT_A_BIT) != 0) result |= MTLColorWriteMaskAlpha;
    return result;
}

MTLPrimitiveType PrimitiveOf(VkPrimitiveTopology topology) {
    switch (topology) {
    case VK_PRIMITIVE_TOPOLOGY_POINT_LIST: return MTLPrimitiveTypePoint;
    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST: return MTLPrimitiveTypeLine;
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP: return MTLPrimitiveTypeLineStrip;
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST: return MTLPrimitiveTypeTriangle;
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP: return MTLPrimitiveTypeTriangleStrip;
    default:
        throw MetalUnsupported("Metal backend: primitive topology " + std::to_string(static_cast<int>(topology)) + " is not implemented");
    }
}

MTLPrimitiveTopologyClass TopologyClassOf(MTLPrimitiveType primitive) {
    switch (primitive) {
    case MTLPrimitiveTypePoint: return MTLPrimitiveTopologyClassPoint;
    case MTLPrimitiveTypeLine:
    case MTLPrimitiveTypeLineStrip: return MTLPrimitiveTopologyClassLine;
    default: return MTLPrimitiveTopologyClassTriangle;
    }
}

bool HasStencilFormat(MTLPixelFormat format) {
    return format == MTLPixelFormatStencil8 || format == MTLPixelFormatDepth32Float_Stencil8;
}

bool HasDepthFormat(MTLPixelFormat format) {
    return format == MTLPixelFormatDepth16Unorm || format == MTLPixelFormatDepth32Float || format == MTLPixelFormatDepth32Float_Stencil8;
}

std::uint32_t DynamicBitOf(VkDynamicState state) {
    switch (state) {
    case VK_DYNAMIC_STATE_VIEWPORT: return DynamicViewport;
    case VK_DYNAMIC_STATE_SCISSOR: return DynamicScissor;
    case VK_DYNAMIC_STATE_STENCIL_REFERENCE: return DynamicStencilReference;
    case VK_DYNAMIC_STATE_DEPTH_BIAS: return DynamicDepthBias;
    case VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK: return DynamicStencilCompareMask;
    case VK_DYNAMIC_STATE_STENCIL_WRITE_MASK: return DynamicStencilWriteMask;
    case VK_DYNAMIC_STATE_DEPTH_BOUNDS: return DynamicDepthBounds;
    case VK_DYNAMIC_STATE_BLEND_CONSTANTS: return DynamicBlendConstants;
    default:
        throw MetalUnsupported("Metal backend: dynamic state " + std::to_string(static_cast<int>(state)) + " is not implemented");
    }
}

MTLStageInputOutputDescriptor* StageInputOf(const VkPipelineVertexInputStateCreateInfo* input, std::uint32_t indexBytes) {
    MTLStageInputOutputDescriptor* descriptor = [MTLStageInputOutputDescriptor stageInputOutputDescriptor];
    if (indexBytes != 0) {
        descriptor.indexType = indexBytes == 2 ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32;
        descriptor.indexBufferIndex = TessellationIndexBufferIndex;
    }
    if (input == nullptr) return descriptor;
    for (std::uint32_t i = 0; i < input->vertexBindingDescriptionCount; ++i) {
        const auto& binding = input->pVertexBindingDescriptions[i];
        if (binding.binding >= TessellatedVertexBindings) throw MetalUnsupported("Metal backend: vertex binding " + std::to_string(binding.binding) + " is out of range for a tessellated draw");
        auto* layout = descriptor.layouts[VertexBufferBase + binding.binding];
        if (binding.stride == 0) {
            layout.stepFunction = MTLStepFunctionConstant;
            layout.stepRate = 0;
            layout.stride = 4;
        } else {
            layout.stride = binding.stride;
            layout.stepRate = 1;
            if (binding.inputRate == VK_VERTEX_INPUT_RATE_INSTANCE) layout.stepFunction = MTLStepFunctionThreadPositionInGridY;
            else layout.stepFunction = indexBytes != 0 ? MTLStepFunctionThreadPositionInGridXIndexed : MTLStepFunctionThreadPositionInGridX;
        }
    }
    for (std::uint32_t i = 0; i < input->vertexAttributeDescriptionCount; ++i) {
        const auto& attribute = input->pVertexAttributeDescriptions[i];
        auto* item = descriptor.attributes[attribute.location];
        item.format = static_cast<MTLAttributeFormat>(VertexFormatOf(attribute.format));
        item.offset = attribute.offset;
        item.bufferIndex = VertexBufferBase + attribute.binding;
    }
    return descriptor;
}

std::vector<PulledAttribute> PulledAttributesOf(const VkPipelineVertexInputStateCreateInfo* input) {
    std::vector<PulledAttribute> result;
    if (input == nullptr) return result;
    if (FindIn<VkPipelineVertexInputDivisorStateCreateInfoKHR>(input->pNext, VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_KHR) != nullptr) throw MetalUnsupported("Metal backend: vertex attribute divisors are not implemented");
    const std::span bindings(input->pVertexBindingDescriptions, input->vertexBindingDescriptionCount);
    for (const auto& attribute : std::span(input->pVertexAttributeDescriptions, input->vertexAttributeDescriptionCount)) {
        const auto binding = std::ranges::find(bindings, attribute.binding, &VkVertexInputBindingDescription::binding);
        if (binding == bindings.end()) throw std::runtime_error("Metal backend: vertex attribute " + std::to_string(attribute.location) + " names a binding the pipeline does not describe");
        if (binding->binding >= MaxVertexBindings) throw MetalUnsupported("Metal backend: vertex binding " + std::to_string(binding->binding) + " is out of range");
        const auto buffer = VertexBufferBase + binding->binding;
        if (std::ranges::find(result, buffer, &PulledAttribute::buffer) != result.end()) throw MetalUnsupported("Metal backend: a vertex function that fetches its own attributes with two attributes in one binding is not implemented");
        result.push_back({attribute.location, buffer, attribute.offset, binding->stride, binding->inputRate == VK_VERTEX_INPUT_RATE_INSTANCE, attribute.format});
    }
    return result;
}

NSUInteger BufferBytes(NSArray<id<MTLBinding>>* bindings, NSUInteger index) {
    for (id<MTLBinding> binding in bindings) {
        if (binding.type == MTLBindingTypeBuffer && binding.index == index) return static_cast<id<MTLBufferBinding>>(binding).bufferDataSize;
    }
    return 0;
}

id<MTLComputePipelineState> TessellationKernel(Device& device, MTLComputePipelineDescriptor* descriptor, MTLComputePipelineReflection** reflection) {
    NSError* error = nil;
    id<MTLComputePipelineState> state = ArchivedComputePipeline(device.pipelines, device.metal, descriptor, MTLPipelineOptionBindingInfo | MTLPipelineOptionBufferTypeInfo, reflection, &error);
    if (state == nil) throw std::runtime_error(std::string("Metal backend: a tessellation kernel failed to build: ") + (error != nil ? error.localizedDescription.UTF8String : "unknown error"));
    HarvestLibraries(device.store, device.metal, descriptor);
    return state;
}

struct StageUse {
    bool images = false;
    bool stores = false;
};

StageUse UseOf(std::span<const std::uint32_t> words) {
    StageUse use;
    std::unordered_map<std::uint32_t, std::uint32_t> pointerClass;
    std::unordered_map<std::uint32_t, std::uint32_t> typeOf;
    for (std::size_t at = 5; at < words.size();) {
        const std::uint32_t length = words[at] >> 16u;
        const std::uint32_t op = words[at] & 0xffffu;
        if (length == 0 || at + length > words.size()) return {true, true};
        const std::uint32_t* w = &words[at];
        switch (op) {
            case spv::OpTypeImage:
            case spv::OpTypeSampledImage:
            case spv::OpTypeSampler:
                use.images = true;
                break;
            case spv::OpTypePointer:
                if (length >= 3) pointerClass[w[1]] = w[2];
                break;
            case spv::OpVariable:
            case spv::OpAccessChain:
            case spv::OpInBoundsAccessChain:
            case spv::OpPtrAccessChain:
            case spv::OpInBoundsPtrAccessChain:
            case spv::OpFunctionParameter:
            case spv::OpCopyObject:
                if (length >= 3) typeOf[w[2]] = w[1];
                break;
            case spv::OpStore: {
                const auto type = length >= 2 ? typeOf.find(w[1]) : typeOf.end();
                const auto found = type == typeOf.end() ? pointerClass.end() : pointerClass.find(type->second);
                if (found == pointerClass.end() || (found->second != spv::StorageClassFunction && found->second != spv::StorageClassPrivate && found->second != spv::StorageClassOutput)) use.stores = true;
                break;
            }
            case spv::OpCopyMemory:
            case spv::OpCopyMemorySized:
            case spv::OpImageWrite:
            case spv::OpImageTexelPointer:
            case spv::OpAtomicStore:
            case spv::OpAtomicExchange:
            case spv::OpAtomicCompareExchange:
            case spv::OpAtomicCompareExchangeWeak:
            case spv::OpAtomicIIncrement:
            case spv::OpAtomicIDecrement:
            case spv::OpAtomicIAdd:
            case spv::OpAtomicISub:
            case spv::OpAtomicSMin:
            case spv::OpAtomicUMin:
            case spv::OpAtomicSMax:
            case spv::OpAtomicUMax:
            case spv::OpAtomicAnd:
            case spv::OpAtomicOr:
            case spv::OpAtomicXor:
            case spv::OpAtomicFlagTestAndSet:
            case spv::OpAtomicFlagClear:
                use.stores = true;
                break;
            default:
                break;
        }
        at += length;
    }
    return use;
}

TessellationModes MslTessellationModesOf(std::span<const std::uint32_t> words) {
    const auto modes = ShaderRecompiler::MslModuleTessellationModes(words);
    if (!modes) throw std::runtime_error("Metal backend: an MSL tessellation stage declares no tessellation modes");
    TessellationModes result;
    result.domain = modes->domain == 2u ? spv::ExecutionModeQuads : spv::ExecutionModeTriangles;
    result.spacing = modes->partitioning == 0u ? spv::ExecutionModeSpacingEqual : modes->partitioning == 3u ? spv::ExecutionModeSpacingFractionalEven : spv::ExecutionModeSpacingFractionalOdd;
    result.order = modes->outputTopology == 3u ? spv::ExecutionModeVertexOrderCcw : spv::ExecutionModeVertexOrderCw;
    result.outputVertices = modes->outputControlPoints;
    return result;
}

TessellationModes MergedModes(const TessellationModes& control, const TessellationModes& evaluation) {
    const auto pick = [](std::uint32_t first, std::uint32_t second, const char* what) {
        if (first != 0 && second != 0 && first != second) throw std::runtime_error(std::string("Metal backend: the tessellation stages declare different ") + what);
        return first != 0 ? first : second;
    };
    TessellationModes result;
    result.domain = pick(control.domain, evaluation.domain, "domains");
    result.spacing = pick(control.spacing, evaluation.spacing, "spacings");
    result.order = pick(control.order, evaluation.order, "vertex orders");
    result.outputVertices = pick(control.outputVertices, evaluation.outputVertices, "output vertex counts");
    result.pointMode = control.pointMode || evaluation.pointMode;
    if (result.domain == 0 || result.outputVertices == 0) throw std::runtime_error("Metal backend: the tessellation stages declare no domain or no output vertex count");
    if (result.domain == spv::ExecutionModeIsolines) throw MetalUnsupported("Metal backend: isoline tessellation is not implemented");
    if (result.pointMode) throw MetalUnsupported("Metal backend: tessellation point mode is not implemented");
    return result;
}

struct PassFormats {
    std::vector<VkFormat> colors;
    VkFormat depth = VK_FORMAT_UNDEFINED;
};

PassFormats PassFormatsOf(const VkGraphicsPipelineCreateInfo& info) {
    PassFormats formats;
    if (info.renderPass != VK_NULL_HANDLE) {
        const auto& pass = *As<RenderPass>(info.renderPass);
        for (const auto index : pass.colors) formats.colors.push_back(index == VK_ATTACHMENT_UNUSED ? VK_FORMAT_UNDEFINED : pass.attachments.at(index).format);
        if (pass.depth != VK_ATTACHMENT_UNUSED) formats.depth = pass.attachments.at(pass.depth).format;
        return formats;
    }
    const auto* rendering = FindIn<VkPipelineRenderingCreateInfoKHR>(info.pNext, VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR);
    if (rendering == nullptr) throw std::runtime_error("Metal backend: a graphics pipeline without a render pass or target formats");
    if (rendering->viewMask != 0) throw MetalUnsupported("Metal backend: multiview pipelines are not implemented");
    formats.colors.assign(rendering->pColorAttachmentFormats, rendering->pColorAttachmentFormats + rendering->colorAttachmentCount);
    formats.depth = rendering->depthAttachmentFormat != VK_FORMAT_UNDEFINED ? rendering->depthAttachmentFormat : rendering->stencilAttachmentFormat;
    if (rendering->stencilAttachmentFormat != VK_FORMAT_UNDEFINED && rendering->stencilAttachmentFormat != formats.depth) throw MetalUnsupported("Metal backend: depth and stencil targets of different formats are not implemented");
    return formats;
}

std::unique_ptr<Pipeline> GraphicsPipeline(Device& device, const VkGraphicsPipelineCreateInfo& info) {
    const VkPipelineShaderStageCreateInfo* vertexStage = nullptr;
    const VkPipelineShaderStageCreateInfo* controlStage = nullptr;
    const VkPipelineShaderStageCreateInfo* evaluationStage = nullptr;
    for (std::uint32_t i = 0; i < info.stageCount; ++i) {
        if (info.pStages[i].stage == VK_SHADER_STAGE_VERTEX_BIT) vertexStage = &info.pStages[i];
        if (info.pStages[i].stage == VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT) controlStage = &info.pStages[i];
        if (info.pStages[i].stage == VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT) evaluationStage = &info.pStages[i];
    }
    const bool tessellated = controlStage != nullptr || evaluationStage != nullptr;
    if (tessellated && (vertexStage == nullptr || controlStage == nullptr || evaluationStage == nullptr)) throw MetalUnsupported("Metal backend: tessellation without a vertex, control and evaluation shader is not implemented");
    const auto* clipControl = info.pViewportState == nullptr ? nullptr : FindIn<VkPipelineViewportDepthClipControlCreateInfoEXT>(info.pViewportState->pNext, VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT);
    const bool negativeOneToOne = clipControl != nullptr && clipControl->negativeOneToOne == VK_TRUE;
    const auto formats = PassFormatsOf(info);
    const auto& layout = *As<PipelineLayout>(info.layout);
    auto pipeline = std::make_unique<Pipeline>();
    pipeline->bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    MTLRenderPipelineDescriptor* descriptor = [MTLRenderPipelineDescriptor new];
    std::uint32_t samples = 1;
    bool sampleRate = false;
    std::uint32_t sampleMask = 0xffffffffu;
    if (info.pMultisampleState != nullptr) {
        const auto& multisample = *info.pMultisampleState;
        samples = multisample.rasterizationSamples;
        sampleRate = multisample.sampleShadingEnable && multisample.minSampleShading * static_cast<float>(samples) > 1.0f;
        const auto covered = samples >= 32 ? 0xffffffffu : (1u << samples) - 1u;
        if (multisample.pSampleMask != nullptr && (*multisample.pSampleMask & covered) != covered) sampleMask = *multisample.pSampleMask & covered;
        if (multisample.pNext != nullptr) throw MetalUnsupported("Metal backend: sample locations and coverage reduction are not implemented");
        descriptor.alphaToCoverageEnabled = multisample.alphaToCoverageEnable ? YES : NO;
        descriptor.alphaToOneEnabled = multisample.alphaToOneEnable ? YES : NO;
    }
    descriptor.rasterSampleCount = samples;
    pipeline->samples = samples;
    const auto topology = info.pInputAssemblyState != nullptr ? info.pInputAssemblyState->topology : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    const auto depthFormat = formats.depth != VK_FORMAT_UNDEFINED ? PixelFormatOf(formats.depth) : MTLPixelFormatInvalid;
    const bool polygons = topology >= VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST && topology <= VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
    const bool rasterizationDisabled = info.pRasterizationState != nullptr && (info.pRasterizationState->rasterizerDiscardEnable || (info.pRasterizationState->cullMode == VK_CULL_MODE_FRONT_AND_BACK && polygons));
    const auto prepare = [&](const VkPipelineShaderStageCreateInfo& stage) {
        auto request = RequestFor(stage, layout);
        request.clipNegativeOneToOne = negativeOneToOne;
        request.rasterizationDisabled = rasterizationDisabled;
        request.sampleRate = sampleRate;
        request.sampleMask = sampleMask;
        request.depthAttachment = depthFormat != MTLPixelFormatInvalid && HasDepthFormat(depthFormat);
        request.stencilAttachment = depthFormat != MTLPixelFormatInvalid && HasStencilFormat(depthFormat);
        request.points = topology == VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
        return request;
    };
    if (tessellated) {
        if (info.pTessellationState == nullptr) throw std::runtime_error("Metal backend: a tessellation pipeline without tessellation state");
        for (auto* next = static_cast<const VkBaseInStructure*>(info.pTessellationState->pNext); next != nullptr; next = next->pNext) {
            if (next->sType != VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_DOMAIN_ORIGIN_STATE_CREATE_INFO || reinterpret_cast<const VkPipelineTessellationDomainOriginStateCreateInfo*>(next)->domainOrigin != VK_TESSELLATION_DOMAIN_ORIGIN_UPPER_LEFT) throw MetalUnsupported("Metal backend: tessellation state extension " + std::to_string(static_cast<int>(next->sType)) + " is not implemented");
        }
        const auto vertexWords = As<ShaderModule>(vertexStage->module)->words;
        const auto controlWords = As<ShaderModule>(controlStage->module)->words;
        const auto evaluationWords = As<ShaderModule>(evaluationStage->module)->words;
        const bool text = IsMslModule(vertexWords) && IsMslModule(controlWords) && IsMslModule(evaluationWords);
        if (!text && (IsMslModule(vertexWords) || IsMslModule(controlWords) || IsMslModule(evaluationWords))) throw MetalUnsupported("Metal backend: a tessellation pipeline with some stages as MSL modules and others as SPIR-V is not implemented");
        const auto modes = text ? MergedModes(MslTessellationModesOf(controlWords), MslTessellationModesOf(evaluationWords)) : MergedModes(StageTessellationModes(controlWords, controlStage->pName, VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT), StageTessellationModes(evaluationWords, evaluationStage->pName, VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT));
        std::vector<InterfaceVariable> vertexInterface;
        std::vector<InterfaceVariable> controlInterface;
        std::vector<std::uint32_t> controlBuiltins;
        if (!text) {
            const auto controlReads = StageInterface(controlWords, controlStage->pName, VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, false);
            auto vertexWrites = StageInterface(vertexWords, vertexStage->pName, VK_SHADER_STAGE_VERTEX_BIT, true);
            std::erase_if(vertexWrites, [&](const InterfaceVariable& written) { return std::none_of(controlReads.begin(), controlReads.end(), [&](const InterfaceVariable& read) { return read.location == written.location; }); });
            vertexInterface = MergedInterface(controlReads, vertexWrites);
            controlBuiltins = StageBuiltins(controlWords, controlStage->pName, VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, false);
            controlInterface = MergedInterface(StageInterface(controlWords, controlStage->pName, VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, true), StageInterface(evaluationWords, evaluationStage->pName, VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, false));
        }
        pipeline->tessellation = true;
        pipeline->tessellationText = text;
        pipeline->inputControlPoints = info.pTessellationState->patchControlPoints;
        pipeline->outputControlPoints = modes.outputVertices;
        constexpr std::array<std::uint32_t, 3> indexBytes{0, 2, 4};
        for (std::size_t variant = 0; variant < indexBytes.size(); ++variant) {
            auto request = prepare(*vertexStage);
            request.tessellation = TessellationRole::Vertex;
            request.indexBytes = indexBytes[variant];
            request.outputs = vertexInterface;
            request.keptBuiltins = controlBuiltins;
            MTLComputePipelineDescriptor* kernel = [MTLComputePipelineDescriptor new];
            kernel.computeFunction = TranslatedFunction(device, request, nullptr);
            kernel.stageInputDescriptor = StageInputOf(info.pVertexInputState, indexBytes[variant]);
            MTLComputePipelineReflection* reflection = nil;
            pipeline->vertexKernels[variant] = TessellationKernel(device, kernel, &reflection);
            const auto stride = BufferBytes(reflection.bindings, TessellationOutputBufferIndex);
            if (variant == 0) pipeline->vertexStride = stride;
            if (stride == 0 || stride != pipeline->vertexStride) throw std::runtime_error("Metal backend: the vertex stage of a tessellation pipeline writes no output record or records of varying size");
        }
        auto controlRequest = prepare(*controlStage);
        controlRequest.tessellation = TessellationRole::Control;
        controlRequest.inputs = vertexInterface;
        controlRequest.outputs = controlInterface;
        std::erase_if(controlRequest.outputs, [](const InterfaceVariable& variable) { return variable.patch; });
        controlRequest.modes = modes;
        MTLComputePipelineDescriptor* control = [MTLComputePipelineDescriptor new];
        control.computeFunction = TranslatedFunction(device, controlRequest, nullptr);
        MTLComputePipelineReflection* controlReflection = nil;
        pipeline->controlKernel = TessellationKernel(device, control, &controlReflection);
        const auto controlInput = BufferBytes(controlReflection.bindings, TessellationInputBufferIndex);
        if (controlInput != 0 && controlInput != pipeline->vertexStride) throw MetalUnsupported("Metal backend: the vertex outputs and tessellation control inputs have different layouts (" + std::to_string(pipeline->vertexStride) + " and " + std::to_string(controlInput) + " bytes)");
        pipeline->controlStride = BufferBytes(controlReflection.bindings, TessellationOutputBufferIndex);
        pipeline->patchStride = BufferBytes(controlReflection.bindings, TessellationPatchOutputBufferIndex);
        NSUInteger width = pipeline->controlKernel.threadExecutionWidth;
        const auto lcm = [](NSUInteger a, NSUInteger b) { NSUInteger x = a, y = b; while (y != 0) { const auto t = x % y; x = y; y = t; } return a / x * b; };
        NSUInteger group = lcm(pipeline->outputControlPoints, width);
        while (group > pipeline->controlKernel.maxTotalThreadsPerThreadgroup && width > 1) {
            width >>= 1u;
            group = lcm(pipeline->outputControlPoints, width);
        }
        if (group > pipeline->controlKernel.maxTotalThreadsPerThreadgroup) throw MetalUnsupported("Metal backend: a tessellation control threadgroup cannot hold whole patches of " + std::to_string(pipeline->outputControlPoints) + " control points");
        pipeline->controlGroup = group;
        pipeline->factorBytes = modes.domain == spv::ExecutionModeTriangles ? sizeof(MTLTriangleTessellationFactorsHalf) : sizeof(MTLQuadTessellationFactorsHalf);
        auto evaluationRequest = prepare(*evaluationStage);
        evaluationRequest.tessellation = TessellationRole::Evaluation;
        evaluationRequest.inputs = controlInterface;
        evaluationRequest.modes = modes;
        evaluationRequest.points = false;
        descriptor.vertexFunction = TranslatedFunction(device, evaluationRequest, nullptr);
        const auto patchPoints = descriptor.vertexFunction.patchControlPointCount;
        if (patchPoints >= 0 && static_cast<std::uint64_t>(patchPoints) != pipeline->outputControlPoints) throw std::runtime_error("Metal backend: the tessellation evaluation function reads patches of " + std::to_string(patchPoints) + " control points, its pipeline declares " + std::to_string(pipeline->outputControlPoints));
        pipeline->stagesVertex = true;
        descriptor.tessellationPartitionMode = modes.spacing == spv::ExecutionModeSpacingFractionalEven ? MTLTessellationPartitionModeFractionalEven : modes.spacing == spv::ExecutionModeSpacingFractionalOdd ? MTLTessellationPartitionModeFractionalOdd : MTLTessellationPartitionModeInteger;
        descriptor.tessellationFactorFormat = MTLTessellationFactorFormatHalf;
        descriptor.tessellationFactorStepFunction = MTLTessellationFactorStepFunctionPerPatch;
        descriptor.tessellationOutputWindingOrder = modes.order == spv::ExecutionModeVertexOrderCw ? MTLWindingCounterClockwise : MTLWindingClockwise;
        descriptor.tessellationControlPointIndexType = MTLTessellationControlPointIndexTypeNone;
        descriptor.maxTessellationFactor = 64;
    }
    bool pullsAttributes = false;
    for (std::uint32_t i = 0; i < info.stageCount; ++i) {
        const auto& stage = info.pStages[i];
        if (tessellated && stage.stage != VK_SHADER_STAGE_FRAGMENT_BIT) continue;
        auto request = prepare(stage);
        if (stage.stage == VK_SHADER_STAGE_FRAGMENT_BIT && rasterizationDisabled) continue;
        const auto& words = As<ShaderModule>(stage.module)->words;
        if (stage.stage == VK_SHADER_STAGE_VERTEX_BIT && IsMslModule(words) && ShaderRecompiler::MslModulePullsVertexAttributes(words)) {
            request.pulledAttributes = PulledAttributesOf(info.pVertexInputState);
            pullsAttributes = true;
        }
        if (stage.stage == VK_SHADER_STAGE_VERTEX_BIT && IsMslModule(words)) pipeline->rectList = ShaderRecompiler::MslModuleDrawsRectLists(words);
        id<MTLFunction> function = TranslatedFunction(device, request, nullptr);
        if (stage.stage == VK_SHADER_STAGE_VERTEX_BIT) {
            descriptor.vertexFunction = function;
            pipeline->stagesVertex = true;
        } else if (stage.stage == VK_SHADER_STAGE_FRAGMENT_BIT) {
            descriptor.fragmentFunction = function;
            pipeline->stagesFragment = true;
        } else {
            throw MetalUnsupported("Metal backend: graphics stage " + std::to_string(static_cast<unsigned>(stage.stage)) + " is not implemented");
        }
    }
    if (!tessellated && !pullsAttributes && info.pVertexInputState != nullptr && info.pVertexInputState->vertexAttributeDescriptionCount != 0) {
        const auto& input = *info.pVertexInputState;
        if (FindIn<VkPipelineVertexInputDivisorStateCreateInfoKHR>(input.pNext, VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_KHR) != nullptr) throw MetalUnsupported("Metal backend: vertex attribute divisors are not implemented");
        MTLVertexDescriptor* vertex = [MTLVertexDescriptor vertexDescriptor];
        for (std::uint32_t i = 0; i < input.vertexBindingDescriptionCount; ++i) {
            const auto& binding = input.pVertexBindingDescriptions[i];
            if (binding.binding >= MaxVertexBindings) throw MetalUnsupported("Metal backend: vertex binding " + std::to_string(binding.binding) + " is out of range");
            auto* layoutDescriptor = vertex.layouts[VertexBufferBase + binding.binding];
            if (binding.stride == 0) {
                layoutDescriptor.stepFunction = MTLVertexStepFunctionConstant;
                layoutDescriptor.stepRate = 0;
                layoutDescriptor.stride = 4;
            } else {
                layoutDescriptor.stride = binding.stride;
                layoutDescriptor.stepFunction = binding.inputRate == VK_VERTEX_INPUT_RATE_INSTANCE ? MTLVertexStepFunctionPerInstance : MTLVertexStepFunctionPerVertex;
                layoutDescriptor.stepRate = 1;
            }
        }
        for (std::uint32_t i = 0; i < input.vertexAttributeDescriptionCount; ++i) {
            const auto& attribute = input.pVertexAttributeDescriptions[i];
            auto* attributeDescriptor = vertex.attributes[attribute.location];
            attributeDescriptor.format = VertexFormatOf(attribute.format);
            attributeDescriptor.offset = attribute.offset;
            attributeDescriptor.bufferIndex = VertexBufferBase + attribute.binding;
        }
        descriptor.vertexDescriptor = vertex;
    }
    pipeline->fan = !tessellated && info.pInputAssemblyState != nullptr && info.pInputAssemblyState->topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
    pipeline->drawStores = false;
    pipeline->tessellationStores = false;
    for (std::uint32_t i = 0; i < info.stageCount; ++i) {
        if (!StageStoresMemory(As<ShaderModule>(info.pStages[i].module)->words)) continue;
        pipeline->drawStores = true;
        if (tessellated && info.pStages[i].stage != VK_SHADER_STAGE_FRAGMENT_BIT) pipeline->tessellationStores = true;
    }
    if (pipeline->fan && info.pInputAssemblyState->primitiveRestartEnable) throw MetalUnsupported("Metal backend: triangle fans with primitive restart are not implemented");
    pipeline->primitive = tessellated || pipeline->fan ? MTLPrimitiveTypeTriangle : info.pInputAssemblyState != nullptr ? PrimitiveOf(info.pInputAssemblyState->topology) : MTLPrimitiveTypeTriangle;
    descriptor.inputPrimitiveTopology = TopologyClassOf(pipeline->primitive);
    for (std::size_t i = 0; i < formats.colors.size(); ++i) {
        if (formats.colors[i] == VK_FORMAT_UNDEFINED) continue;
        auto* color = descriptor.colorAttachments[i];
        color.pixelFormat = PixelFormatOf(formats.colors[i]);
        if (info.pColorBlendState != nullptr && i < info.pColorBlendState->attachmentCount) {
            const auto& blend = info.pColorBlendState->pAttachments[i];
            color.writeMask = WriteMaskOf(blend.colorWriteMask);
            color.blendingEnabled = blend.blendEnable ? YES : NO;
            if (blend.blendEnable) {
                color.sourceRGBBlendFactor = FactorOf(blend.srcColorBlendFactor);
                color.destinationRGBBlendFactor = FactorOf(blend.dstColorBlendFactor);
                color.rgbBlendOperation = OperationOf(blend.colorBlendOp);
                color.sourceAlphaBlendFactor = FactorOf(blend.srcAlphaBlendFactor);
                color.destinationAlphaBlendFactor = FactorOf(blend.dstAlphaBlendFactor);
                color.alphaBlendOperation = OperationOf(blend.alphaBlendOp);
            }
        }
    }
    if (info.pColorBlendState != nullptr) {
        if (info.pColorBlendState->logicOpEnable) throw MetalUnsupported("Metal backend: color logic operations are not implemented");
        std::copy(info.pColorBlendState->blendConstants, info.pColorBlendState->blendConstants + 4, pipeline->blendConstants.begin());
    }
    if (formats.depth != VK_FORMAT_UNDEFINED) {
        if (HasDepthFormat(depthFormat)) descriptor.depthAttachmentPixelFormat = depthFormat;
        if (HasStencilFormat(depthFormat)) descriptor.stencilAttachmentPixelFormat = depthFormat;
    }
    if (info.pRasterizationState != nullptr) {
        const auto& raster = *info.pRasterizationState;
        if (raster.pNext != nullptr) throw MetalUnsupported("Metal backend: conservative rasterization and provoking vertex modes are not implemented");
        descriptor.rasterizationEnabled = rasterizationDisabled ? NO : YES;
        pipeline->cull = raster.cullMode == VK_CULL_MODE_FRONT_BIT ? MTLCullModeFront : raster.cullMode == VK_CULL_MODE_BACK_BIT ? MTLCullModeBack : MTLCullModeNone;
        pipeline->winding = raster.frontFace == VK_FRONT_FACE_CLOCKWISE ? MTLWindingClockwise : MTLWindingCounterClockwise;
        pipeline->fill = raster.polygonMode == VK_POLYGON_MODE_LINE ? MTLTriangleFillModeLines : MTLTriangleFillModeFill;
        if (raster.polygonMode == VK_POLYGON_MODE_POINT) throw MetalUnsupported("Metal backend: point polygon mode is not implemented");
        pipeline->clip = raster.depthClampEnable ? MTLDepthClipModeClamp : MTLDepthClipModeClip;
        pipeline->depthBias = raster.depthBiasEnable == VK_TRUE;
        pipeline->biasConstant = raster.depthBiasConstantFactor;
        pipeline->biasSlope = raster.depthBiasSlopeFactor;
        pipeline->biasClamp = raster.depthBiasClamp;
    }
    if (info.pViewportState != nullptr) {
        const auto& viewports = *info.pViewportState;
        for (auto* next = static_cast<const VkBaseInStructure*>(viewports.pNext); next != nullptr; next = next->pNext) {
            if (next->sType != VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT) throw MetalUnsupported("Metal backend: viewport state extension " + std::to_string(static_cast<int>(next->sType)) + " is not implemented");
        }
        if (viewports.pViewports != nullptr) pipeline->viewports.assign(viewports.pViewports, viewports.pViewports + viewports.viewportCount);
        if (viewports.pScissors != nullptr) pipeline->scissors.assign(viewports.pScissors, viewports.pScissors + viewports.scissorCount);
        if (viewports.viewportCount > 1) throw MetalUnsupported("Metal backend: several viewports are not implemented");
    }
    if (info.pDynamicState != nullptr) {
        for (std::uint32_t i = 0; i < info.pDynamicState->dynamicStateCount; ++i) pipeline->dynamic |= DynamicBitOf(info.pDynamicState->pDynamicStates[i]);
    }
    if (info.pDepthStencilState != nullptr && formats.depth != VK_FORMAT_UNDEFINED) {
        pipeline->hasDepthStencil = true;
        pipeline->depthStencil = *info.pDepthStencilState;
        pipeline->depthStencil.pNext = nullptr;
    }
    NSError* error = nil;
    MTLRenderPipelineReflection* reflection = nil;
    pipeline->render = ArchivedRenderPipeline(device.pipelines, device.metal, descriptor, tessellated ? MTLPipelineOptionBindingInfo | MTLPipelineOptionBufferTypeInfo : MTLPipelineOptionNone, tessellated ? &reflection : nil, &error);
    if (pipeline->render == nil) throw std::runtime_error(std::string("Metal backend: render pipeline creation failed: ") + (error != nil ? error.localizedDescription.UTF8String : "unknown error"));
    HarvestLibraries(device.store, device.metal, descriptor);
    if (tessellated) {
        const auto pointBytes = BufferBytes(reflection.vertexBindings, TessellationInputBufferIndex);
        const auto patchBytes = BufferBytes(reflection.vertexBindings, TessellationPatchInputBufferIndex);
        if (pointBytes != 0 && pointBytes != pipeline->controlStride) throw MetalUnsupported("Metal backend: the tessellation control outputs and evaluation inputs have different layouts (" + std::to_string(pipeline->controlStride) + " and " + std::to_string(pointBytes) + " bytes per control point)");
        if (patchBytes != 0 && patchBytes != pipeline->patchStride) throw MetalUnsupported("Metal backend: the tessellation patch outputs and evaluation patch inputs have different layouts (" + std::to_string(pipeline->patchStride) + " and " + std::to_string(patchBytes) + " bytes per patch)");
    }
    return pipeline;
}

VkResult VKAPI_CALL CreateGraphicsPipelines(VkDevice device, VkPipelineCache, std::uint32_t count, const VkGraphicsPipelineCreateInfo* infos, const VkAllocationCallbacks*, VkPipeline* pipelines) {
    const AutoreleaseScope released;
    std::fill_n(pipelines, count, VK_NULL_HANDLE);
    for (std::uint32_t i = 0; i < count; ++i) pipelines[i] = To<VkPipeline>(GraphicsPipeline(*As<Device>(device), infos[i]).release());
    return VK_SUCCESS;
}

}

bool StageStoresMemory(std::span<const std::uint32_t> words) {
    return IsMslModule(words) ? ShaderRecompiler::MslModuleStoresMemory(words) : UseOf(words).stores;
}

bool DrawsHoistPast(VkPipeline pipeline) {
    return !As<Pipeline>(pipeline)->drawStores;
}

void RegisterGraphicsFunctions(const Register& use) {
    use("vkCreateRenderPass", reinterpret_cast<PFN_vkVoidFunction>(&CreateRenderPass));
    use("vkDestroyRenderPass", reinterpret_cast<PFN_vkVoidFunction>(&DestroyRenderPass));
    use("vkCreateFramebuffer", reinterpret_cast<PFN_vkVoidFunction>(&CreateFramebuffer));
    use("vkDestroyFramebuffer", reinterpret_cast<PFN_vkVoidFunction>(&DestroyFramebuffer));
    use("vkCreateGraphicsPipelines", reinterpret_cast<PFN_vkVoidFunction>(&CreateGraphicsPipelines));
}

}
