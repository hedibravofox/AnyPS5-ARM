#include "EmitterSupport/StageInputs.hpp"
#include <algorithm>
#include <stdexcept>
#include <string>

namespace ShaderRecompiler {

namespace {

constexpr std::uint32_t PsInputFlatShade = 0x00000400u;
constexpr std::uint32_t PixelParameterLimit = 32u;

}

std::uint32_t PixelInputLocation(const ShaderPixelInputInfo& info, std::uint32_t input) {
    if (input >= PixelParameterLimit || input >= info.inputNum) {
        throw std::runtime_error("SPIR-V module emission failed: pixel interpolator index is out of range");
    }
    if (info.InputIsDefault(input) && (!info.InputIsFp16(input) || info.InputHalfIsDefault(input, true))) {
        throw std::runtime_error("SPIR-V module emission failed: pixel input " + std::to_string(input) + " reads a default value, not a parameter");
    }
    return info.InputSlot(input);
}

bool PixelInputIsCustom(const ShaderPixelInputInfo& info, std::uint32_t input) {
    return info.InputIsCustom(input);
}

bool PixelInputIsFlat(const ShaderPixelInputInfo& info, std::uint32_t input) {
    return input < info.inputNum && input < PixelParameterLimit && (info.interpolatorSettings[input] & PsInputFlatShade) != 0u && !PixelInputIsCustom(info, input);
}

std::vector<FragmentParameter> DescribeFragmentParameters(const IrProgram& program, const ShaderStageInputInfo& inputInfo) {
    if (inputInfo.pixel == nullptr) throw std::runtime_error("SPIR-V module emission failed: pixel input info is missing");
    const auto& pixel = *inputInfo.pixel;
    std::vector<FragmentParameter> result;
    std::array<bool, 32> readsP10{};
    std::array<bool, 32> readsP20{};
    for (const auto& block : program.Blocks()) {
        for (const auto* instruction : block->Instructions()) {
            if (instruction->Opcode() != IrOpcode::GetInterpolationParameter) continue;
            const auto mode = instruction->Argument(2)->Resolve()->ImmediateU32();
            const auto attribute = instruction->Argument(0)->Resolve()->ImmediateU32();
            if (attribute >= readsP10.size()) continue;
            readsP10[attribute] = readsP10[attribute] || mode == 0u;
            readsP20[attribute] = readsP20[attribute] || mode == 1u;
        }
    }
    for (const auto& input : program.Info().inputs) {
        if (input.kind != StageInputKind::Parameter) continue;
        const auto location = PixelInputLocation(pixel, input.location);
        const bool flat = PixelInputIsFlat(pixel, input.location) || (input.location < 32u && (program.Metadata().pixelFirstVertexInputs >> input.location & 1u) != 0u);
        const bool flatP10 = flat && !input.perVertex && input.location < readsP10.size() && readsP10[input.location];
        const bool flatP20 = flat && !input.perVertex && input.location < readsP20.size() && readsP20[input.location];
        const bool vertexOrder = input.perVertex && (input.location >= 32u || (program.Metadata().pixelVertexOrderInputs >> input.location & 1u) != 0u);
        const auto existing = std::find_if(result.begin(), result.end(), [&](const auto& parameter) { return parameter.location == location && parameter.perVertex == input.perVertex; });
        if (existing != result.end()) {
            existing->flatP10 = existing->flatP10 || flatP10;
            existing->flatP20 = existing->flatP20 || flatP20;
            existing->vertexOrder = existing->vertexOrder || vertexOrder;
            continue;
        }
        result.push_back({location, location, flat, input.perVertex, PixelInputIsCustom(pixel, input.location), flatP10, vertexOrder, flatP20});
    }
    return result;
}

std::array<std::uint32_t, 3> WorkgroupLocalSize(const ShaderWorkgroupInputInfo& workgroup, bool computeDerivatives, bool spannedWave, std::uint32_t laneCount) {
    const std::uint32_t derivativeDefault = computeDerivatives ? 2u : 1u;
    std::array<std::uint32_t, 3> size {
        workgroup.threadsNum[0] != 0u ? workgroup.threadsNum[0] : derivativeDefault,
        workgroup.threadsNum[1] != 0u ? workgroup.threadsNum[1] : derivativeDefault,
        workgroup.threadsNum[2] != 0u ? workgroup.threadsNum[2] : 1u};
    if (spannedWave) {
        size = {64u, 1u, 1u};
    }
    if (laneCount == 2u) {
        size = {((size[0] * size[1] * size[2] + 63u) / 64u) * 32u, 1u, 1u};
    }
    return size;
}

}
