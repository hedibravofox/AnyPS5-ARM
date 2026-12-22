#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALMSLMODULE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALMSLMODULE_HPP

#include "prx/libSceAgcDriver/Execution/include/MetalVulkanShaders.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace AgcDriver::Metal {

constexpr std::uint32_t MslModuleMagic = 0x314c534du;
constexpr std::uint32_t MslModuleFormat = 1;

bool IsMslModule(std::span<const std::uint32_t> words);
std::vector<std::uint32_t> PackMslModule(const ShaderTranslation& shader);
ShaderTranslation UnpackMslModule(std::span<const std::uint32_t> words);
std::string MslModuleSettings(const ShaderRequest& request);
ShaderTranslation MslModuleTranslation(const ShaderRequest& request);

}

#endif
