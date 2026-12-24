#include "EmitterSupport/ExecutionValues.hpp"
#include "EmitterSupport/ProgramRequirements.hpp"
#include "EmitterSupport/StageInputs.hpp"
#include <spirv/unified1/spirv.hpp>
#include <algorithm>
#include <stdexcept>

namespace ShaderRecompiler {
namespace {

constexpr std::uint32_t MaxSelectWindowSlots = 128;
constexpr std::uint64_t MaxSelectWindowCases = 32768;

const ShaderWorkgroupInputInfo* WorkgroupInput(const IrProgram& program, const ShaderStageInputInfo& inputInfo) {
    switch (program.Resources().stage) {
    case IrShaderStage::Compute:
        if (inputInfo.compute == nullptr) throw std::runtime_error("execution values: compute input info is missing");
        return inputInfo.compute;
    case IrShaderStage::Mesh:
        if (inputInfo.vertex == nullptr) throw std::runtime_error("execution values: vertex input info is missing");
        return &inputInfo.vertex->mesh;
    default:
        return nullptr;
    }
}

std::uint32_t GuestThreads(const ShaderWorkgroupInputInfo& workgroup) {
    return std::max(workgroup.threadsNum[0], 1u) * std::max(workgroup.threadsNum[1], 1u) * std::max(workgroup.threadsNum[2], 1u);
}

std::uint32_t ScratchPoolLanes(std::uint32_t invocations, std::uint32_t laneCount) {
    if (laneCount != 2u) return invocations;
    const auto last = invocations - 1u;
    return last + (last & ~31u) + 33u;
}

}

bool WindowSelectsAllowed(const IrProgram& program, std::uint32_t laneCount) {
    const auto window = program.Metadata().vectorWindowSize;
    if (window == 0u || window > MaxSelectWindowSlots) return false;
    std::uint64_t dynamicAccesses = 0;
    for (const auto& block : program.Blocks()) {
        for (const IrValue* inst : block->Instructions()) {
            if (inst->Opcode() != IrOpcode::LoadVectorWindow && inst->Opcode() != IrOpcode::StoreVectorWindow) continue;
            const IrValue* index = inst->Argument(0)->Resolve();
            if (index->HasImmediate()) {
                if (index->ImmediateU32() >= window) return false;
                continue;
            }
            if (index->Opcode() != IrOpcode::UMin32) return false;
            const IrValue* lhs = index->Argument(0)->Resolve();
            const IrValue* rhs = index->Argument(1)->Resolve();
            const bool bounded = (rhs->HasImmediate() && rhs->ImmediateU32() < window) || (lhs->HasImmediate() && lhs->ImmediateU32() < window);
            if (!bounded) return false;
            ++dynamicAccesses;
        }
    }
    return dynamicAccesses != 0u && dynamicAccesses * window * laneCount <= MaxSelectWindowCases;
}

ExecutionValues ComputeExecutionValues(const IrProgram& program, const ShaderStageInputInfo& inputInfo, const ShaderTargetOptions& target) {
    const auto requirements = AnalyzeProgramRequirements(program);
    const auto stage = program.Resources().stage;
    const auto window = program.Metadata().vectorWindowSize;
    const auto* workgroup = WorkgroupInput(program, inputInfo);
    const bool halfHost = workgroup != nullptr && program.WaveSize() == 64u && workgroup->hostSubgroupSize == 32u;

    ExecutionValues values;
    values.fullSubgroups = halfHost && target.spannedWaves && stage == IrShaderStage::Compute && !requirements.computeDerivatives && GuestThreads(*workgroup) == 64u;
    values.anySubgroupSize = values.fullSubgroups && target.spannedAnySubgroup;
    const std::uint32_t laneCount = halfHost && !values.fullSubgroups ? 2u : 1u;
    std::uint32_t invocations = 0u;
    if (workgroup != nullptr) {
        const auto size = WorkgroupLocalSize(*workgroup, requirements.computeDerivatives, values.fullSubgroups, laneCount);
        invocations = size[0] * size[1] * size[2];
    }
    values.functionLdsBuffer = target.largePixelFunctionLdsBuffer && stage == IrShaderStage::Pixel && requirements.functionLds && requirements.functionLdsDwords > target.pixelFunctionStorageDwords;
    values.meshWindowBuffer = target.meshWindowBuffer && stage == IrShaderStage::Mesh && window != 0u && laneCount * invocations * window <= MeshWindowSlotDwords;
    values.windowSelects = target.windowSelects && !values.meshWindowBuffer && WindowSelectsAllowed(program, laneCount);
    if (stage == IrShaderStage::Compute) {
        if (program.Metadata().splitState) values.splitStateLanes = laneCount * invocations;
        if (requirements.functionScratch) values.scratchPoolSlotDwords = ScratchPoolLanes(invocations, laneCount) * program.Info().scratchDwords;
    }
    const bool deviceFloat64 = std::ranges::find(target.supportedCapabilities, static_cast<std::uint32_t>(spv::CapabilityFloat64)) != target.supportedCapabilities.end();
    values.missingFloat64 = !deviceFloat64 && requirements.float64 && requirements.float64NeedsDevice;
    return values;
}

std::string DescribeExecutionValueDifferences(const ExecutionValues& computed, const ExecutionValues& emitted) {
    std::string text;
    const auto compare = [&](const char* name, std::uint32_t left, std::uint32_t right) {
        if (left == right) return;
        if (!text.empty()) text += ", ";
        text += std::string(name) + " computed " + std::to_string(left) + " emitted " + std::to_string(right);
    };
    compare("fullSubgroups", computed.fullSubgroups, emitted.fullSubgroups);
    compare("windowSelects", computed.windowSelects, emitted.windowSelects);
    compare("functionLdsBuffer", computed.functionLdsBuffer, emitted.functionLdsBuffer);
    compare("meshWindowBuffer", computed.meshWindowBuffer, emitted.meshWindowBuffer);
    compare("splitStateLanes", computed.splitStateLanes, emitted.splitStateLanes);
    compare("scratchPoolSlotDwords", computed.scratchPoolSlotDwords, emitted.scratchPoolSlotDwords);
    compare("anySubgroupSize", computed.anySubgroupSize, emitted.anySubgroupSize);
    compare("missingFloat64", computed.missingFloat64, emitted.missingFloat64);
    return text;
}

}
