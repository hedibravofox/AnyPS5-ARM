#ifndef CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLMESH_HPP
#define CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLMESH_HPP

#include "MslBackend/MslEmitter.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ShaderRecompiler {

struct MslMeshLayout {
    std::vector<std::uint32_t> parameters;
    std::uint32_t vertexSlots = 0;
    std::uint32_t primitiveSlots = 0;
    std::uint32_t maxVertices = 0;
    std::uint32_t maxPrimitives = 0;
    std::uint32_t provokingVertex = 0;
    bool layer = false;
};

struct MslMeshParameter {
    std::uint32_t location = 0;
    std::uint32_t slot = 0;
    bool missing = false;
};

std::string MslMeshSlots(bool argumentTable);
std::string_view MslMeshPrelude();
std::string MslMeshInterface(const MslMeshLayout& layout);
std::string MslMeshRecords(const MslMeshLayout& layout, const std::vector<std::string>& lanes);
MslProgram MslMeshPassthrough(std::uint32_t recordSlots, const std::vector<MslMeshParameter>& parameters, bool layered, bool argumentTable);

}

#endif
