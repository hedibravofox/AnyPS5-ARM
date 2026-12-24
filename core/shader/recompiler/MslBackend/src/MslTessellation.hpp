#ifndef CORE_SHADER_RECOMPILER_MSLBACKEND_SRC_MSLTESSELLATION_HPP
#define CORE_SHADER_RECOMPILER_MSLBACKEND_SRC_MSLTESSELLATION_HPP

#include "IntermediateRepresentation/IrProgram.hpp"
#include "IntermediateRepresentation/IrValue.hpp"
#include "Optimization/ShaderStageInputInfo.hpp"
#include "ShaderModuleFacts.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ShaderRecompiler::MslTessellation {

enum class Stage { None, Local, Control, Evaluation };

struct Layout {
    Stage stage = Stage::None;
    ShaderTessellationInputInfo tess;
    std::uint32_t localStride = 0;
    std::uint32_t controlStride = 0;
    std::uint32_t sharedStride = 0;
    std::uint32_t patchStride = 0;
    bool readsLocal = false;
    bool readsLocalRecord = false;
    bool readsInstance = false;
    bool writesLocal = false;
    bool writesInstance = false;
    bool writesControl = false;
    bool writesPatch = false;
    bool readsControl = false;
    bool readsPatch = false;
    bool readsParams = false;
};

Stage StageOf(IrShaderStage stage);
Layout LayoutOf(const IrProgram& program, const ShaderTessellationInputInfo& tess);
std::uint32_t BarrierCount(const IrProgram& program);
std::optional<std::string> BarrierRefusal(const IrProgram& program);
std::uint32_t ModesWord(const Layout& layout);
void AddInterface(const Layout& layout, ShaderModuleFacts& facts);
std::string Interface(const Layout& layout);
std::string Entry(const Layout& layout);
std::vector<std::string> Parameters(const Layout& layout);
std::string Prologue(const Layout& layout, bool ownerReturns);
std::string Builtin(const Layout& layout, StageInputKind kind, std::uint32_t component);
std::string Access(const Layout& layout, const IrValue& instruction, const std::function<std::string(const IrValue&)>& name);
std::string FactorStore(const Layout& layout, const IrValue& instruction, const std::string& bits);

}

#endif
