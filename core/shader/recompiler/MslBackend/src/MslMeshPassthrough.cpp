#include "DeviceFeature.hpp"
#include "Recompiler.hpp"
#include "MslBackend/MslEmitter.hpp"
#include "MslBackend/MslMesh.hpp"
#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>

namespace ShaderRecompiler {
namespace {

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(std::string("Mesh pass-through: ") + message);
}

}

MeshEmulationSlots EmulatedMeshSlots(const MeshConfiguration& mesh) {
    return {std::min(mesh.maxVertices, mesh.threadsPerGroup), std::min(mesh.maxPrimitives, mesh.threadsPerGroup)};
}

RecompileResult BuildMeshPassthroughVertexShader(const RecompileResult& mesh, const RecompileResult& fragment, const SpirvTarget& target, bool layered) {
    require(mesh.meshEmulation == MeshEmulationRole::Compute, "the mesh program was not compiled as a compute shader");
    const auto supports = [&](std::uint32_t capability) { return std::find(target.supportedCapabilities.begin(), target.supportedCapabilities.end(), capability) != target.supportedCapabilities.end(); };
    require(!layered || supports(DeviceFeature::ShaderViewportIndexLayer), "a layered draw needs VK_EXT_shader_viewport_index_layer");
    std::vector<MslMeshParameter> parameters;
    std::set<std::uint32_t> locations;
    for (const auto& input : fragment.fragmentParameters) {
        require(input.location < 32 && locations.insert(input.location).second, "invalid fragment parameter location");
        require(!input.custom, "custom per-vertex interpolation is unsupported");
        const auto found = std::find(mesh.parameterExports.begin(), mesh.parameterExports.end(), input.sourceLocation);
        parameters.push_back({input.location, static_cast<std::uint32_t>(found - mesh.parameterExports.begin()) + 1u, found == mesh.parameterExports.end()});
    }
    const auto recordSlots = static_cast<std::uint32_t>(mesh.parameterExports.size()) + 1u;
    std::vector<std::uint32_t> key{recordSlots, (layered ? 1u : 0u) | (target.argumentTable ? 2u : 0u), mesh.hostSubgroupSize};
    for (const auto& parameter : parameters) key.insert(key.end(), {parameter.location, parameter.slot, parameter.missing ? 1u : 0u});
    static std::mutex cacheMutex;
    static std::map<std::vector<std::uint32_t>, RecompileResult> cache;
    std::lock_guard lock(cacheMutex);
    if (const auto found = cache.find(key); found != cache.end()) return found->second;
    RecompileResult result;
    NoteCompiledProgram(false);
    result.meshEmulation = MeshEmulationRole::Passthrough;
    auto written = MslMeshPassthrough(recordSlots, parameters, layered, target.argumentTable);
    result.msl = PackMslModuleWords(written);
    result.facts = std::move(written.facts);
    result.hostSubgroupSize = mesh.hostSubgroupSize;
    cache.emplace(std::move(key), result);
    return result;
}

}
