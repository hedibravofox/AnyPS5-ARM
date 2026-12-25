#include "DeviceFeature.hpp"
#include "MslText.hpp"
#include "Recompiler.hpp"
#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {

void requireInvariantMslPosition(const ShaderRecompiler::RecompileResult& result, const std::string& what) {
    const auto text = MslSource(result, what);
    constexpr std::string_view position = "float4 position [[position, invariant]];";
    const auto accepts = [&](const std::string& candidate) { return CountText(candidate, "[[position") == 1u && CountText(candidate, position) == 1u; };
    RequireMslText(text, ReplaceText(text, "[[position, invariant]]", "[[position]]"), what + ": the Metal position output is not invariant", accepts);
}

void requireMslClipDistances(const ShaderRecompiler::RecompileResult& result, std::uint32_t length, const std::string& what) {
    const auto text = MslSource(result, what);
    const auto declaration = "float clip [[clip_distance]] [" + std::to_string(length) + "];";
    const auto accepts = [&](const std::string& candidate) { return CountText(candidate, "[[clip_distance]]") == 1u && CountText(candidate, declaration) == 1u; };
    RequireMslText(text, ReplaceText(text, declaration, "float clip [[clip_distance]] [" + std::to_string(length - 1u) + "];"), what + ": the Metal text does not declare " + std::to_string(length) + " clip distances", accepts);
}

constexpr std::array<std::uint32_t, 3> PositionExport{0xf80008cfu, 0u, 0xbf810000u};

constexpr std::array<std::uint32_t, 1> VertexCapabilities{ShaderRecompiler::DeviceFeature::ClipDistance};

ShaderRecompiler::RecompileRequest baseRequest(ShaderRecompiler::ShaderStage stage) {
    using namespace ShaderRecompiler;
    RecompileRequest request{};
    request.shader = {stage, 0x10000u, PositionExport, 0, {}};
    request.context.waveSize = 64;
    request.context.vertex = ShaderVertexStageInfo{};
    request.target.vulkanVersion = 0x00401000u;
    request.target.spirvVersion = 0x00010300u;
    request.target.subgroupSize = 64;
    request.target.supportedCapabilities = VertexCapabilities;
    request.layout.pushConstantSizeBytes = 128;
    request.useCache = false;
    return request;
}

void verifyVertex() {
    using namespace ShaderRecompiler;
    const auto result = Recompile(baseRequest(ShaderStage::Vertex));
    requireInvariantMslPosition(result, "vertex shader");
}

constexpr std::array<std::uint32_t, 7> DistanceExports{0xf80000dfu, 0u, 0xf80000efu, 0u, 0xf80008cfu, 0u, 0xbf810000u};

void verifyGuestClipDistances() {
    using namespace ShaderRecompiler;
    static constexpr std::array<std::uint32_t, 2> capabilities{ShaderRecompiler::DeviceFeature::ClipDistance, ShaderRecompiler::DeviceFeature::CullDistance};
    for (const auto [enabled, expected] : {std::pair{0x007fu, 8u}, std::pair{0x00ffu, 8u}, std::pair{0xf007u, 4u}, std::pair{0xf00fu, 4u}}) {
        auto request = baseRequest(ShaderStage::Vertex);
        request.shader.code = DistanceExports;
        request.target.supportedCapabilities = capabilities;
        request.context.vertex->paClVsOutCntl = 0x00c00000u | enabled;
        const auto result = Recompile(request);
        const auto what = "clip and cull distance enables " + std::to_string(enabled);
        if ((enabled & 0xff00u) == 0u) requireMslClipDistances(result, expected, what);
        else if (!result.msl.empty() || result.mslRefusal.find("cull distance") == std::string::npos) throw std::runtime_error(what + ": the Metal writer does not refuse the cull distances: " + result.mslRefusal);
    }
}

} // namespace

int main() {
    try {
        verifyVertex();
        verifyGuestClipDistances();
        std::cout << "Vertex position outputs are invariant\n";
        return 0;
    } catch (const std::exception& error) {
        const std::string message(error.what());
        std::cerr << message.substr(0, message.find("RecompileRequest:")) << '\n';
        return 1;
    }
}
