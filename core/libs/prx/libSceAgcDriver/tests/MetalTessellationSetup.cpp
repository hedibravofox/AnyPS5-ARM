#include "prx/libSceAgcDriver/Execution/include/MetalTessellationSetup.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <stdexcept>
#include <string>

namespace {

void Expect(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error("metal tessellation setup: " + what);
}

void DirectDrawsDispatchOnlyTheirPatches() {
    using namespace AgcDriver::Metal;
    struct Draw { std::uint32_t count; std::uint32_t instances; std::uint32_t inputPoints; std::uint32_t outputPoints; };
    constexpr std::array<Draw, 6> draws{{{1u, 131072u, 3u, 3u}, {7u, 5u, 3u, 4u}, {131073u, 1u, 3u, 3u}, {4u, 3u, 4u, 1u}, {5u, 2u, 32u, 32u}, {0u, 9u, 3u, 3u}}};
    for (const auto& draw : draws) {
        const auto name = "direct " + std::to_string(draw.count) + " vertices, " + std::to_string(draw.instances) + " instances, " + std::to_string(draw.inputPoints) + " to " + std::to_string(draw.outputPoints) + " points";
        const auto sizes = DirectTessellation(draw.count, draw.instances, draw.inputPoints, draw.outputPoints);
        const std::uint64_t perInstance = std::uint64_t{draw.count} / draw.inputPoints;
        Expect(sizes.instancePatches == perInstance && sizes.patches == perInstance * draw.instances, name + ": " + std::to_string(sizes.patches) + " patches");
        Expect(sizes.points == std::uint64_t{draw.count} * draw.instances, name + ": " + std::to_string(sizes.points) + " vertex records");
        Expect(sizes.controlThreads == sizes.instancePatches * draw.outputPoints, name + ": each instance dispatches " + std::to_string(sizes.controlThreads) + " control threads");
        Expect(sizes.instancePatches * draw.inputPoints <= draw.count && draw.count - sizes.instancePatches * draw.inputPoints < draw.inputPoints, name + ": the patches read past the vertex records of their instance or leave a whole patch out");
    }
}

}

int main() {
    try {
        DirectDrawsDispatchOnlyTheirPatches();
        std::puts("metal tessellation setup: passed");
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return EXIT_FAILURE;
    }
}
