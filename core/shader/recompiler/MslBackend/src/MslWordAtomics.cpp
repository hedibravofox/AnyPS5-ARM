#include "MslBackend/MslWordAtomics.hpp"

#include <stdexcept>

namespace ShaderRecompiler {

namespace {

constexpr std::string_view Prelude = R"MSL(
struct aps5_word_inc
{
    static uint next(uint old, uint value, uint) { return old >= value ? 0u : old + 1u; }
};

struct aps5_word_dec
{
    static uint next(uint old, uint value, uint) { return (old == 0u || old > value) ? value : old - 1u; }
};

struct aps5_word_sub_saturate
{
    static uint next(uint old, uint value, uint) { return old >= value ? old - value : 0u; }
};

template <bool Maximum, bool Flush>
struct aps5_word_fminmax
{
    static uint next(uint old, uint value, uint) { return aps5_fminmax(old, value, Maximum, Flush); }
};

template <bool Flush>
struct aps5_word_fcmpswap
{
    static uint next(uint old, uint value, uint comparator) { return aps5_float_equal(aps5_float_flush(old, Flush), aps5_float_flush(comparator, Flush)) ? value : old; }
};

template <typename Operation, typename T>
static inline uint aps5_word_update(T target, uint value, uint comparator)
{
    uint observed = atomic_load_explicit(target, memory_order_relaxed);
    while (true) {
        uint expected = observed;
        if (atomic_compare_exchange_weak_explicit(target, &expected, Operation::next(observed, value, comparator), memory_order_relaxed, memory_order_relaxed)) return observed;
        observed = expected;
    }
}

)MSL";

std::string Operation(IrOpcode opcode, bool flushDenormals) {
    const std::string flush = flushDenormals ? "true" : "false";
    switch (opcode) {
    case IrOpcode::BufferAtomicInc32: return "aps5_word_inc";
    case IrOpcode::BufferAtomicDec32: return "aps5_word_dec";
    case IrOpcode::BufferAtomicUSubSat32:
    case IrOpcode::AddressAtomicUSubSat32: return "aps5_word_sub_saturate";
    case IrOpcode::BufferAtomicFCmpSwap32:
    case IrOpcode::AddressAtomicFCmpSwap32: return "aps5_word_fcmpswap<" + flush + ">";
    case IrOpcode::AddressAtomicFMin32: return "aps5_word_fminmax<false, " + flush + ">";
    case IrOpcode::AddressAtomicFMax32: return "aps5_word_fminmax<true, " + flush + ">";
    default: throw std::runtime_error("MSL emitter: the opcode is not a 32-bit word atomic");
    }
}

std::string Comparator(const MslWordAtomicOperands& operands) {
    return operands.comparator.empty() ? std::string("0u") : operands.comparator;
}

}

bool IsMslWordCompareSwap(IrOpcode opcode) {
    return opcode == IrOpcode::BufferAtomicFCmpSwap32 || opcode == IrOpcode::AddressAtomicFCmpSwap32;
}

bool IsMslWordAtomic(IrOpcode opcode) {
    switch (opcode) {
    case IrOpcode::BufferAtomicInc32:
    case IrOpcode::BufferAtomicDec32:
    case IrOpcode::BufferAtomicUSubSat32:
    case IrOpcode::AddressAtomicUSubSat32:
    case IrOpcode::AddressAtomicFMin32:
    case IrOpcode::AddressAtomicFMax32: return true;
    default: return IsMslWordCompareSwap(opcode);
    }
}

std::string_view MslWordAtomicPrelude() {
    return Prelude;
}

std::string MslWordAtomic(IrOpcode opcode, const MslWordAtomicOperands& operands) {
    return "aps5_word_update<" + Operation(opcode, operands.flushDenormals) + ">(" + operands.target + ", " + operands.value + ", " + Comparator(operands) + ")";
}

std::string MslWordAtomicNext(IrOpcode opcode, const MslWordAtomicOperands& operands) {
    return Operation(opcode, operands.flushDenormals) + "::next(" + operands.target + ", " + operands.value + ", " + Comparator(operands) + ")";
}

}
