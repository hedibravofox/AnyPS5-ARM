#include "MslTessellation.hpp"

#include "IntermediateRepresentation/IrBlock.hpp"
#include "IntermediateRepresentation/IrMetadata/StageIO.hpp"
#include "IntermediateRepresentation/IrOpcode.hpp"
#include "MslBackend/MslEmitter.hpp"

#include <algorithm>
#include <stdexcept>
#include <unordered_set>

namespace ShaderRecompiler::MslTessellation {

namespace {

std::string Decimal(std::uint32_t value) {
    return std::to_string(value);
}

std::string Unsigned(std::uint32_t value) {
    return std::to_string(value) + "u";
}

std::uint32_t Vectors(std::uint32_t stride) {
    return (stride + 15u) / 16u;
}

std::uint32_t OuterFactors(const Layout& layout) {
    return layout.tess.domain == 2u ? 4u : 3u;
}

std::uint32_t InnerFactors(const Layout& layout) {
    return layout.tess.domain == 2u ? 2u : 1u;
}

const char* StageName(Stage stage) {
    switch (stage) {
    case Stage::Local: return "local";
    case Stage::Control: return "tessellation control";
    case Stage::Evaluation: return "tessellation evaluation";
    default: return "other";
    }
}

TessellationAttribute KindOf(const IrValue& instruction) {
    return static_cast<TessellationAttribute>(instruction.Argument(0)->Resolve()->ImmediateU32());
}

bool Reads(const IrValue& instruction) {
    return instruction.Opcode() == IrOpcode::GetTessellationAttribute;
}

std::uint32_t Limit(const Layout& layout) {
    return layout.tess.partitioning == 2u ? 63u : 64u;
}

}

Stage StageOf(IrShaderStage stage) {
    switch (stage) {
    case IrShaderStage::Local: return Stage::Local;
    case IrShaderStage::TessellationControl: return Stage::Control;
    case IrShaderStage::TessellationEvaluation: return Stage::Evaluation;
    default: return Stage::None;
    }
}

Layout LayoutOf(const IrProgram& program, const ShaderTessellationInputInfo& tess) {
    Layout layout;
    layout.stage = StageOf(program.Resources().stage);
    layout.tess = tess;
    const auto& metadata = program.Metadata();
    layout.localStride = metadata.tessellationLocalStride;
    layout.controlStride = metadata.tessellationControlStride;
    layout.sharedStride = metadata.tessellationSharedStride;
    layout.patchStride = metadata.tessellationPatchStride;
    if (tess.inputControlPoints == 0u || tess.outputControlPoints == 0u) throw std::runtime_error("MSL emitter: a tessellation program without control point counts");
    if ((tess.domain != 1u && tess.domain != 2u) || (tess.partitioning != 0u && tess.partitioning != 2u && tess.partitioning != 3u) || (tess.outputTopology != 2u && tess.outputTopology != 3u)) throw MslNotYet("tessellation domain, partitioning or output topology");
    if (tess.mergedHull) throw MslNotYet("merged hull program");
    if (tess.geometryItemDwords != 0u) throw MslNotYet("tessellation evaluation feeding a geometry stage");
    for (const IrBlock* block : program.BlockOrder()) {
        for (const IrValue* instruction : block->Instructions()) {
            if (instruction->Opcode() == IrOpcode::TessellationBase) throw MslNotYet("tessellation base address left after lowering");
            if (instruction->Opcode() == IrOpcode::GetBuiltin && layout.stage != Stage::Local) {
                const auto kind = static_cast<StageInputKind>(instruction->Argument(0)->Resolve()->ImmediateU32());
                if (kind == StageInputKind::PrimitiveId) layout.readsParams = true;
            }
            if (instruction->Opcode() != IrOpcode::GetTessellationAttribute && instruction->Opcode() != IrOpcode::SetTessellationAttribute) continue;
            const auto kind = KindOf(*instruction);
            switch (kind) {
            case TessellationAttribute::LocalOutput: layout.writesLocal = true; break;
            case TessellationAttribute::InstanceOutput: layout.writesInstance = true; break;
            case TessellationAttribute::ControlInput: layout.readsLocalRecord = layout.readsLocal = true; break;
            case TessellationAttribute::InstanceInput: layout.readsLocal = true; layout.readsInstance = true; break;
            case TessellationAttribute::ControlOutput: (Reads(*instruction) ? layout.readsControl : layout.writesControl) = true; break;
            case TessellationAttribute::EvaluationInput: layout.readsControl = true; break;
            case TessellationAttribute::PatchOutput: (Reads(*instruction) ? layout.readsPatch : layout.writesPatch) = true; break;
            case TessellationAttribute::PatchInput: layout.readsPatch = true; break;
            case TessellationAttribute::ControlShared: throw MslNotYet("values shared between control points");
            case TessellationAttribute::GeometryOutput: throw MslNotYet("tessellation evaluation feeding a geometry stage");
            default: break;
            }
        }
    }
    if (layout.stage == Stage::Control) layout.readsParams = true;
    if ((layout.writesControl || layout.readsControl) && layout.controlStride == 0u) throw std::runtime_error("MSL emitter: control-point records without a stride");
    if ((layout.writesPatch || layout.readsPatch) && layout.patchStride == 0u) throw std::runtime_error("MSL emitter: patch records without a stride");
    return layout;
}

std::uint32_t BarrierCount(const IrProgram& program) {
    std::uint32_t count = 0;
    for (const IrBlock* block : program.BlockOrder()) {
        for (const IrValue* instruction : block->Instructions()) {
            if (instruction->Opcode() == IrOpcode::Barrier) ++count;
        }
    }
    return count;
}

std::optional<std::string> BarrierRefusal(const IrProgram& program) {
    const auto& blocks = program.BlockOrder();
    for (IrBlock* block : blocks) {
        if (std::none_of(block->Instructions().begin(), block->Instructions().end(), [](const IrValue* instruction) { return instruction->Opcode() == IrOpcode::Barrier; })) continue;
        std::unordered_set<IrBlock*> seen{block};
        std::vector<IrBlock*> pending;
        if (blocks.front() != block) pending.push_back(blocks.front());
        while (!pending.empty()) {
            IrBlock* current = pending.back();
            pending.pop_back();
            if (!seen.insert(current).second) continue;
            if (current->Successors().empty()) return "a tessellation control program with a barrier that some invocations do not reach";
            pending.insert(pending.end(), current->Successors().begin(), current->Successors().end());
        }
        seen.clear();
        pending.assign(block->Successors().begin(), block->Successors().end());
        while (!pending.empty()) {
            IrBlock* current = pending.back();
            pending.pop_back();
            if (current == block) return "a tessellation control program with a barrier inside a loop";
            if (!seen.insert(current).second) continue;
            pending.insert(pending.end(), current->Successors().begin(), current->Successors().end());
        }
    }
    return std::nullopt;
}

std::uint32_t ModesWord(const Layout& layout) {
    if (layout.stage != Stage::Control && layout.stage != Stage::Evaluation) return 0u;
    return MslModuleTessellationFlag | layout.tess.domain | layout.tess.partitioning << 2u | layout.tess.outputTopology << 4u | std::min(layout.tess.outputControlPoints, 255u) << 8u | std::min(layout.tess.inputControlPoints, 255u) << 16u;
}

void AddInterface(const Layout& layout, ShaderModuleFacts& facts) {
    const auto add = [](std::vector<std::uint32_t>& locations, std::uint32_t first, std::uint32_t count, std::uint32_t flags) {
        for (std::uint32_t index = 0; index < count; ++index) locations.push_back((first + index) | flags);
    };
    const auto local = Vectors(layout.localStride);
    const auto control = Vectors(layout.controlStride);
    const auto patch = Vectors(layout.patchStride);
    switch (layout.stage) {
    case Stage::Local:
        if (layout.writesLocal) add(facts.outputs, 0u, local, 0u);
        if (layout.writesInstance) add(facts.outputs, local, 1u, ShaderModuleFacts::ScalarLocation);
        break;
    case Stage::Control:
        if (layout.readsLocalRecord) add(facts.inputs, 0u, local, 0u);
        if (layout.readsInstance) add(facts.inputs, local, 1u, ShaderModuleFacts::ScalarLocation);
        if (layout.writesControl || layout.readsControl) add(facts.outputs, 0u, control, 0u);
        if (layout.writesPatch || layout.readsPatch) add(facts.outputs, control, patch, ShaderModuleFacts::PatchLocation);
        break;
    case Stage::Evaluation:
        if (layout.readsControl) add(facts.inputs, 0u, control, 0u);
        if (layout.readsPatch) add(facts.inputs, control, patch, ShaderModuleFacts::PatchLocation);
        break;
    default: break;
    }
}

std::string Interface(const Layout& layout) {
    std::string text;
    text += "#define APS5_TESS_INPUT_POINTS " + Unsigned(layout.tess.inputControlPoints) + "\n";
    text += "#define APS5_TESS_OUTPUT_POINTS " + Unsigned(layout.tess.outputControlPoints) + "\n";
    if (layout.stage == Stage::Local || layout.readsLocal) {
        text += "struct aps5_local_record {\n";
        if (Vectors(layout.localStride) != 0u) text += "    uint4 a[" + Decimal(Vectors(layout.localStride)) + "];\n";
        text += "    uint instance;\n};\n";
    }
    if (layout.writesControl || layout.readsControl) text += "struct aps5_control_record {\n    uint4 a[" + Decimal(Vectors(layout.controlStride)) + "];\n};\n";
    if (layout.writesPatch || layout.readsPatch) text += "struct aps5_patch_record {\n    uint4 a[" + Decimal(Vectors(layout.patchStride)) + "];\n};\n";
    if (layout.stage == Stage::Local) {
        text += "#ifndef APS5_MSL_TESS_INDEX_BYTES\n#define APS5_MSL_TESS_INDEX_BYTES 0\n#endif\n";
        text += "#if APS5_MSL_TESS_INDEX_BYTES == 2\n#define APS5_TESS_INDEX_PARAMETER const device ushort* aps5_tess_indices [[buffer(24)]],\n";
        text += "#elif APS5_MSL_TESS_INDEX_BYTES == 4\n#define APS5_TESS_INDEX_PARAMETER const device uint* aps5_tess_indices [[buffer(24)]],\n";
        text += "#elif APS5_MSL_TESS_INDEX_BYTES == 0\n#define APS5_TESS_INDEX_PARAMETER\n#else\n#error a local function reads indices of 2 or 4 bytes\n#endif\n";
    }
    if (layout.stage == Stage::Control) {
        const auto limit = Decimal(Limit(layout)) + ".0f";
        text += "struct aps5_tess_factors {\n    half edge[" + Decimal(OuterFactors(layout)) + "];\n    half inside[" + Decimal(InnerFactors(layout)) + "];\n};\n";
        text += "static inline half aps5_tess_outer(uint bits, constant uint* push)\n{\n    const float level = as_type<float>(bits);\n";
        text += "    return half(level > 0.0f ? min(max(level, as_type<float>(push[30])), min(as_type<float>(push[31]), " + limit + ")) : level);\n}\n";
        text += "static inline half aps5_tess_inner(uint bits, constant uint* push)\n{\n    const float level = as_type<float>(bits);\n    const float lowest = max(as_type<float>(push[30]), 1.0f);\n";
        text += "    return half(level > 1.0f ? min(max(level, lowest), min(as_type<float>(push[31]), " + limit + ")) : lowest);\n}\n";
    }
    return text;
}

std::string Entry(const Layout& layout) {
    if (layout.stage == Stage::Evaluation) return std::string("[[patch(") + (layout.tess.domain == 2u ? "quad" : "triangle") + ", " + Decimal(layout.tess.outputControlPoints) + ")]] APS5_VERTEX_RESULT main0(";
    return "kernel void main0(";
}

std::vector<std::string> Parameters(const Layout& layout) {
    std::vector<std::string> parameters;
    switch (layout.stage) {
    case Stage::Local:
        parameters.push_back("APS5_TESS_INDEX_PARAMETER uint3 aps5_tess_thread [[thread_position_in_grid]]");
        parameters.push_back("uint3 aps5_tess_grid [[grid_size]]");
        parameters.push_back("uint3 aps5_tess_origin [[grid_origin]]");
        parameters.push_back("device aps5_local_record* aps5_local_out [[buffer(28)]]");
        break;
    case Stage::Control:
        parameters.push_back("uint3 aps5_tess_thread [[thread_position_in_grid]]");
        parameters.push_back("constant uint* aps5_tess_params [[buffer(29)]]");
        if (layout.readsLocal) parameters.push_back("const device aps5_local_record* aps5_local_in [[buffer(25)]]");
        if (layout.writesControl || layout.readsControl) parameters.push_back("device aps5_control_record* aps5_control_out [[buffer(28)]]");
        if (layout.writesPatch || layout.readsPatch) parameters.push_back("device aps5_patch_record* aps5_patch_out [[buffer(27)]]");
        parameters.push_back("device aps5_tess_factors* aps5_factor_out [[buffer(26)]]");
        break;
    case Stage::Evaluation:
        parameters.push_back(std::string(layout.tess.domain == 2u ? "float2" : "float3") + " aps5_tess_coord [[position_in_patch]]");
        parameters.push_back("uint aps5_patch_id [[patch_id]]");
        if (layout.readsControl) parameters.push_back("const device aps5_control_record* aps5_control_in [[buffer(25)]]");
        if (layout.readsPatch) parameters.push_back("const device aps5_patch_record* aps5_patch_in [[buffer(23)]]");
        if (layout.readsParams) parameters.push_back("constant uint* aps5_tess_params [[buffer(29)]]");
        break;
    default: break;
    }
    return parameters;
}

std::string Prologue(const Layout& layout, bool ownerReturns) {
    std::string text;
    switch (layout.stage) {
    case Stage::Local:
        text += "    if (any(aps5_tess_thread >= aps5_tess_grid)) return;\n";
        text += "    device aps5_local_record& aps5_record = aps5_local_out[aps5_tess_thread.y * aps5_tess_grid.x + aps5_tess_thread.x];\n";
        text += "#if APS5_MSL_TESS_INDEX_BYTES != 0\n    const uint aps5_vertex_id = uint(aps5_tess_indices[aps5_tess_thread.x]) + aps5_tess_origin.x;\n#else\n";
        text += "    const uint aps5_vertex_id = aps5_tess_thread.x + aps5_tess_origin.x;\n#endif\n";
        text += "    const uint aps5_instance_id = aps5_tess_thread.y + aps5_tess_origin.y;\n";
        text += "    const uint aps5_base_instance = aps5_tess_origin.y;\n";
        break;
    case Stage::Control:
        text += "    const uint aps5_point = aps5_tess_thread.x % APS5_TESS_OUTPUT_POINTS;\n";
        text += "    const uint aps5_running = aps5_tess_thread.x / APS5_TESS_OUTPUT_POINTS;\n";
        text += "    const bool aps5_owner = aps5_running < aps5_tess_params[1];\n";
        text += "    const uint aps5_patch = min(aps5_running, aps5_tess_params[1] - 1u);\n";
        text += "    const uint aps5_primitive = aps5_tess_params[2] != 0u ? aps5_patch % aps5_tess_params[2] : aps5_patch;\n";
        if (layout.readsLocal) text += "    const device aps5_local_record* aps5_inputs = &aps5_local_in[aps5_patch * aps5_tess_params[0]];\n";
        if (layout.writesControl || layout.readsControl) text += "    device aps5_control_record* aps5_outputs = &aps5_control_out[aps5_patch * APS5_TESS_OUTPUT_POINTS];\n";
        if (ownerReturns) text += "    if (!aps5_owner) return;\n";
        break;
    case Stage::Evaluation:
        if (layout.readsControl) text += "    const device aps5_control_record* aps5_points = &aps5_control_in[aps5_patch_id * APS5_TESS_OUTPUT_POINTS];\n";
        break;
    default: break;
    }
    return text;
}

std::string Builtin(const Layout& layout, StageInputKind kind, std::uint32_t component) {
    switch (layout.stage) {
    case Stage::Local:
        if (kind == StageInputKind::VertexIndex) return "aps5_vertex_id";
        if (kind == StageInputKind::InstanceIndex) return "aps5_instance_id";
        if (kind == StageInputKind::BaseInstance) return "aps5_base_instance";
        break;
    case Stage::Control:
        if (kind == StageInputKind::InvocationId) return "aps5_point";
        if (kind == StageInputKind::PrimitiveId) return "aps5_primitive";
        break;
    case Stage::Evaluation:
        if (kind == StageInputKind::TessCoord) {
            if (component > 2u) throw std::runtime_error("MSL emitter: tessellation coordinate component out of range");
            if (component == 2u && layout.tess.domain == 2u) return "0u";
            return std::string("as_type<uint>(aps5_tess_coord.") + "xyz"[component] + ")";
        }
        if (kind == StageInputKind::PrimitiveId) return "(aps5_tess_params[2] != 0u ? aps5_patch_id % aps5_tess_params[2] : aps5_patch_id)";
        break;
    default: break;
    }
    throw MslNotYet("builtin " + Decimal(static_cast<std::uint32_t>(kind)) + " in a " + StageName(layout.stage) + " function");
}

std::string Access(const Layout& layout, const IrValue& instruction, const std::function<std::string(const IrValue&)>& name) {
    const auto kind = KindOf(instruction);
    const bool read = Reads(instruction);
    const auto expect = [&](Stage stage, bool reading) {
        if (layout.stage != stage || read != reading) throw std::runtime_error(std::string("MSL emitter: a tessellation attribute of kind ") + Decimal(static_cast<std::uint32_t>(kind)) + " in a " + StageName(layout.stage) + " function");
    };
    switch (kind) {
    case TessellationAttribute::InstanceOutput:
        expect(Stage::Local, false);
        return "aps5_record.instance";
    case TessellationAttribute::InstanceInput:
        expect(Stage::Control, true);
        return "aps5_inputs[0].instance";
    case TessellationAttribute::LocalOutput: expect(Stage::Local, false); break;
    case TessellationAttribute::ControlInput: expect(Stage::Control, true); break;
    case TessellationAttribute::ControlOutput:
    case TessellationAttribute::PatchOutput:
        if (layout.stage != Stage::Control) expect(Stage::Control, read);
        break;
    case TessellationAttribute::EvaluationInput:
    case TessellationAttribute::PatchInput: expect(Stage::Evaluation, true); break;
    default: throw MslNotYet("tessellation attribute of kind " + Decimal(static_cast<std::uint32_t>(kind)));
    }
    const bool patch = kind == TessellationAttribute::PatchOutput || kind == TessellationAttribute::PatchInput;
    const bool local = kind == TessellationAttribute::LocalOutput || kind == TessellationAttribute::ControlInput;
    const auto stride = patch ? layout.patchStride : local ? layout.localStride : layout.controlStride;
    if (stride == 0u) throw std::runtime_error("MSL emitter: a tessellation record access without a stride");
    std::string record;
    std::uint32_t points = 0;
    switch (kind) {
    case TessellationAttribute::LocalOutput: record = "aps5_record"; break;
    case TessellationAttribute::ControlInput: record = "aps5_inputs"; points = layout.tess.inputControlPoints; break;
    case TessellationAttribute::ControlOutput: record = "aps5_outputs"; points = layout.tess.outputControlPoints; break;
    case TessellationAttribute::EvaluationInput: record = "aps5_points"; points = layout.tess.outputControlPoints; break;
    case TessellationAttribute::PatchOutput: record = "aps5_patch_out[aps5_patch]"; break;
    case TessellationAttribute::PatchInput: record = "aps5_patch_in[aps5_patch_id]"; break;
    default: break;
    }
    const bool own = kind == TessellationAttribute::ControlOutput && !read;
    const bool clamped = kind == TessellationAttribute::ControlInput || kind == TessellationAttribute::EvaluationInput || (kind == TessellationAttribute::ControlOutput && read);
    const auto inPatch = [&](const std::string& vertex) { return clamped ? "min(" + vertex + ", " + Unsigned(points - 1u) + ")" : vertex; };
    const auto element = [&](const std::string& vertex, const std::string& vector, const std::string& component) {
        const auto prefix = kind == TessellationAttribute::LocalOutput || patch ? record : record + "[" + (own ? std::string("aps5_point") : vertex) + "]";
        return prefix + ".a[" + vector + "][" + component + "]";
    };
    const IrValue* address = instruction.Argument(1)->Resolve();
    const IrValue* scaled = address->Opcode() == IrOpcode::IAdd32 ? address->Argument(0)->Resolve() : nullptr;
    const bool indexed = kind == TessellationAttribute::ControlInput || (kind == TessellationAttribute::ControlOutput && read);
    if (indexed && scaled != nullptr && address->Argument(1)->Resolve()->HasImmediate() && scaled->Opcode() == IrOpcode::IMul32 && scaled->Argument(1)->Resolve()->HasImmediate() && scaled->Argument(1)->Resolve()->ImmediateU32() == stride) {
        const auto constant = address->Argument(1)->Resolve()->ImmediateU32();
        const auto vertex = inPatch("(" + name(*scaled->Argument(0)->Resolve()) + " + " + Unsigned(constant / stride) + ")");
        return element(vertex, Unsigned(constant % stride / 16u), Unsigned(constant % stride % 16u / 4u));
    }
    if (address->HasImmediate()) {
        const auto value = address->ImmediateU32();
        const auto offset = patch ? value : value % stride;
        const auto vertex = clamped ? std::min(value / stride, points - 1u) : value / stride;
        return element(Unsigned(vertex), Unsigned(offset >> 4u), Unsigned((offset >> 2u) & 3u));
    }
    const auto bytes = name(*address);
    const auto offset = patch ? bytes : "(" + bytes + " % " + Unsigned(stride) + ")";
    return element(inPatch("(" + bytes + " / " + Unsigned(stride) + ")"), "(" + offset + " >> 4u)", "((" + offset + " >> 2u) & 3u)");
}

std::string FactorStore(const Layout& layout, const IrValue& instruction, const std::string& bits) {
    if (layout.stage != Stage::Control || Reads(instruction)) throw std::runtime_error("MSL emitter: tessellation factors outside a control function");
    if (!instruction.Argument(1)->Resolve()->HasImmediate()) throw MslNotYet("tessellation factor with a computed index");
    const auto index = instruction.Argument(1)->Resolve()->ImmediateU32() / 4u;
    const auto outer = OuterFactors(layout);
    if (index >= outer + InnerFactors(layout)) throw std::runtime_error("MSL emitter: tessellation factor index out of range");
    if (index < outer) return "aps5_factor_out[aps5_patch].edge[" + Unsigned(index) + "] = aps5_tess_outer(" + bits + ", aps5_push);";
    return "aps5_factor_out[aps5_patch].inside[" + Unsigned(index - outer) + "] = aps5_tess_inner(" + bits + ", aps5_push);";
}

}
