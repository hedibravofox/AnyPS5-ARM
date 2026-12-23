#ifndef CORE_SHADER_RECOMPILER_EMITTERSUPPORT_INCLUDE_EMITTERSUPPORT_TARGETOPTIONS_HPP
#define CORE_SHADER_RECOMPILER_EMITTERSUPPORT_INCLUDE_EMITTERSUPPORT_TARGETOPTIONS_HPP

#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace ShaderRecompiler {

struct ShaderTargetOptions {
    std::uint32_t vulkanVersion;
    std::uint32_t spirvVersion;
    std::uint32_t subgroupSize;
    std::uint32_t bdaAbiVersion;
    std::span<const std::uint32_t> supportedCapabilities;
    std::span<const std::string_view> supportedExtensions;
    bool nonConstantImageOffsets = false;
    bool shaderImageMinLod = false;
    bool narrowSubgroupClock = false;
    std::uint32_t subgroupStages = 0xffffffffu;
    bool float64DenormPreserve = false;
    bool depthRangeRemap = false;
    bool registrationModules = false;
    bool fragmentDescriptorSet = false;
    bool contractFloat = false;
    bool meshAsCompute = false;
    bool float16DenormPreserve = false;
    bool spannedWaves = false;
    bool spannedAnySubgroup = false;
    bool windowSelects = false;
    bool robustBufferAccess2 = false;
    bool exactRobustLoads = false;
    bool float32FlushToZero = false;
    bool float32DenormPreserve = false;
    bool fusedExactArithmetic = false;
    bool meshBarycentricPixel = false;
    bool meshBarycentricVertex = false;
    std::uint32_t barycentricSmoothLocation = 0xffffffffu;
    std::uint32_t barycentricLinearLocation = 0xffffffffu;
    std::uint32_t barycentricPositionsLocation = 0xffffffffu;
    std::vector<std::uint32_t> meshExportedLocations;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> meshPerVertexLocations;
    bool waveLdsMemoryBarriers = false;
    bool largePixelFunctionLdsBuffer = false;
    std::uint32_t pixelFunctionStorageDwords = 4096u;
    bool deviceScopeLdsMemoryBarriers = false;
    bool ldsLockFences = false;
    bool laneOrderedLdsAtomics = false;
    bool deviceAtomicWorkgroupMemoryBarriers = false;
    bool meshWindowBuffer = false;
    bool float16WidenNans = false;
    bool float16NarrowNans = false;
    bool meshInlineFunctions = false;
    bool coherentBufferAtomics = false;
    bool spannedShuffleThroughMemory = false;
    bool spannedUnreachableStays = false;
    bool spannedUnreachableVerify = false;
    bool narrowReadFirstLaneExchange = true;
    bool allowMissingFloat64 = false;
};

}

#endif
