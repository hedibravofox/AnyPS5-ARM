#include "BdaAbi.hpp"
#include "EmitterSupport/ProgramRequirements.hpp"
#include "MslBackend/MslEmitter.hpp"
#include "prx/libSceAgcDriver/Graphics/include/DrawVerifier.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Pipeline.hpp"
#include "prx/libSceAgcDriver/Graphics/include/PipelineSpecialization.hpp"
#include "prx/libSceAgcDriver/Graphics/include/VertexInput.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace AgcDriver::Graphics {
namespace {

struct Interface {
    std::map<std::uint32_t, std::string> inputs;
    std::map<std::uint32_t, std::string> outputs;
    std::optional<std::string> secondSource;
};

}

bool DeclaresEarlyFragmentTests(const ShaderRecompiler::RecompileResult& program) {
    return program.facts.earlyFragmentTests;
}

namespace {

bool TessellationStage(ShaderRecompiler::ShaderStage stage) {
    using Stage = ShaderRecompiler::ShaderStage;
    return stage == Stage::Local || stage == Stage::TessellationControl || stage == Stage::TessellationEvaluation;
}

void CheckTessellationModes(const CompiledShader& compiled, const State& state) {
    const auto modes = ShaderRecompiler::MslModuleTessellationModes(compiled.program->msl.Words());
    Require(modes.has_value(), "the Metal text of a tessellation stage names no tessellation modes");
    const auto& expected = *state.stages.tessellation;
    Require(modes->inputControlPoints == expected.inputControlPoints && modes->outputControlPoints == expected.outputControlPoints, "the Metal text of a tessellation stage disagrees with the pipeline's control-point counts");
    Require(modes->domain == expected.domain && modes->partitioning == expected.partitioning && modes->outputTopology == expected.outputTopology, "the Metal text of a tessellation stage disagrees with the pipeline's domain, partitioning or output topology");
}

void CheckPatchConstantReads(const ShaderRecompiler::RecompileResult& hull, const ShaderRecompiler::RecompileResult& domain) {
    const auto limit = domain.facts.tessellationControlStrideLimit;
    Require(limit == 0u || hull.facts.tessellationControlStride <= limit, "the domain shader reads patch constants inside the hull shader's control points");
}

Interface InterfaceOf(const CompiledShader& compiled, const State& state) {
    const auto& shader = *compiled.program;
    const auto& facts = shader.facts;
    Interface module;
    if (EmulatedMesh(compiled)) return module;
    const bool local = compiled.stage == ShaderRecompiler::ShaderStage::Local;
    if (compiled.stage == ShaderRecompiler::ShaderStage::Vertex || local) {
        for (const auto& attribute : shader.vertexAttributes) Require(module.inputs.emplace(attribute.location, "vertex:" + VertexAttributeSignature(attribute)).second, "duplicate vertex attribute metadata");
        Require(module.inputs.size() == facts.inputs.size() && std::ranges::all_of(facts.inputs, [&](std::uint32_t location) { return module.inputs.contains(location); }), "vertex attribute metadata disagrees with shader input");
        if (local) return module;
        for (const auto location : facts.outputs) module.outputs.emplace(location, "vertex:f32x4");
        Require(state.rasterizerDiscard || facts.exportsPosition, "vertex shader does not export position");
        return module;
    }
    Require(shader.vertexAttributes.empty(), "vertex attribute metadata is invalid for this stage");
    if (TessellationStage(compiled.stage)) {
        CheckTessellationModes(compiled, state);
        if (compiled.stage == ShaderRecompiler::ShaderStage::TessellationControl) return module;
        for (const auto location : facts.outputs) module.outputs.emplace(location, "vertex:f32x4");
        Require(state.rasterizerDiscard || facts.exportsPosition, "tessellation evaluation shader does not export position");
        return module;
    }
    for (const auto location : facts.inputs) module.inputs.emplace(location, "vertex:f32x4");
    for (const auto location : facts.outputs) {
        const bool uintOutput = std::ranges::find(facts.uintOutputs, location) != facts.uintOutputs.end();
        if (state.dualSourceBlend && location == 1u) {
            module.secondSource = uintOutput ? "u32x4" : "f32x4";
            continue;
        }
        const bool packed = std::ranges::any_of(state.colors, [&](const ColorTarget& target) { return target.exportIndex == location && target.packing != ShaderRecompiler::ColorExportPacking::None; });
        module.outputs.emplace(location, uintOutput || packed ? "vertex:u32x4" : "vertex:f32x4");
        if (state.reversedBlend != 0 && location == 0u && !uintOutput) module.secondSource = "f32x4";
    }
    return module;
}

}

std::set<std::uint32_t> ValidateShaders(std::span<const CompiledShader> shaders, const State& state, bool meshShader) {
    using Stage = ShaderRecompiler::ShaderStage;
    const bool tessellation = state.stages.path == ShaderPath::Tessellation;
    const bool mesh = state.stages.path == ShaderPath::Geometry;
    Require(state.stages.path == ShaderPath::Vertex || tessellation || mesh, "unsupported graphics shader path");
    Require(state.stages.mesh.has_value() == mesh && state.stages.tessellation.has_value() == tessellation, "graphics stage configuration disagrees with its path");
    Require(!state.rectList || (state.stages.path == ShaderPath::Vertex && state.topology == VK_PRIMITIVE_TOPOLOGY_PATCH_LIST && state.cullMode == VK_CULL_MODE_NONE), "invalid rect-list pipeline state");
    const bool emulated = mesh && !shaders.empty() && EmulatedMesh(shaders.front());
    // Without mesh shaders (MoltenVK) a mesh stage runs emulated as compute.
    Require(!mesh || meshShader || emulated, "device does not support mesh shaders");
    Require(shaders.size() == (tessellation ? 4u : emulated ? 3u : 2u), "incorrect graphics stage count");
    Require(!emulated || shaders[1].program->meshEmulation == ShaderRecompiler::MeshEmulationRole::Passthrough, "an emulated mesh stage needs its pass-through vertex stage");
    const bool captured = tessellation && state.tessellationCapture != nullptr;
    Require(!captured || state.rasterizerDiscard, "a captured tessellation pass must discard its primitives");
    const std::array<Stage, 4> tessStages{Stage::Local, Stage::TessellationControl, Stage::TessellationEvaluation, captured ? Stage::Geometry : Stage::Fragment};
    static_cast<void>(AssemblePushConstants(shaders));
    Interface previous;
    for (std::size_t i = 0; i < shaders.size(); ++i) {
        const auto expected = tessellation ? tessStages[i] : emulated && i == 1 ? Stage::Vertex : i == shaders.size() - 1 ? Stage::Fragment : state.stages.path == ShaderPath::Geometry ? Stage::Mesh : Stage::Vertex;
        Require(shaders[i].program != nullptr, "missing compiled shader");
        Require(shaders[i].stage == expected, "graphics stage order disagrees");
        for (const auto& binding : shaders[i].program->bindings) Require(binding.descriptorSet == ShaderRecompiler::RuntimeAbi::DescriptorSet || (shaders[i].stage == ShaderRecompiler::ShaderStage::Fragment && binding.descriptorSet == ShaderRecompiler::RuntimeAbi::FragmentDescriptorSet), "graphics resource uses a descriptor set other than its stage's");
    }
    if (tessellation) CheckPatchConstantReads(*shaders[1].program, *shaders[2].program);
    RequirePipelineText(state, shaders);
    for (std::size_t i = 0; i < shaders.size(); ++i) {
        PipelineSpecialization::Validate(*shaders[i].program);
        const auto current = InterfaceOf(shaders[i], state);
        if (i != 0) {
            for (const auto& [location, signature] : current.inputs) {
                const auto output = previous.outputs.find(location);
                if (output == previous.outputs.end() || output->second != signature) {
                    std::string exports;
                    for (const auto value : shaders[i - 1].program->parameterExports) exports += " " + std::to_string(value);
                    std::string parameters;
                    for (const auto& parameter : shaders[i].program->fragmentParameters) parameters += " " + std::to_string(parameter.location) + "<-" + std::to_string(parameter.sourceLocation);
                    std::string outputs;
                    for (const auto& [index, kind] : previous.outputs) outputs += " " + std::to_string(index) + ":" + kind;
                    Require(false, "graphics interfaces disagree at location " + std::to_string(location) +
                        " (stage " + std::to_string(i - 1) + " output " +
                        (output == previous.outputs.end() ? "missing" : output->second) +
                        ", stage " + std::to_string(i) + " input " + signature + "; previous outputs:" + outputs + "; parameter exports:" + exports + "; fragment parameters:" + parameters + ")");
                }
            }
        }
        previous = current;
    }
    if (captured) return {};
    const auto attachments = std::max<std::size_t>(state.blends.size(), 1u);
    std::set<std::uint32_t> locations;
    for (const auto& [location, signature] : previous.outputs) {
        if (location >= attachments) continue;
        const auto color = std::find_if(state.colors.begin(), state.colors.end(), [&](const ColorTarget& target) { return target.exportIndex == location; });
        const bool uintExport = color != state.colors.end() && color->uintExport;
        const bool packed = color != state.colors.end() && color->packing != ShaderRecompiler::ColorExportPacking::None;
        Require(color == state.colors.end() || signature == (uintExport || packed ? "vertex:u32x4" : "vertex:f32x4"), packed ? "fragment shader must export uint4 words to its packed color attachments" : uintExport ? "fragment shader must export uint4 colors to its unsigned integer attachments" : "fragment shader must export float4 colors to its attachments");
        locations.insert(location);
    }
    Require((!state.dualSourceBlend && state.reversedBlend == 0) || previous.secondSource == "f32x4", "dual-source blending needs a float4 second color at location 0 index 1");
    return locations;
}

void ValidateShaderPair(const ShaderRecompiler::RecompileResult& vertex, const ShaderRecompiler::RecompileResult& fragment) {
    const std::array<CompiledShader, 2> shaders{{{ShaderRecompiler::ShaderStage::Vertex, &vertex, 0}, {ShaderRecompiler::ShaderStage::Fragment, &fragment, static_cast<std::uint32_t>(vertex.pushConstants.size())}}};
    State state{};
    state.stages.path = ShaderPath::Vertex;
    ValidateShaders(shaders, state);
}

}
