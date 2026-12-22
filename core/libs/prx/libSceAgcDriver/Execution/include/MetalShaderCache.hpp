#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALSHADERCACHE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALSHADERCACHE_HPP

#include "prx/libSceAgcDriver/Execution/include/MetalVulkanShaders.hpp"

#include <array>
#include <cstdint>
#include <filesystem>

namespace AgcDriver::Metal {

using TranslationKey = std::array<std::uint8_t, 32>;

TranslationKey TranslationKeyOf(const ShaderRequest& request);
std::filesystem::path TranslationCacheDirectory();
std::filesystem::path TranslationPath(const std::filesystem::path& directory, const TranslationKey& key);
bool LoadTranslation(const std::filesystem::path& directory, const TranslationKey& key, ShaderTranslation& translation);
bool StoreTranslation(const std::filesystem::path& directory, const TranslationKey& key, const ShaderTranslation& translation);
ShaderTranslation CachedTranslation(const ShaderRequest& request, const std::filesystem::path& directory, bool verified);
ShaderTranslation CachedTranslation(const ShaderRequest& request);

}

#endif
