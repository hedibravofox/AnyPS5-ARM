#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_INTERNALCOMPUTE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_INTERNALCOMPUTE_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include <array>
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

struct InternalComputeProgram {
    std::string_view name;
    std::string_view msl;
    std::array<std::uint32_t, 3> workgroup{1, 1, 1};
    std::span<const InternalBindingKind> bindings;
    std::uint32_t pushBytes = 0;
    std::span<const std::uint32_t> constants;
};

class InternalCompute {
public:
    static constexpr std::size_t MaxBindings = 8;

    InternalCompute(const Context& context, const InternalComputeProgram& program);
    ~InternalCompute();
    InternalCompute(InternalCompute&& other) noexcept;
    InternalCompute& operator=(InternalCompute&& other) noexcept;
    InternalCompute(const InternalCompute&) = delete;
    InternalCompute& operator=(const InternalCompute&) = delete;

    void Bind(VkCommandBuffer commands, std::span<const InternalBinding> bindings) const;
    void Dispatch(VkCommandBuffer commands, std::span<const std::byte> push, std::uint32_t x, std::uint32_t y, std::uint32_t z) const;

private:
    void release() noexcept;

    VkDevice device = VK_NULL_HANDLE;
    std::string name;
    std::vector<InternalBindingKind> kinds;
    std::uint32_t pushBytes = 0;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
};

}

#endif
