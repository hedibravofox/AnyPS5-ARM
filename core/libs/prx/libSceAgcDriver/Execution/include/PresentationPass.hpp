#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_PRESENTATIONPASS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_PRESENTATIONPASS_HPP

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "prx/libSceAgcDriver/Execution/include/AspectFit.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace AgcDriver {

namespace Graphics {
class Buffer;
}

class PresentationPass {
public:
    PresentationPass(const Graphics::Context& context, std::size_t slots);
    ~PresentationPass();
    PresentationPass(const PresentationPass&) = delete;
    PresentationPass& operator=(const PresentationPass&) = delete;

    void Bind(std::size_t slot, VkImage image, std::uint32_t width, std::uint32_t height, std::uint64_t pixelFormat, float whiteNits, std::uint32_t layer = 0);
    void BindTexels(std::size_t slot, VkCommandBuffer commands, std::span<const std::byte> texels, std::uint32_t width, std::uint32_t height, std::uint64_t pixelFormat, float whiteNits);
    void RecordPresent(VkCommandBuffer commands, std::size_t slot, VkImage destination, VkFormat format, VkColorSpaceKHR colorSpace, VkExtent2D extent, VkImageLayout finalLayout);
    void RecordStage(VkCommandBuffer commands, std::size_t slot, VkImage destination, VkFormat format, VkColorSpaceKHR colorSpace, VkExtent2D extent, VkImageLayout finalLayout);
    void RecordOverlay(VkCommandBuffer commands, std::size_t slot, VkImage destination, VkFormat format, VkColorSpaceKHR colorSpace, VkExtent2D extent, VkImageLayout initialLayout, VkImageLayout finalLayout, bool capture);
    void RecordDump(VkCommandBuffer commands, std::size_t slot, std::uint32_t stride, VkBuffer destination);
    void RecordDumpImage(VkCommandBuffer commands, std::size_t slot, std::uint32_t stride);
    void RecordDumpReadback(VkCommandBuffer commands, std::size_t slot, VkBuffer destination);
    VkImage DumpImage(std::size_t slot) const;
    VkExtent2D DumpImageExtent(std::size_t slot) const;
    void Release(std::size_t slot) noexcept;
    static bool TenBitFormat(VkFormat format);
    static VkExtent2D DumpExtent(std::uint32_t width, std::uint32_t height, std::uint32_t stride);

private:
    struct Slot {
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkImageView source = VK_NULL_HANDLE;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint32_t mode = 0;
        float whiteNits = 0.0f;
        std::vector<VkImageView> transient;
        VkImage dumpImage = VK_NULL_HANDLE;
        VkDeviceMemory dumpMemory = VK_NULL_HANDLE;
        VkImageView dumpView = VK_NULL_HANDLE;
        VkExtent2D dumpExtent{};
        VkImage uploadImage = VK_NULL_HANDLE;
        VkDeviceMemory uploadMemory = VK_NULL_HANDLE;
        VkExtent2D uploadExtent{};
        std::unique_ptr<Graphics::Buffer> uploadTexels;
    };

    VkPipeline pipeline(VkFormat format, bool blended);
    VkImageView createView(VkImage image, VkFormat format, VkImageUsageFlags usage, std::uint32_t layer = 0) const;
    VkImageView destinationView(Slot& slot, VkImage destination, VkFormat format, VkImageLayout initialLayout, VkImageLayout finalLayout);
    void ensureDumpTarget(Slot& slot, VkExtent2D extent);
    void releaseDumpTarget(Slot& slot) noexcept;
    void ensureUploadImage(Slot& slot, VkExtent2D extent);
    void releaseUploadImage(Slot& slot) noexcept;
    void draw(VkCommandBuffer commands, const Slot& slot, VkImageView destination, VkFormat format, bool blended, VkExtent2D extent, VkRect2D scissor, const std::int32_t (&parameters)[9]);
    void recordInto(VkCommandBuffer commands, std::size_t slot, VkImage destination, VkFormat format, VkColorSpaceKHR colorSpace, VkExtent2D extent, VkImageLayout finalLayout, const AspectFitRect& rect);
    void release() noexcept;

    Graphics::Context context;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptorLayout = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    VkShaderModule vertex = VK_NULL_HANDLE;
    VkShaderModule fragment = VK_NULL_HANDLE;
    std::unique_ptr<Graphics::Buffer> pqNits;
    std::map<std::pair<VkFormat, bool>, VkPipeline> pipelines;
    std::vector<Slot> slots;
};

}

#endif
