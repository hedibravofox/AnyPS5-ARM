#include "prx/libSceAgcDriver/Execution/include/MetalDevice.hpp"
#include <spirv_msl.hpp>
#include <algorithm>
#include <string>

namespace AgcDriver::Metal {

namespace {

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

}
