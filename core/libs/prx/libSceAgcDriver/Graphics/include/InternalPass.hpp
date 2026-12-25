#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_INTERNALPASS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_INTERNALPASS_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace AgcDriver::Graphics {

enum class InternalBindingKind { StorageBuffer, SampledImage, StorageImage, SampledImageWithSampler };

struct InternalBinding {
    static InternalBinding Storage(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize bytes);
    static InternalBinding Sampled(VkImageView view);
    static InternalBinding StorageTexture(VkImageView view);
    static InternalBinding SampledWith(VkImageView view, VkSampler sampler);

    InternalBindingKind kind = InternalBindingKind::StorageBuffer;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    VkDeviceSize bytes = 0;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
};

class InternalPass {
public:
    static constexpr std::size_t MaxBindings = 8;

    ~InternalPass();
    InternalPass(InternalPass&& other) noexcept;
    InternalPass& operator=(InternalPass&& other) noexcept;
    InternalPass(const InternalPass&) = delete;
    InternalPass& operator=(const InternalPass&) = delete;

protected:
    InternalPass(const Context& context, std::string_view name, VkPipelineBindPoint point, std::span<const InternalBindingKind> bindings, std::uint32_t pushBytes);

    void checkResources(std::span<const InternalBinding> bindings) const;
    void bindResources(VkCommandBuffer commands, std::span<const InternalBinding> bindings) const;
    void push(VkCommandBuffer commands, std::span<const std::byte> bytes) const;

    VkDevice device = VK_NULL_HANDLE;
    std::string name;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;

private:
    void release() noexcept;

    VkPipelineBindPoint point = VK_PIPELINE_BIND_POINT_COMPUTE;
    std::vector<InternalBindingKind> kinds;
    std::uint32_t pushBytes = 0;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
};

}

#endif
