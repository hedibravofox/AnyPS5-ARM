#ifndef CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLFLOAT64_HPP
#define CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLFLOAT64_HPP

#include "IntermediateRepresentation/IrOpcode.hpp"

#include <span>
#include <string>
#include <string_view>

namespace ShaderRecompiler {

std::string_view MslFloat64Prelude();
std::string MslFloat64(IrOpcode opcode, std::span<const std::string> arguments);

}

#endif
