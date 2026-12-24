#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALVULKANSHADERS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALVULKANSHADERS_HPP

#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace AgcDriver::Metal {

constexpr std::uint32_t PushConstantBufferIndex = 8;
constexpr std::uint32_t MaxDescriptorSets = 8;
constexpr std::uint32_t TessellationPatchInputBufferIndex = 23;
constexpr std::uint32_t TessellationIndexBufferIndex = 24;
constexpr std::uint32_t TessellationInputBufferIndex = 25;
constexpr std::uint32_t TessellationFactorBufferIndex = 26;
constexpr std::uint32_t TessellationPatchOutputBufferIndex = 27;
constexpr std::uint32_t TessellationOutputBufferIndex = 28;
constexpr std::uint32_t TessellationParamsBufferIndex = 29;
constexpr std::uint32_t RectDrawBufferIndex = 30;

enum class TessellationRole : std::uint8_t {
    None,
    Vertex,
    Control,
    Evaluation,
};

struct ShaderBinding {
    std::uint32_t set = 0;
    std::uint32_t binding = 0;
    std::uint32_t count = 0;
    VkDescriptorType type = VK_DESCRIPTOR_TYPE_MAX_ENUM;
    std::uint32_t slot = 0;
    bool immutable = false;
};

struct PulledAttribute {
    std::uint32_t location = 0;
    std::uint32_t buffer = 0;
    std::uint32_t offset = 0;
    std::uint32_t stride = 0;
    bool perInstance = false;
    VkFormat format = VK_FORMAT_UNDEFINED;
};

struct ShaderRequest {
    std::span<const std::uint32_t> words;
    std::string entryPoint;
    VkShaderStageFlagBits stage = VK_SHADER_STAGE_COMPUTE_BIT;
    std::vector<ShaderBinding> bindings;
    const VkSpecializationInfo* specialization = nullptr;
    bool clipNegativeOneToOne = false;
    bool rasterizationDisabled = false;
    bool sampleRate = false;
    std::uint32_t sampleMask = 0xffffffffu;
    std::vector<std::uint32_t> sizeSlots;
    std::uint32_t fixedSubgroupSize = 32;
    bool depthAttachment = true;
    bool stencilAttachment = true;
    bool points = false;
    TessellationRole tessellation = TessellationRole::None;
    std::uint32_t indexBytes = 0;
    std::vector<PulledAttribute> pulledAttributes;
};

struct ShaderTranslation {
    std::string source;
    std::string entryPoint;
    std::array<std::uint32_t, 3> workgroup{1, 1, 1};
};

std::uint32_t DescriptorSlots(VkDescriptorType type, std::uint32_t count);

}

#endif
