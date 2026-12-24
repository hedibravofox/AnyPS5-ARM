#include "MslText.hpp"
#include "Recompiler.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <span>
#include <string>

namespace {

using namespace ShaderRecompiler;

constexpr std::array<std::uint32_t, 6> PrimitiveAndPosition{0x7e000208u, 0xf8000141u, 0u, 0xf80008cfu, 0u, 0xbf810000u};
constexpr std::array<std::uint32_t, 8> PrimitiveLayerAndPosition{0x7e000208u, 0xf8000141u, 0u, 0xf80000dfu, 0u, 0xf80008cfu, 0u, 0xbf810000u};
constexpr std::array<std::uint32_t, 8> CrossLanePrimitiveAndPosition{0x7e000208u, 0x7e000500u, 0x7e000200u, 0xf8000141u, 0u, 0xf80008cfu, 0u, 0xbf810000u};
constexpr std::array<std::uint32_t, 10> CrossLanePrimitiveLayerAndPosition{0x7e000208u, 0x7e000500u, 0x7e000200u, 0xf8000141u, 0u, 0xf80000dfu, 0u, 0xf80008cfu, 0u, 0xbf810000u};
constexpr std::uint32_t LayerOutput = (1u << 18u) | (1u << 21u);

std::string Text(std::span<const std::uint32_t> code, std::uint32_t paClVsOutCntl, std::uint32_t waveSize) {
    static constexpr std::array<std::uint32_t, 12> userWords{0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0x3f000000u, 0u, 0u, 0u};
    RecompileRequest request{};
    request.shader = {ShaderStage::Mesh, 0x10000u, code, 0, {}};
    request.context.waveSize = waveSize;
    request.context.vertex = ShaderVertexStageInfo{};
    request.context.vertex->paClVsOutCntl = paClVsOutCntl;
    request.context.userData = userWords;
    request.target.vulkanVersion = 0x00401000u;
    request.target.spirvVersion = 0x00010400u;
    request.target.subgroupSize = 32u;
    request.target.maxWorkgroupSize = {1024u, 1024u, 64u};
    request.target.maxWorkgroupInvocations = 1024u;
    request.target.maxWorkgroupSharedMemoryBytes = 32768u;
    request.target.meshAsCompute = true;
    request.target.mslModules = true;
    request.layout.pushConstantSizeBytes = MeshDrawPushOffsetBytes;
    request.graphics = GraphicsCompileContext{0u, {}, MeshConfiguration{4u, 1u, 3u, 3u, 1u, 64u, 128u, 0u, 4u}, std::nullopt, {}};
    request.useCache = false;
    return MslSource(Recompile(request), "mesh program");
}

void CheckOutputs(std::span<const std::uint32_t> code, std::uint32_t control, bool layer, std::uint32_t waveSize, std::uint32_t halves) {
    const auto label = "wave" + std::to_string(waveSize) + " mesh program" + (halves == 2u ? " in two halves" : "") + (layer ? " with a layer" : "");
    const auto source = Text(code, control, waveSize);
    const auto text = MslMain(source, label);
    const auto staging = "aps5_mesh_lane aps5_mesh[" + std::to_string(halves) + "] = {};";
    const auto starts = [&](const std::string& body) {
        const auto call = body.find("aps5_guest_mesh(");
        if (call == std::string::npos || body.find(staging) > call) return false;
        for (std::uint32_t half = 0; half < halves; ++half) {
            if (body.find("aps5_mesh[" + std::to_string(half) + "].primitive = 0x80000000u;") > call) return false;
        }
        return true;
    };
    RequireMslText(text, ReplaceText(text, staging, staging.substr(0, staging.find(" = {}")) + ";"), label + ": outputs the guest leaves unwritten do not start at zero in the Metal text", starts);
    RequireMslText(text, ReplaceText(text, ".primitive = 0x80000000u;", ".primitive = 0u;"), label + ": a primitive the guest leaves unwritten is not culled in the Metal text", starts);
    const std::string culled = "drawn ? uint4(corners + aps5_first_vertex, layer) : uint4(0u, 0u, 0u, 0x80000000u);";
    const auto decides = [&](const std::string& body) {
        return CountText(body, "< aps5_primitives && (packed & 0x80000000u) == 0u;") == halves && CountText(body, culled) == halves && CountText(body, "const uint packed = aps5_mesh[") == halves;
    };
    const auto message = label + ": the null primitive bit or the primitive count does not decide whether a primitive is drawn in the Metal text";
    RequireMslText(text, ReplaceText(text, " && (packed & 0x80000000u) == 0u;", ";"), message, decides);
    RequireMslText(text, ReplaceText(text, "< aps5_primitives && ", "< 0x80u && "), message, decides);
    RequireMslText(text, ReplaceText(text, ": uint4(0u, 0u, 0u, 0x80000000u)", ": uint4(0u)"), message, decides);
    const auto layers = [&](const std::string& body) {
        return CountText(body, "const uint layer = " + std::string(layer ? "aps5_mesh_layers[corners[" : "0u;")) == halves && (body.find("threadgroup uint aps5_mesh_layers[") != std::string::npos) == layer;
    };
    RequireMslText(text, ReplaceText(text, "const uint layer = ", "const uint layer = 1u + "), label + ": the primitive does not take the layer of its provoking vertex, or zero without one, in the Metal text", layers);
}

}

int main() {
    try {
        for (const std::uint32_t waveSize : {32u, 64u}) {
            CheckOutputs(PrimitiveAndPosition, 0u, false, waveSize, 1u);
            CheckOutputs(PrimitiveLayerAndPosition, LayerOutput, true, waveSize, 1u);
        }
        CheckOutputs(CrossLanePrimitiveAndPosition, 0u, false, 64u, 2u);
        CheckOutputs(CrossLanePrimitiveLayerAndPosition, LayerOutput, true, 64u, 2u);
        std::puts("Metal mesh program tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
