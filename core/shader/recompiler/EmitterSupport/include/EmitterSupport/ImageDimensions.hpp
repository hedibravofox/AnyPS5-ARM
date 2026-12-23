#ifndef CORE_SHADER_RECOMPILER_EMITTERSUPPORT_INCLUDE_EMITTERSUPPORT_IMAGEDIMENSIONS_HPP
#define CORE_SHADER_RECOMPILER_EMITTERSUPPORT_INCLUDE_EMITTERSUPPORT_IMAGEDIMENSIONS_HPP

#include "IntermediateRepresentation/IrProgram.hpp"
#include <cstdint>

namespace ShaderRecompiler {

inline constexpr std::uint32_t NoImageComponent = 0xffffffffu;

struct RdnaImageDimensionInfo {
    RdnaImageDimension dimension;
    std::uint32_t spirvDimension;
    std::uint32_t coordinateComponents;
    std::uint32_t spatialComponents;
    std::uint32_t arrayed;
    std::uint32_t multisampled;
};

struct ImageSampleLayout {
    std::uint32_t offset = NoImageComponent;
    std::uint32_t dref = NoImageComponent;
    std::uint32_t bias = NoImageComponent;
    std::uint32_t coord = 0;
    std::uint32_t lod = NoImageComponent;
    std::uint32_t clamp = NoImageComponent;
    std::uint32_t gradX = NoImageComponent;
    std::uint32_t gradY = NoImageComponent;
};

[[nodiscard]] const RdnaImageDimensionInfo& RdnaImageDimensionInfoFor(RdnaImageDimension dimension);

}

#endif
