#include "MslText.hpp"
#include "Recompiler.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct Module {
    std::vector<std::uint32_t> capabilities;
    std::vector<std::string> extensions;
    bool layerOutput = false;
    std::uint32_t version = 0;
};

Module inspect(std::span<const std::uint32_t> words) {
    Module module;
    if (words.size() > 1) module.version = words[1];
    std::vector<std::uint32_t> layerIds;
    for (std::size_t at = 5; at < words.size();) {
        const auto length = words[at] >> 16u;
        const auto opcode = words[at] & 0xffffu;
        if (length == 0 || at + length > words.size()) break;
        if (opcode == 17u && length == 2) module.capabilities.push_back(words[at + 1]);
        if (opcode == 10u && length >= 2) module.extensions.emplace_back(reinterpret_cast<const char*>(&words[at + 1]));
        if (opcode == 71u && length == 4 && words[at + 2] == 11u && words[at + 3] == 9u) module.layerOutput = true;
        at += length;
    }
    return module;
}

bool has(std::span<const std::uint32_t> values, std::uint32_t value) {
    for (const auto entry : values) {
        if (entry == value) return true;
    }
    return false;
}

bool named(const std::vector<std::string>& values, std::string_view value) {
    for (const auto entry : values) {
        if (entry == value) return true;
    }
    return false;
}

ShaderRecompiler::RecompileResult compile(std::uint32_t control, bool layerExtension, bool metal) {
    using namespace ShaderRecompiler;
    static const std::array<std::uint32_t, 5> code{0xf80000cfu, 0x00000000u, 0xf80008dfu, 0x01010101u, 0xbf810000u};
    static const std::array<std::uint32_t, 3> withExtension{1u, 32u, 5254u};
    static const std::array<std::uint32_t, 2> without{1u, 32u};
    ShaderVertexStageInfo vertex{};
    vertex.paClVsOutCntl = control;
    RecompileRequest request{};
    request.shader = {ShaderStage::Vertex, 0x30000u, code, 0, {}};
    request.context.waveSize = 64;
    request.context.vertex = vertex;
    request.target.vulkanVersion = layerExtension ? 0x00401000u : 0x00402000u;
    request.target.spirvVersion = layerExtension ? 0x00010300u : 0x00010500u;
    request.target.subgroupSize = metal ? 32u : 64u;
    request.target.mslModules = metal;
    if (layerExtension) request.target.supportedCapabilities = withExtension;
    else request.target.supportedCapabilities = without;
    request.layout.pushConstantSizeBytes = 128;
    request.useCache = false;
    return Recompile(request);
}

Module recompile(std::uint32_t control, bool layerExtension) {
    return inspect(compile(control, layerExtension, false).spirv);
}

void checkMetalLayer(std::uint32_t enabled) {
    const auto source = [](std::uint32_t control) { return MslSource(compile(control, true, true), "vertex layer export"); };
    const auto writesLayer = [](const std::string& text) { return CountText(text, "    uint layer [[render_target_array_index]];\n") == 1u && CountText(text, "aps5_out.layer = ") == 1u && CountText(text, " & 0x7ffu;") == 1u; };
    const auto written = source(enabled);
    const auto ignored = source(0u);
    const std::string message = "a vertex layer export does not write the low 11 bits to the layer output of the Metal text";
    RequireMslText(written, ReplaceText(written, " & 0x7ffu;", ";"), message, writesLayer);
    RequireMslText(written, ReplaceText(written, "[[render_target_array_index]]", "[[user(layer)]]"), message, writesLayer);
    RequireMslText(ignored, written, "a misc export without USE_VTX_RENDER_TARGET_INDX writes a layer in the Metal text", [](const std::string& text) { return CountText(text, "render_target_array_index") == 0u && CountText(text, "aps5_out.layer") == 0u; });
}

}

int main() {
    try {
        constexpr std::uint32_t layer = (1u << 18u) | (1u << 21u);
        const auto extension = recompile(layer, true);
        if (!extension.layerOutput || !has(extension.capabilities, 5254u) || has(extension.capabilities, 69u) || !named(extension.extensions, "SPV_EXT_shader_viewport_index_layer") || extension.version != 0x00010300u) {
            std::fprintf(stderr, "a vertex layer export with VK_EXT_shader_viewport_index_layer: layer %d, version 0x%x\n", extension.layerOutput ? 1 : 0, extension.version);
            return 1;
        }
        const auto core = recompile(layer, false);
        if (!core.layerOutput || !has(core.capabilities, 69u) || has(core.capabilities, 5254u) || core.version != 0x00010500u) {
            std::fprintf(stderr, "a vertex layer export without the extension: layer %d, version 0x%x\n", core.layerOutput ? 1 : 0, core.version);
            return 1;
        }
        checkMetalLayer(layer);
        const auto ignored = recompile(0u, true);
        if (ignored.layerOutput || has(ignored.capabilities, 5254u)) {
            std::fprintf(stderr, "a misc export without USE_VTX_RENDER_TARGET_INDX wrote gl_Layer\n");
            return 1;
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "unexpected error: %s\n", error.what());
        return 1;
    }
    return 0;
}
