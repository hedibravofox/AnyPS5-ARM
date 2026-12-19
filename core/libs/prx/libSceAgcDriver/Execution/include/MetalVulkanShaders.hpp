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

struct ShaderBinding {
    std::uint32_t set = 0;
    std::uint32_t binding = 0;
    std::uint32_t count = 0;
    VkDescriptorType type = VK_DESCRIPTOR_TYPE_MAX_ENUM;
    std::uint32_t slot = 0;
    bool immutable = false;
};

struct ShaderRequest {
    std::span<const std::uint32_t> spirv;
    std::string entryPoint;
    VkShaderStageFlagBits stage = VK_SHADER_STAGE_COMPUTE_BIT;
    std::vector<ShaderBinding> bindings;
    std::uint32_t setCount = 0;
    const VkSpecializationInfo* specialization = nullptr;
    bool clipNegativeOneToOne = false;
    bool rasterizationDisabled = false;
    bool sampleRate = false;
    std::uint32_t sampleMask = 0xffffffffu;
    std::vector<std::uint32_t> sizeSlots;
    std::uint32_t fixedSubgroupSize = 32;
    std::uint32_t languageMinor = 1;
    bool depthAttachment = true;
    bool stencilAttachment = true;
    bool points = false;
};

struct ShaderTranslation {
    std::string source;
    std::string entryPoint;
    std::array<std::uint32_t, 3> workgroup{1, 1, 1};
};

std::uint32_t DescriptorSlots(VkDescriptorType type, std::uint32_t count);
ShaderTranslation TranslateVulkanShader(const ShaderRequest& request);

}

#endif
