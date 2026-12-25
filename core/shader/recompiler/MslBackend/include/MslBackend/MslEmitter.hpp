#ifndef CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLEMITTER_HPP
#define CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLEMITTER_HPP

#include "ArgumentTableAbi.hpp"
#include "IntermediateRepresentation/IrProgram.hpp"
#include "Optimization/BindingAllocator.hpp"
#include "Optimization/ShaderStageInputInfo.hpp"
#include "PipelineSpecialization.hpp"
#include "ShaderModuleFacts.hpp"
#include "EmitterSupport/TargetOptions.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <optional>
#include <vector>

namespace ShaderRecompiler {

class MslNotYet : public std::runtime_error {
public:
    explicit MslNotYet(const std::string& reason) : std::runtime_error(reason) {}
};

struct MslAppendStore {
    std::int32_t index = 0;
    std::uint32_t offset = 0;
    std::uint32_t bytes = 0;
    bool operator==(const MslAppendStore&) const = default;
};

struct MslAppendOutput {
    std::uint32_t counterElement = 0;
    std::uint32_t recordElement = 0;
    std::vector<MslAppendStore> stores;
    bool operator==(const MslAppendOutput&) const = default;
};

enum class MslRectListRefusal : std::uint32_t {
    Unrecorded,
    NotVertex,
    Layer,
    ViewportIndex,
    Resources,
};

struct MslProgram {
    std::string source;
    std::string entryPoint;
    std::array<std::uint32_t, 3> workgroup{1, 1, 1};
    std::vector<MslAppendOutput> appends;
    bool storesMemory = true;
    bool expandsRectLists = false;
    MslRectListRefusal rectListRefusal = MslRectListRefusal::Unrecorded;
    bool readsBarycentrics = false;
    bool pullsVertexAttributes = false;
    bool drawsRectLists = false;
    std::uint32_t tessellationModes = 0;
    ShaderModuleFacts facts;
    std::optional<ArgumentTableAbi::Layout> argumentTable;
};

struct MslTessellationModes {
    std::uint32_t domain = 0;
    std::uint32_t partitioning = 0;
    std::uint32_t outputTopology = 0;
    std::uint32_t outputControlPoints = 0;
    std::uint32_t inputControlPoints = 0;
    bool operator==(const MslTessellationModes&) const = default;
};

inline constexpr std::uint32_t MslModuleMagic = 0x314c534du;
inline constexpr std::uint32_t MslModuleFormat = 10;
inline constexpr std::size_t MslModuleHeaderWords = 9;
inline constexpr std::uint32_t MslModuleStoresMemoryFlag = 1u;
inline constexpr std::uint32_t MslModuleExpandsRectListsFlag = 2u;
inline constexpr std::uint32_t MslModuleReadsBarycentricsFlag = 4u;
inline constexpr std::uint32_t MslModulePullsVertexAttributesFlag = 8u;
inline constexpr std::uint32_t MslModuleDrawsRectListsFlag = 16u;
inline constexpr std::uint32_t MslModuleArgumentTableFlag = 32u;
inline constexpr std::uint32_t MslModuleRectListRefusalShift = 8u;
inline constexpr std::uint32_t MslModuleTessellationFlag = 0x80000000u;
inline constexpr std::uint32_t MslModuleMaxControlPoints = 32u;

MslProgram EmitMsl(const IrProgram& program, const ShaderStageInputInfo& inputInfo, const CompiledBindingLayout& bindings, const ShaderTargetOptions& target);
bool WritesNoMslText(IrOpcode opcode);
std::string_view MslInterpolationText();
bool IsMslModuleWords(std::span<const std::uint32_t> words);
std::vector<std::uint32_t> PackMslModuleWords(const MslProgram& program);
MslProgram UnpackMslModuleWords(std::span<const std::uint32_t> words);
bool MslModuleStoresMemory(std::span<const std::uint32_t> words);
bool MslModuleExpandsRectLists(std::span<const std::uint32_t> words);
std::string_view MslModuleRectListRefusal(std::span<const std::uint32_t> words);
bool MslModuleReadsBarycentrics(std::span<const std::uint32_t> words);
bool MslModulePullsVertexAttributes(std::span<const std::uint32_t> words);
bool MslModuleDrawsRectLists(std::span<const std::uint32_t> words);
std::optional<MslTessellationModes> MslModuleTessellationModes(std::span<const std::uint32_t> words);
std::optional<ArgumentTableAbi::Layout> MslModuleArgumentTable(std::span<const std::uint32_t> words);
std::uint32_t MslBufferFormatBytes(std::uint32_t format);
std::vector<std::uint32_t> MslPipelineConstants(std::string_view source);
[[nodiscard]] bool MslNamesAtomicLockTable(std::string_view source);
std::vector<std::uint32_t> SpecializeMslModule(std::span<const std::uint32_t> words, std::span<const PipelineSpecializationConstant> constants);
std::string MslSpecializationDefine(std::uint32_t id, std::uint32_t value);
void NoteMslCoverage(const char* outcome);
void NoteShaderRoute(IrShaderStage stage, std::uint64_t program, std::string_view refusal);
void NoteCompiledProgram(bool spirvWritten);
void RequireMetalText(IrShaderStage stage, std::uint64_t program, std::uint64_t address, std::string_view refusal);
std::string ShaderRouteSummary();
void ReportShaderRoutes();

}

#endif
