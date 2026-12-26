#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_FIRSTSAMPLECOPY_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_FIRSTSAMPLECOPY_HPP

#include "prx/libSceAgcDriver/Graphics/include/InternalDraw.hpp"
#include <optional>

namespace AgcDriver::Graphics {

class Recorder;

class FirstSampleCopy {
public:
    FirstSampleCopy(const Context& context, VkFormat format, VkExtent2D extent, bool averagePacked = false);
    ~FirstSampleCopy();
    FirstSampleCopy(const FirstSampleCopy&) = delete;
    FirstSampleCopy& operator=(const FirstSampleCopy&) = delete;

    void Record(Recorder& recorder, VkImageView source);
    void RecordInto(VkCommandBuffer commands, Recorder* recorder, VkImageView source, VkImageView destination);
    VkImage Image() const { return image; }

private:
    void release() noexcept;
    void record(Recorder* recorder, VkCommandBuffer commands, VkImageView source, VkImageView target);

    Context context;
    VkFormat format;
    VkExtent2D extent;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    std::optional<InternalDraw> drawing;
};

}

#endif
