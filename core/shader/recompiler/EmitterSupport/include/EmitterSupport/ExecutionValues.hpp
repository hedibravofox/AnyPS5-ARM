#ifndef CORE_SHADER_RECOMPILER_EMITTERSUPPORT_INCLUDE_EMITTERSUPPORT_EXECUTIONVALUES_HPP
#define CORE_SHADER_RECOMPILER_EMITTERSUPPORT_INCLUDE_EMITTERSUPPORT_EXECUTIONVALUES_HPP

#include "EmitterSupport/TargetOptions.hpp"
#include "IntermediateRepresentation/IrProgram.hpp"
#include "Optimization/ShaderStageInputInfo.hpp"
#include <cstdint>
#include <string>

namespace ShaderRecompiler {

struct ExecutionValues {
    bool fullSubgroups = false;
    bool windowSelects = false;
    bool functionLdsBuffer = false;
    bool meshWindowBuffer = false;
    std::uint32_t splitStateLanes = 0;
    std::uint32_t scratchPoolSlotDwords = 0;
    bool anySubgroupSize = false;
    bool missingFloat64 = false;

    bool operator==(const ExecutionValues&) const = default;
};

[[nodiscard]] bool WindowSelectsAllowed(const IrProgram& program, std::uint32_t laneCount);
[[nodiscard]] ExecutionValues ComputeExecutionValues(const IrProgram& program, const ShaderStageInputInfo& inputInfo, const ShaderTargetOptions& target);
[[nodiscard]] std::string DescribeExecutionValueDifferences(const ExecutionValues& computed, const ExecutionValues& emitted);

}

#endif
