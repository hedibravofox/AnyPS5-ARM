#include "MslText.hpp"
#include "Recompiler.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace ShaderRecompiler;

namespace {

RecompileResult Recompiled(std::span<const std::uint32_t> code, bool relaxedFloat) {
    const std::array<std::uint32_t, 4> userData{0x10000000u, 0x00100000u, 0x40u, 0x00027facu};
    const std::array<std::uint32_t, 2> capabilities{1u, 61u};
    const std::array<std::string_view, 1> extensions{"SPV_KHR_storage_buffer_storage_class"};
    RecompileRequest request{};
    request.shader = {ShaderStage::Compute, 0x20000u, code, 0, {}};
    request.context.waveSize = 64;
    request.context.userDataBaseRegister = 0;
    request.context.userData = userData;
    request.context.compute = ShaderComputeStageInfo{{64u, 1u, 1u}, 0u, {false, false, false}, false, 1u};
    request.target.vulkanVersion = 0x00403000u;
    request.target.spirvVersion = 0x00010600u;
    request.target.subgroupSize = 32u;
    request.target.relaxedFloat = relaxedFloat;
    request.target.bdaAbiVersion = 1;
    request.target.supportedCapabilities = capabilities;
    request.target.supportedExtensions = extensions;
    request.target.maxWorkgroupSize = {1024u, 1024u, 64u};
    request.target.maxWorkgroupInvocations = 1024;
    request.target.maxWorkgroupSharedMemoryBytes = 49152;
    request.layout = {0, 0, 0, 128};
    request.useCache = false;
    request.target.mslModules = true;
    return Recompile(request);
}

std::vector<std::uint32_t> MslNanSelects(const std::string& text) {
    const auto assignments = MslAssignments(text);
    const auto named = [&](const std::string& value) {
        const auto found = std::find_if(assignments.begin(), assignments.end(), [&](const auto& assignment) { return assignment.second == value; });
        return found == assignments.end() ? std::string() : found->first;
    };
    std::vector<std::uint32_t> selects;
    for (const auto& [name, value] : assignments) {
        const bool operands = value.starts_with("(v") && value.find(" v") != std::string::npos && (value.find(" + ") != std::string::npos || value.find(" - ") != std::string::npos);
        if (text.find("    float " + name + ";\n") == std::string::npos || (!operands && !value.starts_with("spvFAdd(") && !value.starts_with("spvFSub("))) continue;
        std::uint32_t count = 0;
        auto bits = named("as_type<uint>(" + name + ")");
        while (!bits.empty()) {
            const auto test = named("(" + named("(" + bits + " & 0x7fffffffu)") + " > 0x7f800000u)");
            const auto selected = std::find_if(assignments.begin(), assignments.end(), [&](const auto& assignment) {
                return !test.empty() && assignment.second.starts_with("(" + test + " ? ") && assignment.second.ends_with(" : " + bits + ")");
            });
            if (selected == assignments.end()) break;
            ++count;
            bits = selected->first;
        }
        selects.push_back(count);
    }
    return selects;
}

void CheckMslNanSelects(const RecompileResult& result, std::uint32_t expected) {
    const std::string name = "f32 NaN result selects";
    const auto text = MslMain(MslSource(result, name), name);
    const auto accepts = [&](const std::string& candidate) { return MslNanSelects(candidate) == std::vector<std::uint32_t>(4u, expected); };
    const auto wrong = expected == 0u ? text + "    float v999;\n    v999 = spvFAdd(v1, v2);\n" : ReplaceText(text, " > 0x7f800000u)", " > 0x7f800001u)");
    RequireMslText(text, wrong, name + ": the Metal text does not pass each of the four f32 add and sub results through " + std::to_string(expected) + " NaN selects", accepts);
}

alignas(256) constexpr std::array<std::uint32_t, 11> Chain{
    0x34020084u, 0xe0381000u, 0x80000401u, 0xbf8c3f70u,
    0x06100b04u, 0x08100d08u, 0x0a100f08u, 0x06100908u,
    0xe0701000u, 0x80000801u, 0xbf810000u,
};

}

int main(int argc, char** argv) {
    try {
        const bool relaxedFloat = argc == 2 && std::string(argv[1]) == "--relaxed-float";
        const bool hostNans = relaxedFloat && RelaxedF32Adds();
        const auto result = Recompiled(Chain, relaxedFloat);
        CheckMslNanSelects(result, hostNans ? 0u : 1u);
        std::puts(hostNans ? "PASS: under relaxed float no f32 add or sub result passes a NaN select" : "PASS: every f32 add and sub result passes one NaN select");
        return 0;
    } catch (const std::exception& error) {
        std::printf("FAIL: %s\n", error.what());
        return 1;
    }
}
