#ifndef CORE_SHADER_RECOMPILIER_SPIRVBACKEND_INCLUDE_SPIRVBACKEND_SPIRVEMITTER_HPP
#define CORE_SHADER_RECOMPILIER_SPIRVBACKEND_INCLUDE_SPIRVBACKEND_SPIRVEMITTER_HPP

#include "EmitterSupport/ExecutionValues.hpp"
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

struct SpirvEmitInfo : ExecutionValues {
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
