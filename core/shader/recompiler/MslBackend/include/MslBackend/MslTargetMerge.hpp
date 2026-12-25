#ifndef CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLTARGETMERGE_HPP
#define CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLTARGETMERGE_HPP

#include "Optimization/ShaderStageInputInfo.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace ShaderRecompiler {

struct MslMergeTexture {
    std::string slot;
    std::string type;
};

std::string_view MslTargetMergePrelude();
void CheckMslTargetMerges(const ShaderPixelInputInfo& pixel, bool writesDepth, bool writesStencil, bool writesGuestMemory, bool pixelInterlock);
std::string MslMergeArguments(const std::vector<MslMergeTexture>& textures);
std::string MslMergeDeclarations(const ShaderPixelInputInfo& pixel);
std::string MslMergeExport(const TargetMerge& merge, std::size_t entry, const std::string& color, const std::string& packed);
std::string MslMergeFlush(const ShaderPixelInputInfo& pixel, bool validMask);

}

#endif
