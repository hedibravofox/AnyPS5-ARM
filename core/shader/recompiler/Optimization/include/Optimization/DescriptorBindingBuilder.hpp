#ifndef CORE_SHADER_RECOMPILIER_OPTIMIZATION_INCLUDE_OPTIMIZATION_DESCRIPTORBINDINGBUILDER_HPP
#define CORE_SHADER_RECOMPILIER_OPTIMIZATION_INCLUDE_OPTIMIZATION_DESCRIPTORBINDINGBUILDER_HPP

#include "IntermediateRepresentation/IrProgram.hpp"
#include "Optimization/BindingAllocator.hpp"
#include "Optimization/ResourceMaterializer.hpp"
#include "Recompiler.hpp"
#include <cstdint>

namespace ShaderRecompiler {

std::uint32_t PointFilteredSamplerWord(std::uint32_t word0, std::uint32_t filter);
struct PreparedDescriptorBinding {
    DescriptorBinding descriptor;
    std::vector<std::uint32_t> resources;
    std::vector<bool> identityImageSwizzle;
    std::vector<std::uint32_t> samplerFilterElements;
    std::vector<std::uint64_t> tableSamplerMasks;
    std::size_t writtenBuffers = 0;
    std::size_t readOnlyBuffers = 0;
};

struct BufferSubstitute {
    std::uint32_t word1 = 0;
    std::uint32_t word3 = 0;
    std::uint32_t misalignment = 0;
    std::uint32_t tail = 0;
    bool known = false;

    bool operator==(const BufferSubstitute&) const = default;
};

bool BufferDescriptorPresent(const DescriptorValue& descriptor);
BufferSubstitute BufferSpecializationFields(const DescriptorValue& descriptor, std::span<const BufferSubstitute> substitutes, std::size_t index);

struct DescriptorBindingPlan {
    std::vector<PreparedDescriptorBinding> bindings;
    std::vector<PipelineSpecializationConstant> specialization;
    std::vector<std::uint32_t> imageKinds;
    bool storageData = false;
};

class DescriptorBindingBuilder {
public:
    DescriptorBindingPlan Prepare(const IrBindingLayout& layout, const ShaderInfo& info, IrShaderStage stage, const ResourceSnapshot& snapshot, std::span<const std::uint8_t> exportMappings = {}, std::span<const BufferSubstitute> substitutes = {}, bool shaderImageMinLod = false, std::span<const std::uint64_t> storageReadFormats = {}) const;
    DescriptorBindingPlan Select(const DescriptorBindingPlan& plan, std::span<const std::uint32_t> bindings) const;
    void Populate(BindingAllocationResult& allocation, const CompiledBindingLayout& compiled, const DescriptorBindingPlan& plan, std::uint32_t userDataBase, const ResourceSnapshot& snapshot, const std::array<std::uint32_t, 3>& partialThreads, const ResolvedImageTables* tables = nullptr) const;
    void Populate(BindingAllocationResult& allocation, const IrProgram& program, const ResourceSnapshot& snapshot, const std::array<std::uint32_t, 3>& partialThreads, std::span<const std::uint8_t> exportMappings = {}) const;
    void Populate(BindingAllocationResult& allocation, const ShaderInfo& info, IrShaderStage stage, std::uint32_t userDataBase, const ResourceSnapshot& snapshot, const std::array<std::uint32_t, 3>& partialThreads, std::span<const std::uint8_t> exportMappings = {}) const;
};

}

#endif
