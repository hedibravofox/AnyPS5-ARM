#include "DeviceFeature.hpp"
#include "BdaAbi.hpp"
#include "MslText.hpp"
#include "Recompiler.hpp"
#include <array>
#include <cstdio>
#include <exception>
#include <initializer_list>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ShaderRecompiler;

void Check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

SpirvTarget Target(bool nativeFloat16) {
    static constexpr std::array<std::uint32_t, 5> plain{
        ShaderRecompiler::DeviceFeature::Int64, ShaderRecompiler::DeviceFeature::Float64, ShaderRecompiler::DeviceFeature::PhysicalStorageBufferAddresses, ShaderRecompiler::DeviceFeature::StorageBuffer8BitAccess, ShaderRecompiler::DeviceFeature::ClipDistance,
    };
    static constexpr std::array<std::uint32_t, 8> native{
        ShaderRecompiler::DeviceFeature::Int64, ShaderRecompiler::DeviceFeature::Float64, ShaderRecompiler::DeviceFeature::PhysicalStorageBufferAddresses, ShaderRecompiler::DeviceFeature::StorageBuffer8BitAccess, ShaderRecompiler::DeviceFeature::ClipDistance,
        ShaderRecompiler::DeviceFeature::Float16, ShaderRecompiler::DeviceFeature::RoundingModeRTE, ShaderRecompiler::DeviceFeature::DenormPreserve,
    };
    static constexpr std::array<std::string_view, 4> extensions{
        "SPV_EXT_descriptor_indexing", "SPV_KHR_8bit_storage", "SPV_KHR_float_controls", "SPV_KHR_physical_storage_buffer",
    };
    if (nativeFloat16) return {0x00401000u, 0x00010300u, 32, BdaAbi::Version, native, extensions, false, {1024, 1024, 64}, 1024, 32768, {}, {}};
    return {0x00401000u, 0x00010300u, 32, BdaAbi::Version, plain, extensions, false, {1024, 1024, 64}, 1024, 32768, {}, {}};
}

void CheckMslConversions(const RecompileResult& result) {
    const std::string name = "f16 single convert";
    const auto text = MslMain(MslSource(result, name), name);
    const auto accepts = [](const std::string& candidate) { return CountText(candidate, "aps5_f16_decoded(") == 4u && CountText(candidate, "aps5_f16_rte(") == 4u; };
    for (const std::string conversion : {"aps5_f16_decoded(", "aps5_f16_rte("}) {
        RequireMslText(text, text + conversion, name + ": the Metal text calls " + conversion + ") " + std::to_string(CountText(text, conversion)) + " times for four v_rcp_f16", accepts);
    }
}

void Compile(bool nativeFloat16) {
    std::vector<std::uint32_t> code{0xe0300000u, 0x80010100u, 0xbf8c3f70u};
    for (std::uint32_t op = 0; op < 4u; ++op) code.push_back(0x7e04a900u | (256u + (op == 0u ? 1u : 2u)));
    code.insert(code.end(), {0xe0700000u, 0x80010200u, 0xbf810000u});
    const std::span<const std::uint32_t> words(code);
    const std::array<MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(words)}}};
    const std::array<std::uint32_t, 8> userData{0u, 0u, 0u, 0u, 0x10000000u, 0u, 0x1000u, 0x31016facu};
    RecompileRequest request{};
    request.shader = {ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), words, 0, {}};
    request.target = Target(nativeFloat16);
    request.layout = {0, 0, 0, 128};
    request.context.waveSize = 32;
    request.context.userDataBaseRegister = 0;
    request.context.userData = userData;
    request.context.compute = ShaderComputeStageInfo{{32u, 1u, 1u}, 0u, {false, false, false}, false, 1u};
    request.context.memory = memory;
    request.useCache = false;
    CheckMslConversions(Recompile(request));
}

}

int main() {
    try {
        for (const bool nativeFloat16 : {false, true}) Compile(nativeFloat16);
        std::puts("f16 single convert tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
