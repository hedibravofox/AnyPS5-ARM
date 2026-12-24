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
constexpr std::uint32_t BufferSizesBufferIndex = 30;
constexpr std::uint32_t RectDrawBufferIndex = 30;

enum class TessellationRole : std::uint8_t {
    None,
    Vertex,
    Control,
    Evaluation,
};

struct InterfaceVariable {
    std::uint32_t location = 0;
    std::uint32_t vecsize = 0;
    std::uint32_t width = 32;
    bool patch = false;
};

struct TessellationModes {
    std::uint32_t domain = 0;
    std::uint32_t spacing = 0;
    std::uint32_t order = 0;
    bool pointMode = false;
    std::uint32_t outputVertices = 0;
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
    TessellationRole tessellation = TessellationRole::None;
    std::uint32_t indexBytes = 0;
    std::vector<InterfaceVariable> inputs;
    std::vector<InterfaceVariable> outputs;
    std::vector<std::uint32_t> keptBuiltins;
    TessellationModes modes;
    std::vector<PulledAttribute> pulledAttributes;
};

struct ShaderTranslation {
    std::string source;
    std::string entryPoint;
    std::array<std::uint32_t, 3> workgroup{1, 1, 1};
};

std::uint32_t DescriptorSlots(VkDescriptorType type, std::uint32_t count);
ShaderTranslation TranslateVulkanShader(const ShaderRequest& request);
std::vector<InterfaceVariable> StageInterface(std::span<const std::uint32_t> spirv, const std::string& entryPoint, VkShaderStageFlagBits stage, bool outputs);
TessellationModes StageTessellationModes(std::span<const std::uint32_t> spirv, const std::string& entryPoint, VkShaderStageFlagBits stage);
std::vector<std::uint32_t> StageBuiltins(std::span<const std::uint32_t> spirv, const std::string& entryPoint, VkShaderStageFlagBits stage, bool outputs);
std::vector<InterfaceVariable> MergedInterface(const std::vector<InterfaceVariable>& first, const std::vector<InterfaceVariable>& second);

}

#endif
