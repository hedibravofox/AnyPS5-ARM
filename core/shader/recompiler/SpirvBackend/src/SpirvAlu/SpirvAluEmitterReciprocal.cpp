#include "SpirvBackend/SpirvEmitterHelpers.hpp"
#include "SpirvBackend/SpirvEmitterInstructions.hpp"
#include "IntermediateRepresentation/IrBlock.hpp"
#include "IntermediateRepresentation/IrValue.hpp"
#include "ReciprocalTables.hpp"
#include <spirv/unified1/spirv.hpp>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <span>

namespace ShaderRecompiler {
namespace {

template<std::size_t Size>
std::uint32_t DefineTable(SpirvEmitterState& state, const std::array<std::uint32_t, Size>& values) {
    std::array<std::uint32_t, Size> words{};
    for (std::size_t index = 0; index < Size; ++index) words[index] = ConstantU32(state, values[index]);
    const auto arrayType = state.module.Type(spv::OpTypeArray, TypeU32(state), ConstantU32(state, static_cast<std::uint32_t>(Size)));
    const auto table = state.module.Constant(spv::OpConstantComposite, arrayType, std::span<const std::uint32_t>(words));
    return state.module.DefineInitializedGlobalVariable(TypePointer(state, spv::StorageClassPrivate, arrayType), spv::StorageClassPrivate, table);
}

std::uint32_t LoadTable(SpirvEmitterState& state, std::uint32_t table, std::uint32_t index) {
    const auto pointer = state.module.AllocateId();
    state.module.AddFunction(spv::OpAccessChain, TypePointer(state, spv::StorageClassPrivate, TypeU32(state)), pointer, table, index);
    const auto value = state.module.AllocateId();
    state.module.AddFunction(spv::OpLoad, TypeU32(state), value, pointer);
    return value;
}

std::array<std::uint32_t, 2> MultiplyExtended(SpirvEmitterState& state, std::uint32_t lhs, std::uint32_t rhs) {
    const auto product = state.module.AllocateId();
    state.module.AddFunction(spv::OpUMulExtended, TypeU32Pair(state), product, lhs, rhs);
    std::array<std::uint32_t, 2> words{state.module.AllocateId(), state.module.AllocateId()};
    state.module.AddFunction(spv::OpCompositeExtract, TypeU32(state), words[0], product, 0u);
    state.module.AddFunction(spv::OpCompositeExtract, TypeU32(state), words[1], product, 1u);
    return words;
}

std::uint32_t ReciprocalCorrection(SpirvEmitterState& state, std::uint32_t mantissa) {
    const auto u32 = TypeU32(state);
    const auto boolean = TypeBool(state);
    const auto op = [&](spv::Op opcode, std::uint32_t lhs, std::uint32_t value) { return Binary(state, opcode, u32, lhs, ConstantU32(state, value)); };
    const auto starts = DefineTable(state, ReciprocalCorrectionStarts);
    const auto corrections = DefineTable(state, ReciprocalCorrections);
    const auto halfword = [&](std::uint32_t table, std::uint32_t index, std::uint32_t last) {
        const auto clamped = Select(state, u32, Binary(state, spv::OpULessThan, boolean, index, ConstantU32(state, last)), index, ConstantU32(state, last));
        const auto word = LoadTable(state, table, op(spv::OpShiftRightLogical, clamped, 1u));
        return op(spv::OpBitwiseAnd, Binary(state, spv::OpShiftRightLogical, u32, word, op(spv::OpShiftLeftLogical, op(spv::OpBitwiseAnd, clamped, 1u), 4u)), 0xffffu);
    };
    const auto lastStart = static_cast<std::uint32_t>(ReciprocalCorrectionStarts.size() * 2u - 1u);
    const auto lastCorrection = static_cast<std::uint32_t>(ReciprocalCorrections.size() * 2u - 1u);
    const auto bucket = op(spv::OpShiftRightLogical, mantissa, 12u);
    const auto key = op(spv::OpBitwiseAnd, mantissa, 0xfffu);
    const auto end = halfword(starts, op(spv::OpIAdd, bucket, 1u), lastStart);
    auto first = halfword(starts, bucket, lastStart);
    auto remaining = Binary(state, spv::OpISub, u32, end, first);
    for (const std::uint32_t step : {8u, 4u, 2u, 1u}) {
        const auto probe = op(spv::OpBitwiseAnd, halfword(corrections, op(spv::OpIAdd, first, step - 1u), lastCorrection), 0xfffu);
        const auto inside = Binary(state, spv::OpULessThanEqual, boolean, ConstantU32(state, step), remaining);
        const auto skip = Binary(state, spv::OpLogicalAnd, boolean, inside, Binary(state, spv::OpULessThan, boolean, probe, key));
        first = Select(state, u32, skip, op(spv::OpIAdd, first, step), first);
        remaining = Select(state, u32, skip, op(spv::OpISub, remaining, step), remaining);
    }
    const auto entry = halfword(corrections, first, lastCorrection);
    const auto hit = Binary(state, spv::OpLogicalAnd, boolean, Binary(state, spv::OpULessThan, boolean, first, end), Binary(state, spv::OpIEqual, boolean, op(spv::OpBitwiseAnd, entry, 0xfffu), key));
    const auto delta = Select(state, u32, Binary(state, spv::OpINotEqual, boolean, op(spv::OpBitwiseAnd, entry, 0x1000u), ConstantU32(state, 0u)), ConstantU32(state, 1u), ConstantU32(state, 0xffffffffu));
    return Select(state, u32, hit, delta, ConstantU32(state, 0u));
}

bool ExactReciprocal() {
    static const bool exact = std::getenv("APS5_EXACT_RCP") != nullptr;
    return exact;
}

std::uint32_t DeviceReciprocal(SpirvEmitterState& state, std::uint32_t value) {
    return Binary(state, spv::OpFDiv, TypeF32(state), ConstantF32(state, 0x3f800000u), value);
}

std::uint32_t HardwareReciprocal(SpirvEmitterState& state, std::uint32_t value) {
    const auto u32 = TypeU32(state);
    const auto f32 = TypeF32(state);
    const auto boolean = TypeBool(state);
    const auto op = [&](spv::Op opcode, std::uint32_t lhs, std::uint32_t constant) { return Binary(state, opcode, u32, lhs, ConstantU32(state, constant)); };
    const auto add = [&](std::uint32_t lhs, std::uint32_t rhs) { return Binary(state, spv::OpIAdd, u32, lhs, rhs); };
    const auto sub = [&](std::uint32_t lhs, std::uint32_t rhs) { return Binary(state, spv::OpISub, u32, lhs, rhs); };
    const auto test = [&](spv::Op opcode, std::uint32_t lhs, std::uint32_t rhs) { return Binary(state, opcode, boolean, lhs, rhs); };
    const auto pick = [&](std::uint32_t condition, std::uint32_t whenTrue, std::uint32_t whenFalse) { return Select(state, u32, condition, ConstantU32(state, whenTrue), ConstantU32(state, whenFalse)); };
    if (state.reciprocalTables[0] == 0u) {
        state.reciprocalTables = {DefineTable(state, ReciprocalConstant), DefineTable(state, ReciprocalLinear), DefineTable(state, ReciprocalHigherOrder)};
    }
    const auto bits = Unary(state, spv::OpBitcast, u32, value);
    const auto exponent = op(spv::OpBitwiseAnd, op(spv::OpShiftRightLogical, bits, 23u), 0xffu);
    const auto mantissa = op(spv::OpBitwiseAnd, bits, 0x7fffffu);
    const auto segment = op(spv::OpShiftRightLogical, mantissa, 18u);
    const auto fraction = op(spv::OpBitwiseAnd, mantissa, 0x3ffffu);
    const auto constant = LoadTable(state, state.reciprocalTables[0], segment);
    const auto linearFactor = LoadTable(state, state.reciprocalTables[1], segment);
    const auto higherOrder = LoadTable(state, state.reciprocalTables[2], segment);

    const auto linearProduct = MultiplyExtended(state, linearFactor, fraction);
    const auto wide = test(spv::OpUGreaterThanEqual, linearProduct[1], ConstantU32(state, 64u));
    const auto shift = pick(wide, 15u, 14u);
    const auto quotient = Binary(state, spv::OpBitwiseOr, u32, Binary(state, spv::OpShiftLeftLogical, u32, linearProduct[1], sub(ConstantU32(state, 32u), shift)), Binary(state, spv::OpShiftRightLogical, u32, linearProduct[0], shift));
    const auto midpoint = pick(wide, 0x4000u, 0x2000u);
    const auto remainder = Binary(state, spv::OpBitwiseAnd, u32, linearProduct[0], pick(wide, 0x7fffu, 0x3fffu));
    const auto odd = test(spv::OpINotEqual, op(spv::OpBitwiseAnd, quotient, 1u), ConstantU32(state, 0u));
    const auto roundUp = Binary(state, spv::OpLogicalOr, boolean, test(spv::OpUGreaterThan, remainder, midpoint), Binary(state, spv::OpLogicalAnd, boolean, test(spv::OpIEqual, remainder, midpoint), odd));
    const auto rounded = add(quotient, pick(roundUp, 1u, 0u));
    const auto linear = Binary(state, spv::OpShiftLeftLogical, u32, rounded, pick(wide, 1u, 0u));

    const auto half = op(spv::OpShiftRightLogical, fraction, 1u);
    const auto quadraticProduct = MultiplyExtended(state, op(spv::OpBitwiseAnd, higherOrder, 0xffffu), half);
    const auto shiftedHigh = Binary(state, spv::OpBitwiseOr, u32, op(spv::OpShiftLeftLogical, quadraticProduct[1], 18u), op(spv::OpShiftRightLogical, quadraticProduct[0], 14u));
    const auto shiftedLow = op(spv::OpShiftLeftLogical, quadraticProduct[0], 18u);
    const auto cubicProduct = MultiplyExtended(state, Binary(state, spv::OpIMul, u32, op(spv::OpShiftRightLogical, higherOrder, 16u), fraction), half);
    const auto innerLow = sub(shiftedLow, cubicProduct[0]);
    const auto innerHigh = sub(sub(shiftedHigh, cubicProduct[1]), pick(test(spv::OpULessThan, shiftedLow, cubicProduct[0]), 1u, 0u));
    const auto upper = MultiplyExtended(state, innerHigh, half);
    const auto lower = MultiplyExtended(state, innerLow, half);
    const auto upperPart = Binary(state, spv::OpBitwiseOr, u32, op(spv::OpShiftLeftLogical, upper[1], 15u), op(spv::OpShiftRightLogical, upper[0], 17u));
    const auto carryPart = op(spv::OpShiftRightLogical, add(op(spv::OpBitwiseAnd, upper[0], 0x1ffffu), lower[1]), 17u);
    const auto quadratic = add(upperPart, carryPart);

    const auto sum = add(sub(op(spv::OpShiftLeftLogical, constant, 4u), linear), op(spv::OpIAdd, op(spv::OpShiftLeftLogical, quadratic, 1u), 32u));
    const auto dropped = op(spv::OpBitwiseAnd, sum, 63u);
    const auto nearCut = Binary(state, spv::OpLogicalOr, boolean, test(spv::OpULessThan, dropped, ConstantU32(state, 2u)), test(spv::OpUGreaterThanEqual, dropped, ConstantU32(state, 62u)));
    const auto correction = EmitValueOrZeroIfCondition(state, nearCut, [&] {
        const auto result = state.module.AllocateId();
        state.module.AddFunction(spv::OpFunctionCall, u32, result, state.reciprocalCorrectionFunction, mantissa);
        return result;
    });
    const auto normalized = add(op(spv::OpIAdd, op(spv::OpShiftRightLogical, sum, 6u), 0x3e800000u), correction);
    const auto resultExponent = sub(op(spv::OpIAdd, op(spv::OpShiftRightLogical, normalized, 23u), 127u), exponent);
    const auto exactBits = Binary(state, spv::OpBitwiseOr, u32, Binary(state, spv::OpBitwiseOr, u32, op(spv::OpBitwiseAnd, bits, 0x80000000u), op(spv::OpShiftLeftLogical, resultExponent, 23u)), op(spv::OpBitwiseAnd, normalized, 0x7fffffu));
    const auto normalInput = Binary(state, spv::OpLogicalAnd, boolean, test(spv::OpINotEqual, exponent, ConstantU32(state, 0u)), test(spv::OpINotEqual, exponent, ConstantU32(state, 0xffu)));
    const auto normalResult = Binary(state, spv::OpLogicalAnd, boolean, test(spv::OpSGreaterThan, resultExponent, ConstantU32(state, 0u)), test(spv::OpSLessThan, resultExponent, ConstantU32(state, 0xffu)));
    const auto approximate = DeviceReciprocal(state, value);
    return Select(state, f32, Binary(state, spv::OpLogicalAnd, boolean, normalInput, normalResult), Unary(state, spv::OpBitcast, f32, exactBits), approximate);
}

}

void DefineReciprocalCorrectionFunction(SpirvEmitterState& state) {
    bool used = false;
    for (const IrBlock* block : state.program.BlockOrder()) {
        for (const IrValue* inst : block->Instructions()) used = used || inst->Opcode() == IrOpcode::FPRecip32 || inst->Opcode() == IrOpcode::FPRecipIFlag32;
    }
    if (!used || !ExactReciprocal()) return;
    const auto u32 = TypeU32(state);
    state.reciprocalCorrectionFunction = state.module.AllocateId();
    state.module.AddName(state.reciprocalCorrectionFunction, "rcp_f32_correction");
    state.module.AddFunction(spv::OpFunction, u32, state.reciprocalCorrectionFunction, spv::FunctionControlDontInlineMask, state.module.Type(spv::OpTypeFunction, u32, u32));
    const auto mantissa = state.module.AllocateId();
    state.module.AddFunction(spv::OpFunctionParameter, u32, mantissa);
    EmitLabel(state, state.module.AllocateId());
    state.module.AddFunction(spv::OpReturnValue, ReciprocalCorrection(state, mantissa));
    state.module.AddFunction(spv::OpFunctionEnd);
}

std::uint32_t EmitFPRecip32(SpirvEmitterState& state, std::uint32_t arg0) {
    if (!ExactReciprocal()) return DeviceReciprocal(state, arg0);
    if (state.reciprocalCorrectionFunction == 0u) FailEmit("v_rcp_f32 correction function was not defined before function emission");
    return HardwareReciprocal(state, arg0);
}

std::uint32_t EmitFPRecipIFlag32(SpirvEmitterState& state, std::uint32_t arg0) {
    if (!ExactReciprocal()) return DeviceReciprocal(state, arg0);
    if (state.reciprocalCorrectionFunction == 0u) FailEmit("v_rcp_iflag_f32 correction function was not defined before function emission");
    return HardwareReciprocal(state, arg0);
}

}
