#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALTESSELLATIONSETUP_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALTESSELLATIONSETUP_HPP

#include <array>
#include <cstdint>

namespace AgcDriver::Metal {

constexpr std::uint32_t IndirectTessellationVertices = 131072;

constexpr std::uint32_t IndirectTessellationPatches(std::uint32_t inputPoints) {
    return (IndirectTessellationVertices + inputPoints - 1) / inputPoints;
}

constexpr std::uint32_t IndirectTessellationRecordPatches(std::uint32_t inputPoints, std::uint32_t outputPoints, std::uint32_t controlGroup) {
    return IndirectTessellationPatches(inputPoints) + (controlGroup + outputPoints - 1) / outputPoints;
}

constexpr std::array<std::uint32_t, 6> IndirectTessellationLimits(std::uint32_t inputPoints, std::uint32_t outputPoints, std::uint32_t vertexWidth, std::uint32_t controlGroup) {
    return {inputPoints, outputPoints, vertexWidth, controlGroup, IndirectTessellationVertices, IndirectTessellationPatches(inputPoints)};
}

constexpr const char* TessellationSetupSource = R"(#include <metal_stdlib>
using namespace metal;
struct Limits { uint inputPoints; uint outputPoints; uint vertexWidth; uint controlGroup; uint cap; uint patchCap; };
kernel void setup(const device uint* draw [[buffer(0)]], constant Limits& limits [[buffer(1)]], device uint* out [[buffer(2)]]) {
    uint count = draw[0];
    uint instances = draw[1];
    ulong instancePatches = (ulong(count) + limits.inputPoints - 1) / limits.inputPoints;
    bool fits = count != 0 && instances != 0 && ulong(count) * ulong(instances) <= ulong(limits.cap) && instancePatches * ulong(instances) <= ulong(limits.patchCap);
    uint vertices = fits ? count : 0;
    uint copies = fits ? instances : 0;
    uint patches = (vertices + limits.inputPoints - 1) / limits.inputPoints * copies;
    out[0] = draw[2]; out[1] = draw[3]; out[2] = 0;
    out[3] = vertices; out[4] = copies; out[5] = 1;
    out[6] = (vertices + limits.vertexWidth - 1) / limits.vertexWidth; out[7] = copies; out[8] = 1;
    out[9] = (patches * limits.outputPoints + limits.controlGroup - 1) / limits.controlGroup; out[10] = 1; out[11] = 1;
    out[12] = limits.inputPoints; out[13] = patches; out[14] = 0; out[15] = 0;
    out[16] = patches; out[17] = 1; out[18] = 0; out[19] = 0;
}
)";

}

#endif
