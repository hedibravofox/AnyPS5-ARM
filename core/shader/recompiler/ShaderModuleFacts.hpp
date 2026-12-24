#ifndef CORE_SHADER_RECOMPILER_SHADERMODULEFACTS_HPP
#define CORE_SHADER_RECOMPILER_SHADERMODULEFACTS_HPP

#include <cstdint>
#include <vector>

namespace ShaderRecompiler {

struct ShaderModuleFacts {
    static constexpr std::uint32_t PatchLocation = 0x10000u;
    static constexpr std::uint32_t ScalarLocation = 0x20000u;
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
    std::vector<std::uint32_t> inputs;
    std::vector<std::uint32_t> outputs;
    std::vector<std::uint32_t> uintOutputs;
    bool operator==(const ShaderModuleFacts&) const = default;
};

}

#endif
