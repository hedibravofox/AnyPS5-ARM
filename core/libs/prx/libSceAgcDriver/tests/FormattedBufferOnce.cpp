#include "DeviceFeature.hpp"
#include "BdaAbi.hpp"
#include "MslText.hpp"
#include "Recompiler.hpp"
#include <array>
#include <cstdio>
#include <exception>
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

SpirvTarget Target() {
    static constexpr std::array<std::uint32_t, 5> capabilities{
        ShaderRecompiler::DeviceFeature::Int64, ShaderRecompiler::DeviceFeature::PhysicalStorageBufferAddresses, ShaderRecompiler::DeviceFeature::StorageBuffer8BitAccess, ShaderRecompiler::DeviceFeature::ClipDistance, ShaderRecompiler::DeviceFeature::Int64Atomics,
    };
    static constexpr std::array<std::string_view, 4> extensions{
        "SPV_EXT_descriptor_indexing", "SPV_KHR_8bit_storage", "SPV_KHR_float_controls", "SPV_KHR_physical_storage_buffer",
    };
    return {0x00401000u, 0x00010300u, 32, BdaAbi::Version, capabilities, extensions, false,
            {1024, 1024, 64}, 1024, 32768, {}, {}};
}

void CheckKnownFormats(const RecompileResult& result, std::size_t accesses) {
    const std::string name = "formatted buffer once";
    const auto text = MslMain(MslSource(result, name), name);
    const std::string fromFixedValue = "_word3 >> 12u) & 0x7fu)) {";
    const auto accepts = [&](const std::string& candidate) {
        return CountText(candidate, "_word3 = APS5_SPEC_") >= accesses && CountText(candidate, fromFixedValue) == accesses && CountText(candidate, "switch (((") == accesses;
    };
    RequireMslText(text, ReplaceText(text, fromFixedValue, "_word3, 12u, 7u))) {"), name + ": the Metal text does not select the format of a known descriptor with a shift that the Metal compiler folds", accepts);
}

void Compile(std::size_t loads, bool formattedStores = false, bool gpu = false, bool pixel = false) {
    std::vector<std::uint32_t> code;
    if (gpu) code.push_back(0x7e160500u);
    for (std::uint32_t load = 0; load < loads; ++load) code.insert(code.end(), {0xe0000000u | (load * 4u), 0x80020000u | ((10u + load) << 8u)});
    code.push_back(0xbf8c3f70u);
    for (std::uint32_t load = 0; load < loads; ++load) code.insert(code.end(), {(formattedStores ? 0xe0100000u : 0xe0700000u) | (load * 4u), 0x80010000u | ((10u + load) << 8u)});
    if (pixel) code.insert(code.end(), {0x7e0e02f2u, 0xf800180fu, 0x07070707u});
    code.push_back(0xbf810000u);
    const std::span<const std::uint32_t> words(code);
    const std::array<MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(words)}}};
    const std::array<std::uint32_t, 12> userData{0u, 0u, 0u, 0u, 0x10000000u, 0u, 0x1000u, 0x31016facu, 0x20000000u, 0u, 0x1000u, 0x31038facu};
    RecompileRequest request{};
    request.shader = {pixel ? ShaderStage::Fragment : ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), words, 0, {}};
    request.target = Target();
    request.layout = {0, 0, 0, 128};
    request.context.waveSize = 32;
    request.context.userDataBaseRegister = 0;
    request.context.userData = userData;
    if (pixel) {
        request.context.pixel = ShaderPixelStageInfo{};
        request.context.pixel->wave32 = true;
        request.context.pixel->targetOutputMode[0] = 9u;
        request.context.pixel->targetExportMapping.fill(0xe4u);
    } else {
        request.context.compute = ShaderComputeStageInfo{{32u, 1u, 1u}, 0u, {false, false, false}, false, 1u};
    }
    request.context.memory = memory;
    request.useCache = false;
    const auto result = Recompile(request);
    if (!gpu) return CheckKnownFormats(result, formattedStores ? loads * 2u : loads);
    const std::string name = "formatted buffer once";
    const auto text = MslMain(MslSource(result, name), name);
    Check(CountText(text, "switch (") == loads && CountText(text, "switch (((") == 0u, name + ": the Metal text does not select the format of a descriptor the GPU chooses once per load at run time");
}

}

int main() {
    try {
        Compile(1);
        Compile(3);
        Compile(3, true);
        Compile(1, false, true);
        Compile(3, false, true);
        Compile(1, false, false, true);
        std::puts("formatted buffer once tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
