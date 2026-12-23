#include "prx/libSceAgcDriver/Execution/include/MetalMslModule.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalDevice.hpp"
#include "MslBackend/MslEmitter.hpp"

#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace AgcDriver::Metal {

namespace {

static_assert(sizeof(ShaderRequest) == 232, "ShaderRequest changed: decide whether MslModuleSettings passes the new field on");
static_assert(sizeof(ShaderTranslation) == 64, "ShaderTranslation changed: add the new field to the MSL module");

void Setting(std::string& text, const char* name, std::uint32_t value) {
    char line[96];
    std::snprintf(line, sizeof(line), "#define %s 0x%xu\n", name, static_cast<unsigned>(value));
    text += line;
}

}

bool IsMslModule(std::span<const std::uint32_t> words) {
    return ShaderRecompiler::IsMslModuleWords(words);
}

std::vector<std::uint32_t> PackMslModule(const ShaderTranslation& shader) {
    try {
        return ShaderRecompiler::PackMslModuleWords({shader.source, shader.entryPoint, shader.workgroup});
    } catch (const std::runtime_error& error) {
        throw std::runtime_error(std::string("Metal backend: ") + error.what());
    }
}

ShaderTranslation UnpackMslModule(std::span<const std::uint32_t> words) {
    try {
        auto program = ShaderRecompiler::UnpackMslModuleWords(words);
        ShaderTranslation shader;
        shader.source = std::move(program.source);
        shader.entryPoint = std::move(program.entryPoint);
        shader.workgroup = program.workgroup;
        return shader;
    } catch (const std::runtime_error& error) {
        throw std::runtime_error(std::string("Metal backend: ") + error.what());
    }
}

std::string MslModuleResources(const ShaderRequest& request) {
    std::string text;
    for (const auto& binding : request.bindings) text += "#define APS5_SLOT_" + std::to_string(binding.set) + "_" + std::to_string(binding.binding) + " " + std::to_string(binding.slot) + "u\n";
    for (std::uint32_t set = 0; set < request.sizeSlots.size(); ++set) text += "#define APS5_SIZE_SLOT_" + std::to_string(set) + " " + std::to_string(request.sizeSlots[set]) + "u\n";
    if (request.specialization == nullptr) return text;
    const auto& info = *request.specialization;
    const auto* data = static_cast<const std::byte*>(info.pData);
    for (std::uint32_t index = 0; index < info.mapEntryCount; ++index) {
        const auto& entry = info.pMapEntries[index];
        if (entry.size != sizeof(std::uint32_t) || entry.offset > info.dataSize || info.dataSize - entry.offset < entry.size) throw std::runtime_error("Metal backend: a specialization constant of an MSL module is not a 32-bit value inside its data");
        std::uint32_t value = 0;
        std::memcpy(&value, data + entry.offset, sizeof(value));
        text += ShaderRecompiler::MslSpecializationDefine(entry.constantID, value);
    }
    return text;
}

std::string MslModuleSettings(const ShaderRequest& request) {
    std::string text;
    Setting(text, "APS5_MSL_CLIP_NEGATIVE_ONE_TO_ONE", request.clipNegativeOneToOne);
    Setting(text, "APS5_MSL_RASTERIZATION_DISABLED", request.rasterizationDisabled);
    Setting(text, "APS5_MSL_SAMPLE_RATE", request.sampleRate);
    Setting(text, "APS5_MSL_SAMPLE_MASK", request.sampleMask);
    Setting(text, "APS5_MSL_FIXED_SUBGROUP_SIZE", request.fixedSubgroupSize);
    Setting(text, "APS5_MSL_DEPTH_ATTACHMENT", request.depthAttachment);
    Setting(text, "APS5_MSL_STENCIL_ATTACHMENT", request.stencilAttachment);
    Setting(text, "APS5_MSL_POINTS", request.points);
    return text;
}

ShaderTranslation MslModuleTranslation(const ShaderRequest& request, bool guardSlots) {
    if (request.tessellation != TessellationRole::None) throw MetalUnsupported("Metal backend: MSL modules in tessellation pipelines are not implemented");
    auto shader = UnpackMslModule(request.spirv);
    if (shader.entryPoint != request.entryPoint && !(request.entryPoint == "main" && shader.entryPoint == "main0")) throw std::runtime_error("Metal backend: the pipeline names entry point " + request.entryPoint + " and its MSL module holds " + shader.entryPoint);
    shader.source.insert(0, (guardSlots ? std::string("#define APS5_MSL_GUARD_SLOTS 1\n") : std::string()) + MslModuleSettings(request) + MslModuleResources(request));
    return shader;
}

}
