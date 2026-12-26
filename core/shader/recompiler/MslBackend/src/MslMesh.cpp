#include "MslBackend/MslMesh.hpp"

namespace ShaderRecompiler {

namespace {

std::string Count(std::size_t value) {
    return std::to_string(value) + "u";
}

}

std::string MslMeshSlots(bool argumentTable) {
    std::string text;
    if (!argumentTable) return text;
    for (std::uint32_t slot = 0; slot < ArgumentTableAbi::MeshRecordsSlots; ++slot) text += "#define APS5_SLOT_2_" + std::to_string(slot) + " " + Count(slot) + "\n";
    return text;
}

std::string_view MslMeshPrelude() {
    return R"MSL(struct aps5_mesh_slot {
    device uint* words;
};

static inline uint aps5_mesh_argument(constant aps5_mesh_slot* records, uint index)
{
    return records[APS5_SLOT_2_2].words[index];
}

)MSL";
}

std::string MslMeshInterface(const MslMeshLayout& layout) {
    std::string text = "struct aps5_mesh_lane {\n    float4 position;\n    uint primitive;\n    uint2 request;\n";
    if (layout.layer) text += "    uint layer;\n";
    for (const auto index : layout.parameters) text += "    float4 p" + std::to_string(index) + ";\n";
    return text + "};\n";
}

std::string MslMeshRecords(const MslMeshLayout& layout, const std::vector<std::string>& lanes) {
    const auto slots = Count(layout.parameters.size() + 1u);
    std::string text = "    if (" + lanes.front() + " == 0u) aps5_mesh_allocation = aps5_mesh[0].request;\n";
    if (layout.layer) {
        for (std::size_t half = 0; half < lanes.size(); ++half) text += "    if (" + lanes[half] + " < " + Count(layout.maxVertices) + ") aps5_mesh_layers[" + lanes[half] + "] = aps5_mesh[" + std::to_string(half) + "].layer;\n";
    }
    text += "    threadgroup_barrier(mem_flags::mem_threadgroup);\n";
    text += "    const uint aps5_vertices = aps5_groups.x == 0u ? 0u : min(aps5_mesh_allocation.x, " + Count(layout.maxVertices) + ");\n";
    text += "    const uint aps5_primitives = min(aps5_mesh_allocation.y, " + Count(layout.maxPrimitives) + ");\n";
    text += "    const uint aps5_last_vertex = max(aps5_vertices, 1u) - 1u;\n";
    text += "    const uint aps5_mesh_group = aps5_group.y * aps5_groups.x + aps5_group.x;\n";
    text += "    const uint aps5_first_vertex = aps5_mesh_group * " + Count(layout.vertexSlots) + ";\n";
    text += "    const uint aps5_first_primitive = aps5_mesh_group * " + Count(layout.primitiveSlots) + ";\n";
    for (std::size_t half = 0; half < lanes.size(); ++half) {
        const auto lane = "aps5_mesh[" + std::to_string(half) + "]";
        text += "    if (" + lanes[half] + " < aps5_vertices) {\n";
        text += "        device float4* const record = reinterpret_cast<device float4*>(aps5_records[APS5_SLOT_2_0].words) + (aps5_first_vertex + " + lanes[half] + ") * " + slots + ";\n";
        text += "        record[0] = " + lane + ".position;\n";
        for (std::size_t slot = 0; slot < layout.parameters.size(); ++slot) text += "        record[" + std::to_string(slot + 1u) + "] = " + lane + ".p" + std::to_string(layout.parameters[slot]) + ";\n";
        text += "    }\n";
        text += "    if (" + lanes[half] + " < " + Count(layout.primitiveSlots) + ") {\n";
        text += "        const uint packed = " + lane + ".primitive;\n";
        text += "        const uint3 corners = min(uint3(packed, packed >> 10u, packed >> 20u) & 0x1ffu, uint3(aps5_last_vertex));\n";
        text += "        const bool drawn = " + lanes[half] + " < aps5_primitives && (packed & 0x80000000u) == 0u;\n";
        text += "        const uint layer = " + (layout.layer ? "aps5_mesh_layers[corners[" + std::to_string(layout.provokingVertex) + "]]" : std::string("0u")) + ";\n";
        text += "        reinterpret_cast<device uint4*>(aps5_records[APS5_SLOT_2_1].words)[aps5_first_primitive + " + lanes[half] + "] = drawn ? uint4(corners + aps5_first_vertex, layer) : uint4(0u, 0u, 0u, 0x80000000u);\n";
        text += "    }\n";
    }
    return text;
}

MslProgram MslMeshPassthrough(std::uint32_t recordSlots, const std::vector<MslMeshParameter>& parameters, bool layered, bool argumentTable) {
    MslProgram program;
    program.entryPoint = "main0";
    program.storesMemory = false;
    program.facts.exportsPosition = true;
    program.facts.writesLayerOrViewport = layered;
    auto& text = program.source;
    text = "#include <metal_stdlib>\nusing namespace metal;\n\n";
    text += MslMeshSlots(argumentTable) + "struct aps5_mesh_slot {\n    device const uint* words;\n};\n";
    text += "struct aps5_vertex_out {\n    float4 position [[position]];\n#if APS5_MSL_POINTS\n    float point_size [[point_size]];\n#endif\n";
    if (layered) text += "    uint layer [[render_target_array_index]];\n";
    for (const auto& parameter : parameters) {
        const auto location = std::to_string(parameter.location);
        text += "    float4 p" + location + " [[user(locn" + location + ")]];\n";
        program.facts.outputs.push_back(parameter.location);
    }
    text += "};\n";
    text += "#if APS5_MSL_RASTERIZATION_DISABLED\nvertex void main0()\n{\n}\n#else\n";
    text += "vertex aps5_vertex_out main0(constant aps5_mesh_slot* aps5_records [[buffer(2)]], uint aps5_vertex_id [[vertex_id]])\n{\n";
    text += "    const uint4 primitive = reinterpret_cast<device const uint4*>(aps5_records[APS5_SLOT_2_1].words)[aps5_vertex_id / 3u];\n";
    text += "    const bool culled = (primitive.w & 0x80000000u) != 0u;\n";
    text += "    const uint chosen = culled ? 0u : primitive[aps5_vertex_id % 3u];\n";
    text += "    device const float4* const record = reinterpret_cast<device const float4*>(aps5_records[APS5_SLOT_2_0].words) + chosen * " + Count(recordSlots) + ";\n";
    text += "    aps5_vertex_out out = {};\n    out.position = culled ? float4(0.0f, 0.0f, 0.0f, 1.0f) : record[0];\n";
    for (const auto& parameter : parameters) {
        if (!parameter.missing) text += "    out.p" + std::to_string(parameter.location) + " = record[" + std::to_string(parameter.slot) + "];\n";
    }
    if (layered) text += "    out.layer = primitive.w & 0x7ffu;\n";
    text += "#if APS5_MSL_POINTS\n    out.point_size = 1.0f;\n#endif\n";
    text += "#if APS5_MSL_CLIP_NEGATIVE_ONE_TO_ONE\n    out.position.z = (out.position.z + out.position.w) * 0.5f;\n#endif\n";
    text += "    out.position.y = -(out.position.y);\n    return out;\n}\n#endif\n";
    return program;
}

}
