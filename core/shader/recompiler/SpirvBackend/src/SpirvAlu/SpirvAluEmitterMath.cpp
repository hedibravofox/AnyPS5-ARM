#include "SpirvBackend/SpirvEmitterInstructions.hpp"
#include "EmitterSupport/LaneReductions.hpp"
#include "EmitterSupport/ProgramRequirements.hpp"
#include "PipelineSpecialization.hpp"
#include "SpirvBackend/SpirvMemory/SpirvSubgroup.hpp"
#include "IntermediateRepresentation/IrBlock.hpp"
#include "IntermediateRepresentation/IrValue.hpp"
#include "RdnaDecoder/RdnaInstructionDecoder.hpp"
#include <spirv/unified1/GLSL.std.450.h>
#include <spirv/unified1/spirv.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <initializer_list>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ShaderRecompiler {
namespace {

struct Pair {
    std::uint32_t low = 0;
    std::uint32_t high = 0;
};

std::uint32_t Exact(SpirvEmitterState& state, std::uint32_t result) {
    state.module.AddAnnotation(spv::OpDecorate, result, spv::DecorationNoContraction);
    return result;
}

std::uint32_t Arithmetic(SpirvEmitterState& state, std::uint32_t result) {
    return state.contractFloat ? result : Exact(state, result);
}

Pair ExtractPair(SpirvEmitterState& state, std::uint32_t value) {
    Pair result{state.module.AllocateId(), state.module.AllocateId()};
    state.module.AddFunction(spv::OpCompositeExtract, TypeU32(state), result.low, value, 0u);
    state.module.AddFunction(spv::OpCompositeExtract, TypeU32(state), result.high, value, 1u);
    return result;
}

std::uint32_t MakePair(SpirvEmitterState& state, std::uint32_t low, std::uint32_t high) {
    const auto result = state.module.AllocateId();
    state.module.AddFunction(spv::OpCompositeConstruct, TypeU64(state), result, low, high);
    return result;
}

std::uint32_t CompareEqual64(SpirvEmitterState& state, std::uint32_t lhsValue, std::uint32_t rhsValue, bool notEqual) {
    const auto compare = Binary(state, notEqual ? spv::OpINotEqual : spv::OpIEqual, TypeBoolVector(state, 2), lhsValue, rhsValue);
    return Unary(state, notEqual ? spv::OpAny : spv::OpAll, TypeBool(state), compare);
}

std::uint32_t CompareOrdered64(SpirvEmitterState& state, std::uint32_t lhsValue, std::uint32_t rhsValue, spv::Op highCompare, spv::Op lowCompare) {
    const auto lhs = ExtractPair(state, lhsValue);
    const auto rhs = ExtractPair(state, rhsValue);
    const auto highEqual = Binary(state, spv::OpIEqual, TypeBool(state), lhs.high, rhs.high);
    const auto highResult = Binary(state, highCompare, TypeBool(state), lhs.high, rhs.high);
    const auto lowResult = Binary(state, lowCompare, TypeBool(state), lhs.low, rhs.low);
    const auto lowPath = Binary(state, spv::OpLogicalAnd, TypeBool(state), highEqual, lowResult);
    return Binary(state, spv::OpLogicalOr, TypeBool(state), highResult, lowPath);
}

std::uint32_t EmitMulHigh(SpirvEmitterState& state, std::uint32_t lhs, std::uint32_t rhs, bool signedValue) {
    const auto pairType = TypeU32Pair(state);
    const auto extended = state.module.AllocateId();
    state.module.AddFunction(spv::OpUMulExtended, pairType, extended, lhs, rhs);
    const auto high = state.module.AllocateId();
    state.module.AddFunction(spv::OpCompositeExtract, TypeU32(state), high, extended, 1u);
    if (!signedValue) return high;
    const auto aNeg = Binary(state, spv::OpSLessThan, TypeBool(state), lhs, ConstantU32(state, 0u));
    const auto bNeg = Binary(state, spv::OpSLessThan, TypeBool(state), rhs, ConstantU32(state, 0u));
    const auto corrA = Select(state, TypeU32(state), aNeg, rhs, ConstantU32(state, 0u));
    const auto corrB = Select(state, TypeU32(state), bNeg, lhs, ConstantU32(state, 0u));
    return Binary(state, spv::OpISub, TypeU32(state), high, Binary(state, spv::OpIAdd, TypeU32(state), corrA, corrB));
}

std::uint32_t EmitShift64(SpirvEmitterState& state, spv::Op opcode, std::uint32_t value, std::uint32_t shift) {
    const auto pair = ExtractPair(state, value);
    const auto amount = EmitAndConstant(state, shift, 63u);
    const auto wordShift = EmitAndConstant(state, amount, 31u);
    const auto atLeast32 = Binary(state, spv::OpUGreaterThanEqual, TypeBool(state), amount, ConstantU32(state, 32u));
    const auto nonzero = Binary(state, spv::OpINotEqual, TypeBool(state), amount, ConstantU32(state, 0u));
    const auto carryCount = EmitAndConstant(state, Binary(state, spv::OpISub, TypeU32(state), ConstantU32(state, 32u), wordShift), 31u);
    if (opcode == spv::OpShiftLeftLogical) {
        const auto low = Binary(state, opcode, TypeU32(state), pair.low, wordShift);
        const auto carry = Select(state, TypeU32(state), nonzero, Binary(state, spv::OpShiftRightLogical, TypeU32(state), pair.low, carryCount), ConstantU32(state, 0u));
        const auto high = Binary(state, spv::OpBitwiseOr, TypeU32(state), Binary(state, opcode, TypeU32(state), pair.high, wordShift), carry);
        return MakePair(state, Select(state, TypeU32(state), atLeast32, ConstantU32(state, 0u), low), Select(state, TypeU32(state), atLeast32, low, high));
    }
    const auto high = Binary(state, opcode, TypeU32(state), pair.high, wordShift);
    const auto carry = Select(state, TypeU32(state), nonzero, Binary(state, spv::OpShiftLeftLogical, TypeU32(state), pair.high, carryCount), ConstantU32(state, 0u));
    const auto low = Binary(state, spv::OpBitwiseOr, TypeU32(state), Binary(state, spv::OpShiftRightLogical, TypeU32(state), pair.low, wordShift), carry);
    const auto fill = opcode == spv::OpShiftRightArithmetic ? Binary(state, opcode, TypeU32(state), pair.high, ConstantU32(state, 31u)) : ConstantU32(state, 0u);
    return MakePair(state, Select(state, TypeU32(state), atLeast32, high, low), Select(state, TypeU32(state), atLeast32, fill, high));
}

std::uint32_t EmitConstantShift64(SpirvEmitterState& state, spv::Op opcode, std::uint32_t value, std::uint32_t shift) {
    shift &= 63u;
    if (shift == 0u) {
        return value;
    }
    const auto pair = ExtractPair(state, value);
    if (opcode == spv::OpShiftLeftLogical) {
        if (shift < 32u) {
            const auto low = Binary(state, spv::OpShiftLeftLogical, TypeU32(state), pair.low, ConstantU32(state, shift));
            const auto highShifted = Binary(state, spv::OpShiftLeftLogical, TypeU32(state), pair.high, ConstantU32(state, shift));
            const auto lowCarry = Binary(state, spv::OpShiftRightLogical, TypeU32(state), pair.low, ConstantU32(state, 32u - shift));
            return MakePair(state, low, Binary(state, spv::OpBitwiseOr, TypeU32(state), highShifted, lowCarry));
        }
        const auto high = shift == 32u ? pair.low : Binary(state, spv::OpShiftLeftLogical, TypeU32(state), pair.low, ConstantU32(state, shift - 32u));
        return MakePair(state, ConstantU32(state, 0u), high);
    }
    if (shift < 32u) {
        const auto lowShifted = Binary(state, spv::OpShiftRightLogical, TypeU32(state), pair.low, ConstantU32(state, shift));
        const auto highCarry = Binary(state, spv::OpShiftLeftLogical, TypeU32(state), pair.high, ConstantU32(state, 32u - shift));
        const auto low = Binary(state, spv::OpBitwiseOr, TypeU32(state), lowShifted, highCarry);
        return MakePair(state, low, Binary(state, opcode, TypeU32(state), pair.high, ConstantU32(state, shift)));
    }
    const auto high = opcode == spv::OpShiftRightArithmetic ? Binary(state, spv::OpShiftRightArithmetic, TypeU32(state), pair.high, ConstantU32(state, 31u)) : ConstantU32(state, 0u);
    const auto low = shift == 32u ? pair.high : Binary(state, opcode, TypeU32(state), pair.high, ConstantU32(state, shift - 32u));
    return MakePair(state, low, high);
}

std::uint32_t EmitMinMax3(SpirvEmitterState& state, std::uint32_t a, std::uint32_t b, std::uint32_t c, bool signedValue, bool maxValue) {
    const auto ab = signedValue ? EmitMinMaxI32Value(state, a, b, maxValue) : EmitMinMaxU32Value(state, a, b, maxValue);
    return signedValue ? EmitMinMaxI32Value(state, ab, c, maxValue) : EmitMinMaxU32Value(state, ab, c, maxValue);
}

std::uint32_t EmitMed3(SpirvEmitterState& state, std::uint32_t a, std::uint32_t b, std::uint32_t c, bool signedValue) {
    const auto minimum = EmitMinMax3(state, a, b, c, signedValue, false);
    const auto maximum = EmitMinMax3(state, a, b, c, signedValue, true);
    const auto ab = Binary(state, spv::OpIAdd, TypeU32(state), a, b);
    const auto abc = Binary(state, spv::OpIAdd, TypeU32(state), ab, c);
    return Binary(state, spv::OpISub, TypeU32(state), Binary(state, spv::OpISub, TypeU32(state), abc, minimum), maximum);
}

std::uint32_t EmitFMinMax3(SpirvEmitterState& state, std::uint32_t a, std::uint32_t b, std::uint32_t c, bool maxValue) {
    return EmitMinMaxF32Value(state, EmitMinMaxF32Value(state, a, b, maxValue), c, maxValue);
}

std::uint32_t EmitExt(SpirvEmitterState& state, std::uint32_t type, std::uint32_t opcode, std::initializer_list<std::uint32_t> args) {
    const auto result = state.module.AllocateId();
    std::vector<std::uint32_t> words{spv::OpExtInst, type, result, GlslStd450(state), opcode};
    words.insert(words.end(), args.begin(), args.end());
    state.module.AddFunction(words);
    return result;
}

namespace {

std::uint32_t ExactMul(SpirvEmitterState& state, std::uint32_t lhs, std::uint32_t rhs) {
    if (state.fusedExactArithmetic) return Exact(state, EmitExt(state, TypeF32(state), GLSLstd450Fma, {lhs, rhs, ConstantF32(state, 0x80000000u)}));
    return Exact(state, Binary(state, spv::OpFMul, TypeF32(state), lhs, rhs));
}

std::uint32_t ExactSub(SpirvEmitterState& state, std::uint32_t lhs, std::uint32_t rhs) {
    if (state.fusedExactArithmetic) return Exact(state, EmitExt(state, TypeF32(state), GLSLstd450Fma, {ConstantF32(state, 0xbf800000u), rhs, lhs}));
    return Exact(state, Binary(state, spv::OpFSub, TypeF32(state), lhs, rhs));
}

}

std::uint32_t EmitDppWriteCondition(SpirvValueEmitContext& ctx, const IrValue& inst) {
    auto& state = ctx.state;
    const auto flags = inst.Flags<DppMoveFlags>();
    const auto lane = EmitSubgroupLocalInvocationId(state);
    const auto bankShift = state.module.AllocateId();
    const auto rowShift = state.module.AllocateId();
    const auto bank = state.module.AllocateId();
    const auto row = state.module.AllocateId();
    const auto bankBit = state.module.AllocateId();
    const auto rowBit = state.module.AllocateId();
    const auto bankHit = state.module.AllocateId();
    const auto rowHit = state.module.AllocateId();
    const auto bankOk = state.module.AllocateId();
    const auto rowOk = state.module.AllocateId();
    const auto masksOk = state.module.AllocateId();
    state.module.AddFunction(spv::OpShiftRightLogical, TypeU32(state), bankShift, lane, ConstantU32(state, 2u));
    state.module.AddFunction(spv::OpShiftRightLogical, TypeU32(state), rowShift, lane, ConstantU32(state, 4u));
    state.module.AddFunction(spv::OpBitwiseAnd, TypeU32(state), bank, bankShift, ConstantU32(state, 3u));
    state.module.AddFunction(spv::OpBitwiseAnd, TypeU32(state), row, rowShift, ConstantU32(state, 3u));
    state.module.AddFunction(spv::OpShiftLeftLogical, TypeU32(state), bankBit, ConstantU32(state, 1u), bank);
    state.module.AddFunction(spv::OpShiftLeftLogical, TypeU32(state), rowBit, ConstantU32(state, 1u), row);
    state.module.AddFunction(spv::OpBitwiseAnd, TypeU32(state), bankHit, ConstantU32(state, flags.bankMask), bankBit);
    state.module.AddFunction(spv::OpBitwiseAnd, TypeU32(state), rowHit, ConstantU32(state, flags.rowMask), rowBit);
    state.module.AddFunction(spv::OpINotEqual, TypeBool(state), bankOk, bankHit, ConstantU32(state, 0u));
    state.module.AddFunction(spv::OpINotEqual, TypeBool(state), rowOk, rowHit, ConstantU32(state, 0u));
    state.module.AddFunction(spv::OpLogicalAnd, TypeBool(state), masksOk, bankOk, rowOk);
    auto writable = masksOk;
    if (!flags.boundControl) {
        const auto target = EmitDppTargetLane(state, flags.control);
        const auto bounded = state.module.AllocateId();
        state.module.AddFunction(spv::OpLogicalAnd, TypeBool(state), bounded, writable, target.valid);
        writable = bounded;
        if (!flags.fetchInactive && (flags.control & DppMoveFlags::Lanes8) == 0u) {
            const auto sourceActive = DppQuadRead(state, flags.control) ? EmitDppQuadRead(state, TypeBool(state), ctx.Arg(inst, 2), flags.control) : EmitBallotLaneActiveBool(state, ctx.Ballot(inst.Argument(2)), target.lane);
            writable = Binary(state, spv::OpLogicalAnd, TypeBool(state), writable, sourceActive);
        }
    }
    const auto result = state.module.AllocateId();
    state.module.AddFunction(spv::OpLogicalAnd, TypeBool(state), result, ctx.Arg(inst, 2), writable);
    return result;
}

std::uint32_t EmitDsMaskedLaneRead(SpirvEmitterState& state, std::uint32_t source, std::uint32_t target, std::uint32_t exec) {
    auto lane = target;
    if (state.laneCount == 2) {
        lane = Binary(state, spv::OpBitwiseAnd, TypeU32(state), lane, ConstantU32(state, 31u));
    }
    // The shuffle is stored to a variable so every lane runs it (EmitConvergentResult).
    const auto shuffleInHalf = [&](std::uint32_t type, std::uint32_t value) {
        if (HostSubgroupSingleLane(state)) return value;
        const auto shuffledValue = state.module.AllocateId();
        EmitSubgroupShuffleInHalf(state, type, shuffledValue, value, lane);
        return EmitConvergentResult(state, type, shuffledValue);
    };
    const auto shuffled = shuffleInHalf(TypeU32(state), source);
    const auto sourceExec = shuffleInHalf(TypeBool(state), exec);
    const auto sourceActive = Binary(state, spv::OpLogicalAnd, TypeBool(state), sourceExec, EmitSubgroupLaneActiveBool(state, lane));
    return Select(state, TypeU32(state), sourceActive, shuffled, ConstantU32(state, 0u));
}

bool HostSubgroupNarrowerThanWave(const SpirvEmitterState& state) {
    return state.program.Resources().stage != IrShaderStage::Compute && state.laneCount == 1u && state.hostSubgroupSize < state.program.WaveSize();
}

[[noreturn]] void FailOutsideHostSubgroup(const SpirvValueEmitContext& ctx, const IrValue& inst, const std::string& access) {
    const auto& state = ctx.state;
    ctx.Fail(inst, (access + " is outside the " + std::to_string(state.hostSubgroupSize) + "-lane host subgroup that runs this wave" + std::to_string(state.program.WaveSize()) + " program at one lane per invocation").c_str());
}

bool OneLaneWave(const SpirvEmitterState& state) {
    return HostSubgroupNarrowerThanWave(state) && HostSubgroupSingleLane(state);
}

using LaneReductions::WaveReduction;
using LaneReductions::WaveReductions;
using LaneReductions::HalfWaveScan;
using LaneReductions::Resolved;
using LaneReductions::IsU32;
using LaneReductions::DppFirstLaneSource;
using LaneReductions::DsSwizzleFirstLaneSource;
using LaneReductions::MatchHalfWaveScan;
using LaneReductions::MatchElectedMaxScan;
using LaneReductions::CrossesElectedMaxScan;
using LaneReductions::MatchRowScan;

spv::Op GroupReduction(const WaveReduction& reduction) {
    switch (reduction.opcode) {
        case IrOpcode::UMin32: return spv::OpGroupNonUniformUMin;
        case IrOpcode::UMax32: return spv::OpGroupNonUniformUMax;
        case IrOpcode::SMin32: return spv::OpGroupNonUniformSMin;
        case IrOpcode::SMax32: return spv::OpGroupNonUniformSMax;
        case IrOpcode::IAdd32: return spv::OpGroupNonUniformIAdd;
        case IrOpcode::BitwiseAnd32: return spv::OpGroupNonUniformBitwiseAnd;
        case IrOpcode::BitwiseOr32: return spv::OpGroupNonUniformBitwiseOr;
        default: FailEmit("a lane reduction has no subgroup operation");
    }
}

bool QuadCombinedHalfWave(const SpirvEmitterState& state) {
    const auto& capabilities = state.supportedCapabilities;
    const auto supports = [&](spv::Capability capability) { return std::ranges::find(capabilities, static_cast<std::uint32_t>(capability)) != capabilities.end(); };
    return state.program.Resources().stage == IrShaderStage::Pixel && HostSubgroupNarrowerThanWave(state) && state.hostSubgroupSize == 32u && !HostSubgroupSingleLane(state) && supports(spv::CapabilityGroupNonUniformQuad) && supports(spv::CapabilityGroupNonUniformArithmetic);
}

std::uint32_t CombineReduction(SpirvEmitterState& state, const WaveReduction& reduction, std::uint32_t lhs, std::uint32_t rhs) {
    switch (reduction.opcode) {
        case IrOpcode::UMin32: return EmitExt(state, TypeU32(state), GLSLstd450UMin, {lhs, rhs});
        case IrOpcode::UMax32: return EmitExt(state, TypeU32(state), GLSLstd450UMax, {lhs, rhs});
        case IrOpcode::SMin32: return EmitExt(state, TypeU32(state), GLSLstd450SMin, {lhs, rhs});
        case IrOpcode::SMax32: return EmitExt(state, TypeU32(state), GLSLstd450SMax, {lhs, rhs});
        case IrOpcode::BitwiseAnd32: return Binary(state, spv::OpBitwiseAnd, TypeU32(state), lhs, rhs);
        case IrOpcode::BitwiseOr32: return Binary(state, spv::OpBitwiseOr, TypeU32(state), lhs, rhs);
        default: FailEmit("a quad-combined half-wave reduction needs an idempotent integer reduction");
    }
}

std::uint32_t EmitQuadCombinedReduction(SpirvEmitterState& state, const WaveReduction& reduction, std::uint32_t keys) {
    state.module.EmitCapability(spv::CapabilityGroupNonUniformQuad);
    state.module.EmitCapability(spv::CapabilityGroupNonUniformArithmetic);
    std::array<std::uint32_t, 4> lanes{};
    for (std::uint32_t lane = 0; lane < 4u; ++lane) {
        lanes[lane] = state.module.AllocateId();
        state.module.AddFunction(spv::OpGroupNonUniformQuadBroadcast, TypeU32(state), lanes[lane], ConstantU32(state, spv::ScopeSubgroup), keys, ConstantU32(state, lane));
    }
    const auto quad = CombineReduction(state, reduction, CombineReduction(state, reduction, lanes[0], lanes[1]), CombineReduction(state, reduction, lanes[2], lanes[3]));
    const auto result = state.module.AllocateId();
    state.module.AddFunction(GroupReduction(reduction), TypeU32(state), result, ConstantU32(state, spv::ScopeSubgroup), static_cast<std::uint32_t>(spv::GroupOperationReduce), quad);
    return result;
}

std::optional<std::uint32_t> EmitHalfWaveReduction(SpirvValueEmitContext& ctx, const IrValue& inst, std::uint32_t lane) {
    auto& state = ctx.state;
    if (state.program.WaveSize() != 64u || (lane & 31u) != 31u || state.spannedWave) return std::nullopt;
    const auto stage = state.program.Resources().stage;
    if (HostSubgroupSingleLane(state)) {
        if (const auto elected = MatchElectedMaxScan(inst.Argument(0), state.program)) return lane >= 32u ? ConstantU32(state, elected->reduction->identity) : ctx.Def(elected->source);
    }
    auto scan = MatchHalfWaveScan(inst.Argument(0), stage, false);
    const bool narrow = !scan && HostSubgroupNarrowerThanWave(state) && state.hostSubgroupSize == 32u;
    if (narrow) scan = MatchHalfWaveScan(inst.Argument(0), stage, true);
    if (!scan && QuadCombinedHalfWave(state)) {
        scan = MatchHalfWaveScan(inst.Argument(0), stage, false, false, true);
        if (scan && (scan->reduction->floating || scan->reduction->opcode == IrOpcode::IAdd32)) scan.reset();
    }
    if (!scan) return std::nullopt;
    if (scan->helperKeys) return lane >= 32u ? ConstantU32(state, scan->reduction->identity) : EmitQuadCombinedReduction(state, *scan->reduction, ctx.Def(scan->source));
    if (scan->reduction->floating) {
        if (lane < 32u || state.hostSubgroupSize > 32u) return std::nullopt;
        return ConstantU32(state, scan->reduction->identity);
    }
    if (HostSubgroupSingleLane(state)) return lane >= 32u ? ConstantU32(state, scan->reduction->identity) : ctx.Def(scan->source);
    const auto read = "v_readlane_b32 of lane " + std::to_string(lane) + " of a wave64 half-wave reduction scan";
    const auto& capabilities = state.supportedCapabilities;
    if (std::find(capabilities.begin(), capabilities.end(), static_cast<std::uint32_t>(spv::CapabilityGroupNonUniformArithmetic)) == capabilities.end()) {
        if (narrow) return lane >= 32u ? std::optional<std::uint32_t>(ConstantU32(state, scan->reduction->identity)) : std::nullopt;
        ctx.Fail(inst, (read + " needs subgroup arithmetic, which the device lacks").c_str());
    }
    if (state.hostSubgroupSize > 64u) ctx.Fail(inst, (read + " on a " + std::to_string(state.hostSubgroupSize) + "-lane host subgroup, which is wider than the wave").c_str());
    const auto identity = ConstantU32(state, scan->reduction->identity);
    if (lane >= 32u && state.hostSubgroupSize <= 32u) return identity;
    auto keys = ctx.Def(scan->source);
    if (state.hostSubgroupSize > 32u) {
        const auto upper = Binary(state, spv::OpUGreaterThanEqual, TypeBool(state), EmitSubgroupLocalInvocationId(state), ConstantU32(state, 32u));
        keys = lane >= 32u ? Select(state, TypeU32(state), upper, keys, identity) : Select(state, TypeU32(state), upper, identity, keys);
    }
    state.module.EmitCapability(spv::CapabilityGroupNonUniformArithmetic);
    const auto result = state.module.AllocateId();
    state.module.AddFunction(GroupReduction(*scan->reduction), TypeU32(state), result, ConstantU32(state, spv::ScopeSubgroup), static_cast<std::uint32_t>(spv::GroupOperationReduce), keys);
    return result;
}

std::optional<std::uint32_t> EmitRowReduction(SpirvValueEmitContext& ctx, const IrValue& inst, std::uint32_t lane) {
    auto& state = ctx.state;
    const bool split = state.splitSubgroup && state.hostSubgroupSize == 64u && state.program.WaveSize() == 32u;
    if ((lane & 15u) != 15u || state.laneCount != 1u || HostSubgroupSingleLane(state) || (!split && (state.splitSubgroup || state.hostSubgroupSize != state.program.WaveSize()))) return std::nullopt;
    const auto stage = state.program.Resources().stage;
    auto scan = MatchRowScan(inst.Argument(0), stage, false);
    if (!scan) scan = MatchRowScan(inst.Argument(0), stage, true);
    if (!scan) return std::nullopt;
    const auto& capabilities = state.supportedCapabilities;
    if (std::find(capabilities.begin(), capabilities.end(), static_cast<std::uint32_t>(spv::CapabilityGroupNonUniformArithmetic)) == capabilities.end()) return std::nullopt;
    const auto u32 = TypeU32(state);
    const auto boolean = TypeBool(state);
    const auto identity = ConstantU32(state, scan->reduction->identity);
    const auto row = Binary(state, spv::OpShiftRightLogical, u32, EmitSubgroupLocalInvocationId(state), ConstantU32(state, 4u));
    const auto inRow = Binary(state, spv::OpIEqual, boolean, row, ConstantU32(state, lane >> 4u));
    const auto source = ctx.Def(scan->source);
    state.module.EmitCapability(spv::CapabilityGroupNonUniformArithmetic);
    const auto reduce = [&](std::uint32_t include) {
        const auto keys = Select(state, u32, include, source, identity);
        const auto result = state.module.AllocateId();
        state.module.AddFunction(GroupReduction(*scan->reduction), u32, result, ConstantU32(state, spv::ScopeSubgroup), static_cast<std::uint32_t>(spv::GroupOperationReduce), keys);
        return result;
    };
    if (!split) return reduce(inRow);
    const auto upper = Binary(state, spv::OpUGreaterThanEqual, boolean, EmitHostSubgroupLane(state, ConstantU32(state, 0u)), ConstantU32(state, 32u));
    const auto lower = Unary(state, spv::OpLogicalNot, boolean, upper);
    const auto lowerTotal = reduce(Binary(state, spv::OpLogicalAnd, boolean, inRow, lower));
    const auto upperTotal = reduce(Binary(state, spv::OpLogicalAnd, boolean, inRow, upper));
    return Select(state, u32, upper, upperTotal, lowerTotal);
}

}

std::uint32_t EmitConvertU16U32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitNative<spv::OpBitwiseAnd, IrType::U16>(state, arg0, ConstantU32(state, 0xffffu));
}

std::uint32_t EmitConvertU8U32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitNative<spv::OpBitwiseAnd, IrType::U8>(state, arg0, ConstantU32(state, 0xffu));
}

std::uint32_t EmitConvertF16F32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitF32ToF16BitsRte(state, arg0);
}

std::uint32_t EmitConvertS32F32(SpirvEmitterState& state, std::uint32_t arg0) {
    const auto converted = Unary(state, spv::OpConvertFToS, TypeI32(state), arg0);
    return Unary(state, spv::OpBitcast, TypeU32(state), converted);
}

std::uint32_t EmitConvertU32F32(SpirvEmitterState& state, std::uint32_t arg0) {
    return Unary(state, spv::OpConvertFToU, TypeU32(state), arg0);
}

std::uint32_t EmitConvertF32S32(SpirvEmitterState& state, std::uint32_t arg0) {
    const auto signedValue = Unary(state, spv::OpBitcast, TypeI32(state), arg0);
    return EmitNative<spv::OpConvertSToF, IrType::F32>(state, signedValue);
}

std::uint32_t EmitCompositeExtractU64(SpirvEmitterState& state, std::uint32_t arg0, const IrValue* arg1) {
    return EmitNative<spv::OpCompositeExtract, IrType::U32>(state, arg0, arg1->ImmediateU32());
}

static bool NativeF16Rte(const SpirvEmitterState& state);

static std::uint32_t EmitF32ToF16BitsTowardZero(SpirvEmitterState& state, std::uint32_t value) {
    if (!NativeF16Rte(state)) return EmitF32ToF16RtzBits(state, value);
    const auto u32 = TypeU32(state);
    const auto nearest = EmitF32ToF16BitsRte(state, value);
    if (!state.float16NarrowNans) {
        const auto f16 = state.module.Type(spv::OpTypeFloat, 16u);
        const auto half = state.module.AllocateId();
        state.module.AddFunction(spv::OpCompositeExtract, f16, half, Unary(state, spv::OpBitcast, state.module.Type(spv::OpTypeVector, f16, 2u), nearest), 0u);
        const auto widenedHalf = Unary(state, spv::OpFConvert, TypeF32(state), half);
        const auto awayHalf = Binary(state, spv::OpFOrdGreaterThan, TypeBool(state), EmitFAbsValue(state, widenedHalf), EmitFAbsValue(state, value));
        return Select(state, u32, awayHalf, Binary(state, spv::OpISub, u32, nearest, ConstantU32(state, 1u)), nearest);
    }
    const auto magnitude = Binary(state, spv::OpBitwiseAnd, u32, nearest, ConstantU32(state, 0x7fffu));
    const auto normal = Binary(state, spv::OpShiftLeftLogical, u32, Binary(state, spv::OpIAdd, u32, magnitude, ConstantU32(state, 0x1c000u)), ConstantU32(state, 13u));
    const auto denormal = Unary(state, spv::OpBitcast, u32, Exact(state, Binary(state, spv::OpFMul, TypeF32(state), Unary(state, spv::OpConvertUToF, TypeF32(state), magnitude), ConstantF32(state, 0x33800000u))));
    const auto finite = Select(state, u32, Binary(state, spv::OpIEqual, TypeBool(state), magnitude, ConstantU32(state, 0x7c00u)), ConstantU32(state, 0x7f800000u), normal);
    const auto widened = Select(state, u32, Binary(state, spv::OpULessThan, TypeBool(state), magnitude, ConstantU32(state, 0x400u)), denormal, finite);
    const auto source = Binary(state, spv::OpBitwiseAnd, u32, Unary(state, spv::OpBitcast, u32, value), ConstantU32(state, 0x7fffffffu));
    const auto away = Binary(state, spv::OpUGreaterThan, TypeBool(state), widened, source);
    return Select(state, u32, away, Binary(state, spv::OpISub, u32, nearest, ConstantU32(state, 1u)), nearest);
}

std::uint32_t EmitPackFloat2x16Rtz(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    const auto low = EmitF32ToF16BitsTowardZero(state, arg0);
    const auto high = Binary(state, spv::OpShiftLeftLogical, TypeU32(state), EmitF32ToF16BitsTowardZero(state, arg1), ConstantU32(state, 16u));
    return Binary(state, spv::OpBitwiseOr, TypeU32(state), low, high);
}

std::uint32_t EmitFPSaturate32(SpirvValueEmitContext& ctx, const IrValue& inst) {
    auto& state = ctx.state;
    const auto uncast = [](const IrValue* value) {
        value = value->Resolve();
        while (value->Flags<std::uint64_t>() == 0u && (value->Opcode() == IrOpcode::BitCastU32F32 || value->Opcode() == IrOpcode::BitCastF32U32)) value = value->Argument(0)->Resolve();
        return value;
    };
    const auto* source = uncast(inst.Argument(0));
    if (inst.Flags<std::uint64_t>() == 0u && source->Flags<std::uint64_t>() == 0u && source->Opcode() == IrOpcode::FPMax32) {
        for (std::uint32_t index = 0u; index < 2u; ++index) {
            const auto* zero = source->Argument(index)->Resolve();
            if (zero->HasImmediate() && zero->Type() == IrType::F32 && std::bit_cast<std::uint32_t>(zero->ImmediateF32()) == 0u) {
                source = uncast(source->Argument(1u - index));
                break;
            }
        }
    }
    if (inst.Flags<std::uint64_t>() == 0u && source->Flags<std::uint64_t>() == 0u && source->Opcode() == IrOpcode::SelectU32) {
        const auto* test = source->Argument(0)->Resolve();
        const auto* sign = source->Argument(1)->Resolve();
        const auto* original = source->Argument(2)->Resolve();
        const auto masked = [&](const IrValue* value, std::uint32_t mask) {
            return value->Flags<std::uint64_t>() == 0u && value->Opcode() == IrOpcode::BitwiseAnd32 &&
                ((uncast(value->Argument(0)) == uncast(original) && IsU32(value->Argument(1), mask)) || (uncast(value->Argument(1)) == uncast(original) && IsU32(value->Argument(0), mask)));
        };
        if (test->Flags<std::uint64_t>() == 0u && test->Opcode() == IrOpcode::IEqual32 && masked(sign, 0x80000000u) &&
            ((IsU32(test->Argument(0), 0u) && masked(test->Argument(1)->Resolve(), 0x7f800000u)) || (IsU32(test->Argument(1), 0u) && masked(test->Argument(0)->Resolve(), 0x7f800000u)))) {
            const auto bits = ctx.Def(original);
            const auto range = Binary(state, spv::OpISub, TypeU32(state), bits, ConstantU32(state, 0x00800000u));
            const auto positive = Binary(state, spv::OpULessThanEqual, TypeBool(state), range, ConstantU32(state, 0x7f000000u));
            const auto upper = EmitExt(state, TypeU32(state), GLSLstd450UMin, {bits, ConstantU32(state, 0x3f800000u)});
            return Unary(state, spv::OpBitcast, TypeF32(state), Select(state, TypeU32(state), positive, upper, ConstantU32(state, 0u)));
        }
    }
    const auto bits = Unary(state, spv::OpBitcast, TypeU32(state), ctx.Arg(inst, 0));
    const auto positive = Binary(state, spv::OpULessThan, TypeBool(state), Binary(state, spv::OpISub, TypeU32(state), bits, ConstantU32(state, 1u)), ConstantU32(state, 0x7f800000u));
    const auto upper = EmitExt(state, TypeU32(state), GLSLstd450UMin, {bits, ConstantU32(state, 0x3f800000u)});
    return Unary(state, spv::OpBitcast, TypeF32(state), Select(state, TypeU32(state), positive, upper, ConstantU32(state, 0u)));
}

std::uint32_t EmitIAdd64(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    const auto lhs = ExtractPair(state, arg0);
    const auto rhs = ExtractPair(state, arg1);
    const auto lowPair = state.module.AllocateId();
    const auto low = state.module.AllocateId();
    const auto carry = state.module.AllocateId();
    state.module.AddFunction(spv::OpIAddCarry, TypeU32Pair(state), lowPair, lhs.low, rhs.low);
    state.module.AddFunction(spv::OpCompositeExtract, TypeU32(state), low, lowPair, 0u);
    state.module.AddFunction(spv::OpCompositeExtract, TypeU32(state), carry, lowPair, 1u);
    const auto high0 = Binary(state, spv::OpIAdd, TypeU32(state), lhs.high, rhs.high);
    return MakePair(state, low, Binary(state, spv::OpIAdd, TypeU32(state), high0, carry));
}

std::uint32_t EmitISub64(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    const auto lhs = ExtractPair(state, arg0);
    const auto rhs = ExtractPair(state, arg1);
    const auto low = Binary(state, spv::OpISub, TypeU32(state), lhs.low, rhs.low);
    const auto borrow = Binary(state, spv::OpULessThan, TypeBool(state), lhs.low, rhs.low);
    const auto borrowValue = Select(state, TypeU32(state), borrow, ConstantU32(state, 1u), ConstantU32(state, 0u));
    const auto high0 = Binary(state, spv::OpISub, TypeU32(state), lhs.high, rhs.high);
    return MakePair(state, low, Binary(state, spv::OpISub, TypeU32(state), high0, borrowValue));
}

std::uint32_t EmitIMul64(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    const auto lhs = ExtractPair(state, arg0);
    const auto rhs = ExtractPair(state, arg1);
    const auto low = Binary(state, spv::OpIMul, TypeU32(state), lhs.low, rhs.low);
    const auto high0 = EmitMulHigh(state, lhs.low, rhs.low, false);
    const auto high1 = Binary(state, spv::OpIMul, TypeU32(state), lhs.low, rhs.high);
    const auto high2 = Binary(state, spv::OpIMul, TypeU32(state), lhs.high, rhs.low);
    const auto high = Binary(state, spv::OpIAdd, TypeU32(state), Binary(state, spv::OpIAdd, TypeU32(state), high0, high1), high2);
    return MakePair(state, low, high);
}

std::uint32_t EmitSMulHi(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitMulHigh(state, arg0, arg1, true);
}

std::uint32_t EmitUMulHi(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitMulHigh(state, arg0, arg1, false);
}

std::uint32_t EmitIAbs32(SpirvEmitterState& state, std::uint32_t arg0) {
    const auto negated = Unary(state, spv::OpSNegate, TypeU32(state), arg0);
    const auto negative = Binary(state, spv::OpSLessThan, TypeBool(state), arg0, ConstantU32(state, 0u));
    return Select(state, TypeU32(state), negative, negated, arg0);
}

std::uint32_t EmitShiftLeftLogical64(SpirvValueEmitContext& ctx, std::uint32_t arg0, const IrValue* arg1) {
    const IrValue* resolved = arg1->Resolve();
    return resolved->HasImmediate() ? EmitConstantShift64(ctx.state, spv::OpShiftLeftLogical, arg0, resolved->ImmediateU32()) : EmitShift64(ctx.state, spv::OpShiftLeftLogical, arg0, ctx.Def(arg1));
}

std::uint32_t EmitShiftRightLogical64(SpirvValueEmitContext& ctx, std::uint32_t arg0, const IrValue* arg1) {
    const IrValue* resolved = arg1->Resolve();
    return resolved->HasImmediate() ? EmitConstantShift64(ctx.state, spv::OpShiftRightLogical, arg0, resolved->ImmediateU32()) : EmitShift64(ctx.state, spv::OpShiftRightLogical, arg0, ctx.Def(arg1));
}

std::uint32_t EmitShiftRightArithmetic64(SpirvValueEmitContext& ctx, std::uint32_t arg0, const IrValue* arg1) {
    const IrValue* resolved = arg1->Resolve();
    return resolved->HasImmediate() ? EmitConstantShift64(ctx.state, spv::OpShiftRightArithmetic, arg0, resolved->ImmediateU32()) : EmitShift64(ctx.state, spv::OpShiftRightArithmetic, arg0, ctx.Def(arg1));
}

std::uint32_t EmitBitwiseAnd64(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return Binary(state, spv::OpBitwiseAnd, TypeU64(state), arg0, arg1);
}

std::uint32_t EmitBitCount64(SpirvEmitterState& state, std::uint32_t arg0) {
    const auto pair = ExtractPair(state, Unary(state, spv::OpBitCount, TypeU64(state), arg0));
    return Binary(state, spv::OpIAdd, TypeU32(state), pair.low, pair.high);
}

std::uint32_t EmitFindILsb32(SpirvEmitterState& state, std::uint32_t arg0) {
    const auto value = EmitExt(state, TypeI32(state), GLSLstd450FindILsb, {arg0});
    return Unary(state, spv::OpBitcast, TypeU32(state), value);
}

std::uint32_t EmitFindUMsb32(SpirvEmitterState& state, std::uint32_t arg0) {
    const auto value = EmitExt(state, TypeI32(state), GLSLstd450FindUMsb, {arg0});
    return Unary(state, spv::OpBitcast, TypeU32(state), value);
}

std::uint32_t EmitFindUMsb64(SpirvEmitterState& state, std::uint32_t arg0) {
    const auto pair = ExtractPair(state, arg0);
    const auto high = Unary(state, spv::OpBitcast, TypeU32(state), EmitExt(state, TypeI32(state), GLSLstd450FindUMsb, {pair.high}));
    const auto low = Unary(state, spv::OpBitcast, TypeU32(state), EmitExt(state, TypeI32(state), GLSLstd450FindUMsb, {pair.low}));
    const auto highNonzero = Binary(state, spv::OpINotEqual, TypeBool(state), pair.high, ConstantU32(state, 0u));
    return Select(state, TypeU32(state), highNonzero, Binary(state, spv::OpIAdd, TypeU32(state), high, ConstantU32(state, 32u)), low);
}

std::uint32_t EmitSMin32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitMinMaxI32Value(state, arg0, arg1, false);
}

std::uint32_t EmitSMax32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitMinMaxI32Value(state, arg0, arg1, true);
}

std::uint32_t EmitUMin32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitMinMaxU32Value(state, arg0, arg1, false);
}

std::uint32_t EmitUMax32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitMinMaxU32Value(state, arg0, arg1, true);
}

std::uint32_t EmitSMinTri32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitMinMax3(state, arg0, arg1, arg2, true, false);
}

std::uint32_t EmitSMaxTri32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitMinMax3(state, arg0, arg1, arg2, true, true);
}

std::uint32_t EmitUMinTri32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitMinMax3(state, arg0, arg1, arg2, false, false);
}

std::uint32_t EmitUMaxTri32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitMinMax3(state, arg0, arg1, arg2, false, true);
}

std::uint32_t EmitSMedTri32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitMed3(state, arg0, arg1, arg2, true);
}

std::uint32_t EmitUMedTri32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitMed3(state, arg0, arg1, arg2, false);
}

std::uint32_t EmitIEqual64(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return CompareEqual64(state, arg0, arg1, false);
}

std::uint32_t EmitINotEqual64(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return CompareEqual64(state, arg0, arg1, true);
}

std::uint32_t EmitULessThan64(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return CompareOrdered64(state, arg0, arg1, spv::OpULessThan, spv::OpULessThan);
}

std::uint32_t EmitSLessThan64(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return CompareOrdered64(state, arg0, arg1, spv::OpSLessThan, spv::OpULessThan);
}

std::uint32_t EmitUGreaterThan64(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return CompareOrdered64(state, arg0, arg1, spv::OpUGreaterThan, spv::OpUGreaterThan);
}

// NaN from the bits, (bits & 0x7fffffff) > 0x7f800000, not x != x: through MoltenVK, Metal evaluated
// x != x as false for a NaN converted from f16.
std::uint32_t EmitFPIsNan32(SpirvEmitterState& state, std::uint32_t arg0) {
    const auto bits = Unary(state, spv::OpBitcast, TypeU32(state), arg0);
    const auto magnitude = Binary(state, spv::OpBitwiseAnd, TypeU32(state), bits, ConstantU32(state, 0x7fffffffu));
    return Binary(state, spv::OpUGreaterThan, TypeBool(state), magnitude, ConstantU32(state, 0x7f800000u));
}

std::uint32_t EmitFPMin32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitMinMaxF32Value(state, arg0, arg1, false);
}

std::uint32_t EmitFPMax32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitMinMaxF32Value(state, arg0, arg1, true);
}

std::uint32_t EmitFPMinTri32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitFMinMax3(state, arg0, arg1, arg2, false);
}

std::uint32_t EmitFPMaxTri32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitFMinMax3(state, arg0, arg1, arg2, true);
}

std::uint32_t EmitFPMedTri32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    const auto u32 = TypeU32(state);
    const auto boolean = TypeBool(state);
    const auto bits = [&](std::uint32_t value) { return Unary(state, spv::OpBitcast, u32, value); };
    const auto value = [&](std::uint32_t valueBits) { return Unary(state, spv::OpBitcast, TypeF32(state), valueBits); };
    const auto isNan = [&](std::uint32_t valueBits) { return EmitCompareU32Constant(state, spv::OpUGreaterThan, EmitAndConstant(state, valueBits, 0x7fffffffu), 0x7f800000u); };
    const auto numeric = [&](std::uint32_t lhs, std::uint32_t rhs, bool maxValue) {
        const auto either = Binary(state, spv::OpBitwiseOr, u32, lhs, rhs);
        const auto bothZero = EmitCompareU32Constant(state, spv::OpIEqual, EmitAndConstant(state, either, 0x7fffffffu), 0u);
        const auto zeroBits = maxValue ? Binary(state, spv::OpBitwiseAnd, u32, lhs, rhs) : either;
        const auto ordered = Select(state, u32, Binary(state, maxValue ? spv::OpFOrdGreaterThanEqual : spv::OpFOrdLessThan, boolean, value(lhs), value(rhs)), lhs, rhs);
        return Select(state, u32, bothZero, zeroBits, ordered);
    };
    const auto a = bits(arg0);
    const auto b = bits(arg1);
    const auto c = bits(arg2);
    const auto nanA = isNan(a);
    const auto nanB = isNan(b);
    const auto nanC = isNan(c);
    const auto minAb = Select(state, u32, nanB, a, numeric(a, b, false));
    const auto min3 = Select(state, u32, nanC, minAb, numeric(minAb, c, false));
    const auto median = numeric(minAb, numeric(numeric(a, b, true), c, false), true);
    const auto anyNan = Binary(state, spv::OpLogicalOr, boolean, Binary(state, spv::OpLogicalOr, boolean, nanA, nanB), nanC);
    return value(Select(state, u32, anyNan, min3, median));
}

std::uint32_t EmitFPRecipSqrt32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitExt(state, TypeF32(state), GLSLstd450InverseSqrt, {arg0});
}

std::uint32_t EmitFPSqrt(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitExt(state, TypeF32(state), GLSLstd450Sqrt, {arg0});
}

std::uint32_t EmitFPExp2(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitExt(state, TypeF32(state), GLSLstd450Exp2, {arg0});
}

std::uint32_t Log2SeriesNearOne(SpirvEmitterState& state, std::uint32_t difference) {
    auto polynomial = ConstantF32(state, 0xbe000000u);
    for (const std::uint32_t coefficient : {0x3e124925u, 0xbe2aaaabu, 0x3e4ccccdu, 0xbe800000u, 0x3eaaaaabu, 0xbf000000u, 0x3f800000u}) {
        polynomial = Exact(state, EmitExt(state, TypeF32(state), GLSLstd450Fma, {polynomial, difference, ConstantF32(state, coefficient)}));
    }
    const auto product = ExactMul(state, difference, polynomial);
    return ExactMul(state, product, ConstantF32(state, 0x3fb8aa3bu));
}

std::uint32_t EmitFPLog2(SpirvEmitterState& state, std::uint32_t arg0) {
    const auto value = EmitExt(state, TypeF32(state), GLSLstd450Log2, {arg0});
    const auto difference = ExactSub(state, arg0, ConstantF32(state, 0x3f800000u));
    const auto near = Binary(state, spv::OpFOrdLessThanEqual, TypeBool(state), EmitExt(state, TypeF32(state), GLSLstd450FAbs, {difference}), ConstantF32(state, 0x3e000000u));
    return EmitValueOrDefaultIfCondition(state, near, TypeF32(state), value, [&] {
        const auto series = Log2SeriesNearOne(state, difference);
        const auto valueBits = Unary(state, spv::OpBitcast, TypeU32(state), value);
        const auto seriesBits = Unary(state, spv::OpBitcast, TypeU32(state), series);
        const auto biasedDifference = Binary(state, spv::OpIAdd, TypeU32(state), Binary(state, spv::OpISub, TypeU32(state), valueBits, seriesBits), ConstantU32(state, 4u));
        const auto far = Binary(state, spv::OpUGreaterThan, TypeBool(state), biasedDifference, ConstantU32(state, 8u));
        return Select(state, TypeF32(state), far, series, value);
    });
}

std::uint32_t SinTurnSeries(SpirvEmitterState& state, std::uint32_t turns) {
    const auto square = ExactMul(state, turns, turns);
    auto polynomial = ConstantF32(state, 0xc17183a8u);
    for (const std::uint32_t coefficient : {0x42283c1au, 0xc2996966u, 0x42a335e3u, 0xc2255de7u, 0x40c90fdbu}) {
        polynomial = Exact(state, EmitExt(state, TypeF32(state), GLSLstd450Fma, {polynomial, square, ConstantF32(state, coefficient)}));
    }
    return ExactMul(state, turns, polynomial);
}

std::uint32_t CosTurnSeries(SpirvEmitterState& state, std::uint32_t turns) {
    const auto square = ExactMul(state, turns, turns);
    auto polynomial = ConstantF32(state, 0x40fce9c5u);
    for (const std::uint32_t coefficient : {0xc1d368f9u, 0x4270fa83u, 0xc2aae9e4u, 0x4281e0f8u, 0xc19de9e6u, 0x3f800000u}) {
        polynomial = Exact(state, EmitExt(state, TypeF32(state), GLSLstd450Fma, {polynomial, square, ConstantF32(state, coefficient)}));
    }
    return polynomial;
}

std::uint32_t SeriesWhenFar(SpirvEmitterState& state, std::uint32_t value, std::uint32_t series) {
    const auto valueBits = Unary(state, spv::OpBitcast, TypeU32(state), value);
    const auto seriesBits = Unary(state, spv::OpBitcast, TypeU32(state), series);
    const auto biasedDifference = Binary(state, spv::OpIAdd, TypeU32(state), Binary(state, spv::OpISub, TypeU32(state), valueBits, seriesBits), ConstantU32(state, 4u));
    return Select(state, TypeF32(state), Binary(state, spv::OpUGreaterThan, TypeBool(state), biasedDifference, ConstantU32(state, 8u)), series, value);
}

std::uint32_t TrigLinearNearZero(SpirvEmitterState& state, std::uint32_t value, std::uint32_t distance, std::uint32_t linearConstant, std::uint32_t limit) {
    const auto linear = Binary(state, spv::OpFMul, TypeF32(state), distance, linearConstant);
    const auto magnitude = Binary(state, spv::OpBitwiseAnd, TypeU32(state), Unary(state, spv::OpBitcast, TypeU32(state), distance), ConstantU32(state, 0x7fffffffu));
    const auto near = Binary(state, spv::OpULessThan, TypeBool(state), magnitude, limit);
    return Select(state, TypeF32(state), near, linear, value);
}

std::uint32_t EmitFPSin(SpirvEmitterState& state, std::uint32_t arg0) {
    const auto cycle = EmitTrigCycleF32(state, arg0, true);
    const auto absolute = EmitExt(state, TypeF32(state), GLSLstd450FAbs, {cycle});
    const auto signBits = Binary(state, spv::OpBitwiseAnd, TypeU32(state), Unary(state, spv::OpBitcast, TypeU32(state), cycle), ConstantU32(state, 0x80000000u));
    const auto nearHalf = Binary(state, spv::OpFOrdGreaterThan, TypeBool(state), absolute, ConstantF32(state, 0x3e800000u));
    const auto distance = Select(state, TypeF32(state), nearHalf, ExactSub(state, ConstantF32(state, 0x3f000000u), absolute), absolute);
    const auto pastEighth = Binary(state, spv::OpFOrdGreaterThan, TypeBool(state), distance, ConstantF32(state, 0x3e000000u));
    const auto cosineLabel = state.module.AllocateId();
    const auto sineLabel = state.module.AllocateId();
    const auto mergeLabel = state.module.AllocateId();
    state.module.AddFunction(spv::OpSelectionMerge, mergeLabel, spv::SelectionControlMaskNone);
    state.module.AddFunction(spv::OpBranchConditional, pastEighth, cosineLabel, sineLabel);
    EmitLabel(state, cosineLabel);
    const auto cosine = CosTurnSeries(state, ExactSub(state, ConstantF32(state, 0x3e800000u), distance));
    state.module.AddFunction(spv::OpBranch, mergeLabel);
    EmitLabel(state, sineLabel);
    const auto sine = SinTurnSeries(state, distance);
    state.module.AddFunction(spv::OpBranch, mergeLabel);
    EmitLabel(state, mergeLabel);
    const auto series = state.module.AllocateId();
    state.module.AddFunction(spv::OpPhi, TypeF32(state), series, cosine, cosineLabel, sine, sineLabel);
    const auto value = SeriesWhenFar(state, EmitExt(state, TypeF32(state), GLSLstd450Sin, {Binary(state, spv::OpFMul, TypeF32(state), absolute, ConstantF32(state, 0x40c90fdbu))}), series);
    const auto linearConstant = Select(state, TypeF32(state), nearHalf, ConstantF32(state, 0x40c90fdbu), ConstantF32(state, 0x40c90fd5u));
    const auto linearLimit = Select(state, TypeU32(state), nearHalf, ConstantU32(state, 0x39800000u), ConstantU32(state, 0x39c00000u));
    const auto result = TrigLinearNearZero(state, value, distance, linearConstant, linearLimit);
    const auto signedResult = Unary(state, spv::OpBitcast, TypeF32(state), Binary(state, spv::OpBitwiseOr, TypeU32(state), Unary(state, spv::OpBitcast, TypeU32(state), result), signBits));
    const auto halfCycle = Binary(state, spv::OpFOrdEqual, TypeBool(state), absolute, ConstantF32(state, 0x3f000000u));
    return Select(state, TypeF32(state), halfCycle, ConstantF32(state, 0u), signedResult);
}

std::uint32_t EmitFPCos(SpirvEmitterState& state, std::uint32_t arg0) {
    const auto cycle = EmitTrigCycleF32(state, arg0, false);
    const auto absolute = EmitExt(state, TypeF32(state), GLSLstd450FAbs, {cycle});
    const auto distance = ExactSub(state, ConstantF32(state, 0x3e800000u), absolute);
    const auto pastEighth = Binary(state, spv::OpFOrdGreaterThan, TypeBool(state), absolute, ConstantF32(state, 0x3e000000u));
    const auto pastThreeEighths = Binary(state, spv::OpFOrdGreaterThan, TypeBool(state), absolute, ConstantF32(state, 0x3ec00000u));
    const auto middleRange = Binary(state, spv::OpLogicalAnd, TypeBool(state), pastEighth, Unary(state, spv::OpLogicalNot, TypeBool(state), pastThreeEighths));
    const auto sineLabel = state.module.AllocateId();
    const auto cosineLabel = state.module.AllocateId();
    const auto mergeLabel = state.module.AllocateId();
    state.module.AddFunction(spv::OpSelectionMerge, mergeLabel, spv::SelectionControlMaskNone);
    state.module.AddFunction(spv::OpBranchConditional, middleRange, sineLabel, cosineLabel);
    EmitLabel(state, sineLabel);
    const auto middle = SinTurnSeries(state, distance);
    state.module.AddFunction(spv::OpBranch, mergeLabel);
    EmitLabel(state, cosineLabel);
    const auto turns = Select(state, TypeF32(state), pastThreeEighths, ExactSub(state, ConstantF32(state, 0x3f000000u), absolute), absolute);
    const auto low = CosTurnSeries(state, turns);
    const auto high = Unary(state, spv::OpFNegate, TypeF32(state), low);
    const auto cosine = Select(state, TypeF32(state), pastThreeEighths, high, low);
    state.module.AddFunction(spv::OpBranch, mergeLabel);
    EmitLabel(state, mergeLabel);
    const auto series = state.module.AllocateId();
    state.module.AddFunction(spv::OpPhi, TypeF32(state), series, middle, sineLabel, cosine, cosineLabel);
    const auto value = SeriesWhenFar(state, EmitExt(state, TypeF32(state), GLSLstd450Cos, {Binary(state, spv::OpFMul, TypeF32(state), absolute, ConstantF32(state, 0x40c90fdbu))}), series);
    return TrigLinearNearZero(state, value, distance, ConstantF32(state, 0x40c90fdbu), ConstantU32(state, 0x39800000u));
}

namespace {

bool ImmediateBits(const IrValue* value, std::uint32_t bits) {
    value = value->Resolve();
    return value->HasImmediate() && value->ImmediateU32() == bits;
}

const IrValue* MaskedValue(const IrValue* value, std::uint32_t mask) {
    value = value->Resolve();
    if (value->Opcode() != IrOpcode::BitwiseAnd32) return nullptr;
    if (ImmediateBits(value->Argument(1), mask)) return value->Argument(0)->Resolve();
    if (ImmediateBits(value->Argument(0), mask)) return value->Argument(1)->Resolve();
    return nullptr;
}

const IrValue* NanQuerySource(const IrValue* value) {
    value = value->Resolve();
    if (value->Opcode() == IrOpcode::FPIsNan32) return value->Argument(0)->Resolve();
    if (value->Opcode() != IrOpcode::UGreaterThan32 || !ImmediateBits(value->Argument(1), 0x7f800000u)) return nullptr;
    return MaskedValue(value->Argument(0), 0x7fffffffu);
}

class NormalizedSampleValues {
public:
    explicit NormalizedSampleValues(SpirvEmitterState& state) : program(state.program), known(state.normalizedSampleImages) {}

    std::optional<std::vector<std::uint32_t>> Images(const IrValue* value) {
        value = value->Resolve();
        if (const auto found = known.find(value); found != known.end()) return found->second;
        known.emplace(value, std::nullopt);
        const auto result = compute(value);
        known[value] = result;
        return result;
    }

private:
    std::optional<std::vector<std::uint32_t>> merge(const IrValue* lhs, const IrValue* rhs) {
        auto first = Images(lhs);
        const auto second = Images(rhs);
        if (!first || !second) return std::nullopt;
        first->insert(first->end(), second->begin(), second->end());
        std::ranges::sort(*first);
        first->erase(std::unique(first->begin(), first->end()), first->end());
        return first;
    }

    std::optional<std::vector<std::uint32_t>> compute(const IrValue* value) {
        if (value->HasImmediate()) return (value->ImmediateU32() & 0x7fffffffu) <= 0x3f800000u ? std::optional(std::vector<std::uint32_t>{}) : std::nullopt;
        if (value->Flags<std::uint64_t>() != 0u) return std::nullopt;
        switch (value->Opcode()) {
            case IrOpcode::BitCastU32F32:
            case IrOpcode::BitCastF32U32:
            case IrOpcode::FPAbs32:
            case IrOpcode::FPNeg32:
                return Images(value->Argument(0));
            case IrOpcode::BitwiseAnd32:
                if (const auto source = MaskedValue(value, 0x7fffffffu)) return Images(source);
                return std::nullopt;
            case IrOpcode::BitwiseXor32:
                if (ImmediateBits(value->Argument(1), 0x80000000u)) return Images(value->Argument(0));
                if (ImmediateBits(value->Argument(0), 0x80000000u)) return Images(value->Argument(1));
                return std::nullopt;
            case IrOpcode::FPMul32:
                return merge(value->Argument(0), value->Argument(1));
            case IrOpcode::SelectU32:
            case IrOpcode::SelectF32:
                if (const auto source = NanQuerySource(value->Argument(0)); source != nullptr && Images(source)) return merge(source, value->Argument(2));
                return merge(value->Argument(1), value->Argument(2));
            case IrOpcode::CompositeExtractU32x4: {
                const auto vector = value->Argument(0)->Resolve();
                const auto component = value->Argument(1)->Resolve();
                if (!component->HasImmediate() || component->ImmediateU32() >= 4u) return std::nullopt;
                if (vector->Opcode() == IrOpcode::CompositeConstructU32x4) return Images(vector->Argument(component->ImmediateU32()));
                if (vector->Opcode() != IrOpcode::ImageSampleRaw) return std::nullopt;
                const auto& memory = program.Resources().memoryInfo.at(vector->Flags<MemoryFlags>().index);
                const auto& image = program.Info().images.at(memory.resource);
                if (memory.dataBits != 32u || (memory.imageSampleFlags & RdnaImageSampleFlagCompare) != 0u || image.table != NoTable || image.numericClass != IrTextureNumericClass::Float || image.depthBits || image.packed) return std::nullopt;
                return std::vector<std::uint32_t>{memory.resource};
            }
            default:
                return std::nullopt;
        }
    }

    const IrProgram& program;
    std::unordered_map<const IrValue*, std::optional<std::vector<std::uint32_t>>>& known;
};

std::uint32_t SampleNanQuery(SpirvValueEmitContext& ctx, const IrValue* source, std::uint32_t fallback) {
    NormalizedSampleValues values(ctx.state);
    const auto images = values.Images(source);
    if (!images || images->empty()) return fallback;
    auto normalized = ConstantBool(ctx.state, true);
    for (const auto image : *images) {
        const auto flags = ctx.state.module.SpecializationConstant(TypeU32(ctx.state), PipelineSpecialization::NormalizedImageBase + image, 0u);
        const auto bounded = Binary(ctx.state, spv::OpINotEqual, TypeBool(ctx.state), flags, ConstantU32(ctx.state, 0u));
        normalized = Binary(ctx.state, spv::OpLogicalAnd, TypeBool(ctx.state), normalized, bounded);
    }
    return Select(ctx.state, TypeBool(ctx.state), normalized, ConstantBool(ctx.state, false), fallback);
}

}

std::uint32_t EmitSampleNanQuery(SpirvValueEmitContext& ctx, const IrValue& inst) {
    const auto fallback = inst.Opcode() == IrOpcode::FPIsNan32 ? EmitFPIsNan32(ctx.state, ctx.Arg(inst, 0)) : EmitUGreaterThan32(ctx.state, ctx.Arg(inst, 0), ctx.Arg(inst, 1));
    const auto source = NanQuerySource(&inst);
    return source != nullptr ? SampleNanQuery(ctx, source, fallback) : fallback;
}

std::uint32_t EmitIdentity(SpirvValueEmitContext&, std::uint32_t value) {
    return value;
}

std::uint32_t EmitUndefU1(SpirvEmitterState& state, const IrValue& inst) {
    const auto result = state.module.AllocateId();
    state.module.AddFunction(spv::OpUndef, TypeId(state, inst.Type()), result);
    return result;
}

std::uint32_t EmitDppMoveU32(SpirvValueEmitContext& ctx, const IrValue& inst) {
    auto& state = ctx.state;
    const auto flags = inst.Flags<DppMoveFlags>();
    if (DppQuadRead(state, flags.control)) {
        const auto read = EmitDppQuadRead(state, TypeU32(state), ctx.Arg(inst, 0), flags.control);
        if (flags.fetchInactive) return read;
        return EmitNative<spv::OpSelect, IrType::U32>(state, EmitDppQuadRead(state, TypeBool(state), ctx.Arg(inst, 1), flags.control), read, ConstantU32(state, 0u));
    }
    const auto target = EmitDppTargetLane(state, flags.control);
    if (const auto lane = DppFirstLaneSource(flags.control); OneLaneWave(state) && lane.value_or(0u) != 0u) FailOutsideHostSubgroup(ctx, inst, "DPP read of lane " + std::to_string(*lane));
    const auto shuffled = ctx.ShuffleInHalf(inst, 0, target.lane);
    if (flags.fetchInactive) {
        return EmitNative<spv::OpSelect, IrType::U32>(state, target.valid, shuffled, ConstantU32(state, 0u));
    }
    const auto ballot = ctx.Ballot(inst.Argument(1));
    const auto sourceActive = EmitBallotLaneActiveBool(state, ballot, target.lane);
    const auto canFetch = state.module.AllocateId();
    state.module.AddFunction(spv::OpLogicalAnd, TypeBool(state), canFetch, target.valid, sourceActive);
    return EmitNative<spv::OpSelect, IrType::U32>(state, canFetch, shuffled, ConstantU32(state, 0u));
}

std::uint32_t EmitDppUpdateU32(SpirvValueEmitContext& ctx, const IrValue& inst) {
    const auto write = EmitDppWriteCondition(ctx, inst);
    return EmitNative<spv::OpSelect, IrType::U32>(ctx.state, write, ctx.Arg(inst, 0), ctx.Arg(inst, 1));
}

std::uint32_t EmitWqmU64(SpirvEmitterState& state, std::uint32_t value) {
    const auto shiftedOne = state.module.AllocateId();
    const auto mergedOne = state.module.AllocateId();
    const auto shiftedTwo = state.module.AllocateId();
    const auto mergedTwo = state.module.AllocateId();
    const auto quadBits = state.module.AllocateId();
    const auto result = state.module.AllocateId();
    state.module.AddFunction(spv::OpShiftRightLogical, TypeU64(state), shiftedOne, value, ConstantU64(state, 0x0000000100000001ull));
    state.module.AddFunction(spv::OpBitwiseOr, TypeU64(state), mergedOne, value, shiftedOne);
    state.module.AddFunction(spv::OpShiftRightLogical, TypeU64(state), shiftedTwo, mergedOne, ConstantU64(state, 0x0000000200000002ull));
    state.module.AddFunction(spv::OpBitwiseOr, TypeU64(state), mergedTwo, mergedOne, shiftedTwo);
    state.module.AddFunction(spv::OpBitwiseAnd, TypeU64(state), quadBits, mergedTwo, ConstantU64(state, 0x1111111111111111ull));
    state.module.AddFunction(spv::OpIMul, TypeU64(state), result, quadBits, ConstantU64(state, 0x0000000f0000000full));
    return result;
}

std::uint32_t EmitLaneId(SpirvEmitterState& state) {
    if (state.program.Resources().stage != IrShaderStage::TessellationControl) return EmitSubgroupLocalInvocationId(state);
    const auto variable = InputVariableForKind(state, StageInputKind::InvocationId);
    if (variable == 0) FailEmit("stage input InvocationId was not declared");
    const auto value = state.module.AllocateId();
    const auto bits = state.module.AllocateId();
    state.module.AddFunction(spv::OpLoad, TypeI32(state), value, variable);
    state.module.AddFunction(spv::OpBitcast, TypeU32(state), bits, value);
    return bits;
}

std::uint32_t EmitBallot(SpirvValueEmitContext& ctx, const IrValue* predicate) {
    return ctx.Ballot(predicate);
}

std::uint32_t NarrowReadFirstLaneSlot(SpirvEmitterState& state, std::uint32_t index, std::uint32_t slots) {
    if (state.narrowReadFirstLaneVariable == 0u) {
        state.narrowReadFirstLaneVariable = state.module.DefineGlobalVariable(TypeU32ArrayPointer(state, spv::StorageClassWorkgroup, slots), spv::StorageClassWorkgroup);
        state.module.AddName(state.narrowReadFirstLaneVariable, "wave32_readfirstlane_exchange");
    }
    const auto pointer = state.module.AllocateId();
    state.module.AddFunction(spv::OpAccessChain, TypeU32ElementPointer(state, spv::StorageClassWorkgroup), pointer, state.narrowReadFirstLaneVariable, index);
    return pointer;
}

void NarrowReadFirstLaneBarrier(SpirvEmitterState& state) {
    state.module.AddFunction(spv::OpControlBarrier, ConstantU32(state, spv::ScopeWorkgroup), ConstantU32(state, spv::ScopeWorkgroup),
        ConstantU32(state, spv::MemorySemanticsAcquireReleaseMask | spv::MemorySemanticsWorkgroupMemoryMask));
}

std::uint32_t EmitNarrowReadFirstLane(SpirvValueEmitContext& ctx, const IrValue& inst) {
    auto& state = ctx.state;
    const auto* workgroup = ShaderWorkgroupInput(state);
    const auto size = WorkgroupLocalSize(state, *workgroup);
    const auto threads = size[0] * size[1] * size[2];
    const auto waves = (threads + 31u) / 32u;
    const auto slots = threads + waves;
    const auto local = EmitLocalInvocationIndex(state);
    const auto lane = Binary(state, spv::OpBitwiseAnd, TypeU32(state), local, ConstantU32(state, 31u));
    const auto wave = Binary(state, spv::OpShiftRightLogical, TypeU32(state), local, ConstantU32(state, 5u));
    const auto base = Binary(state, spv::OpShiftLeftLogical, TypeU32(state), wave, ConstantU32(state, 5u));
    const auto firstPointer = NarrowReadFirstLaneSlot(state, EmitAddU32(state, ConstantU32(state, threads), wave), slots);
    const auto scope = ConstantU32(state, spv::ScopeWorkgroup);
    const auto relaxed = ConstantU32(state, spv::MemorySemanticsMaskNone);
    state.module.AddFunction(spv::OpAtomicStore, firstPointer, scope, relaxed, ConstantU32(state, 0xffffffffu));
    NarrowReadFirstLaneBarrier(state);
    state.module.AddFunction(spv::OpStore, NarrowReadFirstLaneSlot(state, local, slots), ctx.Arg(inst, 0));
    const auto candidate = Select(state, TypeU32(state), ctx.Arg(inst, 1), lane, ConstantU32(state, 0xffffffffu));
    const auto ignored = state.module.AllocateId();
    state.module.AddFunction(spv::OpAtomicUMin, TypeU32(state), ignored, firstPointer, scope, relaxed, candidate);
    NarrowReadFirstLaneBarrier(state);
    const auto first = state.module.AllocateId();
    state.module.AddFunction(spv::OpLoad, TypeU32(state), first, firstPointer);
    const auto any = Binary(state, spv::OpINotEqual, TypeBool(state), first, ConstantU32(state, 0xffffffffu));
    const auto safeFirst = Select(state, TypeU32(state), any, first, ConstantU32(state, 0u));
    const auto value = state.module.AllocateId();
    state.module.AddFunction(spv::OpLoad, TypeU32(state), value, NarrowReadFirstLaneSlot(state, EmitAddU32(state, base, safeFirst), slots));
    NarrowReadFirstLaneBarrier(state);
    state.usedNarrowReadFirstLaneExchange = true;
    return value;
}

std::uint32_t EmitReadFirstLane(SpirvValueEmitContext& ctx, const IrValue& inst) {
    auto& state = ctx.state;
    if (state.narrowReadFirstLaneExchange) return EmitNarrowReadFirstLane(ctx, inst);
    const auto ballot = ctx.Ballot(inst.Argument(1));
    const auto low = state.module.AllocateId();
    const auto high = state.module.AllocateId();
    state.module.AddFunction(spv::OpCompositeExtract, TypeU32(state), low, ballot, 0u);
    state.module.AddFunction(spv::OpCompositeExtract, TypeU32(state), high, ballot, 1u);
    const auto any = Binary(state, spv::OpINotEqual, TypeBool(state), Binary(state, spv::OpBitwiseOr, TypeU32(state), low, high), ConstantU32(state, 0u));
    return ctx.Shuffle(inst, 0, Select(state, TypeU32(state), any, ctx.FirstLane(ballot), ConstantU32(state, 0u)));
}

std::uint32_t EmitReadLane(SpirvValueEmitContext& ctx, const IrValue& inst) {
    auto& state = ctx.state;
    const IrValue* selector = inst.Argument(1)->Resolve();
    if (selector != nullptr && selector->HasImmediate() && state.program.Resources().stage != IrShaderStage::Compute && state.laneCount == 1u) {
        const auto index = selector->ImmediateU32() & (state.program.WaveSize() - 1u);
        if (const auto reduced = EmitHalfWaveReduction(ctx, inst, index)) return *reduced;
        if (const auto reduced = EmitRowReduction(ctx, inst, index)) return *reduced;
        if (HostSubgroupNarrowerThanWave(state) && index >= state.hostSubgroupSize) {
            if (index >= 32u && LaneReductions::UpperLanesReadZero(inst.Argument(0), state.program.Resources().stage)) return ConstantU32(state, 0u);
            FailOutsideHostSubgroup(ctx, inst, "v_readlane_b32 of lane " + std::to_string(index));
        }
    } else if (HostSubgroupNarrowerThanWave(state) && HostSubgroupSingleLane(state) && !LaneReductions::SelectsOwnLane(selector, inst.Parent(), state.program)) {
        FailOutsideHostSubgroup(ctx, inst, "v_readlane_b32 of a register-selected lane");
    }
    const auto lane = Binary(state, spv::OpBitwiseAnd, TypeU32(state), ctx.Arg(inst, 1), ConstantU32(state, state.program.WaveSize() - 1u));
    return ctx.Shuffle(inst, 0, lane);
}

std::uint32_t EmitWriteLane(SpirvValueEmitContext& ctx, const IrValue& inst) {
    auto& state = ctx.state;
    const auto lane = Binary(state, spv::OpBitwiseAnd, TypeU32(state), ctx.Arg(inst, 1), ConstantU32(state, state.program.WaveSize() - 1u));
    const auto hit = state.module.AllocateId();
    state.module.AddFunction(spv::OpIEqual, TypeBool(state), hit, EmitSubgroupLocalInvocationId(state), lane);
    return EmitNative<spv::OpSelect, IrType::U32>(state, hit, ctx.Arg(inst, 0), ctx.Arg(inst, 2));
}

std::uint32_t EmitPermlane16U32(SpirvValueEmitContext& ctx, const IrValue& inst) {
    auto& state = ctx.state;
    const auto flags = inst.Flags<PermlaneFlags>();
    if (flags.x16 && state.hostSubgroupSize <= 16u && HostSubgroupNarrowerThanWave(state)) {
        if (HostSubgroupSingleLane(state) && CrossesElectedMaxScan(inst, state.program)) return ctx.Arg(inst, 0);
        FailOutsideHostSubgroup(ctx, inst, "v_permlanex16_b32 from lanes 16-31");
    }
    if (!flags.x16 && OneLaneWave(state)) {
        const auto* select = Resolved(inst.Argument(1));
        if (select == nullptr || !select->HasImmediate()) FailOutsideHostSubgroup(ctx, inst, "v_permlane16_b32 of a register-selected lane");
        if (const auto lane = select->ImmediateU32() & 15u; lane != 0u) FailOutsideHostSubgroup(ctx, inst, "v_permlane16_b32 of lane " + std::to_string(lane));
    }
    const auto subid = EmitSubgroupLocalInvocationId(state);
    const auto row = state.module.AllocateId();
    const auto rowValue = state.module.AllocateId();
    const auto lane = state.module.AllocateId();
    const auto lane8 = state.module.AllocateId();
    const auto shift = state.module.AllocateId();
    const auto upper = state.module.AllocateId();
    const auto selected = state.module.AllocateId();
    const auto shifted = state.module.AllocateId();
    const auto index = state.module.AllocateId();
    const auto target = state.module.AllocateId();
    state.module.AddFunction(spv::OpBitwiseAnd, TypeU32(state), row, subid, ConstantU32(state, 0xfffffff0u));
    if (flags.x16) {
        state.module.AddFunction(spv::OpBitwiseXor, TypeU32(state), rowValue, row, ConstantU32(state, 16u));
    } else {
        state.module.AddFunction(spv::OpCopyObject, TypeU32(state), rowValue, row);
    }
    state.module.AddFunction(spv::OpBitwiseAnd, TypeU32(state), lane, subid, ConstantU32(state, 15u));
    state.module.AddFunction(spv::OpBitwiseAnd, TypeU32(state), lane8, lane, ConstantU32(state, 7u));
    state.module.AddFunction(spv::OpShiftLeftLogical, TypeU32(state), shift, lane8, ConstantU32(state, 2u));
    state.module.AddFunction(spv::OpUGreaterThanEqual, TypeBool(state), upper, lane, ConstantU32(state, 8u));
    state.module.AddFunction(spv::OpSelect, TypeU32(state), selected, upper, ctx.Arg(inst, 2), ctx.Arg(inst, 1));
    state.module.AddFunction(spv::OpShiftRightLogical, TypeU32(state), shifted, selected, shift);
    state.module.AddFunction(spv::OpBitwiseAnd, TypeU32(state), index, shifted, ConstantU32(state, 15u));
    state.module.AddFunction(spv::OpBitwiseOr, TypeU32(state), target, rowValue, index);
    const auto shuffled = ctx.ShuffleInHalf(inst, 0, target);
    if (flags.fetchInactive) {
        return shuffled;
    }
    const auto sourceActive = EmitBallotLaneActiveBool(state, ctx.Ballot(inst.Argument(3)), target);
    const auto result = state.module.AllocateId();
    state.module.AddFunction(spv::OpSelect, TypeU32(state), result, sourceActive, shuffled, flags.boundControl ? ConstantU32(state, 0u) : ctx.Arg(inst, 4));
    return result;
}

std::uint32_t EmitBpermuteU32(SpirvValueEmitContext& ctx, const IrValue& inst) {
    auto& state = ctx.state;
    if (OneLaneWave(state)) {
        const auto* address = Resolved(inst.Argument(1));
        if (address != nullptr && address->HasImmediate()) {
            if (const auto lane = (address->ImmediateU32() >> 2u) & 31u; lane != 0u) FailOutsideHostSubgroup(ctx, inst, "ds_bpermute_b32 of lane " + std::to_string(lane));
        } else if (!LaneReductions::AddressesOwnLane(address, state.program)) {
            FailOutsideHostSubgroup(ctx, inst, "ds_bpermute_b32 of a register-selected lane");
        }
    }
    const auto source = ctx.Arg(inst, 0);
    const auto shifted = Binary(state, spv::OpShiftRightLogical, TypeU32(state), ctx.Arg(inst, 1), ConstantU32(state, 2u));
    const auto index = Binary(state, spv::OpBitwiseAnd, TypeU32(state), shifted, ConstantU32(state, 31u));
    const auto base = Binary(state, spv::OpBitwiseAnd, TypeU32(state), EmitSubgroupLocalInvocationId(state), ConstantU32(state, ~31u));
    const auto target = Binary(state, spv::OpBitwiseOr, TypeU32(state), base, index);
    return EmitDsMaskedLaneRead(state, source, target, ctx.Arg(inst, 2));
}

std::uint32_t EmitPermuteU32(SpirvValueEmitContext& ctx, const IrValue& inst) {
    auto& state = ctx.state;
    const auto lane = EmitSubgroupLocalInvocationId(state);
    const auto base = Binary(state, spv::OpBitwiseAnd, TypeU32(state), lane, ConstantU32(state, ~31u));
    const auto own = Binary(state, spv::OpBitwiseAnd, TypeU32(state), lane, ConstantU32(state, 31u));
    auto result = ConstantU32(state, 0u);
    for (std::uint32_t source = 0; source < 32u; ++source) {
        const auto from = Binary(state, spv::OpBitwiseOr, TypeU32(state), base, ConstantU32(state, source));
        const auto value = ctx.ShuffleInHalf(inst, 0, from);
        const auto address = ctx.ShuffleInHalf(inst, 1, from);
        const auto active = ctx.ShuffleInHalf(inst, 2, from);
        const auto target = Binary(state, spv::OpBitwiseAnd, TypeU32(state), Binary(state, spv::OpShiftRightLogical, TypeU32(state), address, ConstantU32(state, 2u)), ConstantU32(state, 31u));
        const auto activeMask = Select(state, TypeU32(state), active, ConstantU32(state, ~0u), ConstantU32(state, 0u));
        const auto targetMask = Select(state, TypeU32(state), Binary(state, spv::OpIEqual, TypeBool(state), target, own), ConstantU32(state, ~0u), ConstantU32(state, 0u));
        const auto hit = Binary(state, spv::OpBitwiseAnd, TypeU32(state), activeMask, targetMask);
        result = Binary(state, spv::OpBitwiseOr, TypeU32(state), Binary(state, spv::OpBitwiseAnd, TypeU32(state), value, hit), Binary(state, spv::OpBitwiseAnd, TypeU32(state), result, Unary(state, spv::OpNot, TypeU32(state), hit)));
    }
    return result;
}

std::uint32_t EmitHalfSwapU32(SpirvValueEmitContext& ctx, const IrValue& inst) {
    auto& state = ctx.state;
    if (state.program.WaveSize() != 64u) ctx.Fail(inst, "a half-wave exchange outside a wave64 program");
    if (ctx.otherHalf != nullptr) return ctx.HalfArg(inst, 0, ctx.half ^ 1u);
    if (!state.spannedWave && (HostSubgroupSingleLane(state) || state.hostSubgroupSize < 64u)) ctx.Fail(inst, "a half-wave exchange without a 64-lane host subgroup");
    return ctx.Shuffle(inst, 0, Binary(state, spv::OpBitwiseXor, TypeU32(state), EmitLaneId(state), ConstantU32(state, 32u)));
}

std::uint32_t EmitSwizzleU32(SpirvValueEmitContext& ctx, const IrValue& inst) {
    auto& state = ctx.state;
    state.module.AddFunction(spv::OpStore, ctx.scratchU32Variable, ctx.Arg(inst, 0));
    const auto source = EmitNative<spv::OpLoad, IrType::U32>(state, ctx.scratchU32Variable);
    const IrValue* control = inst.Argument(1);
    const auto pattern = control->HasImmediate() ? control->ImmediateU32() : 0u;
    if (const auto lane = DsSwizzleFirstLaneSource(pattern); OneLaneWave(state) && lane != 0u) FailOutsideHostSubgroup(ctx, inst, "ds_swizzle_b32 of lane " + std::to_string(lane));
    const auto target = EmitDsSwizzleTargetLane(state, EmitSubgroupLocalInvocationId(state), pattern);
    return EmitDsMaskedLaneRead(state, source, target, ctx.Arg(inst, 2));
}

std::uint32_t EmitBitCastU16F16(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitNative<spv::OpBitcast, IrType::U32>(state, arg0);
}

std::uint32_t EmitBitCastF32U32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitNative<spv::OpBitcast, IrType::F32>(state, arg0);
}

bool SignExtendedU32(const IrValue& root) {
    std::vector<const IrValue*> work{&root};
    std::unordered_set<const IrValue*> visited;
    while (!work.empty()) {
        const IrValue* value = Resolved(work.back());
        work.pop_back();
        if (value == nullptr || value->HasImmediate() || !visited.insert(value).second) continue;
        switch (value->Opcode()) {
            case IrOpcode::BitFieldSExtract:
            case IrOpcode::ShiftRightArithmetic32:
                return true;
            case IrOpcode::Phi:
                for (std::size_t index = 0; index < value->ArgumentCount(); ++index) work.push_back(value->Argument(index));
                break;
            case IrOpcode::Select:
            case IrOpcode::SelectU32:
                if (value->ArgumentCount() >= 3u) {
                    work.push_back(value->Argument(1u));
                    work.push_back(value->Argument(2u));
                }
                break;
            case IrOpcode::WriteLane:
                if (value->ArgumentCount() >= 3u) {
                    work.push_back(value->Argument(0u));
                    work.push_back(value->Argument(2u));
                }
                break;
            case IrOpcode::DppUpdateU32:
                if (value->ArgumentCount() >= 2u) {
                    work.push_back(value->Argument(0u));
                    work.push_back(value->Argument(1u));
                }
                break;
            case IrOpcode::Permlane16U32: {
                const auto flags = value->Flags<PermlaneFlags>();
                if (value->ArgumentCount() >= 1u) work.push_back(value->Argument(0u));
                if (!flags.fetchInactive && !flags.boundControl && value->ArgumentCount() > 4u) work.push_back(value->Argument(4u));
                break;
            }
            case IrOpcode::ReadFirstLane:
            case IrOpcode::ReadLane:
            case IrOpcode::DppMoveU32:
            case IrOpcode::BpermuteU32:
            case IrOpcode::PermuteU32:
            case IrOpcode::HalfSwapU32:
            case IrOpcode::SwizzleU32:
            case IrOpcode::BitCastU32F32:
            case IrOpcode::ConvertU32U16:
            case IrOpcode::ConvertU32U8:
                if (value->ArgumentCount() >= 1u) work.push_back(value->Argument(0u));
                break;
            default:
                break;
        }
    }
    return false;
}

std::uint32_t EmitConvertF32U32(SpirvEmitterState& state, const IrValue& inst, std::uint32_t arg0) {
    if (!SignExtendedU32(*inst.Argument(0))) return EmitNative<spv::OpConvertUToF, IrType::F32>(state, arg0);
    const auto u32 = TypeU32(state);
    const auto f32 = TypeF32(state);
    const auto negative = Binary(state, spv::OpSLessThan, TypeBool(state), Unary(state, spv::OpBitcast, TypeI32(state), arg0), ConstantI32(state, 0));
    const auto half = Binary(state, spv::OpBitwiseOr, u32, Binary(state, spv::OpShiftRightLogical, u32, arg0, ConstantU32(state, 1u)), Binary(state, spv::OpBitwiseAnd, u32, arg0, ConstantU32(state, 1u)));
    const auto magnitude = Unary(state, spv::OpConvertSToF, f32, Unary(state, spv::OpBitcast, TypeI32(state), Select(state, u32, negative, half, arg0)));
    return Select(state, f32, negative, ExactMul(state, magnitude, ConstantF32(state, 0x40000000u)), magnitude);
}

std::uint32_t EmitCompositeConstructU64(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpCompositeConstruct, IrType::U64>(state, arg0, arg1);
}

std::uint32_t EmitCompositeConstructU32x2(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpCompositeConstruct, IrType::U32x2>(state, arg0, arg1);
}

std::uint32_t EmitCompositeConstructU32x3(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitNative<spv::OpCompositeConstruct, IrType::U32x3>(state, arg0, arg1, arg2);
}

std::uint32_t EmitCompositeConstructF32x2(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpCompositeConstruct, IrType::F32x2>(state, arg0, arg1);
}

std::uint32_t EmitCompositeConstructU32x4(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2, std::uint32_t arg3) {
    return EmitNative<spv::OpCompositeConstruct, IrType::U32x4>(state, arg0, arg1, arg2, arg3);
}

std::uint32_t EmitBitFieldInsert(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2, std::uint32_t arg3) {
    return EmitNative<spv::OpBitFieldInsert, IrType::U32>(state, arg0, arg1, arg2, arg3);
}

std::uint32_t EmitBitFieldUExtract(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitNative<spv::OpBitFieldUExtract, IrType::U32>(state, arg0, arg1, arg2);
}

std::uint32_t EmitBitFieldSExtract(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitNative<spv::OpBitFieldSExtract, IrType::U32>(state, arg0, arg1, arg2);
}

std::uint32_t EmitSelectU1(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitNative<spv::OpSelect, IrType::U1>(state, arg0, arg1, arg2);
}

std::uint32_t EmitSelectU32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitNative<spv::OpSelect, IrType::U32>(state, arg0, arg1, arg2);
}

std::uint32_t EmitSelectF32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitNative<spv::OpSelect, IrType::F32>(state, arg0, arg1, arg2);
}

std::uint32_t EmitIAdd32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpIAdd, IrType::U32>(state, arg0, arg1);
}

std::uint32_t EmitISub32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpISub, IrType::U32>(state, arg0, arg1);
}

std::uint32_t EmitIMul32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpIMul, IrType::U32>(state, arg0, arg1);
}

std::uint32_t EmitUDiv32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpUDiv, IrType::U32>(state, arg0, arg1);
}

std::uint32_t EmitIAddCarry32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpIAddCarry, IrType::U32x2>(state, arg0, arg1);
}

std::uint32_t EmitShiftLeftLogical32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpShiftLeftLogical, IrType::U32>(state, arg0, arg1);
}

std::uint32_t EmitShiftRightLogical32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpShiftRightLogical, IrType::U32>(state, arg0, arg1);
}

std::uint32_t EmitShiftRightArithmetic32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpShiftRightArithmetic, IrType::U32>(state, arg0, arg1);
}

std::uint32_t EmitBitwiseAnd32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpBitwiseAnd, IrType::U32>(state, arg0, arg1);
}

std::uint32_t EmitBitwiseOr32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpBitwiseOr, IrType::U32>(state, arg0, arg1);
}

std::uint32_t EmitBitwiseXor32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpBitwiseXor, IrType::U32>(state, arg0, arg1);
}

std::uint32_t EmitBitwiseNot32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitNative<spv::OpNot, IrType::U32>(state, arg0);
}

std::uint32_t EmitBitReverse32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitNative<spv::OpBitReverse, IrType::U32>(state, arg0);
}

std::uint32_t EmitBitCount32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitNative<spv::OpBitCount, IrType::U32>(state, arg0);
}

std::uint32_t EmitSLessThan32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpSLessThan, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitULessThan32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpULessThan, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitIEqual32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpIEqual, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitSLessThanEqual32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpSLessThanEqual, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitULessThanEqual32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpULessThanEqual, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitSGreaterThan32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpSGreaterThan, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitUGreaterThan32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpUGreaterThan, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitINotEqual32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpINotEqual, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitSGreaterThanEqual32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpSGreaterThanEqual, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitUGreaterThanEqual32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpUGreaterThanEqual, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitLogicalOr(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpLogicalOr, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitLogicalAnd(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpLogicalAnd, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitLogicalXor(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpLogicalNotEqual, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitLogicalNot(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitNative<spv::OpLogicalNot, IrType::U1>(state, arg0);
}

std::uint32_t EmitFPOrdEqual32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpFOrdEqual, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitFPUnordEqual32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpFUnordEqual, IrType::U1>(state, arg0, arg1);
}

static std::uint32_t BothOrderedBits32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    const auto ordered = [&](std::uint32_t value) {
        const auto magnitude = EmitNative<spv::OpBitwiseAnd, IrType::U32>(state, EmitNative<spv::OpBitcast, IrType::U32>(state, value), ConstantU32(state, 0x7fffffffu));
        return EmitNative<spv::OpULessThanEqual, IrType::U1>(state, magnitude, ConstantU32(state, 0x7f800000u));
    };
    return EmitNative<spv::OpLogicalAnd, IrType::U1>(state, ordered(arg0), ordered(arg1));
}

std::uint32_t EmitFPOrdNotEqual32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpLogicalAnd, IrType::U1>(state, EmitNative<spv::OpFUnordNotEqual, IrType::U1>(state, arg0, arg1), BothOrderedBits32(state, arg0, arg1));
}

std::uint32_t EmitFPUnordNotEqual32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpFUnordNotEqual, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitFPOrdLessThan32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpLogicalAnd, IrType::U1>(state, EmitNative<spv::OpFOrdLessThan, IrType::U1>(state, arg0, arg1), BothOrderedBits32(state, arg0, arg1));
}

std::uint32_t EmitFPUnordLessThan32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpLogicalNot, IrType::U1>(state, EmitNative<spv::OpFOrdGreaterThanEqual, IrType::U1>(state, arg0, arg1));
}

std::uint32_t EmitFPOrdGreaterThan32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpLogicalAnd, IrType::U1>(state, EmitNative<spv::OpFOrdGreaterThan, IrType::U1>(state, arg0, arg1), BothOrderedBits32(state, arg0, arg1));
}

std::uint32_t EmitFPUnordGreaterThan32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpLogicalNot, IrType::U1>(state, EmitNative<spv::OpFOrdLessThanEqual, IrType::U1>(state, arg0, arg1));
}

std::uint32_t EmitFPOrdLessThanEqual32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpFOrdLessThanEqual, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitFPUnordLessThanEqual32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpLogicalNot, IrType::U1>(state, EmitNative<spv::OpFOrdGreaterThan, IrType::U1>(state, arg0, arg1));
}

std::uint32_t EmitFPOrdGreaterThanEqual32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpFOrdGreaterThanEqual, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitFPUnordGreaterThanEqual32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpLogicalNot, IrType::U1>(state, EmitNative<spv::OpFOrdLessThan, IrType::U1>(state, arg0, arg1));
}

std::uint32_t EmitFPAdd32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    if (state.fusedExactArithmetic) return Exact(state, EmitGlsl<GLSLstd450Fma, IrType::F32>(state, ConstantF32(state, 0x3f800000u), arg0, arg1));
    return Arithmetic(state, EmitNative<spv::OpFAdd, IrType::F32>(state, arg0, arg1));
}

std::uint32_t EmitFPSub32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    if (state.fusedExactArithmetic) return Exact(state, EmitGlsl<GLSLstd450Fma, IrType::F32>(state, ConstantF32(state, 0xbf800000u), arg1, arg0));
    return Arithmetic(state, EmitNative<spv::OpFSub, IrType::F32>(state, arg0, arg1));
}

std::uint32_t EmitFPMul32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    if (state.fusedExactArithmetic) return Exact(state, EmitGlsl<GLSLstd450Fma, IrType::F32>(state, arg0, arg1, ConstantF32(state, 0x80000000u)));
    return Arithmetic(state, EmitNative<spv::OpFMul, IrType::F32>(state, arg0, arg1));
}

std::uint32_t EmitAddU32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpIAdd, IrType::U32>(state, arg0, arg1);
}

std::uint32_t EmitTBufferSelectF32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitNative<spv::OpSelect, IrType::F32>(state, arg0, arg1, arg2);
}

std::uint32_t EmitSelectValueU32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitNative<spv::OpSelect, IrType::U32>(state, arg0, arg1, arg2);
}

std::uint32_t EmitOrU32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpBitwiseOr, IrType::U32>(state, arg0, arg1);
}

std::uint32_t EmitBitcastF32ToU32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitNative<spv::OpBitcast, IrType::U32>(state, arg0);
}

std::uint32_t EmitBitcastU32ToF32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitNative<spv::OpBitcast, IrType::F32>(state, arg0);
}

std::uint32_t EmitAndU32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpBitwiseAnd, IrType::U32>(state, arg0, arg1);
}

std::uint32_t EmitLogicalAndBool(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpLogicalAnd, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitLogicalOrBool(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitNative<spv::OpLogicalOr, IrType::U1>(state, arg0, arg1);
}

std::uint32_t EmitLogicalNotBool(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitNative<spv::OpLogicalNot, IrType::U1>(state, arg0);
}

std::uint32_t EmitFNegateValue(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitNative<spv::OpFNegate, IrType::F32>(state, arg0);
}

std::uint32_t EmitFAbsValue(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitGlsl<GLSLstd450FAbs, IrType::F32>(state, arg0);
}

static bool NativeF16Rte(const SpirvEmitterState& state) {
    const auto supported = [&](spv::Capability capability) {
        return std::find(state.supportedCapabilities.begin(), state.supportedCapabilities.end(), static_cast<std::uint32_t>(capability)) != state.supportedCapabilities.end();
    };
    return supported(spv::CapabilityFloat16) && supported(spv::CapabilityRoundingModeRTE) && (supported(spv::CapabilityDenormPreserve) || state.fusedExactArithmetic);
}

static void EmitNativeF16Modes(SpirvEmitterState& state) {
    state.module.EmitCapability(spv::CapabilityFloat16);
    state.module.EmitCapability(spv::CapabilityRoundingModeRTE);
    if (!state.nativeF16ModesEmitted) {
        state.module.AddExecutionMode(state.mainFunc, spv::ExecutionModeRoundingModeRTE, 16u);
        EmitF16DenormPreserve(state);
        state.module.AddExecutionMode(state.mainFunc, spv::ExecutionModeSignedZeroInfNanPreserve, 16u);
        state.nativeF16ModesEmitted = true;
    }
}

static std::uint32_t EmitNativeF32ToF16BitsRte(SpirvEmitterState& state, std::uint32_t value, bool nanPayloadUnused = false) {
    EmitNativeF16Modes(state);
    const auto u32 = TypeU32(state);
    const auto f16 = state.module.Type(spv::OpTypeFloat, 16u);
    const auto half = Unary(state, spv::OpFConvert, f16, value);
    const auto pair = state.module.AllocateId();
    state.module.AddFunction(spv::OpCompositeConstruct, state.module.Type(spv::OpTypeVector, f16, 2u), pair, half, state.module.Constant(spv::OpConstant, f16, 0u));
    const auto bits = Unary(state, spv::OpBitcast, u32, pair);
    const auto source = Unary(state, spv::OpBitcast, u32, value);
    const auto sign = Binary(state, spv::OpBitwiseAnd, u32, Binary(state, spv::OpShiftRightLogical, u32, source, ConstantU32(state, 16u)), ConstantU32(state, 0x8000u));
    if (state.float16NarrowNans) return Binary(state, spv::OpBitwiseOr, u32, sign, Binary(state, spv::OpBitwiseAnd, u32, bits, ConstantU32(state, 0x7fffu)));
    const auto magnitude = Binary(state, spv::OpBitwiseAnd, u32, source, ConstantU32(state, 0x7fffffffu));
    if (nanPayloadUnused) return Select(state, u32, Binary(state, spv::OpUGreaterThan, TypeBool(state), magnitude, ConstantU32(state, 0x7f800000u)), ConstantU32(state, 0x7e00u), bits);
    const auto payload = Binary(state, spv::OpShiftRightLogical, u32, Binary(state, spv::OpBitwiseAnd, u32, magnitude, ConstantU32(state, 0x7fffffu)), ConstantU32(state, 13u));
    const auto nan = Binary(state, spv::OpBitwiseOr, u32, ConstantU32(state, 0x7e00u), payload);
    const auto result = Select(state, u32, Binary(state, spv::OpUGreaterThan, TypeBool(state), magnitude, ConstantU32(state, 0x7f800000u)), nan, Binary(state, spv::OpBitwiseAnd, u32, bits, ConstantU32(state, 0x7fffu)));
    return Binary(state, spv::OpBitwiseOr, u32, sign, result);
}

static std::uint32_t TypeF16x2(SpirvEmitterState& state) {
    if (!NativeF16Rte(state)) FailEmit("packed f16 math needs Float16, RoundingModeRTE and DenormPreserve");
    EmitNativeF16Modes(state);
    return state.module.Type(spv::OpTypeVector, state.module.Type(spv::OpTypeFloat, 16u), 2u);
}

std::uint32_t EmitFPAdd16x2(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    const auto f16x2 = TypeF16x2(state);
    const auto sum = Binary(state, spv::OpFAdd, f16x2, Unary(state, spv::OpBitcast, f16x2, arg0), Unary(state, spv::OpBitcast, f16x2, arg1));
    return Unary(state, spv::OpBitcast, TypeU32(state), Exact(state, sum));
}

std::uint32_t EmitFPMul16x2(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    const auto f16x2 = TypeF16x2(state);
    const auto lhs = Unary(state, spv::OpBitcast, f16x2, arg0);
    const auto rhs = Unary(state, spv::OpBitcast, f16x2, arg1);
    const auto product = state.fusedExactArithmetic ? EmitExt(state, f16x2, GLSLstd450Fma, {lhs, rhs, Unary(state, spv::OpBitcast, f16x2, ConstantU32(state, 0x80008000u))}) : Binary(state, spv::OpFMul, f16x2, lhs, rhs);
    return Unary(state, spv::OpBitcast, TypeU32(state), Exact(state, product));
}

std::uint32_t EmitFPFma16x2(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    const auto f16x2 = TypeF16x2(state);
    if (std::find(state.supportedCapabilities.begin(), state.supportedCapabilities.end(), static_cast<std::uint32_t>(spv::CapabilityFMAKHR)) == state.supportedCapabilities.end()) FailEmit("packed f16 fma needs FMAKHR");
    state.module.EmitCapability(spv::CapabilityFMAKHR);
    state.module.EmitExtension("SPV_KHR_fma");
    const auto result = state.module.AllocateId();
    state.module.AddFunction(spv::OpFmaKHR, f16x2, result, Unary(state, spv::OpBitcast, f16x2, arg0), Unary(state, spv::OpBitcast, f16x2, arg1), Unary(state, spv::OpBitcast, f16x2, arg2));
    return Unary(state, spv::OpBitcast, TypeU32(state), Exact(state, result));
}

static std::uint32_t TypeU16x2(SpirvEmitterState& state) {
    if (std::find(state.supportedCapabilities.begin(), state.supportedCapabilities.end(), static_cast<std::uint32_t>(spv::CapabilityInt16)) == state.supportedCapabilities.end()) FailEmit("packed 16-bit integer math needs Int16");
    state.module.EmitCapability(spv::CapabilityInt16);
    return state.module.Type(spv::OpTypeVector, state.module.Type(spv::OpTypeInt, 16u, 0u), 2u);
}

std::uint32_t EmitSplatLowU16x2(SpirvEmitterState& state, std::uint32_t value) {
    const auto type = TypeU16x2(state);
    const auto lanes = Unary(state, spv::OpBitcast, type, value);
    const auto splat = state.module.AllocateId();
    state.module.AddFunction(spv::OpVectorShuffle, type, splat, lanes, lanes, 0u, 0u);
    return Unary(state, spv::OpBitcast, TypeU32(state), splat);
}

static std::uint32_t EmitInteger16x2(SpirvEmitterState& state, std::uint32_t opcode, std::uint32_t arg0, std::uint32_t arg1) {
    const auto u16x2 = TypeU16x2(state);
    const auto result = Binary(state, opcode, u16x2, Unary(state, spv::OpBitcast, u16x2, arg0), Unary(state, spv::OpBitcast, u16x2, arg1));
    return Unary(state, spv::OpBitcast, TypeU32(state), result);
}

static std::uint32_t EmitShift16x2(SpirvEmitterState& state, std::uint32_t opcode, std::uint32_t value, std::uint32_t count) {
    const auto u16x2 = TypeU16x2(state);
    const auto u16 = state.module.Type(spv::OpTypeInt, 16u, 0u);
    const auto fifteen = state.module.Constant(spv::OpConstant, u16, 15u);
    const auto mask = state.module.Constant(spv::OpConstantComposite, u16x2, fifteen, fifteen);
    const auto amount = Binary(state, spv::OpBitwiseAnd, u16x2, Unary(state, spv::OpBitcast, u16x2, count), mask);
    const auto result = Binary(state, opcode, u16x2, Unary(state, spv::OpBitcast, u16x2, value), amount);
    return Unary(state, spv::OpBitcast, TypeU32(state), result);
}

static std::uint32_t EmitMinMax16x2(SpirvEmitterState& state, std::uint32_t opcode, std::uint32_t arg0, std::uint32_t arg1) {
    const auto u16x2 = TypeU16x2(state);
    const auto result = EmitExt(state, u16x2, opcode, {Unary(state, spv::OpBitcast, u16x2, arg0), Unary(state, spv::OpBitcast, u16x2, arg1)});
    return Unary(state, spv::OpBitcast, TypeU32(state), result);
}

std::uint32_t EmitIAdd16x2(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitInteger16x2(state, spv::OpIAdd, arg0, arg1);
}

std::uint32_t EmitISub16x2(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitInteger16x2(state, spv::OpISub, arg0, arg1);
}

std::uint32_t EmitIMul16x2(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitInteger16x2(state, spv::OpIMul, arg0, arg1);
}

std::uint32_t EmitShiftLeftLogical16x2(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitShift16x2(state, spv::OpShiftLeftLogical, arg0, arg1);
}

std::uint32_t EmitShiftRightLogical16x2(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitShift16x2(state, spv::OpShiftRightLogical, arg0, arg1);
}

std::uint32_t EmitShiftRightArithmetic16x2(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitShift16x2(state, spv::OpShiftRightArithmetic, arg0, arg1);
}

std::uint32_t EmitSMin16x2(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitMinMax16x2(state, GLSLstd450SMin, arg0, arg1);
}

std::uint32_t EmitSMax16x2(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitMinMax16x2(state, GLSLstd450SMax, arg0, arg1);
}

std::uint32_t EmitUMin16x2(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitMinMax16x2(state, GLSLstd450UMin, arg0, arg1);
}

std::uint32_t EmitUMax16x2(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1) {
    return EmitMinMax16x2(state, GLSLstd450UMax, arg0, arg1);
}

std::uint32_t EmitF32ToF16BitsRte(SpirvEmitterState& state, std::uint32_t value) {
    if (NativeF16Rte(state)) return EmitNativeF32ToF16BitsRte(state, value);
    const auto u32 = TypeU32(state);
    const auto boolean = TypeBool(state);
    const auto constant = [&](std::uint32_t bits) { return ConstantU32(state, bits); };
    const auto op = [&](spv::Op opcode, std::uint32_t lhs, std::uint32_t rhs) { return Binary(state, opcode, u32, lhs, rhs); };
    const auto test = [&](spv::Op opcode, std::uint32_t lhs, std::uint32_t rhs) { return Binary(state, opcode, boolean, lhs, rhs); };
    const auto pick = [&](std::uint32_t condition, std::uint32_t yes, std::uint32_t no) { return Select(state, u32, condition, yes, no); };
    const auto roundEven = [&](std::uint32_t mantissa, std::uint32_t shift) {
        const auto truncated = op(spv::OpShiftRightLogical, mantissa, shift);
        const auto remainder = op(spv::OpBitwiseAnd, mantissa, op(spv::OpISub, op(spv::OpShiftLeftLogical, constant(1u), shift), constant(1u)));
        const auto half = op(spv::OpShiftLeftLogical, constant(1u), op(spv::OpISub, shift, constant(1u)));
        const auto above = test(spv::OpUGreaterThan, remainder, half);
        const auto tie = Binary(state, spv::OpLogicalAnd, boolean, test(spv::OpIEqual, remainder, half), test(spv::OpINotEqual, op(spv::OpBitwiseAnd, truncated, constant(1u)), constant(0u)));
        return op(spv::OpIAdd, truncated, pick(Binary(state, spv::OpLogicalOr, boolean, above, tie), constant(1u), constant(0u)));
    };
    const auto bits = Unary(state, spv::OpBitcast, u32, value);
    const auto sign = op(spv::OpBitwiseAnd, op(spv::OpShiftRightLogical, bits, constant(16u)), constant(0x8000u));
    const auto magnitude = op(spv::OpBitwiseAnd, bits, constant(0x7fffffffu));
    const auto exponent = op(spv::OpShiftRightLogical, magnitude, constant(23u));
    const auto normal = op(spv::OpISub, roundEven(magnitude, constant(13u)), constant(112u << 10u));
    const auto mantissa = op(spv::OpBitwiseOr, op(spv::OpBitwiseAnd, magnitude, constant(0x7fffffu)), constant(0x800000u));
    const auto shift = Select(state, u32, test(spv::OpULessThan, exponent, constant(102u)), constant(31u), op(spv::OpISub, constant(126u), exponent));
    const auto subnormal = pick(test(spv::OpULessThan, exponent, constant(102u)), constant(0u), roundEven(mantissa, shift));
    auto result = pick(test(spv::OpULessThan, magnitude, constant(0x38800000u)), subnormal, normal);
    result = pick(test(spv::OpUGreaterThanEqual, magnitude, constant(0x477ff000u)), constant(0x7c00u), result);
    const auto nan = op(spv::OpBitwiseOr, constant(0x7e00u), op(spv::OpShiftRightLogical, op(spv::OpBitwiseAnd, magnitude, constant(0x7fffffu)), constant(13u)));
    result = pick(test(spv::OpUGreaterThan, magnitude, constant(0x7f800000u)), nan, result);
    return op(spv::OpBitwiseOr, sign, result);
}

static std::uint32_t PackHalf2x16(SpirvEmitterState& state, std::uint32_t arg0, bool nanPayloadUnused) {
    const auto component = [&](std::uint32_t index) {
        const auto value = state.module.AllocateId();
        state.module.AddFunction(spv::OpCompositeExtract, TypeF32(state), value, arg0, index);
        return nanPayloadUnused && NativeF16Rte(state) ? EmitNativeF32ToF16BitsRte(state, value, true) : EmitF32ToF16BitsRte(state, value);
    };
    const auto high = Binary(state, spv::OpShiftLeftLogical, TypeU32(state), component(1u), ConstantU32(state, 16u));
    return Binary(state, spv::OpBitwiseOr, TypeU32(state), component(0u), high);
}

std::uint32_t EmitPackHalf2x16(SpirvEmitterState& state, std::uint32_t arg0) {
    return PackHalf2x16(state, arg0, false);
}

std::uint32_t EmitPackHalf2x16Value(SpirvEmitterState& state, const IrValue& inst, std::uint32_t arg0) {
    return PackHalf2x16(state, arg0, inst.Flags<FloatConvertFlags>().nanPayloadUnused);
}

std::uint32_t EmitFPFma32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return Exact(state, EmitGlsl<GLSLstd450Fma, IrType::F32>(state, arg0, arg1, arg2));
}

std::uint32_t EmitFPMad32(SpirvEmitterState& state, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
    return EmitFPAdd32(state, EmitFPMul32(state, arg0, arg1), arg2);
}

std::uint32_t EmitFPRoundEven32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitGlsl<GLSLstd450RoundEven, IrType::F32>(state, arg0);
}

std::uint32_t EmitFPFloor32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitGlsl<GLSLstd450Floor, IrType::F32>(state, arg0);
}

std::uint32_t EmitFPCeil32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitGlsl<GLSLstd450Ceil, IrType::F32>(state, arg0);
}

std::uint32_t EmitFPTrunc32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitGlsl<GLSLstd450Trunc, IrType::F32>(state, arg0);
}

std::uint32_t EmitFPFract32(SpirvEmitterState& state, std::uint32_t arg0) {
    const auto magnitude = EmitGlsl<GLSLstd450FAbs, IrType::F32>(state, arg0);
    const auto fraction = EmitGlsl<GLSLstd450Fract, IrType::F32>(state, magnitude);
    const auto complement = EmitFPSub32(state, ConstantF32(state, 0x3f800000u), fraction);
    const auto negative = Binary(state, spv::OpFOrdLessThan, TypeBool(state), arg0, ConstantF32(state, 0u));
    const auto partial = Binary(state, spv::OpFOrdNotEqual, TypeBool(state), fraction, ConstantF32(state, 0u));
    const auto below = Binary(state, spv::OpLogicalAnd, TypeBool(state), negative, partial);
    return Select(state, TypeF32(state), below, complement, fraction);
}

std::uint32_t EmitBitCastF16U16(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitBitCastU16F16(state, arg0);
}

std::uint32_t EmitConvertU32U16(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitBitCastU16F16(state, arg0);
}

std::uint32_t EmitConvertU32U8(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitBitCastU16F16(state, arg0);
}

std::uint32_t EmitBitCastU32F32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitBitCastU16F16(state, arg0);
}

static bool NarrowF16Field(const IrValue& half) {
    const IrValue* value = half.Resolve();
    while (value->Opcode() == IrOpcode::BitCastF16U16 || value->Opcode() == IrOpcode::ConvertU16U32) value = value->Argument(0)->Resolve();
    if (value->Opcode() != IrOpcode::BitFieldUExtract && value->Opcode() != IrOpcode::BitFieldSExtract) return false;
    const IrValue* count = value->Argument(2)->Resolve();
    return !count->HasImmediate() || count->ImmediateU32() < 16u;
}

static bool OnlyCompared(const IrValue& value) {
    return std::ranges::all_of(value.Uses(), [](const IrValue* user) {
        switch (user->Opcode()) {
            case IrOpcode::FPOrdEqual32:
            case IrOpcode::FPUnordEqual32:
            case IrOpcode::FPOrdNotEqual32:
            case IrOpcode::FPUnordNotEqual32:
            case IrOpcode::FPOrdLessThan32:
            case IrOpcode::FPUnordLessThan32:
            case IrOpcode::FPOrdGreaterThan32:
            case IrOpcode::FPUnordGreaterThan32:
            case IrOpcode::FPOrdLessThanEqual32:
            case IrOpcode::FPUnordLessThanEqual32:
            case IrOpcode::FPOrdGreaterThanEqual32:
            case IrOpcode::FPUnordGreaterThanEqual32:
            case IrOpcode::FPIsNan32:
                return true;
            case IrOpcode::FPAbs32:
            case IrOpcode::FPNeg32:
            case IrOpcode::Identity:
                return OnlyCompared(*user);
            default:
                return false;
        }
    });
}

std::uint32_t EmitConvertF32F16(SpirvEmitterState& state, const IrValue& inst, std::uint32_t bits) {
    if (NarrowF16Field(*inst.Argument(0))) return EmitF16BitsToF32Decoded(state, bits);
    return inst.Flags<FloatConvertFlags>().nanPayloadUnused || OnlyCompared(inst) ? EmitF16BitsToF32AnyNan(state, bits) : EmitF16BitsToF32(state, bits);
}

std::uint32_t EmitCompositeExtractU32x2(SpirvEmitterState& state, std::uint32_t arg0, const IrValue* arg1) {
    return EmitCompositeExtractU64(state, arg0, arg1);
}

std::uint32_t EmitCompositeExtractU32x3(SpirvEmitterState& state, std::uint32_t arg0, const IrValue* arg1) {
    return EmitCompositeExtractU64(state, arg0, arg1);
}

std::uint32_t EmitCompositeExtractU32x4(SpirvEmitterState& state, std::uint32_t arg0, const IrValue* arg1) {
    return EmitCompositeExtractU64(state, arg0, arg1);
}

std::uint32_t EmitFPAbs32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitFAbsValue(state, arg0);
}

std::uint32_t EmitFPNeg32(SpirvEmitterState& state, std::uint32_t arg0) {
    return EmitFNegateValue(state, arg0);
}

std::uint32_t EmitFPCmpClass32(SpirvEmitterState& state, std::uint32_t value, std::uint32_t mask) {
    return EmitClassMaskF32(state, value, mask);
}

std::uint32_t EmitUndefU8(SpirvEmitterState& state, const IrValue& inst) {
    return EmitUndefU1(state, inst);
}

std::uint32_t EmitUndefU16(SpirvEmitterState& state, const IrValue& inst) {
    return EmitUndefU1(state, inst);
}

std::uint32_t EmitUndefU32(SpirvEmitterState& state, const IrValue& inst) {
    return EmitUndefU1(state, inst);
}

std::uint32_t EmitUndefU64(SpirvEmitterState& state, const IrValue& inst) {
    return EmitUndefU1(state, inst);
}

}
