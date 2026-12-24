#include "MslBackend/MslDataCounters.hpp"

#include <stdexcept>

namespace ShaderRecompiler {

namespace {

std::string Function(IrOpcode opcode) {
    switch (opcode) {
    case IrOpcode::DataAppend:
    case IrOpcode::DataOrderedCount: return "atomic_fetch_add_explicit";
    case IrOpcode::DataConsume: return "atomic_fetch_sub_explicit";
    case IrOpcode::DataOrderedSwap: return "atomic_exchange_explicit";
    default: throw std::runtime_error("MSL emitter: the opcode is not a data counter");
    }
}

std::string PlainOperator(IrOpcode opcode) {
    switch (opcode) {
    case IrOpcode::DataAppend: return "+";
    case IrOpcode::DataConsume: return "-";
    default: throw std::runtime_error("MSL emitter: the data counter has no form for a pixel function's own LDS");
    }
}

std::string FromFirstLane(const MslDataCounterOperands& operands, const std::string& value) {
    return operands.singleLane ? value : "simd_shuffle(" + value + ", ushort(" + operands.prefix + "l))";
}

}

bool IsMslOrderedDataCounter(IrOpcode opcode) {
    return opcode == IrOpcode::DataOrderedCount || opcode == IrOpcode::DataOrderedSwap;
}

bool IsMslDataCounter(IrOpcode opcode) {
    return opcode == IrOpcode::DataAppend || opcode == IrOpcode::DataConsume || IsMslOrderedDataCounter(opcode);
}

std::vector<std::string> MslDataCounter(IrOpcode opcode, const MslDataCounterOperands& operands) {
    const auto& p = operands.prefix;
    const bool ordered = IsMslOrderedDataCounter(opcode);
    if (ordered != !operands.amounts.empty() || operands.amounts.size() > 2u) throw std::runtime_error("MSL emitter: a data counter with the wrong number of amounts");
    std::vector<std::string> lines;
    lines.push_back("const uint4 " + p + "b = " + operands.ballot + ";");
    lines.push_back("const uint " + p + "f = aps5_first_lane(" + p + "b);");
    lines.push_back("const uint " + p + "l = " + p + "f & " + operands.laneMask + ";");
    lines.push_back("const uint " + p + "c = popcount(" + p + "b.x) + popcount(" + p + "b.y);");
    if (!ordered) {
        lines.push_back("const uint " + p + "m = " + p + "c;");
    } else if (operands.amounts.size() == 1u) {
        lines.push_back("const uint " + p + "m = " + FromFirstLane(operands, operands.amounts[0]) + ";");
    } else {
        lines.push_back("const uint " + p + "m0 = " + FromFirstLane(operands, operands.amounts[0]) + ";");
        lines.push_back("const uint " + p + "m1 = " + FromFirstLane(operands, operands.amounts[1]) + ";");
        lines.push_back("const uint " + p + "m = (" + p + "f & 32u) != 0u ? " + p + "m1 : " + p + "m0;");
    }
    lines.push_back("const uint " + p + "i = " + operands.index + ";");
    lines.push_back("uint " + p + "r = 0u;");
    const auto word = operands.words + " + " + p + "i";
    const auto update = operands.addressSpace == "thread" ? "{ " + p + "r = *(" + word + "); *(" + word + ") = " + p + "r " + PlainOperator(opcode) + " " + p + "m; }"
        : p + "r = " + Function(opcode) + "(reinterpret_cast<" + operands.addressSpace + " atomic_uint*>(" + word + "), " + p + "m, memory_order_relaxed);";
    lines.push_back("if (" + operands.lane + " == " + p + "l && " + p + "c != 0u && " + p + "i < " + operands.length + (operands.condition.empty() ? std::string() : " && " + operands.condition) + ") " + update);
    return lines;
}

std::string MslDataCounterResult(const MslDataCounterOperands& operands) {
    return FromFirstLane(operands, operands.prefix + "r");
}

}
