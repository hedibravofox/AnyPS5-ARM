#ifndef CORE_SHADER_RECOMPILIER_SPIRVBACKEND_INCLUDE_SPIRVBACKEND_SPIRVEMITTER_HPP
#define CORE_SHADER_RECOMPILIER_SPIRVBACKEND_INCLUDE_SPIRVBACKEND_SPIRVEMITTER_HPP

#include "EmitterSupport/TargetOptions.hpp"
#include "IntermediateRepresentation/IrProgram.hpp"
#include "Optimization/BindingAllocator.hpp"
#include "Optimization/ShaderStageInputInfo.hpp"
#include <cstdint>
#include <stdexcept>
#include <vector>
#include <span>
#include <string>
#include <string_view>

namespace ShaderRecompiler {

struct SpirvEmitInfo {
    bool fullSubgroups = false;
    bool windowSelects = false;
    bool functionLdsBuffer = false;
    bool meshWindowBuffer = false;
    std::uint32_t splitStateLanes = 0;
    std::uint32_t scratchPoolSlotDwords = 0;
    bool anySubgroupSize = false;
    bool missingFloat64 = false;
    std::string keptPastUnreachable;
};

struct SpannedWaveUnsupported : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct NarrowReadFirstLaneUnsupported : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class SpirvEmitter {
public:
    [[nodiscard]] std::vector<std::uint32_t> Emit(const IrProgram& program, const CompiledBindingLayout& bindings, const ShaderTargetOptions& target) const;
    [[nodiscard]] std::vector<std::uint32_t> Emit(const IrProgram& program, const ShaderStageInputInfo& inputInfo, const CompiledBindingLayout& bindings, const ShaderTargetOptions& target, SpirvEmitInfo* info = nullptr) const;

};

}

#endif
