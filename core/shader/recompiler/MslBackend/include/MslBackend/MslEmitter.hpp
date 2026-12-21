#ifndef CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLEMITTER_HPP
#define CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLEMITTER_HPP

#include "IntermediateRepresentation/IrProgram.hpp"
#include "Optimization/BindingAllocator.hpp"
#include "Optimization/ShaderStageInputInfo.hpp"
#include "PipelineSpecialization.hpp"
#include "SpirvBackend/SpirvEmitter.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace ShaderRecompiler {

class MslNotYet : public std::runtime_error {
public:
    explicit MslNotYet(const std::string& reason) : std::runtime_error(reason) {}
};

struct MslProgram {
    std::string source;
    std::string entryPoint;
    std::array<std::uint32_t, 3> workgroup{1, 1, 1};
};

inline constexpr std::uint32_t MslModuleMagic = 0x314c534du;
inline constexpr std::uint32_t MslModuleFormat = 2;
inline constexpr std::size_t MslModuleHeaderWords = 8;

MslProgram EmitMsl(const IrProgram& program, const ShaderStageInputInfo& inputInfo, const CompiledBindingLayout& bindings, const SpirvTargetOptions& target);
bool IsMslModuleWords(std::span<const std::uint32_t> words);
std::vector<std::uint32_t> PackMslModuleWords(const MslProgram& program);
MslProgram UnpackMslModuleWords(std::span<const std::uint32_t> words);
std::vector<std::uint32_t> SpecializeMslModule(std::span<const std::uint32_t> words, std::span<const PipelineSpecializationConstant> constants);
std::string MslSpecializationDefine(std::uint32_t id, std::uint32_t value);
void NoteMslCoverage(const char* outcome);

}

#endif
