#include "prx/libSceAgcDriver/Execution/include/MetalMslModule.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalDevice.hpp"

#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace AgcDriver::Metal {

namespace {

constexpr std::size_t HeaderWords = 7;

static_assert(sizeof(ShaderRequest) == 232, "ShaderRequest changed: decide whether MslModuleSettings passes the new field on");
static_assert(sizeof(ShaderTranslation) == 64, "ShaderTranslation changed: add the new field to the MSL module");

std::size_t WordsFor(std::size_t bytes) {
    return (bytes + sizeof(std::uint32_t) - 1) / sizeof(std::uint32_t);
}

void Setting(std::string& text, const char* name, std::uint32_t value) {
    char line[96];
    std::snprintf(line, sizeof(line), "#define %s 0x%xu\n", name, static_cast<unsigned>(value));
    text += line;
}

}

bool IsMslModule(std::span<const std::uint32_t> words) {
    return !words.empty() && words[0] == MslModuleMagic;
}

std::vector<std::uint32_t> PackMslModule(const ShaderTranslation& shader) {
    constexpr std::size_t largest = std::numeric_limits<std::uint32_t>::max();
    if (shader.entryPoint.empty() || shader.entryPoint.size() > largest || shader.source.size() > largest) throw std::runtime_error("Metal backend: an MSL module needs an entry point and at most 4 GiB of source");
    const auto entryWords = WordsFor(shader.entryPoint.size());
    std::vector<std::uint32_t> words(HeaderWords + entryWords + WordsFor(shader.source.size()), 0u);
    words[0] = MslModuleMagic;
    words[1] = MslModuleFormat;
    words[2] = shader.workgroup[0];
    words[3] = shader.workgroup[1];
    words[4] = shader.workgroup[2];
    words[5] = static_cast<std::uint32_t>(shader.entryPoint.size());
    words[6] = static_cast<std::uint32_t>(shader.source.size());
    std::memcpy(words.data() + HeaderWords, shader.entryPoint.data(), shader.entryPoint.size());
    std::memcpy(words.data() + HeaderWords + entryWords, shader.source.data(), shader.source.size());
    return words;
}

ShaderTranslation UnpackMslModule(std::span<const std::uint32_t> words) {
    if (words.size() < HeaderWords || words[0] != MslModuleMagic) throw std::runtime_error("Metal backend: the shader module is not an MSL module");
    if (words[1] != MslModuleFormat) throw std::runtime_error("Metal backend: MSL module format " + std::to_string(words[1]) + " is not format " + std::to_string(MslModuleFormat));
    const std::size_t entryBytes = words[5];
    const std::size_t sourceBytes = words[6];
    const auto entryWords = WordsFor(entryBytes);
    if (entryBytes == 0 || words.size() - HeaderWords < entryWords || words.size() - HeaderWords - entryWords != WordsFor(sourceBytes)) throw std::runtime_error("Metal backend: the MSL module's lengths do not match its " + std::to_string(words.size()) + " words");
    ShaderTranslation shader;
    shader.workgroup = {words[2], words[3], words[4]};
    shader.entryPoint.assign(reinterpret_cast<const char*>(words.data() + HeaderWords), entryBytes);
    shader.source.assign(reinterpret_cast<const char*>(words.data() + HeaderWords + entryWords), sourceBytes);
    return shader;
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

ShaderTranslation MslModuleTranslation(const ShaderRequest& request) {
    if (request.tessellation != TessellationRole::None) throw MetalUnsupported("Metal backend: MSL modules in tessellation pipelines are not implemented");
    if (request.specialization != nullptr && request.specialization->mapEntryCount != 0) throw MetalUnsupported("Metal backend: specialization constants on an MSL module are not implemented");
    auto shader = UnpackMslModule(request.spirv);
    if (shader.entryPoint != request.entryPoint) throw std::runtime_error("Metal backend: the pipeline names entry point " + request.entryPoint + " and its MSL module holds " + shader.entryPoint);
    shader.source.insert(0, MslModuleSettings(request));
    return shader;
}

}
