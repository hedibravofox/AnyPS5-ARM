#include "LifterImpl.hpp"

#include <array>
#include <cstring>
#include <map>
#include <set>
#include <vector>

namespace Translator {

std::uint16_t WrittenRegisters(const Instruction& instruction) {
    if (instruction.id == X86_INS_SYSCALL) return 0xffff;
    auto written = instruction.implicitWrites;
    if (instruction.id == X86_INS_CMP || instruction.id == X86_INS_TEST) return written;
    for (unsigned index = 0; index < instruction.x86.op_count; ++index) {
        const auto& operand = instruction.Op(index);
        if (operand.type != X86_OP_REG || operand.access == CS_AC_READ) continue;
        if (const auto reg = RegisterOf(operand.reg); reg.kind == Register::Gpr) written |= static_cast<std::uint16_t>(1u << reg.index);
    }
    return written;
}

namespace {

struct Value {
    enum Kind { Unknown, Address, Entry, Target } kind = Unknown;
    std::uint64_t address = 0;
    std::uint64_t table = 0;
    unsigned id = 0;
};

struct Comparison {
    unsigned id;
    std::uint64_t immediate;
};

constexpr std::uint64_t MaxEntries = 4096;
constexpr std::size_t MaxPath = 512;

bool IsGpr(const cs_x86_op& operand, unsigned bits) {
    if (operand.type != X86_OP_REG) return false;
    const auto reg = RegisterOf(operand.reg);
    return reg.kind == Register::Gpr && reg.bits == bits && reg.shift == 0;
}

bool FixesHighHalf(const Instruction& instruction, unsigned reg) {
    if ((instruction.implicitWrites >> reg & 1) != 0 || instruction.id == X86_INS_BSF || instruction.id == X86_INS_BSR || instruction.id == X86_INS_SYSCALL) return false;
    if (instruction.id == X86_INS_MOVSXD && IsGpr(instruction.Op(0), 64)) return true;
    bool clears = false;
    for (unsigned index = 0; index < instruction.x86.op_count; ++index) {
        const auto& operand = instruction.Op(index);
        if (operand.type != X86_OP_REG || operand.access == CS_AC_READ) continue;
        const auto written = RegisterOf(operand.reg);
        if (written.kind != Register::Gpr || written.index != reg) continue;
        if (written.bits != 32) return false;
        clears = true;
    }
    return clears;
}

std::optional<std::uint64_t> TakenAddress(const Instruction& instruction) {
    if (instruction.id != X86_INS_LEA || !IsGpr(instruction.Op(0), 64)) return std::nullopt;
    const auto& memory = instruction.Op(1).mem;
    if (memory.base != X86_REG_RIP || memory.index != X86_REG_INVALID) return std::nullopt;
    return instruction.Next() + static_cast<std::uint64_t>(memory.disp);
}

bool KeepsFlags(unsigned id) {
    return id == X86_INS_MOV || id == X86_INS_MOVZX || id == X86_INS_MOVSX || id == X86_INS_MOVSXD || id == X86_INS_LEA || id == X86_INS_JMP || id == X86_INS_NOP || IsConditionalJump(id);
}

}

std::map<std::uint64_t, std::vector<std::uint64_t>> Lifter::Impl::ProvenSwitches(std::uint64_t entry, const std::set<std::uint64_t>& addresses) const {
    std::vector<std::uint64_t> indirect;
    for (const auto address : addresses) {
        const auto& instruction = Decode(address);
        if (instruction.id == X86_INS_JMP && !instruction.DirectTarget()) indirect.push_back(address);
    }
    if (indirect.empty()) return {};
    std::set<std::uint64_t> reachedIndirectly;
    if (const auto found = tableTargets.find(entry); found != tableTargets.end()) reachedIndirectly = found->second;
    std::map<std::uint64_t, std::vector<std::uint64_t>> sources;
    for (const auto address : addresses) {
        const auto& instruction = Decode(address);
        if (instruction.size == 0) continue;
        if (const auto target = instruction.DirectTarget(); target && (instruction.id == X86_INS_JMP || IsConditionalJump(instruction.id))) sources[*target].push_back(address);
        if (!EndsPath(instruction.id)) sources[instruction.Next()].push_back(address);
    }
    const bool hasLandingPads = landingPadFunctions.count(entry) != 0;

    auto everyWriteBefore = [&](std::uint64_t head, unsigned reg, const auto& accept) {
        std::set<std::uint64_t> visited;
        std::vector<std::uint64_t> work{head};
        while (!work.empty()) {
            const auto at = work.back();
            work.pop_back();
            if (!visited.insert(at).second) continue;
            if (at == entry) return false;
            std::vector<std::uint64_t> before;
            if (const auto found = sources.find(at); found != sources.end()) before = found->second;
            if (reachedIndirectly.count(at) != 0) {
                if (hasLandingPads) return false;
                before.insert(before.end(), indirect.begin(), indirect.end());
            }
            for (const auto source : before) {
                const auto& instruction = Decode(source);
                const bool calleeSaved = reg == Rbx || reg == Rbp || reg >= R12;
                if (instruction.id == X86_INS_CALL && !calleeSaved) return false;
                if ((WrittenRegisters(instruction) >> reg & 1) == 0) {
                    work.push_back(source);
                    continue;
                }
                if (!accept(instruction)) return false;
            }
        }
        return true;
    };
    auto hoistedAddress = [&](std::uint64_t head, unsigned reg) -> std::optional<std::uint64_t> {
        std::optional<std::uint64_t> value;
        const bool same = everyWriteBefore(head, reg, [&](const Instruction& instruction) {
            const auto taken = TakenAddress(instruction);
            if (!taken || (value && *value != *taken)) return false;
            value = taken;
            return true;
        });
        return same ? value : std::nullopt;
    };

    auto prove = [&](std::uint64_t jump) -> std::vector<std::uint64_t> {
        if (!IsGpr(Decode(jump).Op(0), 64)) return {};
        std::vector<std::uint64_t> path{jump};
        std::set<std::uint64_t> visited{jump};
        while (path.size() < MaxPath) {
            const auto head = path.back();
            if (head == entry || reachedIndirectly.count(head) != 0) break;
            const auto found = sources.find(head);
            if (found == sources.end() || found->second.size() != 1 || !visited.insert(found->second.front()).second) break;
            path.push_back(found->second.front());
        }
        std::reverse(path.begin(), path.end());

        std::vector<unsigned> widths;
        std::map<std::pair<unsigned, unsigned>, unsigned> narrowed;
        std::map<unsigned, std::uint64_t> counts;
        auto fresh = [&](unsigned width) {
            widths.push_back(width);
            return Value{Value::Unknown, 0, 0, static_cast<unsigned>(widths.size() - 1)};
        };
        std::array<Value, 16> registers;
        for (auto& value : registers) value = fresh(64);
        auto narrow = [&](unsigned id, unsigned bits) {
            if (widths[id] <= bits) return id;
            const auto [found, added] = narrowed.try_emplace({id, bits}, 0);
            if (added) found->second = fresh(bits).id;
            return found->second;
        };
        auto bound = [&](unsigned id, std::uint64_t count) {
            const auto [found, added] = counts.try_emplace(id, count);
            if (!added) found->second = std::min(found->second, count);
        };
        auto addressOf = [&](const Value& value) -> std::optional<std::uint64_t> {
            if (value.kind == Value::Address) return value.address;
            if (value.kind == Value::Unknown && value.id < registers.size()) return hoistedAddress(path.front(), value.id);
            return std::nullopt;
        };
        auto sum = [&](const Value& left, const Value& right) {
            const auto& loaded = left.kind == Value::Entry ? left : right;
            const auto& other = left.kind == Value::Entry ? right : left;
            if (loaded.kind != Value::Entry) return fresh(64);
            const auto base = addressOf(other);
            return base ? Value{Value::Target, *base, loaded.table, loaded.id} : fresh(64);
        };
        std::optional<Comparison> comparison;

        for (std::size_t at = 0; at + 1 < path.size(); ++at) {
            const auto& instruction = Decode(path[at]);
            const auto& x86 = instruction.x86;
            const auto id = instruction.id;
            if (IsConditionalJump(id) && instruction.implicitWrites == 0) {
                const auto target = instruction.DirectTarget();
                if (!comparison || !target || *target == instruction.Next()) continue;
                const bool taken = path[at + 1] == *target;
                if (taken ? id == X86_INS_JBE : id == X86_INS_JA) bound(comparison->id, comparison->immediate + 1);
                if (taken ? id == X86_INS_JB : id == X86_INS_JAE) bound(comparison->id, comparison->immediate);
                continue;
            }
            std::optional<Value> result;
            std::optional<Comparison> compared;
            if (x86.op_count == 2 && x86.operands[0].type == X86_OP_REG) {
                const auto& to = x86.operands[0];
                const auto& from = x86.operands[1];
                const auto target = RegisterOf(to.reg);
                const bool wide = IsGpr(to, 64);
                const bool clears = wide || IsGpr(to, 32);
                auto& held = registers[target.kind == Register::Gpr ? target.index : 0];
                auto source = [&]() -> const Value& { return registers[RegisterOf(from.reg).index]; };
                auto narrowSource = [&](unsigned bits) { return source().kind == Value::Unknown ? Value{Value::Unknown, 0, 0, narrow(source().id, bits)} : fresh(bits); };
                if (id == X86_INS_MOV && wide && IsGpr(from, 64)) result = source();
                else if (id == X86_INS_MOV && IsGpr(to, 32) && IsGpr(from, 32)) result = narrowSource(32);
                else if (id == X86_INS_MOVZX && clears && (IsGpr(from, 8) || IsGpr(from, 16))) result = narrowSource(RegisterOf(from.reg).bits);
                else if (id == X86_INS_MOVSXD && wide && IsGpr(from, 32)) result = narrowSource(32);
                else if (id == X86_INS_MOVSXD && wide && from.type == X86_OP_MEM && from.mem.segment == X86_REG_INVALID && from.mem.scale == 4) {
                    const auto base = RegisterOf(from.mem.base), index = RegisterOf(from.mem.index);
                    if (base.kind == Register::Gpr && base.bits == 64 && index.kind == Register::Gpr && index.bits == 64 && registers[index.index].kind == Value::Unknown) {
                        if (const auto table = addressOf(registers[base.index])) result = Value{Value::Entry, 0, *table + static_cast<std::uint64_t>(from.mem.disp), registers[index.index].id};
                    }
                } else if (id == X86_INS_LEA && wide) {
                    const auto base = RegisterOf(from.mem.base), index = RegisterOf(from.mem.index);
                    if (const auto taken = TakenAddress(instruction)) result = Value{Value::Address, *taken, 0, 0};
                    else if (base.kind == Register::Gpr && base.bits == 64 && index.kind == Register::Gpr && index.bits == 64 && from.mem.scale == 1 && from.mem.disp == 0) result = sum(registers[base.index], registers[index.index]);
                } else if (id == X86_INS_ADD && wide && IsGpr(from, 64)) {
                    result = sum(held, source());
                } else if (id == X86_INS_AND && clears && from.type == X86_OP_IMM && from.imm >= 0 && static_cast<std::uint64_t>(from.imm) < MaxEntries && (from.imm & (from.imm + 1)) == 0) {
                    result = fresh(32);
                    bound(result->id, static_cast<std::uint64_t>(from.imm) + 1);
                } else if (id == X86_INS_CMP && from.type == X86_OP_IMM && from.imm >= 0 && target.kind == Register::Gpr && target.shift == 0 && held.kind == Value::Unknown) {
                    compared = Comparison{narrow(held.id, target.bits), static_cast<std::uint64_t>(from.imm)};
                }
            }
            const auto written = id == X86_INS_CALL ? std::uint16_t{0xffff} : WrittenRegisters(instruction);
            for (unsigned reg = 0; reg < registers.size(); ++reg) {
                if ((written >> reg & 1) != 0) registers[reg] = fresh(id != X86_INS_CALL && FixesHighHalf(instruction, reg) ? 32 : 64);
            }
            if (result) registers[RegisterOf(x86.operands[0].reg).index] = *result;
            if (compared) comparison = compared;
            else if (!KeepsFlags(id)) comparison.reset();
        }

        const auto& destination = registers[RegisterOf(Decode(jump).Op(0).reg).index];
        if (destination.kind != Value::Target) return {};
        auto count = counts.find(destination.id);
        if (count == counts.end() && destination.id < registers.size() && everyWriteBefore(path.front(), destination.id, [&](const Instruction& instruction) { return FixesHighHalf(instruction, destination.id); }))
            count = counts.find(narrow(destination.id, 32));
        if (count == counts.end() || count->second == 0 || count->second > MaxEntries) return {};
        if (!elf.InReadOnly(destination.table, count->second * 4)) return {};
        std::set<std::uint64_t> targets;
        for (std::uint64_t index = 0; index < count->second; ++index) {
            const auto* slot = elf.At(destination.table + index * 4, 4);
            if (slot == nullptr) return {};
            std::int32_t offset;
            std::memcpy(&offset, slot, 4);
            const auto target = destination.address + static_cast<std::uint64_t>(static_cast<std::int64_t>(offset));
            if (addresses.count(target) == 0) return {};
            targets.insert(target);
        }
        return {targets.begin(), targets.end()};
    };

    std::map<std::uint64_t, std::vector<std::uint64_t>> proven;
    for (const auto jump : indirect) {
        if (auto targets = prove(jump); !targets.empty()) proven.emplace(jump, std::move(targets));
    }
    return proven;
}

std::vector<std::uint64_t> Lifter::Impl::UnmatchedTables(std::uint64_t entry, const std::set<std::uint64_t>& addresses) const {
    const auto range = unwindRanges.find(entry);
    if (range == unwindRanges.end()) return {};
    std::set<std::uint64_t> tables;
    for (const auto address : addresses) {
        if (const auto taken = TakenAddress(Decode(address)); taken && (*taken & 3) == 0 && elf.InReadOnly(*taken, 8)) tables.insert(*taken);
    }
    const auto known = tableTargets.find(entry);
    std::vector<std::uint64_t> unmatched;
    for (const auto table : tables) {
        bool inFunction = true, matched = known != tableTargets.end();
        for (unsigned index = 0; index < 2 && inFunction; ++index) {
            std::int32_t offset;
            std::memcpy(&offset, elf.At(table + index * 4, 4), 4);
            const auto target = table + static_cast<std::uint64_t>(static_cast<std::int64_t>(offset));
            inFunction = target > entry && target < range->second;
            matched = matched && known->second.count(target) != 0;
        }
        if (inFunction && !matched) unmatched.push_back(table);
    }
    return unmatched;
}

}
