#include "Recompiler.hpp"
#include <algorithm>
#include <array>
#include <set>
#include <stdexcept>
#include <string>

namespace ShaderRecompiler {
namespace {

constexpr std::uint32_t ParameterLocations = 32u;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("Barycentric emulation: " + message);
}

}

BarycentricEmulationLayout LayoutBarycentricEmulation(std::span<const FragmentParameter> parameters, const BarycentricEmulation& emulation, bool meshPositions) {
    BarycentricEmulationLayout layout;
    if (!emulation.active) return layout;
    std::array<bool, ParameterLocations> used {};
    for (const auto& parameter : parameters) {
        require(parameter.location < ParameterLocations, "fragment parameter location " + std::to_string(parameter.location) + " is out of range");
        if (!parameter.perVertex) used[parameter.location] = true;
    }
    const auto take = [&](std::uint32_t count) {
        for (std::uint32_t first = 0; first + count <= ParameterLocations; ++first) {
            if (std::any_of(used.begin() + first, used.begin() + first + count, [](bool taken) { return taken; })) continue;
            std::fill(used.begin() + first, used.begin() + first + count, true);
            return first;
        }
        throw std::runtime_error("Barycentric emulation: the emulated barycentric inputs exceed " + std::to_string(ParameterLocations) + " locations");
    };
    if (emulation.smooth) layout.smoothLocation = take(1u);
    if (emulation.linear) layout.linearLocation = take(1u);
    if (meshPositions) layout.positionsLocation = take(3u);
    if (emulation.smoothOffset) layout.reciprocalWLocation = take(1u);
    for (const auto& parameter : parameters) {
        if (parameter.perVertex) layout.perVertexLocations.emplace_back(parameter.location, take(3u));
    }
    return layout;
}

EmulatedInterface DescribeEmulatedInterface(std::span<const FragmentParameter> parameters, const BarycentricEmulation& emulation, bool meshPositions) {
    EmulatedInterface emulated;
    emulated.layout = LayoutBarycentricEmulation(parameters, emulation, meshPositions);
    for (const auto& parameter : parameters) {
        if (!parameter.perVertex) {
            emulated.passed.push_back(parameter.sourceLocation);
            emulated.passedFlat.push_back(parameter.flat);
            continue;
        }
        const auto relocated = std::find_if(emulated.layout.perVertexLocations.begin(), emulated.layout.perVertexLocations.end(), [&](const auto& entry) { return entry.first == parameter.location; });
        require(relocated != emulated.layout.perVertexLocations.end(), "per-vertex parameter " + std::to_string(parameter.location) + " has no emulated location");
        emulated.perVertex.push_back({parameter.sourceLocation, relocated->second});
    }
    emulated.barycentrics = (emulated.layout.smoothLocation != BarycentricEmulationLayout::NoLocation ? 1u : 0u) + (emulated.layout.linearLocation != BarycentricEmulationLayout::NoLocation ? 1u : 0u);
    std::set<std::uint32_t> sources(emulated.passed.begin(), emulated.passed.end());
    for (const auto& parameter : emulated.perVertex) sources.insert(parameter.sourceLocation);
    emulated.sources = static_cast<std::uint32_t>(sources.size());
    return emulated;
}

}
