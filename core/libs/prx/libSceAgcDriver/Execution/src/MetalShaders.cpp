#include "prx/libSceAgcDriver/Execution/include/MetalDevice.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkanShaders.hpp"
#include <spirv_msl.hpp>
#include <algorithm>
#include <cstring>
#include <string>

namespace AgcDriver::Metal {

namespace {

constexpr std::uint64_t ConstantArgumentBufferBytes = 65536;

namespace SpirvCross = SPIRV_CROSS_NAMESPACE;
namespace SpvHeaders = SPIRV_CROSS_SPV_HEADER_NAMESPACE;

SpvHeaders::ExecutionModel ExecutionModelOf(ShaderRecompiler::ShaderStage stage) {
    switch (stage) {
    case ShaderRecompiler::ShaderStage::Vertex:
        return SpvHeaders::ExecutionModelVertex;
    case ShaderRecompiler::ShaderStage::Fragment:
        return SpvHeaders::ExecutionModelFragment;
    case ShaderRecompiler::ShaderStage::Compute:
        return SpvHeaders::ExecutionModelGLCompute;
    default:
        throw MetalUnsupported("Metal backend: shader stage " + std::to_string(static_cast<int>(stage)) + " is not implemented");
    }
}

}

MslShader TranslateShader(std::span<const std::uint32_t> spirv, ShaderRecompiler::ShaderStage stage) {
    const auto model = ExecutionModelOf(stage);
    try {
        SpirvCross::CompilerMSL compiler(spirv.data(), spirv.size());
        std::string name;
        for (const auto& entry : compiler.get_entry_points_and_stages()) {
            if (entry.execution_model != model) continue;
            if (!name.empty()) throw MetalUnsupported("Metal backend: a SPIR-V module with several entry points of one stage is not implemented");
            name = entry.name;
        }
        if (name.empty()) throw std::runtime_error("Metal backend: the SPIR-V module has no entry point for its stage");
        compiler.set_entry_point(name, model);
        auto options = compiler.get_msl_options();
        options.platform = SpirvCross::CompilerMSL::Options::macOS;
        options.set_msl_version(3, 0);
        compiler.set_msl_options(options);
        auto common = compiler.get_common_options();
        common.vertex.flip_vert_y = model == SpvHeaders::ExecutionModelVertex;
        compiler.set_common_options(common);
        const auto resources = compiler.get_shader_resources();
        const bool vertexInputs = model == SpvHeaders::ExecutionModelVertex && !resources.stage_inputs.empty();
        const bool extraOutputs = model == SpvHeaders::ExecutionModelFragment && std::any_of(resources.stage_outputs.begin(), resources.stage_outputs.end(), [&](const SpirvCross::Resource& output) {
            return compiler.get_decoration(output.id, SpvHeaders::DecorationLocation) != 0u;
        });
        MslShader shader;
        shader.source = compiler.compile();
        shader.entryPoint = compiler.get_cleansed_entry_point_name(name, model);
        shader.bindsResources = vertexInputs || extraOutputs || !resources.uniform_buffers.empty() || !resources.storage_buffers.empty() || !resources.storage_images.empty() || !resources.sampled_images.empty() || !resources.separate_images.empty() || !resources.separate_samplers.empty() || !resources.push_constant_buffers.empty() || !resources.atomic_counters.empty() || !resources.subpass_inputs.empty() || !resources.acceleration_structures.empty();
        return shader;
    } catch (const SpirvCross::CompilerError& error) {
        throw std::runtime_error(std::string("Metal backend: SPIR-V to MSL conversion failed: ") + error.what());
    }
}

namespace {

SpvHeaders::ExecutionModel ExecutionModelOf(VkShaderStageFlagBits stage) {
    switch (stage) {
    case VK_SHADER_STAGE_VERTEX_BIT:
        return SpvHeaders::ExecutionModelVertex;
    case VK_SHADER_STAGE_FRAGMENT_BIT:
        return SpvHeaders::ExecutionModelFragment;
    case VK_SHADER_STAGE_COMPUTE_BIT:
        return SpvHeaders::ExecutionModelGLCompute;
    default:
        throw MetalUnsupported("Metal backend: Vulkan shader stage " + std::to_string(static_cast<unsigned>(stage)) + " is not implemented");
    }
}

SpirvCross::SPIRType::BaseType BaseTypeOf(VkDescriptorType type) {
    switch (type) {
    case VK_DESCRIPTOR_TYPE_SAMPLER:
        return SpirvCross::SPIRType::Sampler;
    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
        return SpirvCross::SPIRType::SampledImage;
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
    case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
        return SpirvCross::SPIRType::Image;
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
        return SpirvCross::SPIRType::Void;
    default:
        throw MetalUnsupported("Metal backend: descriptor type " + std::to_string(static_cast<unsigned>(type)) + " is not implemented");
    }
}

void Specialize(SpirvCross::CompilerMSL& compiler, const VkSpecializationInfo* info) {
    if (info == nullptr) return;
    for (const auto& constant : compiler.get_specialization_constants()) {
        for (std::uint32_t i = 0; i < info->mapEntryCount; ++i) {
            const auto& entry = info->pMapEntries[i];
            if (entry.constantID != constant.constant_id) continue;
            auto& value = compiler.get_constant(constant.id);
            const auto* data = static_cast<const std::byte*>(info->pData) + entry.offset;
            if (entry.size == 8) {
                std::uint64_t wide = 0;
                std::memcpy(&wide, data, sizeof(wide));
                value.m.c[0].r[0].u64 = wide;
            } else if (entry.size == 4) {
                std::uint32_t narrow = 0;
                std::memcpy(&narrow, data, sizeof(narrow));
                value.m.c[0].r[0].u32 = narrow;
            } else {
                throw MetalUnsupported("Metal backend: a specialization constant of " + std::to_string(entry.size) + " bytes is not implemented");
            }
        }
    }
}

std::uint32_t ConstantValue(SpirvCross::CompilerMSL& compiler, std::uint32_t id, std::uint32_t fallback) {
    return id == 0 ? fallback : compiler.get_constant(id).scalar();
}

}

std::uint32_t DescriptorSlots(VkDescriptorType type, std::uint32_t count) {
    return type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ? count * 2u : count;
}

ShaderTranslation TranslateVulkanShader(const ShaderRequest& request) {
    const auto model = ExecutionModelOf(request.stage);
    try {
        SpirvCross::CompilerMSL compiler(request.spirv.data(), request.spirv.size());
        compiler.set_entry_point(request.entryPoint, model);
        auto options = compiler.get_msl_options();
        options.platform = SpirvCross::CompilerMSL::Options::macOS;
        options.set_msl_version(3, request.languageMinor);
        options.argument_buffers = true;
        options.argument_buffers_tier = SpirvCross::CompilerMSL::Options::ArgumentBuffersTier::Tier2;
        options.pad_argument_buffer_resources = true;
        options.force_active_argument_buffer_resources = true;
        options.texture_buffer_native = true;
        options.texture_1D_as_2D = true;
        options.fixed_subgroup_size = request.fixedSubgroupSize;
        options.check_discarded_frag_stores = true;
        options.agx_manual_cube_grad_fixup = true;
        options.replace_recursive_inputs = true;
        options.enable_frag_depth_builtin = request.depthAttachment;
        options.enable_frag_stencil_ref_builtin = request.stencilAttachment;
        options.enable_point_size_builtin = request.points;
        options.enable_point_size_default = request.points;
        options.default_point_size = 1.0f;
        options.dispatch_base = model == SpvHeaders::ExecutionModelGLCompute;
        options.enable_decoration_binding = false;
        options.disable_rasterization = request.rasterizationDisabled && model == SpvHeaders::ExecutionModelVertex;
        options.force_sample_rate_shading = request.sampleRate && model == SpvHeaders::ExecutionModelFragment;
        options.additional_fixed_sample_mask = model == SpvHeaders::ExecutionModelFragment ? request.sampleMask : 0xffffffffu;
        compiler.set_msl_options(options);
        auto common = compiler.get_common_options();
        common.vertex.fixup_clipspace = request.clipNegativeOneToOne && model == SpvHeaders::ExecutionModelVertex;
        common.vertex.flip_vert_y = model == SpvHeaders::ExecutionModelVertex;
        compiler.set_common_options(common);
        for (const auto& binding : request.bindings) {
            SpirvCross::MSLResourceBinding resource;
            resource.stage = model;
            resource.basetype = BaseTypeOf(binding.type);
            resource.desc_set = binding.set;
            resource.binding = binding.binding;
            resource.count = binding.count;
            resource.msl_buffer = binding.slot;
            resource.msl_texture = binding.slot;
            resource.msl_sampler = binding.type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ? binding.slot + binding.count : binding.slot;
            compiler.add_msl_resource_binding(resource);
        }
        for (std::uint32_t set = 0; set < request.sizeSlots.size(); ++set) {
            SpirvCross::MSLResourceBinding sizes;
            sizes.stage = model;
            sizes.basetype = SpirvCross::SPIRType::UInt;
            sizes.desc_set = set;
            sizes.binding = SpirvCross::kBufferSizeBufferBinding;
            sizes.count = 1;
            sizes.msl_buffer = request.sizeSlots[set];
            sizes.msl_texture = request.sizeSlots[set];
            sizes.msl_sampler = request.sizeSlots[set];
            compiler.add_msl_resource_binding(sizes);
        }
        std::array<std::uint32_t, MaxDescriptorSets> setSlots{};
        for (const auto& binding : request.bindings) {
            if (binding.set < MaxDescriptorSets) setSlots[binding.set] = std::max(setSlots[binding.set], binding.slot + DescriptorSlots(binding.type, binding.count));
        }
        for (std::uint32_t set = 0; set < request.sizeSlots.size() && set < MaxDescriptorSets; ++set) setSlots[set] = std::max(setSlots[set], request.sizeSlots[set] + 1);
        for (std::uint32_t set = 0; set < MaxDescriptorSets; ++set) {
            if (static_cast<std::uint64_t>(setSlots[set]) * sizeof(std::uint64_t) > ConstantArgumentBufferBytes) compiler.set_argument_buffer_device_address_space(set, true);
        }
        SpirvCross::MSLResourceBinding push;
        push.stage = model;
        push.basetype = SpirvCross::SPIRType::Void;
        push.desc_set = SpirvCross::kPushConstDescSet;
        push.binding = SpirvCross::kPushConstBinding;
        push.msl_buffer = PushConstantBufferIndex;
        compiler.add_msl_resource_binding(push);
        Specialize(compiler, request.specialization);
        ShaderTranslation translation;
        translation.source = compiler.compile();
        translation.entryPoint = compiler.get_cleansed_entry_point_name(request.entryPoint, model);
        if (model == SpvHeaders::ExecutionModelGLCompute) {
            SpirvCross::SpecializationConstant x, y, z;
            const auto builtin = compiler.get_work_group_size_specialization_constants(x, y, z);
            const bool sizedById = compiler.get_execution_mode_bitset().get(SpvHeaders::ExecutionModeLocalSizeId);
            const std::array<SpirvCross::SpecializationConstant, 3> specialized{x, y, z};
            for (std::uint32_t axis = 0; axis < 3; ++axis) {
                std::uint32_t size = sizedById ? ConstantValue(compiler, compiler.get_execution_mode_argument(SpvHeaders::ExecutionModeLocalSizeId, axis), 1u) : compiler.get_execution_mode_argument(SpvHeaders::ExecutionModeLocalSize, axis);
                if (builtin != 0) size = compiler.get_constant(builtin).scalar(0, axis);
                if (specialized[axis].id != 0) size = compiler.get_constant(specialized[axis].id).scalar();
                translation.workgroup[axis] = size;
            }
        }
        return translation;
    } catch (const SpirvCross::CompilerError& error) {
        throw std::runtime_error(std::string("Metal backend: SPIR-V to MSL conversion failed: ") + error.what());
    }
}

}
