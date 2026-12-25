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
        ShaderRecompiler::DeviceFeature::Int64, ShaderRecompiler::DeviceFeature::Float64, ShaderRecompiler::DeviceFeature::PhysicalStorageBufferAddresses, ShaderRecompiler::DeviceFeature::StorageBuffer8BitAccess, ShaderRecompiler::DeviceFeature::ClipDistance,
    };
    static constexpr std::array<std::string_view, 4> extensions{
        "SPV_EXT_descriptor_indexing", "SPV_KHR_8bit_storage", "SPV_KHR_float_controls", "SPV_KHR_physical_storage_buffer",
    };
    return {0x00401000u, 0x00010300u, 32, BdaAbi::Version, capabilities, extensions, false,
            {1024, 1024, 64}, 1024, 32768, {}, {}};
}

std::size_t CheckMslCalls(const RecompileResult& result, std::uint32_t uses) {
    const std::string name = "fma mix once";
    const auto source = MslSource(result, name);
    const auto accepts = [&](const std::string& candidate) {
        return CountText(candidate, "static inline float aps5_interpolate(") == 1u && CountText(MslMain(candidate, name), "aps5_interpolate(") == uses;
    };
    RequireMslText(source, source + "aps5_interpolate(", name + ": the Metal text does not call one shared function once for each of " + std::to_string(uses) + " v_fma_mix", accepts);
    return source.size();
}

std::size_t Compile(std::uint32_t uses, std::optional<ShaderFloatMode> floatMode = std::nullopt, bool float32DenormPreserve = false, bool float32FlushToZero = false, std::uint32_t waveSize = 32u) {
    std::vector<std::uint32_t> code;
    for (std::uint32_t load = 0; load < 3u; ++load) code.insert(code.end(), {0xe0300000u | (load * 4u), 0x80010000u | ((1u + load) << 8u)});
    code.push_back(0xbf8c3f70u);
    std::uint32_t result = 1u;
    for (std::uint32_t use = 0; use < uses; ++use) {
        const std::uint32_t opcode = use % 2u == 0u ? 0x21u : 0x22u;
        code.insert(code.end(), {0xcc000000u | (opcode << 16u) | 10u, (256u + result) | ((256u + 2u) << 9u) | ((256u + 3u) << 18u)});
        result = 10u;
    }
    code.insert(code.end(), {0xe0700000u, 0x80010000u | (result << 8u)});
    code.push_back(0xbf810000u);
    const std::span<const std::uint32_t> words(code);
    const std::array<MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(words)}}};
    const std::array<std::uint32_t, 8> userData{0u, 0u, 0u, 0u, 0x10000000u, 0u, 0x1000u, 0x31016facu};
    RecompileRequest request{};
    request.shader = {ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), words, 0, {}};
    request.target = Target();
    request.target.float32DenormPreserve = float32DenormPreserve;
    request.target.float32FlushToZero = float32FlushToZero;
    request.layout = {0, 0, 0, 128};
    request.context.waveSize = waveSize;
    request.context.userDataBaseRegister = 0;
    request.context.userData = userData;
    request.context.compute = ShaderComputeStageInfo{{waveSize, 1u, 1u}, 0u, {false, false, false}, false, 1u};
    request.context.floatMode = floatMode;
    request.context.memory = memory;
    request.useCache = false;
    return CheckMslCalls(Recompile(request), uses);
}

}

int main() {
    try {
        const auto one = Compile(1);
        const auto three = Compile(3);
        Check(three - one < 1024u, "fma mix once: two more v_fma_mixlo/mixhi_f16 added " + std::to_string(three - one) + " bytes to the Metal text");
        Compile(1, ShaderFloatMode{0xd0u, true, true, false}, true, false, 32u);
        Compile(1, ShaderFloatMode{0xd0u, true, true, false}, true, false, 64u);
        Compile(1, ShaderFloatMode{0xe0u, true, true, false}, false, false, 32u);
        Compile(1, ShaderFloatMode{0xe0u, true, true, false}, false, false, 64u);
        bool threwRefusal = false;
        try {
            Compile(1, ShaderFloatMode{0xd0u, true, true, false}, false, true, 32u);
        } catch (const std::runtime_error& error) {
            threwRefusal = std::string_view(error.what()).find("needs DenormPreserve 32") != std::string_view::npos;
        }
        Check(threwRefusal, "fma mix once: mode 1 without DenormPreserve 32 must throw refusal");
        std::printf("fma mix once tests passed (%zu bytes of Metal text for 1 v_fma_mix, %zu for 3)\n", one, three);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
