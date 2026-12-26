#include "prx/libSceAgcDriver/Graphics/include/InternalCompute.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalCompute.hpp"
#include "prx/libSceAgcDriver/Graphics/include/InternalShader.hpp"
#include "prx/libSceAgcDriver/Graphics/include/NativeFunctions.hpp"
#include <vector>

namespace AgcDriver::Graphics {

InternalCompute::InternalCompute(const Context& context, const InternalComputeProgram& program) : InternalPass(context, program.name, VK_PIPELINE_BIND_POINT_COMPUTE, program.bindings, program.pushBytes) {
    std::vector<VkSpecializationMapEntry> entries;
    entries.reserve(program.constants.size());
    for (std::uint32_t i = 0; i < program.constants.size(); ++i) entries.push_back({i, static_cast<std::uint32_t>(i * sizeof(std::uint32_t)), sizeof(std::uint32_t)});
    const VkSpecializationInfo specialization{static_cast<std::uint32_t>(entries.size()), entries.data(), program.constants.size_bytes(), program.constants.data()};
    const InternalShader shader(context, program.msl, program.workgroup, "vkCreateShaderModule " + name);
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, shader.Module(), "main", entries.empty() ? nullptr : &specialization};
    info.layout = layout;
    Check(NativeFunction<PFN_vkCreateComputePipelines>(context, "vkCreateComputePipelines")(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline), ("vkCreateComputePipelines " + name).c_str());
}

void InternalCompute::Bind(VkCommandBuffer commands, std::span<const InternalBinding> bindings) const {
    checkResources(bindings);
    Metal::BindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    bindResources(commands, bindings);
}

void InternalCompute::Dispatch(VkCommandBuffer commands, std::span<const std::byte> push, std::uint32_t x, std::uint32_t y, std::uint32_t z) const {
    InternalPass::push(commands, push);
    Metal::Dispatch(commands, 0, 0, 0, x, y, z);
}

}
