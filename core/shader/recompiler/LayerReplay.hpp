#ifndef CORE_SHADER_RECOMPILER_LAYERREPLAY_HPP
#define CORE_SHADER_RECOMPILER_LAYERREPLAY_HPP

#include "IntermediateRepresentation/IrProgram.hpp"

namespace ShaderRecompiler {

[[nodiscard]] bool LayerReplaySafe(const IrProgram& program);

}

#endif
