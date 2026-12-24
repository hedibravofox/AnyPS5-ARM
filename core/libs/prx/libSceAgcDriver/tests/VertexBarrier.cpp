#include "MslText.hpp"
#include "Recompiler.hpp"
#include <spirv/unified1/spirv.hpp>
#include <array>
#include <cstdint>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>

namespace {

constexpr std::array<std::uint32_t, 4> BarrierExport{0xbf8a0000u, 0xf80008cfu, 0u, 0xbf810000u};
constexpr std::array<std::uint32_t, 6> StoreBarrierExport{0xe0700000u, 0x80000000u, 0xbf8a0000u, 0xf80008cfu, 0u, 0xbf810000u};
constexpr std::array<std::uint32_t, 6> LeadingBarrierLds{0xbf8a0000u, 0xd8340000u, 0u, 0xf80008cfu, 0u, 0xbf810000u};
constexpr std::array<std::uint32_t, 7> ScalarBarrierLds{0xbe8003c1u, 0xbf8a0000u, 0xd8340000u, 0u, 0xf80008cfu, 0u, 0xbf810000u};

constexpr std::array<std::uint32_t, 1> VertexCapabilities{spv::CapabilityClipDistance};

ShaderRecompiler::RecompileRequest vertexRequest(std::span<const std::uint32_t> code) {
    static constexpr std::array<std::uint32_t, 4> buffer{0x10000000u, 0u, 0x1000u, 0x31016facu};
    using namespace ShaderRecompiler;
    RecompileRequest request{};
    request.shader = {ShaderStage::Vertex, 0x10000u, code, 0, {}};
    request.context.waveSize = 32;
    request.context.vertex = ShaderVertexStageInfo{};
    request.context.userData = buffer;
    request.target.vulkanVersion = 0x00401000u;
    request.target.spirvVersion = 0x00010300u;
    request.target.subgroupSize = 32;
    request.target.supportedCapabilities = VertexCapabilities;
    request.layout.pushConstantSizeBytes = 128;
    request.target.mslModules = true;
    request.useCache = false;
    return request;
}

void requireNoBarrier(std::span<const std::uint32_t> code, const std::string& message) {
    const auto text = MslMain(MslSource(ShaderRecompiler::Recompile(vertexRequest(code)), "vertex s_barrier"), "vertex s_barrier");
    RequireMslText(text, ReplaceText(text, "return", "threadgroup_barrier(mem_flags::mem_threadgroup); return"), message, [](const std::string& body) { return CountText(body, "_barrier(") == 0; });
}

void verifyBarrierWithoutMemory() {
    requireNoBarrier(BarrierExport, "a vertex program's s_barrier became a barrier in the Metal vertex function");
}

void verifyBarrierBeforeLds() {
    for (const auto code : {std::span<const std::uint32_t>(LeadingBarrierLds), std::span<const std::uint32_t>(ScalarBarrierLds)}) {
        const auto result = ShaderRecompiler::Recompile(vertexRequest(code));
        if (!result.msl.empty() || result.mslRefusal != "LDS in a vertex function") throw std::runtime_error("a vertex program with an s_barrier before its LDS access is not refused for its LDS access: " + result.mslRefusal);
    }
}

void verifyBarrierAfterStore() {
    const auto result = ShaderRecompiler::Recompile(vertexRequest(StoreBarrierExport));
    if (!result.msl.empty() || result.mslRefusal != "s_barrier in a vertex function that accesses LDS or GDS or writes memory") throw std::runtime_error("a vertex program with an s_barrier after a memory write is not refused: " + result.mslRefusal);
}

} // namespace

int main() {
    try {
        verifyBarrierWithoutMemory();
        verifyBarrierBeforeLds();
        verifyBarrierAfterStore();
        std::cout << "vertex barrier tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        const std::string message(error.what());
        std::cerr << message.substr(0, message.find("RecompileRequest:")) << '\n';
        return 1;
    }
}
