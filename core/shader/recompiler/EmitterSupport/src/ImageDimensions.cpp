#include "EmitterSupport/ImageDimensions.hpp"
#include <stdexcept>
#include <string>

namespace ShaderRecompiler {

namespace {

constexpr RdnaImageDimensionInfo ImageDimensions[] = {
    {RdnaImageDimension::Dim1D, 1, 1, 0, 0},
    {RdnaImageDimension::Dim2D, 2, 2, 0, 0},
    {RdnaImageDimension::Dim3D, 3, 3, 0, 0},
    {RdnaImageDimension::Dim1DArray, 2, 1, 1, 0},
    {RdnaImageDimension::Dim2DArray, 3, 2, 1, 0},
    {RdnaImageDimension::Dim2DMsaa, 2, 2, 0, 1},
    {RdnaImageDimension::Dim2DMsaaArray, 3, 2, 1, 1},
};

}

const RdnaImageDimensionInfo& RdnaImageDimensionInfoFor(RdnaImageDimension dimension) {
    for (const auto& info : ImageDimensions) {
        if (info.dimension == dimension) {
            return info;
        }
    }
    throw std::runtime_error("SPIR-V module emission failed: image dimension " + std::to_string(static_cast<std::uint32_t>(dimension)) + " is invalid");
}

}
