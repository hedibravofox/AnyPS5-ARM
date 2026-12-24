#include "BdaAbi.hpp"
#include "MslText.hpp"
#include "Recompiler.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <span>
#include <spirv/unified1/spirv.hpp>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using namespace ShaderRecompiler;

constexpr std::array<std::uint32_t, 7> BufferCopy{0x34040082u, 0xe0301000u, 0x80000302u, 0xbf8c3f70u, 0xe0701400u, 0x80000302u, 0xbf810000u};
constexpr std::array<std::uint32_t, 4> PixelColor{0x7e0e02f2u, 0xf800180fu, 0x07070707u, 0xbf810000u};
constexpr std::array<std::uint32_t, 4> Descriptor{0x1000u, 0u, 2048u, 0x31016facu};

void Check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

struct Options {
    ShaderStage stage = ShaderStage::Compute;
    bool mslModules = true;
    bool omitSpirv = true;
    std::uint32_t waveSize = 32u;
};

RecompileResult Compile(std::span<const std::uint32_t> code, const Options& options) {
    static constexpr std::array<std::uint32_t, 7> capabilities{
        spv::CapabilityShader, spv::CapabilityInt64, spv::CapabilityGroupNonUniform, spv::CapabilityPhysicalStorageBufferAddresses, spv::CapabilityStorageBuffer8BitAccess,
        spv::CapabilityGroupNonUniformBallot, spv::CapabilityGroupNonUniformShuffle,
    };
    static constexpr std::array<std::string_view, 3> extensions{"SPV_KHR_storage_buffer_storage_class", "SPV_KHR_physical_storage_buffer", "SPV_KHR_8bit_storage"};
    RecompileRequest request{};
    request.shader = {options.stage, 0x20000u, code, 0, {}};
    request.context.waveSize = options.waveSize;
    request.context.userData = Descriptor;
    if (options.stage == ShaderStage::Fragment) {
        request.context.pixel = ShaderPixelStageInfo{};
        request.context.pixel->wave32 = true;
        request.context.pixel->targetOutputMode[0] = 9u;
        request.context.pixel->targetExportMapping.fill(0xe4u);
    } else {
        request.context.compute = ShaderComputeStageInfo{{64u, 1u, 1u}, 512u, {false, false, false}, false, 1u};
    }
    request.target.vulkanVersion = 0x00403000u;
    request.target.spirvVersion = 0x00010600u;
    request.target.subgroupSize = 32;
    request.target.bdaAbiVersion = BdaAbi::Version;
    request.target.supportedCapabilities = capabilities;
    request.target.supportedExtensions = extensions;
    request.target.maxWorkgroupSize = {1024u, 1024u, 64u};
    request.target.maxWorkgroupInvocations = 1024;
    request.target.maxWorkgroupSharedMemoryBytes = 49152;
    request.target.spannedWaves = true;
    request.target.mslModules = options.mslModules;
    request.target.omitSpirv = options.omitSpirv;
    request.layout = {0, 0, 0, 128};
    request.useCache = false;
    return Recompile(request);
}

bool SameSpecialization(const RecompileResult& left, const RecompileResult& right) {
    return std::ranges::equal(left.specialization, right.specialization, [](const auto& a, const auto& b) { return a.id == b.id && a.value == b.value; });
}

void CheckCompute(std::uint32_t waveSize) {
    const auto name = "wave" + std::to_string(waveSize) + " compute";
    const auto both = Compile(BufferCopy, {.omitSpirv = false, .waveSize = waveSize});
    const auto alone = Compile(BufferCopy, {.waveSize = waveSize});
    Check(!both.spirv.empty() && !both.msl.empty(), name + ": a target that wants SPIR-V did not get both forms");
    Check(alone.spirv.empty(), name + ": SPIR-V was written beside a Metal text");
    Check(!alone.msl.empty(), name + ": no Metal text: " + alone.mslRefusal);
    Check(std::ranges::equal(alone.msl.Words(), both.msl.Words()), name + ": the Metal text depends on the SPIR-V writer");
    Check(alone.bindings.size() == both.bindings.size(), name + ": the bindings depend on the SPIR-V writer");
    Check(SameSpecialization(alone, both), name + ": the pipeline values depend on the SPIR-V writer");
    Check(alone.fullSubgroups == both.fullSubgroups && alone.hostSubgroupSize == both.hostSubgroupSize && alone.splitStateLanes == both.splitStateLanes && alone.scratchPoolSlotDwords == both.scratchPoolSlotDwords,
        name + ": the execution values depend on the SPIR-V writer");
}

}

int main() {
    try {
        CheckCompute(32u);
        CheckCompute(64u);
        Check(!Compile(BufferCopy, {.mslModules = false}).spirv.empty(), "a target without Metal text got no SPIR-V");
        const auto pixel = Compile(PixelColor, {.stage = ShaderStage::Fragment});
        const auto pixelBoth = Compile(PixelColor, {.stage = ShaderStage::Fragment, .omitSpirv = false});
        Check(pixel.spirv.empty() && !pixel.msl.empty(), "a pixel program kept SPIR-V beside its Metal text");
        Check(!pixelBoth.spirv.empty() && std::ranges::equal(pixel.msl.Words(), pixelBoth.msl.Words()), "the Metal text of a pixel program depends on the SPIR-V writer");
        Check(pixel.facts == pixelBoth.facts && SameSpecialization(pixel, pixelBoth), "the facts or pipeline values of a pixel program depend on the SPIR-V writer");
        RecompileResult mesh;
        mesh.meshEmulation = MeshEmulationRole::Compute;
        SpirvTarget meshTarget{};
        meshTarget.spirvVersion = 0x00010300u;
        meshTarget.mslModules = true;
        const auto passBoth = BuildMeshPassthroughVertexShader(mesh, {}, meshTarget, false);
        meshTarget.omitSpirv = true;
        const auto pass = BuildMeshPassthroughVertexShader(mesh, {}, meshTarget, false);
        Check(!passBoth.spirv.empty() && pass.spirv.empty() && !pass.msl.empty(), "the pass-through stage of a mesh draw kept SPIR-V beside its Metal text");
        Check(std::ranges::equal(pass.msl.Words(), passBoth.msl.Words()) && pass.facts == passBoth.facts, "the pass-through stage of a mesh draw depends on the SPIR-V writer");
        const auto routes = ShaderRouteSummary();
        Check(routes.starts_with("SPIR-V modules written 5 for 9 compiled programs, "), "wrong count of written SPIR-V modules: " + routes);
        std::puts("Metal text first tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
