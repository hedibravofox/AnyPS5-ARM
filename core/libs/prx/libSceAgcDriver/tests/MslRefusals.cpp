#include "DeviceFeature.hpp"
#include "BdaAbi.hpp"
#include "MslBackend/MslEmitter.hpp"
#include "MslText.hpp"
#include "Recompiler.hpp"
#include <array>
#include <cstdint>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ShaderRecompiler;

constexpr std::uint32_t ScratchLimitBytes = 65536u;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::string ErrorOf(IrShaderStage stage, std::uint64_t program, std::uint64_t address, std::string_view refusal) {
    try {
        RequireMetalText(stage, program, address, refusal);
    } catch (const std::runtime_error& error) {
        return error.what();
    }
    return {};
}

RecompileResult CompileScratch(std::uint32_t waveSize, std::uint32_t scratchDwords) {
    static constexpr std::array<std::uint32_t, 7> capabilities{ShaderRecompiler::DeviceFeature::GroupNonUniform, ShaderRecompiler::DeviceFeature::GroupNonUniformBallot, ShaderRecompiler::DeviceFeature::GroupNonUniformShuffle, ShaderRecompiler::DeviceFeature::GroupNonUniformArithmetic, ShaderRecompiler::DeviceFeature::Int64, ShaderRecompiler::DeviceFeature::PhysicalStorageBufferAddresses, ShaderRecompiler::DeviceFeature::StorageBuffer8BitAccess};
    static constexpr std::array<std::string_view, 2> extensions{"SPV_KHR_physical_storage_buffer", "SPV_KHR_8bit_storage"};
    const std::vector<std::uint32_t> code{0x7e0202ffu, (scratchDwords - 1u) * 4u, 0xdc704000u, 0x007d0001u, 0xbf8c0070u, 0xdc304000u, 0x027d0001u, 0xbf8c0070u, 0xbf810000u};
    const std::array<std::uint32_t, 16> userData{};
    ShaderComputeStageInfo compute{{waveSize, 1u, 1u}, 0u, {false, false, false}, false, 1u};
    compute.scratchDwords = scratchDwords;
    RecompileRequest request{};
    request.shader = {ShaderStage::Compute, 0x30000u, code, 0, {}};
    request.context.waveSize = waveSize;
    request.context.userData = userData;
    request.context.compute = compute;
    request.target.vulkanVersion = 0x00401000u;
    request.target.spirvVersion = 0x00010300u;
    request.target.subgroupSize = 32u;
    request.target.bdaAbiVersion = BdaAbi::Version;
    request.target.supportedCapabilities = capabilities;
    request.target.supportedExtensions = extensions;
    request.target.maxWorkgroupSize = {1024u, 1024u, 64u};
    request.target.maxWorkgroupInvocations = 1024u;
    request.target.maxWorkgroupSharedMemoryBytes = 32768u;
    request.layout = {0, 0, 0, 128};
    request.useCache = false;
    return Recompile(request);
}

constexpr std::string_view PlayerSentence = "AnyPS5 cannot run one of the game's graphics programs yet: ";
constexpr std::size_t LauncherMessageLimit = 200u;

void CheckMessage() {
    const std::string_view longestSource = "draw at submission 4294967295 offset 1048576 (finished on the draw finisher): ";
    const auto longest = std::string(longestSource) + ErrorOf(IrShaderStage::TessellationEvaluation, 0x1234abcdu, 0u, "stage not written as MSL");
    Require(longest.substr(0u, LauncherMessageLimit).find("tessellation evaluation program 000000001234abcd") != std::string::npos, "the launcher cuts the program name off: " + longest.substr(0u, LauncherMessageLimit));
    Require(ErrorOf(IrShaderStage::Compute, 1u, 2u, {}).empty(), "a program with Metal text is refused");
    const std::array<std::string_view, 4> reasons{"opcode ShaderClock", "stage not written as MSL", "emitter error, a value has no type", "in a tessellated pipeline"};
    for (const auto reason : reasons) {
        Require(ErrorOf(IrShaderStage::Compute, 0x1234abcdu, 0x710000u, reason) == std::string(PlayerSentence) + "compute program 000000001234abcd at 0x710000 cannot run on Metal: " + std::string(reason), "the error for \"" + std::string(reason) + "\" does not name the program, its address and the reason");
        Require(ErrorOf(IrShaderStage::Pixel, 0x1234abcdu, 0u, reason) == std::string(PlayerSentence) + "pixel program 000000001234abcd cannot run on Metal: " + std::string(reason), "the error for \"" + std::string(reason) + "\" does not name the program and the reason");
    }
}

void CheckScratchLimit() {
    for (const std::uint32_t waveSize : {32u, 64u}) {
        const auto name = "wave" + std::to_string(waveSize) + " scratch";
        const auto limit = ScratchLimitBytes / 4u;
        const auto fits = CompileScratch(waveSize, waveSize == 32u ? limit : limit / 2u);
        Require(!fits.msl.empty() && fits.mslRefusal.empty(), name + " at the limit has no Metal text: " + fits.mslRefusal);
        const auto over = CompileScratch(waveSize, limit + 1u);
        Require(over.msl.empty(), name + " past the limit was written as Metal text");
        Require(over.mslRefusal.starts_with("scratch of ") && over.mslRefusal.ends_with(" bytes per invocation, the limit is 65536"), name + " past the limit is refused for another reason: " + over.mslRefusal);
        const auto bytes = std::stoul(over.mslRefusal.substr(std::string_view("scratch of ").size()));
        Require(bytes == (limit + 1u) * 4u || bytes == (limit + 1u) * 8u, name + " past the limit reports " + std::to_string(bytes) + " bytes");
        Require(ErrorOf(IrShaderStage::Compute, over.ModuleHash().low, 0x30000u, over.mslRefusal).ends_with(over.mslRefusal), name + " past the limit can still run");
    }
}

}

int main() {
    try {
        CheckMessage();
        CheckScratchLimit();
        std::cout << "Metal refusal tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
