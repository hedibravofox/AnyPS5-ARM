#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALMSLMODULE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALMSLMODULE_HPP

#include "prx/libSceAgcDriver/Execution/include/MetalVulkanShaders.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace AgcDriver::Metal {

bool IsMslModule(std::span<const std::uint32_t> words);
std::vector<std::uint32_t> PackMslModule(const ShaderTranslation& shader);
ShaderTranslation UnpackMslModule(std::span<const std::uint32_t> words);
std::string MslModuleSettings(const ShaderRequest& request);
std::string MslModuleResources(const ShaderRequest& request);
ShaderTranslation MslModuleTranslation(const ShaderRequest& request, bool guardSlots = false);
bool StageStoresMemory(std::span<const std::uint32_t> words);
bool DrawsHoistPast(VkPipeline pipeline);

}

#endif
