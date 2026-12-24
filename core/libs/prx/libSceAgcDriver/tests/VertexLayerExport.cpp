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

ShaderRecompiler::RecompileResult compile(std::uint32_t control) {
    using namespace ShaderRecompiler;
    static const std::array<std::uint32_t, 5> code{0xf80000cfu, 0x00000000u, 0xf80008dfu, 0x01010101u, 0xbf810000u};
    static const std::array<std::uint32_t, 3> withExtension{1u, 32u, 5254u};
    ShaderVertexStageInfo vertex{};
    vertex.paClVsOutCntl = control;
    RecompileRequest request{};
    request.shader = {ShaderStage::Vertex, 0x30000u, code, 0, {}};
    request.context.waveSize = 64;
    request.context.vertex = vertex;
    request.target.vulkanVersion = 0x00401000u;
    request.target.spirvVersion = 0x00010300u;
    request.target.subgroupSize = 32u;
    request.target.mslModules = true;
    request.target.supportedCapabilities = withExtension;
    request.layout.pushConstantSizeBytes = 128;
    request.useCache = false;
    return Recompile(request);
}

void checkMetalLayer(std::uint32_t enabled) {
    const auto source = [](std::uint32_t control) { return MslSource(compile(control), "vertex layer export"); };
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
        checkMetalLayer((1u << 18u) | (1u << 21u));
    } catch (const std::exception& error) {
        std::fprintf(stderr, "unexpected error: %s\n", error.what());
        return 1;
    }
    return 0;
}
