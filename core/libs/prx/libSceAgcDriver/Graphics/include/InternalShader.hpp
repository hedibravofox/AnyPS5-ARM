#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_INTERNALSHADER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_INTERNALSHADER_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace AgcDriver::Graphics {

VkShaderModule CreateInternalShader(const Context& context, std::string_view msl, std::array<std::uint32_t, 3> workgroup, const char* operation, bool storesMemory = true);

class InternalShader {
public:
    InternalShader(const Context& context, std::string_view msl, std::array<std::uint32_t, 3> workgroup, const std::string& operation, bool storesMemory = true);
    ~InternalShader();
    InternalShader(const InternalShader&) = delete;
    InternalShader& operator=(const InternalShader&) = delete;

    VkShaderModule Module() const { return module; }

private:
    VkDevice device;
    VkShaderModule module;
};

}

#endif
