#include "prx/libSceAgcDriver/Execution/include/MetalMslModule.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalDevice.hpp"
#include "MslBackend/MslEmitter.hpp"

#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace AgcDriver::Metal {

namespace {

static_assert(sizeof(ShaderRequest) == 152, "ShaderRequest changed: decide whether MslModuleSettings passes the new field on");
static_assert(sizeof(ShaderTranslation) == 64, "ShaderTranslation changed: add the new field to the MSL module");

void Setting(std::string& text, const char* name, std::uint32_t value) {
    char line[96];
    std::snprintf(line, sizeof(line), "#define %s 0x%xu\n", name, static_cast<unsigned>(value));
    text += line;
}

const char* FetchOf(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R8_UNORM: return "aps5_fetch_unorm8<1u>";
    case VK_FORMAT_R8_SNORM: return "aps5_fetch_snorm8<1u>";
    case VK_FORMAT_R8_UINT: return "aps5_fetch<uchar, uint, 1u>";
    case VK_FORMAT_R8_SINT: return "aps5_fetch<char, int, 1u>";
    case VK_FORMAT_R8G8_UNORM: return "aps5_fetch_unorm8<2u>";
    case VK_FORMAT_R8G8_SNORM: return "aps5_fetch_snorm8<2u>";
    case VK_FORMAT_R8G8_UINT: return "aps5_fetch<uchar, uint, 2u>";
    case VK_FORMAT_R8G8_SINT: return "aps5_fetch<char, int, 2u>";
    case VK_FORMAT_R8G8B8A8_UNORM: return "aps5_fetch_unorm8<4u>";
    case VK_FORMAT_R8G8B8A8_SNORM: return "aps5_fetch_snorm8<4u>";
    case VK_FORMAT_R8G8B8A8_UINT: return "aps5_fetch<uchar, uint, 4u>";
    case VK_FORMAT_R8G8B8A8_SINT: return "aps5_fetch<char, int, 4u>";
    case VK_FORMAT_R16_UNORM: return "aps5_fetch_unorm16<1u>";
    case VK_FORMAT_R16_SNORM: return "aps5_fetch_snorm16<1u>";
    case VK_FORMAT_R16_UINT: return "aps5_fetch<ushort, uint, 1u>";
    case VK_FORMAT_R16_SINT: return "aps5_fetch<short, int, 1u>";
    case VK_FORMAT_R16_SFLOAT: return "aps5_fetch<half, float, 1u>";
    case VK_FORMAT_R16G16_UNORM: return "aps5_fetch_unorm16<2u>";
    case VK_FORMAT_R16G16_SNORM: return "aps5_fetch_snorm16<2u>";
    case VK_FORMAT_R16G16_UINT: return "aps5_fetch<ushort, uint, 2u>";
    case VK_FORMAT_R16G16_SINT: return "aps5_fetch<short, int, 2u>";
    case VK_FORMAT_R16G16_SFLOAT: return "aps5_fetch<half, float, 2u>";
    case VK_FORMAT_R16G16B16A16_UNORM: return "aps5_fetch_unorm16<4u>";
    case VK_FORMAT_R16G16B16A16_SNORM: return "aps5_fetch_snorm16<4u>";
    case VK_FORMAT_R16G16B16A16_UINT: return "aps5_fetch<ushort, uint, 4u>";
    case VK_FORMAT_R16G16B16A16_SINT: return "aps5_fetch<short, int, 4u>";
    case VK_FORMAT_R16G16B16A16_SFLOAT: return "aps5_fetch<half, float, 4u>";
    case VK_FORMAT_R32_UINT: return "aps5_fetch<uint, uint, 1u>";
    case VK_FORMAT_R32_SINT: return "aps5_fetch<int, int, 1u>";
    case VK_FORMAT_R32_SFLOAT: return "aps5_fetch_float32<1u>";
    case VK_FORMAT_R32G32_UINT: return "aps5_fetch<uint, uint, 2u>";
    case VK_FORMAT_R32G32_SINT: return "aps5_fetch<int, int, 2u>";
    case VK_FORMAT_R32G32_SFLOAT: return "aps5_fetch_float32<2u>";
    case VK_FORMAT_R32G32B32_UINT: return "aps5_fetch<uint, uint, 3u>";
    case VK_FORMAT_R32G32B32_SINT: return "aps5_fetch<int, int, 3u>";
    case VK_FORMAT_R32G32B32_SFLOAT: return "aps5_fetch_float32<3u>";
    case VK_FORMAT_R32G32B32A32_UINT: return "aps5_fetch<uint, uint, 4u>";
    case VK_FORMAT_R32G32B32A32_SINT: return "aps5_fetch<int, int, 4u>";
    case VK_FORMAT_R32G32B32A32_SFLOAT: return "aps5_fetch_float32<4u>";
    case VK_FORMAT_B8G8R8A8_UNORM: return "aps5_fetch_unorm8_bgra";
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return "aps5_fetch_unorm10a2";
    case VK_FORMAT_A2B10G10R10_SNORM_PACK32: return "aps5_fetch_snorm10a2";
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32: return "aps5_fetch_float11_11_10";
    case VK_FORMAT_E5B9G9R9_UFLOAT_PACK32: return "aps5_fetch_float9_9_9_5";
    default:
        throw MetalUnsupported("Metal backend: vertex format " + std::to_string(static_cast<int>(format)) + " is not implemented for a vertex function that fetches its own attributes");
    }
}

}

std::uint32_t DescriptorSlots(VkDescriptorType type, std::uint32_t count) {
    return type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ? count * 2 : count;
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
    Setting(text, "APS5_MSL_RECT_DRAW_BUFFER", RectDrawBufferIndex);
    for (const auto& attribute : request.pulledAttributes) {
        const auto name = "APS5_MSL_ATTRIBUTE_" + std::to_string(attribute.location);
        text += "#define " + name + "_FETCH " + FetchOf(attribute.format) + "\n";
        text += "#define " + name + "_BUFFER " + std::to_string(attribute.buffer) + "\n";
        Setting(text, (name + "_OFFSET").c_str(), attribute.offset);
        Setting(text, (name + "_STRIDE").c_str(), attribute.stride);
        Setting(text, (name + "_PER_INSTANCE").c_str(), attribute.perInstance);
    }
    if (request.tessellation == TessellationRole::Vertex) Setting(text, "APS5_MSL_TESS_INDEX_BYTES", request.indexBytes);
    return text;
}

ShaderTranslation MslModuleTranslation(const ShaderRequest& request, bool guardSlots) {
    if ((request.tessellation == TessellationRole::Control || request.tessellation == TessellationRole::Evaluation) && !ShaderRecompiler::MslModuleTessellationModes(request.words)) throw MetalUnsupported("Metal backend: an MSL module without tessellation modes in a tessellation stage");
    auto shader = UnpackMslModule(request.words);
    if (shader.entryPoint != request.entryPoint && !(request.entryPoint == "main" && shader.entryPoint == "main0")) throw std::runtime_error("Metal backend: the pipeline names entry point " + request.entryPoint + " and its MSL module holds " + shader.entryPoint);
    shader.source.insert(0, (guardSlots ? std::string("#define APS5_MSL_GUARD_SLOTS 1\n") : std::string()) + MslModuleSettings(request) + MslModuleResources(request));
    return shader;
}

}
