#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_INTERNALCOMPUTE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_INTERNALCOMPUTE_HPP

#include "prx/libSceAgcDriver/Graphics/include/InternalPass.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace AgcDriver::Graphics {

struct InternalComputeProgram {
    std::string_view name;
    std::string_view msl;
    std::array<std::uint32_t, 3> workgroup{1, 1, 1};
    std::span<const InternalBindingKind> bindings;
    std::uint32_t pushBytes = 0;
    std::span<const std::uint32_t> constants;
};

class InternalCompute : public InternalPass {
public:
    InternalCompute(const Context& context, const InternalComputeProgram& program);

    void Bind(VkCommandBuffer commands, std::span<const InternalBinding> bindings) const;
    void Dispatch(VkCommandBuffer commands, std::span<const std::byte> push, std::uint32_t x, std::uint32_t y, std::uint32_t z) const;
};

}

#endif
