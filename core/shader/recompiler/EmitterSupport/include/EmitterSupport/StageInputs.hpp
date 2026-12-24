#ifndef CORE_SHADER_RECOMPILER_EMITTERSUPPORT_INCLUDE_EMITTERSUPPORT_STAGEINPUTS_HPP
#define CORE_SHADER_RECOMPILER_EMITTERSUPPORT_INCLUDE_EMITTERSUPPORT_STAGEINPUTS_HPP

#include "IntermediateRepresentation/IrProgram.hpp"
#include "Optimization/ShaderStageInputInfo.hpp"
#include "Recompiler.hpp"
#include <array>
#include <cstdint>
#include <vector>

namespace ShaderRecompiler {

std::uint32_t PixelInputLocation(const ShaderPixelInputInfo& info, std::uint32_t input);
bool PixelInputIsCustom(const ShaderPixelInputInfo& info, std::uint32_t input);
bool PixelInputIsFlat(const ShaderPixelInputInfo& info, std::uint32_t input);
[[nodiscard]] std::vector<FragmentParameter> DescribeFragmentParameters(const IrProgram& program, const ShaderStageInputInfo& inputInfo);
[[nodiscard]] std::array<std::uint32_t, 3> WorkgroupLocalSize(const ShaderWorkgroupInputInfo& workgroup, bool computeDerivatives, bool spannedWave, std::uint32_t laneCount);

}

#endif
