#include "prx/libSceAgcDriver/Graphics/include/InternalPass.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalCompute.hpp"
#include "prx/libSceAgcDriver/Graphics/include/NativeFunctions.hpp"
#include <array>
#include <utility>

namespace AgcDriver::Graphics {
namespace {

VkDescriptorType descriptorType(InternalBindingKind kind) {
    switch (kind) {
        case InternalBindingKind::StorageBuffer: return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        case InternalBindingKind::SampledImage: return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        case InternalBindingKind::StorageImage: return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        case InternalBindingKind::SampledImageWithSampler: return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    }
    throw std::runtime_error("AGC graphics: an internal pass has an unknown binding kind");
}

}

InternalBinding InternalBinding::Storage(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize bytes) {
    return {InternalBindingKind::StorageBuffer, buffer, offset, bytes, VK_NULL_HANDLE, VK_NULL_HANDLE};
}

InternalBinding InternalBinding::Sampled(VkImageView view) {
    return {InternalBindingKind::SampledImage, VK_NULL_HANDLE, 0, 0, view, VK_NULL_HANDLE};
}

InternalBinding InternalBinding::StorageTexture(VkImageView view) {
    return {InternalBindingKind::StorageImage, VK_NULL_HANDLE, 0, 0, view, VK_NULL_HANDLE};
}

InternalBinding InternalBinding::SampledWith(VkImageView view, VkSampler sampler) {
    return {InternalBindingKind::SampledImageWithSampler, VK_NULL_HANDLE, 0, 0, view, sampler};
}

InternalPass::InternalPass(const Context& context, std::string_view name, VkPipelineBindPoint point, std::span<const InternalBindingKind> bindings, std::uint32_t pushBytes) : device(context.device), name(name), point(point), kinds(bindings.begin(), bindings.end()), pushBytes(pushBytes) {
    Require((!kinds.empty() || pushBytes != 0) && kinds.size() <= MaxBindings && pushBytes % sizeof(std::uint32_t) == 0, "internal pass " + this->name + " has neither bindings nor push data, more bindings than it can hold, or a push size that is not whole words");
    const VkShaderStageFlags stages = point == VK_PIPELINE_BIND_POINT_COMPUTE ? VK_SHADER_STAGE_COMPUTE_BIT : VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    try {
        if (!kinds.empty()) {
            std::vector<VkDescriptorSetLayoutBinding> entries;
            entries.reserve(kinds.size());
            for (const auto kind : kinds) entries.push_back({static_cast<std::uint32_t>(entries.size()), descriptorType(kind), 1, stages, nullptr});
            VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            setInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
            setInfo.bindingCount = static_cast<std::uint32_t>(entries.size());
            setInfo.pBindings = entries.data();
            Check(NativeFunction<PFN_vkCreateDescriptorSetLayout>(context, "vkCreateDescriptorSetLayout")(device, &setInfo, nullptr, &setLayout), ("vkCreateDescriptorSetLayout " + this->name).c_str());
        }
        const VkPushConstantRange range{stages, 0, pushBytes};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = setLayout != VK_NULL_HANDLE ? 1 : 0;
        layoutInfo.pSetLayouts = &setLayout;
        layoutInfo.pushConstantRangeCount = pushBytes != 0 ? 1 : 0;
        layoutInfo.pPushConstantRanges = &range;
        Check(NativeFunction<PFN_vkCreatePipelineLayout>(context, "vkCreatePipelineLayout")(device, &layoutInfo, nullptr, &layout), ("vkCreatePipelineLayout " + this->name).c_str());
    } catch (...) {
        release();
        throw;
    }
}

InternalPass::~InternalPass() {
    release();
}

InternalPass::InternalPass(InternalPass&& other) noexcept
    : device(other.device), name(std::move(other.name)), layout(std::exchange(other.layout, VK_NULL_HANDLE)), pipeline(std::exchange(other.pipeline, VK_NULL_HANDLE)), point(other.point), kinds(std::move(other.kinds)), pushBytes(other.pushBytes), setLayout(std::exchange(other.setLayout, VK_NULL_HANDLE)) {}

InternalPass& InternalPass::operator=(InternalPass&& other) noexcept {
    if (this == &other) return *this;
    release();
    device = other.device;
    name = std::move(other.name);
    layout = std::exchange(other.layout, VK_NULL_HANDLE);
    pipeline = std::exchange(other.pipeline, VK_NULL_HANDLE);
    point = other.point;
    kinds = std::move(other.kinds);
    pushBytes = other.pushBytes;
    setLayout = std::exchange(other.setLayout, VK_NULL_HANDLE);
    return *this;
}

void InternalPass::release() noexcept {
    if (pipeline) reinterpret_cast<PFN_vkDestroyPipeline>(Metal::NativeDeviceFunction("vkDestroyPipeline"))(device, pipeline, nullptr);
    if (layout) reinterpret_cast<PFN_vkDestroyPipelineLayout>(Metal::NativeDeviceFunction("vkDestroyPipelineLayout"))(device, layout, nullptr);
    if (setLayout) reinterpret_cast<PFN_vkDestroyDescriptorSetLayout>(Metal::NativeDeviceFunction("vkDestroyDescriptorSetLayout"))(device, setLayout, nullptr);
    pipeline = VK_NULL_HANDLE;
    layout = VK_NULL_HANDLE;
    setLayout = VK_NULL_HANDLE;
}

void InternalPass::checkResources(std::span<const InternalBinding> bindings) const {
    if (bindings.size() != kinds.size()) throw std::runtime_error("AGC graphics: internal pass " + name + " is bound with another number of resources");
    for (std::size_t i = 0; i < bindings.size(); ++i) {
        if (bindings[i].kind != kinds[i]) throw std::runtime_error("AGC graphics: internal pass " + name + " is bound with another kind of resource at " + std::to_string(i));
    }
}

void InternalPass::bindResources(VkCommandBuffer commands, std::span<const InternalBinding> bindings) const {
    std::array<VkDescriptorBufferInfo, MaxBindings> buffers;
    std::array<VkDescriptorImageInfo, MaxBindings> images;
    std::array<VkWriteDescriptorSet, MaxBindings> writes;
    for (std::uint32_t i = 0; i < bindings.size(); ++i) {
        const auto& binding = bindings[i];
        buffers[i] = {binding.buffer, binding.offset, binding.bytes};
        images[i] = {binding.sampler, binding.view, VK_IMAGE_LAYOUT_GENERAL};
        const bool buffer = binding.kind == InternalBindingKind::StorageBuffer;
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, VK_NULL_HANDLE, i, 0, 1, descriptorType(binding.kind), buffer ? nullptr : &images[i], buffer ? &buffers[i] : nullptr, nullptr};
    }
    if (!bindings.empty()) Metal::PushDescriptorSet(commands, point, layout, 0, std::span(writes).first(bindings.size()));
}

void InternalPass::push(VkCommandBuffer commands, std::span<const std::byte> bytes) const {
    if (bytes.size() > pushBytes) throw std::runtime_error("AGC graphics: internal pass " + name + " pushes more bytes than its program declares");
    if (!bytes.empty()) Metal::PushConstants(commands, 0, bytes);
}

}
