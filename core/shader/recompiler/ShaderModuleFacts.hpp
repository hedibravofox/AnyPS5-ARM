#ifndef CORE_SHADER_RECOMPILER_SHADERMODULEFACTS_HPP
#define CORE_SHADER_RECOMPILER_SHADERMODULEFACTS_HPP

#include <cstdint>
#include <vector>

namespace ShaderRecompiler {

struct ShaderModuleFacts {
    bool fragmentInterlock = false;
    bool earlyFragmentTests = false;
    bool perSampleShading = false;
    bool readsFrontFacing = false;
    bool readsProvokingVertex = false;
    bool writesLayerOrViewport = false;
    bool storesThroughAddresses = false;
    bool faultReportOnly = false;
    bool declaresStorePages = false;
    bool declaresAtomicLockTable = false;
    bool exportsPosition = false;
    std::uint32_t tessellationControlStride = 0;
    std::uint32_t tessellationControlStrideLimit = 0;
    std::vector<std::uint32_t> inputs;
    std::vector<std::uint32_t> outputs;
    std::vector<std::uint32_t> uintOutputs;
    bool operator==(const ShaderModuleFacts&) const = default;
};

}

#endif
