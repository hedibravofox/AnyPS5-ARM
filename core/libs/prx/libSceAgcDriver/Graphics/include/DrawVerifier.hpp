#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_DRAWVERIFIER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_DRAWVERIFIER_HPP

#include "prx/libSceAgcDriver/Graphics/include/Shaders.hpp"
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace AgcDriver::Graphics {

class Recorder;

struct VerifiedDraw {
    Context context;
    std::vector<VkImageView> attachments;
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
    VkRect2D scissor{};
    std::uint32_t layers = 1;
    std::uint32_t samples = 1;
    std::vector<std::uint64_t> variants;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> writes;
    std::vector<VkImage> storageImages;
    std::shared_ptr<void> state;
};

struct DrawVerifier {
    VkPipeline (*twin)(const Context& context, VkPipelineCache cache, const VkGraphicsPipelineCreateInfo& info, std::span<const CompiledShader> shaders) = nullptr;
    bool (*before)(VerifiedDraw& draw, Recorder& recorder) = nullptr;
    void (*between)(VerifiedDraw& draw, Recorder& recorder) = nullptr;
    void (*after)(VerifiedDraw& draw, Recorder& recorder) = nullptr;
    void (*skipped)(const char* reason) = nullptr;
};

void InstallDrawVerifier(const DrawVerifier* verifier) noexcept;
const DrawVerifier* InstalledDrawVerifier() noexcept;

}

#endif
