#include "EmitterSupport/BarrierFlow.hpp"
#include "EmitterSupport/ProgramRequirements.hpp"
#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <utility>

namespace ShaderRecompiler {
namespace {

static_assert(static_cast<unsigned>(IrOpcode::Count) == 497u, "BarrierFlow must class every new opcode");

enum class LaneClass { Same, Collective, SelectedLane, Operands, MemoryRead, PerLane };

LaneClass ClassOf(const IrProgram& program, const IrValue& value) {
    const auto opcode = value.Opcode();
    switch (opcode) {
    case IrOpcode::GetUserData:
    case IrOpcode::GetShaderBase:
    case IrOpcode::MeshDrawParameter:
        return LaneClass::Same;
    case IrOpcode::ReadConst:
    case IrOpcode::ImageQueryDimensions:
        return LaneClass::Operands;
    case IrOpcode::Ballot:
    case IrOpcode::ReadFirstLane:
        return LaneClass::Collective;
    case IrOpcode::ReadLane:
        return LaneClass::SelectedLane;
    case IrOpcode::ReadConstBuffer:
        return LaneClass::MemoryRead;
    case IrOpcode::GetBuiltin: {
        const auto* kind = value.Argument(0)->Resolve();
        return kind->HasImmediate() && static_cast<StageInputKind>(kind->ImmediateU32()) == StageInputKind::WorkgroupId ? LaneClass::Same : LaneClass::PerLane;
    }
    case IrOpcode::GetRegister:
    case IrOpcode::GetThreadBitScalarRegister:
    case IrOpcode::GetScalarMaskTag:
    case IrOpcode::GetScalarRegister:
    case IrOpcode::GetVectorRegister:
    case IrOpcode::GetGotoVariable:
    case IrOpcode::GetScc:
    case IrOpcode::GetExec:
    case IrOpcode::GetExecLo:
    case IrOpcode::GetExecHi:
    case IrOpcode::GetVcc:
    case IrOpcode::GetVccLo:
    case IrOpcode::GetVccHi:
    case IrOpcode::GetM0:
    case IrOpcode::LoadBuffer:
    case IrOpcode::LoadImage:
    case IrOpcode::ImageSampleImplicitLod:
    case IrOpcode::ImageSampleExplicitLod:
    case IrOpcode::LoadShared:
    case IrOpcode::ShaderClock:
    case IrOpcode::RealtimeClock:
    case IrOpcode::MeshArgument:
    case IrOpcode::MeshRestartStart:
    case IrOpcode::MeshAllocate:
    case IrOpcode::MeshCapturedWord:
    case IrOpcode::TessellationBase:
    case IrOpcode::GetTessellationAttribute:
    case IrOpcode::LoadVectorWindow:
    case IrOpcode::LoadSplitState:
    case IrOpcode::DppMoveU32:
    case IrOpcode::DppUpdateU32:
    case IrOpcode::LaneId:
    case IrOpcode::WriteLane:
    case IrOpcode::Permlane16U32:
    case IrOpcode::BpermuteU32:
    case IrOpcode::PermuteU32:
    case IrOpcode::HalfSwapU32:
    case IrOpcode::SwizzleU32:
    case IrOpcode::DataAppend:
    case IrOpcode::DataConsume:
    case IrOpcode::DataOrderedCount:
    case IrOpcode::DataOrderedSwap:
    case IrOpcode::ImageQueryLod:
    case IrOpcode::ImageBvhIntersectRay:
    case IrOpcode::GetAttribute:
    case IrOpcode::GetInterpolationParameter:
    case IrOpcode::GetInterpolationParameterF16:
    case IrOpcode::InterpolateHostP1:
    case IrOpcode::InterpolateHostP2:
    case IrOpcode::FPInterpolateF32:
    case IrOpcode::FPInterpolateF16:
        return LaneClass::PerLane;
    default:
        break;
    }
    const auto address = AddressOpcodeInfoOf(opcode).access;
    if (address == AddressAccess::Read) {
        const auto index = value.Flags<MemoryFlags>().index;
        const auto& memory = program.Resources().memoryInfo;
        if (index < memory.size() && memory[index].kind == ResourceKind::ScalarAddress) return LaneClass::MemoryRead;
    }
    if (address != AddressAccess::None || BufferAccessOf(opcode) != BufferAccess::None || SharedAccessOf(opcode) != SharedAccess::None || ImageOpcodeInfoOf(opcode).access != ImageAccess::None) return LaneClass::PerLane;
    return IrOpcodeHasSideEffects(opcode) ? LaneClass::PerLane : LaneClass::Operands;
}

bool WritesBuffers(const IrValue& value) {
    const auto buffer = BufferAccessOf(value.Opcode());
    const auto address = AddressOpcodeInfoOf(value.Opcode()).access;
    return (buffer != BufferAccess::None && buffer != BufferAccess::Read) || (address != AddressAccess::None && address != AddressAccess::Read);
}

std::string Pc(const BlockInfo& info) {
    char text[16];
    std::snprintf(text, sizeof(text), "0x%x", info.startPc);
    return text;
}

}

BarrierFlow::BarrierFlow(const IrProgram& program, BarrierScope scope, ScalarBranches branches) : program(program), scope(scope), branches(branches) {
    const auto& order = program.BlockOrder();
    if (order.size() != program.Metadata().blockInfo.size()) throw std::runtime_error("barrier flow: block order and block info disagree");
    exit = order.size();
    for (std::size_t block = 0; block < exit; ++block) {
        indices.emplace(order[block], block);
        for (const IrValue* value : order[block]->Instructions()) {
            if (writer == nullptr && WritesBuffers(*value)) writer = value;
        }
    }
    decided.resize(exit);
    joins.resize(exit + 1u);
    split.resize(exit);
    BuildFlow();
    for (bool changed = true; changed;) {
        changed = false;
        for (std::size_t block = 0; block < exit; ++block) {
            changed = Visit(block) || changed;
            changed = Split(block) || changed;
        }
    }
}

std::optional<std::string> BarrierFlow::Divergent(const IrBlock& block) const {
    const auto found = indices.find(&block);
    if (found == indices.end()) throw std::runtime_error("barrier flow: a block outside the program");
    const auto& reason = decided[found->second];
    if (reason.empty()) return std::nullopt;
    return "the block at " + Pc(program.Metadata().blockInfo[found->second]) + " is reached by only some lanes: " + reason;
}

bool BarrierFlow::ConditionDiffers(const IrBlock& block) const {
    const auto index = indices.at(&block);
    const auto& info = program.Metadata().blockInfo[index];
    return successors[index].size() > 1u && !IsWaveMaskBranch(info.terminator.condition) && Differs(info.condition);
}

void BarrierFlow::BuildFlow() {
    const auto& infos = program.Metadata().blockInfo;
    std::unordered_map<std::uint32_t, std::size_t> ids;
    for (std::size_t block = 0; block < exit; ++block) ids.emplace(infos[block].id, block);
    successors.resize(exit + 1u);
    std::vector<std::vector<std::size_t>> predecessors(exit + 1u);
    for (std::size_t block = 0; block < exit; ++block) {
        const auto& term = infos[block].terminator;
        const auto add = [&](std::uint32_t id) {
            const auto found = ids.find(id);
            if (found == ids.end()) throw std::runtime_error("barrier flow: a branch to a missing block");
            if (std::ranges::find(successors[block], found->second) == successors[block].end()) successors[block].push_back(found->second);
        };
        if (term.kind == TerminatorKind::Return) successors[block].push_back(exit);
        else if (term.kind == TerminatorKind::Branch) add(term.trueBlock);
        else if (term.kind == TerminatorKind::ConditionalBranch) {
            add(term.trueBlock);
            add(term.falseBlock);
        } else throw std::runtime_error("barrier flow: an indirect or unsupported branch");
        for (const auto next : successors[block]) predecessors[next].push_back(block);
    }
    std::vector<std::size_t> postorder;
    std::vector<bool> seen(exit + 1u);
    std::vector<std::pair<std::size_t, std::size_t>> stack{{exit, 0u}};
    seen[exit] = true;
    while (!stack.empty()) {
        const auto node = stack.back().first;
        if (stack.back().second == predecessors[node].size()) {
            postorder.push_back(node);
            stack.pop_back();
            continue;
        }
        const auto next = predecessors[node][stack.back().second++];
        if (seen[next]) continue;
        seen[next] = true;
        stack.emplace_back(next, 0u);
    }
    const auto unknown = exit + 1u;
    std::vector<std::size_t> rank(exit + 1u);
    for (std::size_t position = 0; position < postorder.size(); ++position) rank[postorder[position]] = position;
    meets.assign(exit + 1u, unknown);
    meets[exit] = exit;
    for (bool changed = true; changed;) {
        changed = false;
        for (std::size_t position = postorder.size() - 1u; position-- > 0u;) {
            const auto node = postorder[position];
            auto meet = unknown;
            for (auto next : successors[node]) {
                if (meets[next] == unknown) continue;
                if (meet == unknown) {
                    meet = next;
                    continue;
                }
                while (meet != next) {
                    while (rank[meet] < rank[next]) meet = meets[meet];
                    while (rank[next] < rank[meet]) next = meets[next];
                }
            }
            if (meet != meets[node]) {
                meets[node] = meet;
                changed = true;
            }
        }
    }
}

std::size_t BarrierFlow::Meet(std::size_t block) const {
    return std::min(meets[block], exit);
}

bool BarrierFlow::Differs(const IrValue* value) const {
    const auto* resolved = value->Resolve();
    return !resolved->HasImmediate() && differing.contains(resolved);
}

std::string BarrierFlow::Root(const IrValue* value) const {
    return differing.at(value->Resolve());
}

std::string BarrierFlow::OwnReason(const IrValue& value) const {
    const auto name = std::string(IrOpcodeName(value.Opcode()));
    switch (ClassOf(program, value)) {
    case LaneClass::PerLane: return name;
    case LaneClass::Collective: return scope == BarrierScope::Workgroup ? name + ", equal within one subgroup only" : std::string();
    case LaneClass::SelectedLane:
        if (scope == BarrierScope::Workgroup) return name + ", equal within one subgroup only";
        return Differs(value.Argument(1)) ? name + " of a lane that differs" : std::string();
    case LaneClass::MemoryRead:
        if (writer != nullptr) return name + " of memory " + std::string(IrOpcodeName(writer->Opcode())) + " may write";
        break;
    case LaneClass::Operands: break;
    case LaneClass::Same: return {};
    }
    for (std::size_t index = 0; index < value.ArgumentCount(); ++index) {
        if (value.Argument(index) != nullptr && Differs(value.Argument(index))) return Root(value.Argument(index));
    }
    return {};
}

bool BarrierFlow::Visit(std::size_t block) {
    bool changed = false;
    for (const IrValue* value : program.BlockOrder()[block]->Instructions()) {
        if (value->Type() == IrType::Void || differing.contains(value)) continue;
        std::string reason;
        if (!decided[block].empty()) reason = std::string(IrOpcodeName(value->Opcode())) + " in divergent flow";
        else if (value->IsPhi() && joins[block]) reason = "a Phi where divergent flow meets";
        else if (value->IsPhi()) {
            for (std::size_t index = 0; index < value->ArgumentCount() && reason.empty(); ++index) {
                if (Differs(value->Argument(index))) reason = Root(value->Argument(index));
            }
        } else reason = OwnReason(*value);
        if (reason.empty()) continue;
        differing.emplace(value, std::move(reason));
        changed = true;
    }
    return changed;
}

bool BarrierFlow::Split(std::size_t block) {
    const auto& info = program.Metadata().blockInfo[block];
    if (split[block] || successors[block].size() < 2u) return false;
    if (info.condition == nullptr) throw std::runtime_error("barrier flow: a conditional branch without a condition");
    std::string root;
    if (IsWaveMaskBranch(info.terminator.condition)) {
        if (scope == BarrierScope::Workgroup && !info.condition->Resolve()->HasImmediate()) root = "a vote, equal within one subgroup only";
    } else if (Differs(info.condition) && (branches == ScalarBranches::PerLane || scope == BarrierScope::Workgroup)) root = Root(info.condition);
    if (root.empty() && !decided[block].empty()) root = "divergent flow";
    if (root.empty()) return false;
    split[block] = true;
    const auto reason = "the branch at the end of the block at " + Pc(info) + " depends on " + root;
    const auto between = [&](std::size_t meet) {
        std::vector<bool> seen(exit + 1u);
        std::vector<std::size_t> pending(successors[block]);
        while (!pending.empty()) {
            const auto node = pending.back();
            pending.pop_back();
            if (node == meet || node == exit || seen[node]) continue;
            seen[node] = true;
            pending.insert(pending.end(), successors[node].begin(), successors[node].end());
        }
        return seen;
    };
    auto meet = Meet(block);
    auto inside = between(meet);
    for (std::size_t node = 0; node < exit; ++node) {
        if (!inside[node] || meets[node] <= exit) continue;
        meet = exit;
        inside = between(exit);
        break;
    }
    joins[meet] = true;
    for (std::size_t node = 0; node < exit; ++node) {
        if (inside[node] && decided[node].empty()) decided[node] = reason;
    }
    return true;
}

}
