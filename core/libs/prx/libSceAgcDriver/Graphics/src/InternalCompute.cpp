#include "prx/libSceAgcDriver/Graphics/include/InternalCompute.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalCompute.hpp"
#include "prx/libSceAgcDriver/Graphics/include/InternalShader.hpp"
#include "prx/libSceAgcDriver/Graphics/include/NativeFunctions.hpp"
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

template<typename TFunction>
TFunction deviceFunction(const char* name) {
    return reinterpret_cast<TFunction>(Metal::NativeDeviceFunction(name));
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

InternalCompute::InternalCompute(const Context& context, const InternalComputeProgram& program) : device(context.device), name(program.name), kinds(program.bindings.begin(), program.bindings.end()), pushBytes(program.pushBytes) {
    Require(!kinds.empty() && kinds.size() <= MaxBindings && pushBytes % sizeof(std::uint32_t) == 0, "internal pass " + name + " has no bindings, more than it can hold, or a push size that is not whole words");
    try {
        std::vector<VkDescriptorSetLayoutBinding> bindings;
        bindings.reserve(kinds.size());
        for (const auto kind : kinds) bindings.push_back({static_cast<std::uint32_t>(bindings.size()), descriptorType(kind), 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
        setInfo.bindingCount = static_cast<std::uint32_t>(bindings.size());
        setInfo.pBindings = bindings.data();
        Check(deviceFunction<PFN_vkCreateDescriptorSetLayout>("vkCreateDescriptorSetLayout")(device, &setInfo, nullptr, &setLayout), ("vkCreateDescriptorSetLayout " + name).c_str());
        const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, pushBytes};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &setLayout;
        layoutInfo.pushConstantRangeCount = pushBytes != 0 ? 1 : 0;
        layoutInfo.pPushConstantRanges = &push;
        Check(deviceFunction<PFN_vkCreatePipelineLayout>("vkCreatePipelineLayout")(device, &layoutInfo, nullptr, &layout), ("vkCreatePipelineLayout " + name).c_str());
        std::vector<VkSpecializationMapEntry> entries;
        entries.reserve(program.constants.size());
        for (std::uint32_t i = 0; i < program.constants.size(); ++i) entries.push_back({i, static_cast<std::uint32_t>(i * sizeof(std::uint32_t)), sizeof(std::uint32_t)});
        const VkSpecializationInfo specialization{static_cast<std::uint32_t>(entries.size()), entries.data(), program.constants.size_bytes(), program.constants.data()};
        const auto module = CreateInternalShader(context, program.msl, program.workgroup, ("vkCreateShaderModule " + name).c_str());
        VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main", entries.empty() ? nullptr : &specialization};
        info.layout = layout;
        const auto destroyModule = [&] { deviceFunction<PFN_vkDestroyShaderModule>("vkDestroyShaderModule")(device, module, nullptr); };
        VkResult created = VK_SUCCESS;
        try {
            created = deviceFunction<PFN_vkCreateComputePipelines>("vkCreateComputePipelines")(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
        } catch (...) {
            destroyModule();
            throw;
        }
        destroyModule();
        Check(created, ("vkCreateComputePipelines " + name).c_str());
    } catch (...) {
        release();
        throw;
    }
}

InternalCompute::~InternalCompute() {
    release();
}

InternalCompute::InternalCompute(InternalCompute&& other) noexcept
    : device(other.device), name(std::move(other.name)), kinds(std::move(other.kinds)), pushBytes(other.pushBytes), setLayout(std::exchange(other.setLayout, VK_NULL_HANDLE)), layout(std::exchange(other.layout, VK_NULL_HANDLE)), pipeline(std::exchange(other.pipeline, VK_NULL_HANDLE)) {}

InternalCompute& InternalCompute::operator=(InternalCompute&& other) noexcept {
    if (this == &other) return *this;
    release();
    device = other.device;
    name = std::move(other.name);
    kinds = std::move(other.kinds);
    pushBytes = other.pushBytes;
    setLayout = std::exchange(other.setLayout, VK_NULL_HANDLE);
    layout = std::exchange(other.layout, VK_NULL_HANDLE);
    pipeline = std::exchange(other.pipeline, VK_NULL_HANDLE);
    return *this;
}

void InternalCompute::release() noexcept {
    if (pipeline) deviceFunction<PFN_vkDestroyPipeline>("vkDestroyPipeline")(device, pipeline, nullptr);
    if (layout) deviceFunction<PFN_vkDestroyPipelineLayout>("vkDestroyPipelineLayout")(device, layout, nullptr);
    if (setLayout) deviceFunction<PFN_vkDestroyDescriptorSetLayout>("vkDestroyDescriptorSetLayout")(device, setLayout, nullptr);
    pipeline = VK_NULL_HANDLE;
    layout = VK_NULL_HANDLE;
    setLayout = VK_NULL_HANDLE;
}

void InternalCompute::Bind(VkCommandBuffer commands, std::span<const InternalBinding> bindings) const {
    if (bindings.size() != kinds.size()) throw std::runtime_error("AGC graphics: internal pass " + name + " is bound with another number of resources");
    std::array<VkDescriptorBufferInfo, MaxBindings> buffers;
    std::array<VkDescriptorImageInfo, MaxBindings> images;
    std::array<VkWriteDescriptorSet, MaxBindings> writes;
    for (std::uint32_t i = 0; i < bindings.size(); ++i) {
        const auto& binding = bindings[i];
        if (binding.kind != kinds[i]) throw std::runtime_error("AGC graphics: internal pass " + name + " is bound with another kind of resource at " + std::to_string(i));
        buffers[i] = {binding.buffer, binding.offset, binding.bytes};
        images[i] = {binding.sampler, binding.view, VK_IMAGE_LAYOUT_GENERAL};
        const bool buffer = binding.kind == InternalBindingKind::StorageBuffer;
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, VK_NULL_HANDLE, i, 0, 1, descriptorType(binding.kind), buffer ? nullptr : &images[i], buffer ? &buffers[i] : nullptr, nullptr};
    }
    Metal::BindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    Metal::PushDescriptorSet(commands, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, std::span(writes).first(bindings.size()));
}

void InternalCompute::Dispatch(VkCommandBuffer commands, std::span<const std::byte> push, std::uint32_t x, std::uint32_t y, std::uint32_t z) const {
    if (push.size() > pushBytes) throw std::runtime_error("AGC graphics: internal pass " + name + " pushes more bytes than its program declares");
    if (!push.empty()) Metal::PushConstants(commands, 0, push);
    Metal::Dispatch(commands, 0, 0, 0, x, y, z);
}

}
