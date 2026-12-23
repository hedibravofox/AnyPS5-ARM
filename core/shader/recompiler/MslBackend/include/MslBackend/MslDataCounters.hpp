#ifndef CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLDATACOUNTERS_HPP
#define CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLDATACOUNTERS_HPP

#include "IntermediateRepresentation/IrOpcode.hpp"

#include <string>
#include <vector>

namespace ShaderRecompiler {

struct MslDataCounterOperands {
    std::string prefix;
    std::string ballot;
    std::string words;
    std::string addressSpace;
    std::string index;
    std::string length;
    std::string lane;
    std::string laneMask;
    std::string condition;
    std::vector<std::string> amounts;
    bool singleLane = false;
};

bool IsMslDataCounter(IrOpcode opcode);
bool IsMslOrderedDataCounter(IrOpcode opcode);
std::vector<std::string> MslDataCounter(IrOpcode opcode, const MslDataCounterOperands& operands);
std::string MslDataCounterResult(const MslDataCounterOperands& operands);

}

#endif
