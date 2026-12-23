#ifndef CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLIMAGEATOMICS_HPP
#define CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLIMAGEATOMICS_HPP

#include "IntermediateRepresentation/IrOpcode.hpp"

#include <string>
#include <string_view>

namespace ShaderRecompiler {

struct MslImageAtomicOperands {
    std::string texture;
    std::string coordinate;
    std::string value;
    std::string comparator;
    bool flushDenormals = false;
};

bool IsMslImageAtomic32(IrOpcode opcode);
std::string_view MslImageAtomicPrelude();
std::string MslImageAtomic32(IrOpcode opcode, const MslImageAtomicOperands& operands);

}

#endif
