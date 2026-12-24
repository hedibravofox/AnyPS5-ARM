#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_DRAWVERIFIER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_DRAWVERIFIER_HPP

#include "prx/libSceAgcDriver/Graphics/include/Shaders.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace AgcDriver::Graphics {

class VerifiedRecording {
public:
    virtual ~VerifiedRecording() = default;
    virtual VkCommandBuffer Commands() = 0;
    virtual void Keep(std::shared_ptr<void> object) = 0;
    virtual void OnComplete(std::function<void()> action) = 0;
};

struct VerifiedDraw {
    Context context;
    std::vector<VkImageView> attachments;
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
    VkRect2D scissor{};
    std::uint32_t layers = 1;
    std::uint32_t samples = 1;
    std::vector<std::uint64_t> variants;
    std::vector<std::uint64_t> modules;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> writes;
    std::vector<VkImage> storageImages;
    std::shared_ptr<void> state;
    std::uint32_t runs = 1;
    bool twin = true;
};

struct DrawVerifier {
    VkPipeline (*twin)(const Context& context, VkPipelineCache cache, const VkGraphicsPipelineCreateInfo& info, std::span<const CompiledShader> shaders, VkShaderStageFlags patched) = nullptr;
    bool (*before)(VerifiedDraw& draw, VerifiedRecording& recording) = nullptr;
    void (*between)(VerifiedDraw& draw, VerifiedRecording& recording) = nullptr;
    void (*after)(VerifiedDraw& draw, VerifiedRecording& recording) = nullptr;
    void (*skipped)(const char* reason) = nullptr;
    bool (*full)() = nullptr;
    bool (*withoutTwin)() = nullptr;
};

void InstallDrawVerifier(const DrawVerifier* verifier) noexcept;
const DrawVerifier* InstalledDrawVerifier() noexcept;
bool DrawsCompareSpirv() noexcept;

}

#endif
