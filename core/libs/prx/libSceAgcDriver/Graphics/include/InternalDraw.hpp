#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_INTERNALDRAW_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_INTERNALDRAW_HPP

#include "prx/libSceAgcDriver/Graphics/include/InternalPass.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace AgcDriver::Graphics {

class CommandState;

enum class InternalDepthWrite { None, Depth, Stencil };

struct InternalDrawProgram {
    std::string_view name;
    std::string_view vertex;
    std::string_view fragment;
    std::span<const InternalBindingKind> bindings;
    std::uint32_t pushBytes = 0;
    std::span<const std::uint32_t> fragmentConstants;
    VkFormat color = VK_FORMAT_UNDEFINED;
    std::optional<VkPipelineColorBlendAttachmentState> blend;
    VkFormat depth = VK_FORMAT_UNDEFINED;
    InternalDepthWrite depthWrite = InternalDepthWrite::None;
    std::uint32_t samples = 1;
    bool perSample = false;
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    std::uint32_t instanceBytes = 0;
    std::span<const VkVertexInputAttributeDescription> instanceAttributes;
};

class InternalDraw : public InternalPass {
public:
    InternalDraw(const Context& context, const InternalDrawProgram& program);

    void BindPipeline(const Context& context, CommandState& recording) const;
    void BindResources(VkCommandBuffer commands, std::span<const InternalBinding> bindings) const;
    void Push(VkCommandBuffer commands, std::span<const std::byte> bytes) const;

private:
    std::uint32_t dynamicSlots = 0;
};

}

#endif
