#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_PRESENTATIONUPSCALER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_PRESENTATIONUPSCALER_HPP

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include "prx/libSceAgcDriver/Graphics/include/InternalDraw.hpp"
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <utility>
#include <vector>

namespace AgcDriver {

class PresentationUpscaler {
public:
    PresentationUpscaler(const Graphics::Context& context, std::size_t slots, float sharpness);
    ~PresentationUpscaler();
    PresentationUpscaler(const PresentationUpscaler&) = delete;
    PresentationUpscaler& operator=(const PresentationUpscaler&) = delete;

    static bool Upscales(std::uint32_t width, std::uint32_t height, VkExtent2D extent);
    static VkExtent2D StageExtent(std::uint32_t width, std::uint32_t height, VkExtent2D extent);
    VkImage Stage(std::size_t slot, VkFormat format, VkExtent2D extent);
    void RecordStageTransferDestination(VkCommandBuffer commands, std::size_t slot);
    void RecordStageWritten(VkCommandBuffer commands, std::size_t slot, VkImageLayout layout, VkPipelineStageFlags stage, VkAccessFlags access);
    void RecordUpscale(VkCommandBuffer commands, std::size_t slot, VkImage destination, VkExtent2D extent, VkImageLayout finalLayout);
    void RecordPresent(VkCommandBuffer commands, std::size_t slot, std::uint32_t width, std::uint32_t height, VkImage destination, VkExtent2D extent, VkImageLayout finalLayout);
    void Release(std::size_t slot) noexcept;
    float Sharpness() const { return sharpness; }

private:
    enum class Filter { Easu, Rcas };
    struct Surface {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView sampled = VK_NULL_HANDLE;
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkExtent2D extent{};
    };
    struct Slot {
        Surface stage;
        Surface upscaled;
        std::vector<VkImageView> transient;
    };

    const Graphics::InternalDraw& pipeline(VkFormat format, Filter filter);
    void ensureSurface(Surface& surface, VkFormat format, VkExtent2D extent, VkImageUsageFlags usage);
    void releaseSurface(Surface& surface) noexcept;
    VkImageView createView(VkImage image, VkFormat format, VkImageUsageFlags usage) const;
    VkImageView transientView(Slot& slot, VkImage image, VkFormat format, VkImageLayout finalLayout);
    void draw(VkCommandBuffer commands, const Graphics::InternalDraw& drawing, VkImageView destination, VkFormat format, VkExtent2D extent, VkImageView source, std::span<const std::byte> parameters) const;
    void release() noexcept;

    Graphics::Context context;
    float sharpness;
    VkSampler sampler = VK_NULL_HANDLE;
    std::map<std::pair<VkFormat, Filter>, Graphics::InternalDraw> pipelines;
    std::vector<Slot> slots;
};

}

#endif
