#ifndef CORE_LIBS_AGCDRIVER_GRAPHICS_PIPELINESPECIALIZATION_HPP
#define CORE_LIBS_AGCDRIVER_GRAPHICS_PIPELINESPECIALIZATION_HPP

#include "prx/libSceAgcDriver/Graphics/include/Shaders.hpp"
#include <algorithm>
#include <limits>
#include <set>
#include <span>
#include <vector>

namespace AgcDriver::Graphics {

class PipelineSpecialization {
public:
    static void Validate(const ShaderRecompiler::RecompileResult& shader) {
        std::set<std::uint32_t> supplied;
        for (const auto& constant : shader.specialization) Require(supplied.insert(constant.id).second, "duplicate pipeline specialization ID");
        for (std::uint32_t word = 0; shader.facts.declaresAtomicLockTable && word < ShaderRecompiler::PipelineSpecialization::AtomicLockTableWords; ++word) {
            Require(supplied.contains(ShaderRecompiler::PipelineSpecialization::AtomicLockTableBase + word), "required pipeline specialization value is missing");
        }
        Require(!shader.facts.declaresStorePages || supplied.contains(ShaderRecompiler::PipelineSpecialization::StorePages), "required pipeline specialization value is missing");
    }

    PipelineSpecialization(const ShaderRecompiler::RecompileResult& shader, VkDeviceAddress atomicLockTable, std::uint32_t layerBase, std::uint32_t layerCount) : PipelineSpecialization(shader, atomicLockTable) {
        for (auto& constant : values) {
            if (constant.id == ShaderRecompiler::PipelineSpecialization::MeshLayerBase) constant.value = layerBase;
            if (constant.id == ShaderRecompiler::PipelineSpecialization::MeshLayerCount) constant.value = layerCount;
        }
    }

    PipelineSpecialization(const ShaderRecompiler::RecompileResult& shader, VkDeviceAddress atomicLockTable, std::span<const ShaderRecompiler::PipelineSpecializationConstant> replaced = {}) : values(shader.specialization) {
        Validate(shader);
        for (auto& constant : values) {
            if (!ShaderRecompiler::PipelineSpecialization::IsAtomicLockTable(constant.id)) continue;
            Require(atomicLockTable != 0, "a shader emulates 64-bit atomics, but the device has no atomic lock table");
            constant.value = static_cast<std::uint32_t>(atomicLockTable >> (32u * (constant.id - ShaderRecompiler::PipelineSpecialization::AtomicLockTableBase)));
        }
        for (const auto& constant : replaced) {
            const auto found = std::ranges::find(values, constant.id, &ShaderRecompiler::PipelineSpecializationConstant::id);
            Require(found != values.end(), "a replaced pipeline specialization ID is not supplied by the shader");
            found->value = constant.value;
        }
        describe(values);
    }

    PipelineSpecialization(const PipelineSpecialization&) = delete;
    PipelineSpecialization& operator=(const PipelineSpecialization&) = delete;
    PipelineSpecialization(PipelineSpecialization&&) noexcept = default;
    PipelineSpecialization& operator=(PipelineSpecialization&&) noexcept = default;

    [[nodiscard]] const VkSpecializationInfo* Info() const { return entries.empty() ? nullptr : &info; }

private:
    void describe(std::span<const ShaderRecompiler::PipelineSpecializationConstant> constants) {
        entries.reserve(constants.size());
        for (std::size_t index = 0; index < constants.size(); ++index) {
            const auto offset = index * sizeof(ShaderRecompiler::PipelineSpecializationConstant) + offsetof(ShaderRecompiler::PipelineSpecializationConstant, value);
            Require(offset <= std::numeric_limits<std::uint32_t>::max(), "pipeline specialization offset exceeds Vulkan limits");
            entries.push_back({constants[index].id, static_cast<std::uint32_t>(offset), sizeof(std::uint32_t)});
        }
        info.mapEntryCount = static_cast<std::uint32_t>(entries.size());
        info.pMapEntries = entries.data();
        info.dataSize = constants.size() * sizeof(ShaderRecompiler::PipelineSpecializationConstant);
        info.pData = constants.data();
    }

    std::vector<ShaderRecompiler::PipelineSpecializationConstant> values;
    std::vector<VkSpecializationMapEntry> entries;
    VkSpecializationInfo info{};
};

}

#endif
