#ifndef CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLATOMICS64_HPP
#define CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLATOMICS64_HPP

#include "IntermediateRepresentation/IrOpcode.hpp"

#include <string>
#include <string_view>

namespace ShaderRecompiler {

struct MslAtomic64Operands {
    std::string value;
    std::string comparator;
    bool flushDenormals = false;
};

bool IsMslAtomic64(IrOpcode opcode);
bool IsMslCompareSwap64(IrOpcode opcode);
std::string_view MslAtomicLockPrelude();
std::string_view MslAtomic64Prelude();
std::string MslAtomic64Words(IrOpcode opcode, const std::string& low, const std::string& high, const MslAtomic64Operands& operands);
std::string MslAtomic64Texel(IrOpcode opcode, const std::string& texture, const std::string& coordinate, const std::string& lock, const MslAtomic64Operands& operands);

}

#endif
