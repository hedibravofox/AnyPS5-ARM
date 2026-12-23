#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_INTERNALSHADER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_INTERNALSHADER_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace AgcDriver::Graphics {

VkShaderModule CreateInternalShader(const Context& context, std::string_view msl, std::array<std::uint32_t, 3> workgroup, std::span<const std::uint32_t> spirv, const char* operation, bool storesMemory = true);

}

#endif
