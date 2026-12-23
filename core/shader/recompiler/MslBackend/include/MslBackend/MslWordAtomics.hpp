#ifndef CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLWORDATOMICS_HPP
#define CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLWORDATOMICS_HPP

#include "IntermediateRepresentation/IrOpcode.hpp"

#include <string>
#include <string_view>

namespace ShaderRecompiler {

struct MslWordAtomicOperands {
    std::string target;
    std::string value;
    std::string comparator;
    bool flushDenormals = false;
};

bool IsMslWordAtomic(IrOpcode opcode);
bool IsMslWordCompareSwap(IrOpcode opcode);
std::string_view MslWordAtomicPrelude();
std::string MslWordAtomic(IrOpcode opcode, const MslWordAtomicOperands& operands);
std::string MslWordAtomicNext(IrOpcode opcode, const MslWordAtomicOperands& operands);

}

#endif
