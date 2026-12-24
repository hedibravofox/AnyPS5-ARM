#include "MslText.hpp"
#include "Recompiler.hpp"
#include "PipelineSpecialization.hpp"
#include "Optimization/ResourceProgram.hpp"
#include <spirv/unified1/spirv.hpp>
#include <array>
#include <bit>
#include <cstdint>
#include <iostream>
#include <cstdio>
#include <functional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr std::array<std::uint32_t, 3> PositionExport{0xf80008cfu, 0u, 0xbf810000u};
constexpr std::array<std::uint32_t, 5> DomainPositionExport{0xf8000941u, 0u, 0xf80008cfu, 0x06050605u, 0xbf810000u};

ShaderRecompiler::RecompileRequest baseRequest(bool remap, ShaderRecompiler::ShaderStage stage = ShaderRecompiler::ShaderStage::Vertex) {
    using namespace ShaderRecompiler;
    RecompileRequest request{};
    const auto code = stage == ShaderStage::TessellationEvaluation ? std::span<const std::uint32_t>(DomainPositionExport) : std::span<const std::uint32_t>(PositionExport);
    request.shader = {stage, 0x10000u, code, 0, {}};
    request.context.waveSize = 64;
    ShaderVertexStageInfo vertex{};
    vertex.depthRemapMode = 2u;
    request.context.vertex = vertex;
    request.target.vulkanVersion = 0x00401000u;
    request.target.spirvVersion = 0x00010300u;
    request.target.subgroupSize = 64;
    static constexpr std::array<std::uint32_t, 3> capabilities{spv::CapabilityShader, spv::CapabilityClipDistance, spv::CapabilityTessellation};
    request.target.supportedCapabilities = capabilities;
    request.target.depthRangeRemap = remap;
    if (stage == ShaderStage::TessellationEvaluation) {
        request.target.tessellation = TessellationTargetLimits{32u, 128u, 128u, 128u, 4096u, 128u, 128u};
        request.graphics = GraphicsCompileContext{0u, {}, std::nullopt, TessellationConfiguration{3u, 3u, 1u, 2u, 2u}, {0u, 3u, 0u, 1u}};
    }
    request.layout.pushConstantSizeBytes = ShaderRecompiler::DepthRemapPushOffsetBytes;
    request.useCache = false;
    return request;
}

void require(bool condition, const char* what) {
    if (!condition) throw std::runtime_error(what);
}

std::string metalText(ShaderRecompiler::RecompileRequest request, const std::string& name) {
    request.target.subgroupSize = 32u;
    request.target.mslModules = true;
    return MslSource(ShaderRecompiler::Recompile(request), name);
}

std::string metalSpec(std::uint32_t offset) {
    return "APS5_SPEC_" + std::to_string(ShaderRecompiler::PipelineSpecialization::DepthRemapBase + offset);
}

std::function<bool(const std::string&)> metalClipLength(std::uint32_t length) {
    return [=](const std::string& text) { return CountText(text, "    float clip [[clip_distance]] [" + std::to_string(length) + "];\n") == 1u && CountText(text, "[[clip_distance]]") == 1u; };
}

std::string pushedWord(std::uint32_t index) {
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "aps5_push[0x%xu]", index);
    return text.data();
}

void metalRemapTests(ShaderRecompiler::ShaderStage stage) {
    using namespace ShaderRecompiler;
    const auto plain = metalText(baseRequest(false, stage), "vertex program without a depth remap");
    const auto remapped = metalText(baseRequest(true, stage), "vertex program with a depth remap");
    RequireMslText(plain, remapped, "a vertex program without a depth remap does not write one clip distance in the Metal text", metalClipLength(1u));
    RequireMslText(remapped, plain, "the remap does not add its two clip distances to the Metal text", metalClipLength(3u));
    const auto scale = pushedWord(DepthRemapPushOffsetBytes / 4u);
    const auto offset = pushedWord(DepthRemapPushOffsetBytes / 4u + 1u);
    const auto transforms = [&](const std::string& source) {
        const auto text = MslMain(source, "vertex program with a depth remap");
        const auto name = [&]() -> std::string {
            const auto end = text.find("_z = ");
            const auto begin = text.rfind("const float ", end);
            return end == std::string::npos || begin == std::string::npos ? std::string() : text.substr(begin + 12u, end - begin - 12u);
        }();
        if (name.empty()) return false;
        const auto copies = CountText(text, "const float " + name + "_z = ");
        const auto mode = metalSpec(0u);
        const auto z = name + "_z";
        return CountText(text, name + ".z = " + mode + " != 0u ? " + z + " * as_type<float>(" + scale + ") + " + name + ".w * as_type<float>(" + offset + ") : " + z + ";") == copies &&
            CountText(text, "aps5_out.clip[0] = " + mode + " != 0u ? (" + mode + " == 2u ? " + name + ".w + " + z + " : " + z + ") : 1.0f;") == copies &&
            CountText(text, "aps5_out.clip[1] = " + mode + " != 0u ? " + name + ".w - " + z + " : 1.0f;") == copies &&
            text.find("aps5_out.position = " + name + ";") > text.find(name + ".z = ");
    };
    const std::string message = "the Metal text does not scale the clip z by the first pushed word, offset it by w times the second, and clip against the guest's near and far planes";
    RequireMslText(remapped, ReplaceText(remapped, scale, offset), message, transforms);
    RequireMslText(remapped, ReplaceText(remapped, " == 2u ? ", " == 1u ? "), message, transforms);
    RequireMslText(remapped, ReplaceText(remapped, ".w - ", ".w + "), message, transforms);
    RequireMslText(plain, remapped, "a vertex program without a depth remap reads push data or a remap constant in the Metal text", [](const std::string& text) { return text.find("aps5_push[") == std::string::npos && text.find(metalSpec(0u)) == std::string::npos; });
    require(remapped.find(metalSpec(1u)) == std::string::npos && remapped.find(metalSpec(2u)) == std::string::npos && remapped.find(metalSpec(3u)) == std::string::npos, "the depth remap scale or offset is a fixed value of the Metal text");

    static constexpr std::array<std::uint32_t, 7> vertex{0xf80008cfu, 0u, 0xf80008dfu, 0u, 0xf80008efu, 0u, 0xbf810000u};
    static constexpr std::array<std::uint32_t, 9> domain{0xf8000941u, 0u, 0xf80008cfu, 0x05050505u, 0xf80008dfu, 0x05050505u, 0xf80008efu, 0x05050505u, 0xbf810000u};
    const auto distances = stage == ShaderStage::TessellationEvaluation ? std::span<const std::uint32_t>(domain) : std::span<const std::uint32_t>(vertex);
    auto full = baseRequest(true, stage);
    full.shader.code = distances;
    full.context.vertex->paClVsOutCntl = 0xc0003fu;
    const auto guest = metalText(full, "vertex program with six clip distances and a depth remap");
    RequireMslText(guest, remapped, "the remap does not keep six guest clip distances beside its two planes in the Metal text", metalClipLength(8u));
    auto cull = baseRequest(false, stage);
    cull.shader.code = distances;
    cull.context.vertex->paClVsOutCntl = 0x00400201u;
    const auto folded = metalText(cull, "vertex program with a cull distance");
    RequireMslText(folded, plain, "the Metal text does not write the guest cull distance as a clip distance beside the guest clip distance and the all-zero position distance", metalClipLength(3u));
}

void preparedTransformTests(ShaderRecompiler::ShaderStage stage) {
    using namespace ShaderRecompiler;
    auto request = baseRequest(true, stage);
    request.target.subgroupSize = 32u;
    request.target.mslModules = true;
    request.useCache = true;
    const auto handle = PrepareShader(request);
    const auto materialize = [&](std::uint32_t mode) {
        auto moved = request;
        moved.context.vertex->depthRemapMode = mode;
        const auto invocation = PreparedShaderInvocation::TryCreate(moved, handle);
        require(invocation.has_value(), "the prepared vertex shader did not match a request of its own mode");
        return invocation->Materialize(*invocation->Capture(SrtRuntime{}));
    };
    const auto prepared = UnpackMslModuleWords(GetPreparedArtifact(*handle).msl.Words()).source;
    require(prepared.find(metalSpec(0u)) != std::string::npos && prepared.find(metalSpec(1u)) == std::string::npos && prepared.find(metalSpec(2u)) == std::string::npos, "the depth remap mode is not the only fixed value of the prepared vertex shader");
    const auto first = materialize(2u);
    require(materialize(2u)->PipelineVariantId() == first->PipelineVariantId(), "the same depth remap mode did not reuse its materialized vertex shader");
    auto other = request;
    other.context.vertex->depthRemapMode = 1u;
    require(!PreparedShaderInvocation::TryCreate(other, handle).has_value(), "a prepared vertex shader matched a request of another depth remap mode");
}

void pushedTransformTests(ShaderRecompiler::ShaderStage stage) {
    using namespace ShaderRecompiler;
    auto crowded = baseRequest(true, stage);
    crowded.layout.pushConstantSizeBytes = DepthRemapPushOffsetBytes + 4u;
    bool refused = false;
    try {
        static_cast<void>(Recompile(crowded));
    } catch (const std::runtime_error&) {
        refused = true;
    }
    require(refused, "a remapped vertex shader with push data over the depth remap words was accepted");
}

void clipDistanceCapacityTests(ShaderRecompiler::ShaderStage stage) {
    using namespace ShaderRecompiler;
    static constexpr std::array<std::uint32_t, 7> vertex{0xf80008cfu, 0u, 0xf80008dfu, 0u, 0xf80008efu, 0u, 0xbf810000u};
    static constexpr std::array<std::uint32_t, 9> domain{0xf8000941u, 0u, 0xf80008cfu, 0x05050505u, 0xf80008dfu, 0x05050505u, 0xf80008efu, 0x05050505u, 0xbf810000u};
    auto request = baseRequest(true, stage);
    request.shader.code = stage == ShaderStage::TessellationEvaluation ? std::span<const std::uint32_t>(domain) : std::span<const std::uint32_t>(vertex);
    request.context.vertex->paClVsOutCntl = 0xc0003fu;
    for (const auto control : {0xc0007fu, 0xc0403fu, 0xc000ffu}) {
        request.context.vertex->paClVsOutCntl = control;
        const auto result = Recompile(request);
        require(result.msl.empty() && result.mslRefusal.find("two free clip-distance components") != std::string::npos, "a remap that exceeds the combined clip and cull distance capacity was accepted");
    }
}

}

int main() {
    using namespace ShaderRecompiler;
    try {
        for (const auto stage : {ShaderStage::Vertex, ShaderStage::TessellationEvaluation}) {
            metalRemapTests(stage);
            preparedTransformTests(stage);
            pushedTransformTests(stage);
            clipDistanceCapacityTests(stage);
        }
        std::cout << "Depth range remap tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Depth range remap test failed: " << error.what() << '\n';
        return 1;
    }
}
