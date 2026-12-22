#include <set>
#include "LifterImpl.hpp"

#include <llvm/IR/Verifier.h>
#include <llvm/Support/raw_ostream.h>
#include <fstream>
#include <llvm/IR/GlobalAlias.h>
#include <llvm/Transforms/Utils/ModuleUtils.h>

namespace Translator {

Lifter::Impl::Impl(const Elf& elf, llvm::LLVMContext& context) : elf(elf), context(context), builder(context), imageBegin(elf.ImageBegin()) {
    if (cs_open(CS_ARCH_X86, CS_MODE_64, &capstone) != CS_ERR_OK) throw std::runtime_error("cannot open capstone");
    cs_option(capstone, CS_OPT_DETAIL, CS_OPT_ON);
    static const std::set<std::string> returnsTwice = {"gNQ1V2vfXDE", "sjpkrhugvVI", "aRo9AhFUXcM", "dar03AOn+nM", "EXH1U-UBywI"};
    for (const auto& relocation : elf.Relocations()) {
        if (relocation.type != RelocationGlobDat && relocation.type != RelocationJumpSlot && relocation.type != RelocationAbsolute64) continue;
        if (relocation.symbol == 0 || relocation.symbol >= elf.Symbols().size()) continue;
        const auto& symbol = elf.Symbols()[relocation.symbol];
        if (symbol.section == 0 && returnsTwice.count(symbol.name.substr(0, symbol.name.find('#'))) != 0) returnsTwiceSlots.insert(relocation.offset);
    }
}

std::optional<std::uint64_t> Lifter::Impl::SlotOf(const Instruction& instruction) const {
    if (instruction.x86.op_count != 1 || !instruction.Memory(0)) return std::nullopt;
    const auto& memory = instruction.Op(0).mem;
    if (memory.base != X86_REG_RIP || memory.index != X86_REG_INVALID) return std::nullopt;
    return instruction.Next() + static_cast<std::uint64_t>(memory.disp);
}

bool Lifter::Impl::CallsReturnsTwice(const Instruction& instruction) const {
    if (instruction.id != X86_INS_CALL || returnsTwiceSlots.empty()) return false;
    if (const auto slot = SlotOf(instruction)) return returnsTwiceSlots.count(*slot) != 0;
    const auto target = instruction.DirectTarget();
    if (!target || !elf.InExecutable(*target)) return false;
    const auto& stub = Decode(*target);
    if (stub.id != X86_INS_JMP) return false;
    const auto slot = SlotOf(stub);
    return slot && returnsTwiceSlots.count(*slot) != 0;
}

const Instruction& Lifter::Impl::Decode(std::uint64_t address) const {
    if (const auto found = decoded.find(address); found != decoded.end()) return found->second;
    Instruction instruction;
    instruction.address = address;
    std::size_t available = 15;
    const std::uint8_t* code = nullptr;
    while (available != 0 && (code = elf.At(address, available)) == nullptr) --available;
    if (code != nullptr) {
        cs_insn* insn = cs_malloc(capstone);
        std::uint64_t at = address;
        const std::uint8_t* bytes = code;
        const std::size_t length = available;
        bool decodedOk = cs_disasm_iter(capstone, &code, &available, &at, insn);
        unsigned skipped = 0;
        if (!decodedOk && length > 1 && (bytes[0] == 0xF2 || bytes[0] == 0xF3)) {
            const std::uint8_t* rest = bytes + 1;
            std::size_t restLength = length - 1;
            std::uint64_t restAt = address + 1;
            decodedOk = cs_disasm_iter(capstone, &rest, &restLength, &restAt, insn);
            skipped = 1;
        }
        if (decodedOk) {
            instruction.size = static_cast<std::uint16_t>(insn->size + skipped);
            instruction.id = insn->id;
            instruction.mnemonic = insn->mnemonic;
            instruction.x86 = insn->detail->x86;
            for (unsigned i = 0; i < insn->detail->regs_write_count; ++i) {
                if (const auto reg = RegisterOf(insn->detail->regs_write[i]); reg.kind == Register::Gpr) instruction.implicitWrites |= static_cast<std::uint16_t>(1u << reg.index);
            }
            std::uint8_t repeat = 0;
            unsigned index = 0;
            for (; index < instruction.size; ++index) {
                const auto byte = bytes[index];
                if (byte == 0xF2 || byte == 0xF3) repeat = byte;
                else if (byte != 0xF0 && byte != 0x66 && byte != 0x67 && byte != 0x2E && byte != 0x36 && byte != 0x3E && byte != 0x26 && byte != 0x64 && byte != 0x65) break;
            }
            if (index < instruction.size && (bytes[index] & 0xF0) == 0x40) ++index;
            const bool stringOpcode = index < instruction.size && ((bytes[index] >= 0xA4 && bytes[index] <= 0xA7) || (bytes[index] >= 0xAA && bytes[index] <= 0xAF));
            if (stringOpcode && repeat != 0 && instruction.x86.prefix[0] == 0) instruction.x86.prefix[0] = repeat;
        }
        cs_free(insn, 1);
    }
    return decoded.emplace(address, std::move(instruction)).first->second;
}

// Recursive descent from a function entry. Direct call targets become functions of their own; jump
// targets join this function, except entries of known functions, which are lifted as tail calls.
void Lifter::Impl::Explore(std::uint64_t entry, std::deque<std::uint64_t>& pending) {
    auto& addresses = functions[entry];
    std::uint64_t limit = ~0ull;
    if (trustUnwind || routines.count(entry) != 0) {
        if (const auto found = unwindRanges.find(entry); found != unwindRanges.end() && found->second > entry) limit = found->second;
    }
    auto inside = [&](std::uint64_t address) { return limit == ~0ull || (address >= entry && address < limit); };
    exploreStart = entry;
    exploreEnd = limit;
    auto branchesInto = [&] {
        std::map<std::uint64_t, std::vector<std::uint64_t>> incoming;
        for (const auto address : addresses) {
            const auto& instruction = Decode(address);
            if (instruction.id != X86_INS_JMP && !IsConditionalJump(instruction.id)) continue;
            if (const auto target = instruction.DirectTarget()) incoming[*target].push_back(address);
        }
        if (const auto known = tableTargets.find(entry); known != tableTargets.end()) {
            for (const auto target : known->second) incoming[target].insert(incoming[target].end(), 2, target);
        }
        incoming[entry].insert(incoming[entry].end(), 2, entry);
        return incoming;
    };
    auto lookbackOf = [&](std::uint64_t jumpAddress) {
        constexpr std::size_t MaxLookback = 512;
        constexpr std::size_t MaxThroughMerges = 80;
        std::vector<std::uint64_t> lookback{jumpAddress};
        std::set<std::uint64_t> visited{jumpAddress};
        std::optional<std::map<std::uint64_t, std::vector<std::uint64_t>>> incoming;
        while (lookback.size() < MaxLookback) {
            const auto head = lookback.back();
            std::optional<std::uint64_t> previous;
            if (auto before = addresses.lower_bound(head); before != addresses.begin()) {
                --before;
                const auto& instruction = Decode(*before);
                if (instruction.size != 0 && instruction.Next() == head && !EndsPath(instruction.id)) previous = *before;
            }
            if (!incoming && (!previous || lookback.size() >= MaxThroughMerges)) incoming = branchesInto();
            if (incoming) {
                const auto sources = incoming->find(head);
                const std::size_t count = sources == incoming->end() ? 0 : sources->second.size();
                if (count + (previous ? 1 : 0) != 1) break;
                if (!previous) previous = sources->second.front();
            }
            if (!visited.insert(*previous).second) break;
            lookback.push_back(*previous);
        }
        std::reverse(lookback.begin(), lookback.end());
        return lookback;
    };
    auto isTableJump = [](const Instruction& instruction) {
        return instruction.id == X86_INS_JMP && instruction.x86.op_count == 1 && instruction.Op(0).type == X86_OP_REG;
    };
    std::map<std::uint64_t, std::vector<std::uint64_t>> resolved;
    std::vector<std::uint64_t> work;
    std::vector<std::uint64_t> found;
    auto follow = [&](const auto& targets) {
        for (const auto target : targets) {
            if (!inside(target)) continue;
            tableTargets[entry].insert(target);
            if (addresses.count(target) == 0) work.push_back(target);
        }
    };
    auto walk = [&] {
        while (!work.empty()) {
            auto address = work.back();
            work.pop_back();
            while (inside(address) && addresses.insert(address).second) {
                const auto& instruction = Decode(address);
                if (instruction.size == 0) break;
                if (isTableJump(instruction)) {
                    if (resolved.count(address) == 0) resolved[address] = JumpTable(lookbackOf(address), addresses);
                    follow(resolved[address]);
                }
                const auto target = instruction.DirectTarget();
                const bool internal = target && elf.InExecutable(*target) && functions.count(*target) == 0;
                if (instruction.id == X86_INS_CALL) {
                    if (target && elf.InExecutable(*target)) found.push_back(*target);
                } else if (instruction.id == X86_INS_LEA && instruction.Op(1).mem.base == X86_REG_RIP) {
                    const auto taken = instruction.Next() + static_cast<std::uint64_t>(instruction.Op(1).mem.disp);
                    if (elf.InExecutable(taken) && PlausibleStart(taken)) found.push_back(taken);
                    else if (elf.InExecutable(taken) && inside(taken) && limit != ~0ull) {
                        tableTargets[entry].insert(taken);
                        work.push_back(taken);
                    }
                } else if (instruction.id == X86_INS_JMP || IsConditionalJump(instruction.id)) {
                    if (internal && inside(*target)) work.push_back(*target);
                    else if (internal) found.push_back(*target);
                }
                if (EndsPath(instruction.id)) break;
                address = instruction.Next();
            }
        }
    };
    constexpr unsigned MaxRestarts = 8;
    std::map<std::uint64_t, std::vector<std::uint64_t>> narrowed;
    std::set<std::uint64_t> rejected;
    for (bool settled = false; !settled;) {
        for (unsigned round = 0;; ++round) {
            if (round <= MaxRestarts) {
                addresses.clear();
                tableTargets.erase(entry);
                found.clear();
                work = {entry};
                if (const auto interior = interiorTargets.find(entry); interior != interiorTargets.end()) follow(interior->second);
            }
            walk();
            bool changed = false;
            for (const auto address : std::vector<std::uint64_t>(addresses.begin(), addresses.end())) {
                if (!isTableJump(Decode(address)) || narrowed.count(address) != 0) continue;
                auto targets = JumpTable(lookbackOf(address), addresses);
                auto& known = resolved[address];
                if (targets == known) continue;
                changed = true;
                known = std::move(targets);
                if (round >= MaxRestarts) follow(known);
            }
            if (round < MaxRestarts ? !changed : work.empty()) break;
        }
        settled = true;
        if (std::all_of(resolved.begin(), resolved.end(), [](const auto& table) { return table.second.empty(); })) break;
        const auto proven = ProvenSwitches(entry, addresses);
        for (auto table = narrowed.begin(); table != narrowed.end();) {
            if (const auto now = proven.find(table->first); now != proven.end() && now->second == table->second) {
                ++table;
                continue;
            }
            rejected.insert(table->first);
            resolved.erase(table->first);
            table = narrowed.erase(table);
            settled = false;
        }
        for (const auto& [jump, targets] : proven) {
            auto& known = resolved[jump];
            if (rejected.count(jump) != 0 || known.size() <= targets.size() || !std::includes(known.begin(), known.end(), targets.begin(), targets.end())) continue;
            known = targets;
            narrowed[jump] = targets;
            settled = false;
        }
    }
    if (routines.count(entry) != 0) {
        for (auto address = entry; address < limit;) {
            const auto& instruction = Decode(address);
            if (addresses.count(address) == 0 && instruction.size != 0 && instruction.id != X86_INS_INT3 && instruction.id != X86_INS_NOP) {
                follow(std::vector<std::uint64_t>{address});
                walk();
            }
            address += instruction.size == 0 ? 1 : instruction.size;
        }
    }
    pending.insert(pending.end(), found.begin(), found.end());
}

// The targets of a switch jump table, from the instructions leading to "jmp reg". Clang emits
// position-independent tables as 32-bit offsets from the table:
//     cmp idx, N-1; ja default; lea base, [rip+T]; movsxd t, [base + 4*idx]; add t, base; jmp t
std::vector<std::uint64_t> Lifter::Impl::JumpTable(const std::vector<std::uint64_t>& path, const std::set<std::uint64_t>& function) {
    const auto& jump = Decode(path.back());
    const auto jumpReg = RegisterOf(jump.Op(0).reg).index;
    std::optional<std::uint64_t> table;
    std::optional<std::uint64_t> count;
    bool masked = false;
    unsigned baseReg = ~0u, indexReg = ~0u, offsetReg = jumpReg;
    std::set<unsigned> baseCopies;
    auto tableLea = [&](const Instruction& instruction) -> std::optional<std::uint64_t> {
        const auto& x86 = instruction.x86;
        if (instruction.id != X86_INS_LEA || x86.operands[1].mem.base != X86_REG_RIP) return std::nullopt;
        if (const auto loaded = RegisterOf(x86.operands[0].reg).index; loaded != baseReg && baseCopies.count(loaded) == 0) return std::nullopt;
        const auto address = instruction.Next() + static_cast<std::uint64_t>(x86.operands[1].mem.disp);
        if (elf.InExecutable(address) || elf.At(address, 4) == nullptr) return std::nullopt;
        return address;
    };
    std::size_t first = 0;
    std::size_t loadAt = path.size() - 1;
    for (std::size_t i = path.size() - 1; i-- > first;) {
        const auto& instruction = Decode(path[i]);
        const auto& x86 = instruction.x86;
        if (baseReg == ~0u) {
            if (instruction.id == X86_INS_MOVSXD && x86.op_count == 2 && x86.operands[1].type == X86_OP_MEM && x86.operands[1].mem.scale == 4 &&
                (RegisterOf(x86.operands[0].reg).index == jumpReg || RegisterOf(x86.operands[0].reg).index == offsetReg)) {
                baseReg = RegisterOf(x86.operands[1].mem.base).index;
                indexReg = RegisterOf(x86.operands[1].mem.index).index;
                loadAt = i;
                first = loadAt > 16 ? loadAt - 16 : 0;
                continue;
            }
            const bool writesJump = x86.op_count > 0 && x86.operands[0].type == X86_OP_REG && (x86.operands[0].access & CS_AC_WRITE) != 0 &&
                                    RegisterOf(x86.operands[0].reg).kind == Register::Gpr && RegisterOf(x86.operands[0].reg).index == jumpReg;
            const bool addsBase = instruction.id == X86_INS_ADD && x86.op_count == 2 && x86.operands[1].type == X86_OP_REG;
            if (writesJump && !addsBase) break;
            if (writesJump && addsBase && offsetReg == jumpReg) offsetReg = RegisterOf(x86.operands[1].reg).index;
            continue;
        }
        if (!table) {
            if (const auto found = tableLea(instruction); found && (*found & 3) == 0) table = found;
        }
    }
    if (baseReg != ~0u) {
        std::set<unsigned> aliases{indexReg};
        for (std::size_t i = loadAt; i-- > first && !count && !aliases.empty();) {
            const auto& instruction = Decode(path[i]);
            const auto& x86 = instruction.x86;
            const auto id = instruction.id;
            if (x86.op_count == 0 || x86.operands[0].type != X86_OP_REG) continue;
            const auto target = RegisterOf(x86.operands[0].reg);
            if (target.kind != Register::Gpr || aliases.count(target.index) == 0) continue;
            if (x86.op_count == 2 && x86.operands[1].type == X86_OP_IMM && x86.operands[1].imm >= 0) {
                const auto immediate = static_cast<std::uint64_t>(x86.operands[1].imm);
                if (id == X86_INS_AND && immediate < 4096 && ((immediate + 1) & immediate) == 0) {
                    count = immediate + 1;
                    masked = true;
                    break;
                }
                if (id == X86_INS_CMP) {
                    for (std::size_t after = i + 1; after < loadAt && !count; ++after) {
                        const auto& next = Decode(path[after]);
                        if (!IsConditionalJump(next.id)) break;
                        const auto branch = next.DirectTarget();
                        const bool exits = branch && (*branch < instruction.address || *branch > jump.address);
                        const bool exitsWhenAbove = next.id == X86_INS_JA || next.id == X86_INS_JAE;
                        const bool boundCheck = exitsWhenAbove ? exits : (next.id == X86_INS_JB || next.id == X86_INS_JBE) && !exits;
                        if (boundCheck && (next.id == X86_INS_JA || next.id == X86_INS_JBE)) count = immediate + 1;
                        else if (boundCheck) count = immediate;
                    }
                    continue;
                }
            }
            if (id == X86_INS_CMP || id == X86_INS_TEST || (x86.operands[0].access & CS_AC_WRITE) == 0) continue;
            aliases.erase(target.index);
            if (x86.op_count == 2 && x86.operands[1].type == X86_OP_REG && (id == X86_INS_MOV || id == X86_INS_MOVSXD || id == X86_INS_MOVZX || id == X86_INS_MOVSX) &&
                RegisterOf(x86.operands[1].reg).kind == Register::Gpr)
                aliases.insert(RegisterOf(x86.operands[1].reg).index);
        }
    }
    if (baseReg == ~0u) return {};
    auto entryAt = [&](std::uint64_t base, std::uint64_t index) -> std::optional<std::uint64_t> {
        const auto* slot = elf.At(base + index * 4, 4);
        if (slot == nullptr) return std::nullopt;
        std::int32_t offset;
        std::memcpy(&offset, slot, 4);
        const auto target = base + static_cast<std::uint64_t>(static_cast<std::int64_t>(offset));
        return elf.InExecutable(target) ? std::optional(target) : std::nullopt;
    };
    auto nearJump = [&](std::uint64_t target) {
        if (exploreEnd != ~0ull) return target >= exploreStart && target < exploreEnd;
        return target + 0x10000 >= jump.address && target <= jump.address + 0x10000;
    };
    const bool onPath = table.has_value();
    constexpr std::uint64_t MaxEntries = 4096;
    auto entriesOf = [&](std::uint64_t base) {
        std::uint64_t entries = std::min<std::uint64_t>(count.value_or(MaxEntries), MaxEntries);
        if (count && onPath && !masked) return entries;
        for (const auto address : function) {
            const auto& instruction = Decode(address);
            if (instruction.id != X86_INS_LEA || instruction.x86.operands[1].mem.base != X86_REG_RIP) continue;
            const auto other = instruction.Next() + static_cast<std::uint64_t>(instruction.x86.operands[1].mem.disp);
            if (other > base && (other & 3) == 0 && !elf.InExecutable(other)) entries = std::min(entries, (other - base) / 4);
        }
        return entries;
    };
    std::set<std::uint64_t> tables;
    std::uint64_t from = 0;
    auto takeTables = [&] {
        for (const auto address : function) {
            const auto found = tableLea(Decode(address));
            if (!found || (*found & 3) != 0) continue;
            const bool before = address < jump.address, bestBefore = from < jump.address;
            const bool closer = !table || (before && !bestBefore) || (before == bestBefore && (before ? address > from : address < from));
            if (closer) {
                table = found;
                from = address;
            }
            bool plausible = true;
            const auto entries = count ? entriesOf(*found) : 1;
            for (std::uint64_t i = 0; i < entries && plausible; ++i) {
                const auto target = entryAt(*found, i);
                plausible = target && nearJump(*target);
            }
            if (plausible) tables.insert(*found);
        }
    };
    if (!onPath) takeTables();
    if (!onPath && tables.empty()) {
        for (bool grew = true; grew;) {
            grew = false;
            for (const auto address : function) {
                const auto& instruction = Decode(address);
                const auto& x86 = instruction.x86;
                if (instruction.id != X86_INS_MOV || x86.op_count != 2 || x86.operands[0].type != X86_OP_REG || x86.operands[1].type != X86_OP_REG) continue;
                const auto to = RegisterOf(x86.operands[0].reg), source = RegisterOf(x86.operands[1].reg);
                if (to.kind != Register::Gpr || source.kind != Register::Gpr || to.bits != 64 || source.bits != 64) continue;
                if ((to.index == baseReg || baseCopies.count(to.index) != 0) && source.index != baseReg && baseCopies.insert(source.index).second) grew = true;
            }
        }
        if (!baseCopies.empty()) takeTables();
    }
    if (tables.empty() && table) tables.insert(*table);
    if (std::getenv("APS5_TRANSLATOR_TRACE_TABLES"))
        std::fprintf(stderr, "jump table at %llx: base reg %u index %u tables %zu first %llx count %lld\n", (unsigned long long)jump.address, baseReg, indexReg,
                     tables.size(), (unsigned long long)(tables.empty() ? 0 : *tables.begin()), count ? (long long)*count : -1ll);
    std::set<std::uint64_t> targets;
    for (const auto base : tables) {
        const auto entries = entriesOf(base);
        for (std::uint64_t i = 0; i < entries; ++i) {
            const auto target = entryAt(base, i);
            if (!target || (!count && !nearJump(*target))) break;
            targets.insert(*target);
        }
    }
    return {targets.begin(), targets.end()};
}

llvm::ConstantInt* Lifter::Impl::Const(unsigned bits, std::uint64_t value) {
    return llvm::ConstantInt::get(context, llvm::APInt(bits, bits >= 64 ? value : value & ((1ull << bits) - 1)));
}

llvm::Constant* Lifter::Impl::Host(std::uint64_t vaddr) {
    auto* address = llvm::ConstantExpr::getGetElementPtr(builder.getInt8Ty(), image, builder.getInt64(vaddr - imageBegin));
    return llvm::ConstantExpr::getPtrToInt(address, builder.getInt64Ty());
}

llvm::Value* Lifter::Impl::Resize(llvm::Value* value, unsigned bits, bool isSigned) {
    const auto from = value->getType()->getIntegerBitWidth();
    if (from == bits) return value;
    if (from > bits) return builder.CreateTrunc(value, Int(bits));
    return isSigned ? builder.CreateSExt(value, Int(bits)) : builder.CreateZExt(value, Int(bits));
}

llvm::Value* Lifter::Impl::ReadPart(unsigned index, unsigned bits, unsigned shift) {
    llvm::Value* value = Gpr64(index);
    if (shift != 0) value = builder.CreateLShr(value, shift);
    return Resize(value, bits);
}

// 32-bit writes zero the upper half; 8- and 16-bit writes keep the rest of the register.
void Lifter::Impl::WritePart(unsigned index, unsigned bits, llvm::Value* value, unsigned shift) {
    if (bits >= 32) {
        SetGpr64(index, Resize(value, 64));
        return;
    }
    const auto mask = ~(((1ull << bits) - 1) << shift);
    auto* kept = builder.CreateAnd(Gpr64(index), builder.getInt64(mask));
    auto* placed = builder.CreateShl(Resize(value, 64), shift);
    SetGpr64(index, builder.CreateOr(kept, placed));
}

llvm::Value* Lifter::Impl::ReadRegister(unsigned reg) {
    const auto r = RegisterOf(reg);
    switch (r.kind) {
    case Register::Gpr:
        return ReadPart(r.index, r.bits, r.shift);
    case Register::Vector:
        return builder.CreateLoad(Int(r.bits), Field(StateLayout::Ymm + r.index * 32));
    case Register::Mmx:
        return ReadMmx(r.index);
    default:
        throw Unsupported{std::string("register operand ") + (cs_reg_name(capstone, reg) ? cs_reg_name(capstone, reg) : "?")};
    }
}

// Legacy SSE writes keep bits 128-255 of the ymm register; VEX writes zero them.
void Lifter::Impl::WriteRegister(unsigned reg, llvm::Value* value, bool vex) {
    const auto r = RegisterOf(reg);
    switch (r.kind) {
    case Register::Gpr:
        WritePart(r.index, r.bits, value, r.shift);
        return;
    case Register::Vector:
        builder.CreateStore(Resize(value, r.bits), Field(StateLayout::Ymm + r.index * 32));
        if (vex && r.bits == 128) builder.CreateStore(Const(128, 0), Field(StateLayout::Ymm + r.index * 32 + 16));
        return;
    case Register::Mmx:
        WriteMmx(r.index, Resize(value, 64));
        return;
    default:
        throw Unsupported{std::string("register operand ") + (cs_reg_name(capstone, reg) ? cs_reg_name(capstone, reg) : "?")};
    }
}

llvm::Value* Lifter::Impl::Address(const Instruction& instruction, const x86_op_mem& memory, bool segment) {
    llvm::Value* address = nullptr;
    if (memory.base == X86_REG_RIP) {
        address = Host(instruction.Next() + static_cast<std::uint64_t>(memory.disp));
    } else {
        address = builder.getInt64(static_cast<std::uint64_t>(memory.disp));
        if (memory.base != X86_REG_INVALID) address = builder.CreateAdd(Resize(ReadRegister(memory.base), 64), address);
        if (memory.index != X86_REG_INVALID) {
            auto* index = builder.CreateMul(Resize(ReadRegister(memory.index), 64), builder.getInt64(static_cast<std::uint64_t>(memory.scale)));
            address = builder.CreateAdd(address, index);
        }
        if (instruction.x86.addr_size == 4) address = builder.CreateZExt(builder.CreateTrunc(address, builder.getInt32Ty()), builder.getInt64Ty());
    }
    if (segment && memory.segment == X86_REG_FS) address = builder.CreateAdd(address, builder.CreateLoad(builder.getInt64Ty(), Field(StateLayout::FsBase)));
    if (segment && memory.segment == X86_REG_GS) address = builder.CreateAdd(address, builder.CreateLoad(builder.getInt64Ty(), Field(StateLayout::GsBase)));
    return address;
}

llvm::Value* Lifter::Impl::Read(const Instruction& instruction, unsigned index, unsigned bits) {
    const auto& op = instruction.Op(index);
    if (bits == 0) bits = op.size * 8u;
    switch (op.type) {
    case X86_OP_REG:
        return ReadRegister(op.reg);
    case X86_OP_IMM:
        return Const(bits, static_cast<std::uint64_t>(op.imm));
    case X86_OP_MEM:
        return Load(Int(bits), Address(instruction, op.mem));
    default:
        throw Unsupported{"operand"};
    }
}

void Lifter::Impl::Write(const Instruction& instruction, unsigned index, llvm::Value* value, bool vex) {
    const auto& op = instruction.Op(index);
    switch (op.type) {
    case X86_OP_REG:
        WriteRegister(op.reg, value, vex);
        return;
    case X86_OP_MEM:
        Store(Resize(value, op.size * 8u), Address(instruction, op.mem));
        return;
    default:
        throw Unsupported{"destination operand"};
    }
}

void Lifter::Impl::ResultFlags(llvm::Value* result) {
    SetFlag(Zf, builder.CreateICmpEQ(result, llvm::ConstantInt::get(result->getType(), 0)));
    SetFlag(Sf, SignBit(result));
    auto* parity = builder.CreateUnaryIntrinsic(llvm::Intrinsic::ctpop, Resize(result, 8));
    SetFlag(Pf, builder.CreateICmpEQ(builder.CreateAnd(parity, builder.getInt8(1)), builder.getInt8(0)));
}

void Lifter::Impl::AuxiliaryFlag(llvm::Value* a, llvm::Value* b, llvm::Value* result) {
    auto* mixed = builder.CreateXor(builder.CreateXor(a, b), result);
    SetFlag(Af, builder.CreateTrunc(builder.CreateLShr(Resize(mixed, 8), 4), builder.getInt1Ty()));
}

llvm::Value* Lifter::Impl::Add(llvm::Value* a, llvm::Value* b, llvm::Value* carry) {
    const auto bits = a->getType()->getIntegerBitWidth();
    auto* sum = builder.CreateAdd(builder.CreateAdd(Resize(a, bits * 2), Resize(b, bits * 2)), Resize(carry, bits * 2));
    auto* result = Resize(sum, bits);
    SetFlag(Cf, builder.CreateTrunc(builder.CreateLShr(sum, bits), builder.getInt1Ty()));
    SetFlag(Of, SignBit(builder.CreateAnd(builder.CreateXor(a, result), builder.CreateXor(b, result))));
    AuxiliaryFlag(a, b, result);
    ResultFlags(result);
    return result;
}

llvm::Value* Lifter::Impl::Sub(llvm::Value* a, llvm::Value* b, llvm::Value* borrow) {
    const auto bits = a->getType()->getIntegerBitWidth();
    auto* result = builder.CreateSub(builder.CreateSub(a, b), Resize(borrow, bits));
    SetFlag(Cf, builder.CreateICmpULT(Resize(a, bits * 2), builder.CreateAdd(Resize(b, bits * 2), Resize(borrow, bits * 2))));
    SetFlag(Of, SignBit(builder.CreateAnd(builder.CreateXor(a, b), builder.CreateXor(a, result))));
    AuxiliaryFlag(a, b, result);
    ResultFlags(result);
    return result;
}

llvm::Value* Lifter::Impl::Logic(llvm::Value* result) {
    SetFlag(Cf, builder.getFalse());
    SetFlag(Of, builder.getFalse());
    SetFlag(Af, builder.getFalse());
    ResultFlags(result);
    return result;
}

llvm::Value* Lifter::Impl::Test(Condition condition) {
    switch (condition) {
    case Condition::O: return GetFlag(Of);
    case Condition::No: return builder.CreateNot(GetFlag(Of));
    case Condition::B: return GetFlag(Cf);
    case Condition::Ae: return builder.CreateNot(GetFlag(Cf));
    case Condition::E: return GetFlag(Zf);
    case Condition::Ne: return builder.CreateNot(GetFlag(Zf));
    case Condition::Be: return builder.CreateOr(GetFlag(Cf), GetFlag(Zf));
    case Condition::A: return builder.CreateNot(builder.CreateOr(GetFlag(Cf), GetFlag(Zf)));
    case Condition::S: return GetFlag(Sf);
    case Condition::Ns: return builder.CreateNot(GetFlag(Sf));
    case Condition::P: return GetFlag(Pf);
    case Condition::Np: return builder.CreateNot(GetFlag(Pf));
    case Condition::L: return builder.CreateICmpNE(GetFlag(Sf), GetFlag(Of));
    case Condition::Ge: return builder.CreateICmpEQ(GetFlag(Sf), GetFlag(Of));
    case Condition::Le: return builder.CreateOr(GetFlag(Zf), builder.CreateICmpNE(GetFlag(Sf), GetFlag(Of)));
    case Condition::G: return builder.CreateAnd(builder.CreateNot(GetFlag(Zf)), builder.CreateICmpEQ(GetFlag(Sf), GetFlag(Of)));
    case Condition::RcxZero: return builder.CreateICmpEQ(Gpr64(Rcx), builder.getInt64(0));
    case Condition::EcxZero: return builder.CreateICmpEQ(ReadPart(Rcx, 32), builder.getInt32(0));
    case Condition::None: break;
    }
    throw Unsupported{"condition"};
}

void Lifter::Impl::Push(llvm::Value* value) {
    auto* rsp = builder.CreateSub(Gpr64(Rsp), builder.getInt64(8));
    SetGpr64(Rsp, rsp);
    Store(Resize(value, 64), rsp);
}

llvm::Value* Lifter::Impl::Pop() {
    auto* rsp = Gpr64(Rsp);
    auto* value = Load(builder.getInt64Ty(), rsp);
    SetGpr64(Rsp, builder.CreateAdd(rsp, builder.getInt64(8)));
    return value;
}

// The guest return address goes on the guest stack; the callee's ret pops it. Translated calls nest
// native frames, so guest code that rewrites its return address is not supported.
void Lifter::Impl::CallGuest(std::uint64_t target, std::uint64_t returnAddress) {
    auto* rspAfter = Gpr64(Rsp);
    Push(Host(returnAddress));
    if (const auto found = lifted.find(target); found != lifted.end()) EmitGuestCall(found->second, {state}, rspAfter, returnAddress);
    else EmitGuestCall(callRuntime, {state, Host(target)}, rspAfter, returnAddress);
}

void Lifter::Impl::CallIndirect(llvm::Value* target, std::uint64_t returnAddress) {
    auto* rspAfter = Gpr64(Rsp);
    Push(Host(returnAddress));
    EmitGuestCall(callRuntime, {state, target}, rspAfter, returnAddress);
}

std::optional<std::uint64_t> Lifter::Impl::LandingPadOf(std::uint64_t returnAddress) const {
    const auto sites = callSites.find(currentEntry);
    if (sites == callSites.end()) return std::nullopt;
    const auto address = returnAddress - 1;
    auto after = std::upper_bound(sites->second.begin(), sites->second.end(), address, [](std::uint64_t value, const CallSite& site) { return value < site.begin; });
    if (after == sites->second.begin()) return std::nullopt;
    const auto& site = *std::prev(after);
    if (address >= site.end || blocks.count(site.pad) == 0) return std::nullopt;
    return site.pad;
}

void Lifter::Impl::EmitGuestCall(llvm::FunctionCallee callee, llvm::ArrayRef<llvm::Value*> arguments, llvm::Value* rspAfter, std::uint64_t returnAddress) {
    if (!unwinds) {
        builder.CreateCall(callee, arguments);
        return;
    }
    auto* returned = NewBlock("returned");
    auto* unwound = NewBlock("unwound");
    builder.CreateInvoke(callee, returned, unwound, arguments);
    {
        llvm::IRBuilderBase::InsertPointGuard guard(builder);
        builder.SetInsertPoint(unwound);
        auto* pad = builder.CreateLandingPad(llvm::StructType::get(context, {builder.getPtrTy(), builder.getInt32Ty()}), 1);
        pad->addClause(llvm::ConstantPointerNull::get(builder.getPtrTy()));
        auto* landing = builder.CreateCall(unwindCatchRuntime, {builder.CreateExtractValue(pad, 0), rspAfter, frameTop});
        std::vector<std::uint64_t> destinations;
        if (const auto own = LandingPadOf(returnAddress)) destinations.push_back(*own);
        for (const auto resumed : returnsTwiceReturns) {
            if (std::find(destinations.begin(), destinations.end(), resumed) == destinations.end()) destinations.push_back(resumed);
        }
        if (routine) {
            if (blocks.count(returnAddress) != 0) destinations.push_back(returnAddress);
            if (const auto known = tableTargets.find(currentEntry); known != tableTargets.end()) {
                for (const auto target : known->second) {
                    if (target != returnAddress && blocks.count(target) != 0) destinations.push_back(target);
                }
            }
            auto* reentered = NewBlock("reentered");
            auto* finished = NewBlock("finished");
            Dispatch(landing, destinations, reentered);
            builder.SetInsertPoint(reentered);
            builder.CreateInvoke(callRuntime, finished, unwound, {state, landing});
            builder.SetInsertPoint(finished);
            builder.CreateRetVoid();
        } else {
            JumpSwitch(landing, destinations);
        }
    }
    builder.SetInsertPoint(returned);
}

// A jump out of the function: the callee returns to this function's caller, which is a call
// followed by a return here. LLVM emits it as an arm64 tail branch.
void Lifter::Impl::TailCall(std::uint64_t target) {
    if (routine) {
        if (const auto found = lifted.find(target); found != lifted.end()) LeaveTo(found->second, {state}, Host(target));
        else LeaveTo(callRuntime, {state, Host(target)}, Host(target));
        return;
    }
    llvm::CallInst* call = nullptr;
    if (const auto found = lifted.find(target); found != lifted.end()) call = builder.CreateCall(found->second, {state});
    else call = builder.CreateCall(callRuntime, {state, Host(target)});
    call->setTailCall();
    builder.CreateRetVoid();
}

void Lifter::Impl::Jump(std::uint64_t target) {
    const bool otherFunction = target != currentEntry && lifted.count(target) != 0;
    if (const auto found = blocks.find(target); found != blocks.end() && !otherFunction) builder.CreateBr(found->second);
    else TailCall(target);
}

// An indirect jump dispatches over the function's direct branch targets; any other target leaves
// the function through the runtime lookup.
void Lifter::Impl::JumpIndirect(llvm::Value* target) {
    if (routine) {
        LeaveTo(callRuntime, {state, target}, target);
        return;
    }
    if (dispatchBlock == nullptr) {
        llvm::IRBuilderBase::InsertPointGuard guard(builder);
        dispatchBlock = NewBlock("dispatch");
        auto* outside = NewBlock("indirect");
        builder.SetInsertPoint(dispatchBlock);
        dispatchTarget = builder.CreatePHI(builder.getInt64Ty(), 4, "target");
        auto* offset = builder.CreateSub(dispatchTarget, builder.CreatePtrToInt(image, builder.getInt64Ty()));
        auto* dispatch = builder.CreateSwitch(offset, outside, static_cast<unsigned>(branchTargets.size()));
        for (const auto address : branchTargets) dispatch->addCase(builder.getInt64(address - imageBegin), blocks.at(address));
        builder.SetInsertPoint(outside);
        builder.CreateCall(jumpRuntime, {state, dispatchTarget})->setTailCall();
        builder.CreateRetVoid();
    }
    dispatchTarget->addIncoming(target, builder.GetInsertBlock());
    builder.CreateBr(dispatchBlock);
}

void Lifter::Impl::Dispatch(llvm::Value* target, const std::vector<std::uint64_t>& destinations, llvm::BasicBlock* outside) {
    auto* offset = builder.CreateSub(target, builder.CreatePtrToInt(image, builder.getInt64Ty()));
    auto* dispatch = builder.CreateSwitch(offset, outside, static_cast<unsigned>(destinations.size()));
    for (const auto address : destinations) dispatch->addCase(builder.getInt64(address - imageBegin), blocks.at(address));
}

void Lifter::Impl::JumpSwitch(llvm::Value* target, const std::vector<std::uint64_t>& destinations) {
    auto* outside = NewBlock("switch.outside");
    Dispatch(target, destinations, outside);
    builder.SetInsertPoint(outside);
    builder.CreateCall(callRuntime, {state, target})->setTailCall();
    builder.CreateRetVoid();
}

void Lifter::Impl::Trap(llvm::FunctionCallee callee, std::uint64_t address) {
    builder.CreateCall(callee, {state, Host(address)});
    builder.CreateUnreachable();
}

void Lifter::Impl::Arithmetic(const Instruction& instruction) {
    const auto id = instruction.id;
    const auto bits = instruction.Bits(0);
    auto* b = Read(instruction, 1, bits);
    const bool locked = instruction.Prefixed(X86_PREFIX_LOCK) && instruction.Memory(0);
    auto compute = [&](llvm::Value* a) -> llvm::Value* {
        switch (id) {
        case X86_INS_ADD: return Add(a, b, builder.getFalse());
        case X86_INS_ADC: return Add(a, b, GetFlag(Cf));
        case X86_INS_SUB: case X86_INS_CMP: return Sub(a, b, builder.getFalse());
        case X86_INS_SBB: return Sub(a, b, GetFlag(Cf));
        case X86_INS_AND: case X86_INS_TEST: return Logic(builder.CreateAnd(a, b));
        case X86_INS_OR: return Logic(builder.CreateOr(a, b));
        case X86_INS_XOR: return Logic(builder.CreateXor(a, b));
        default: throw Unsupported{instruction.mnemonic};
        }
    };
    if (locked) {
        std::optional<llvm::AtomicRMWInst::BinOp> operation;
        std::function<llvm::Value*(llvm::Value*)> update;
        switch (id) {
        case X86_INS_ADD: operation = llvm::AtomicRMWInst::Add; update = [&](llvm::Value* a) { return builder.CreateAdd(a, b); }; break;
        case X86_INS_SUB: operation = llvm::AtomicRMWInst::Sub; update = [&](llvm::Value* a) { return builder.CreateSub(a, b); }; break;
        case X86_INS_AND: operation = llvm::AtomicRMWInst::And; update = [&](llvm::Value* a) { return builder.CreateAnd(a, b); }; break;
        case X86_INS_OR: operation = llvm::AtomicRMWInst::Or; update = [&](llvm::Value* a) { return builder.CreateOr(a, b); }; break;
        case X86_INS_XOR: operation = llvm::AtomicRMWInst::Xor; update = [&](llvm::Value* a) { return builder.CreateXor(a, b); }; break;
        case X86_INS_ADC: update = [&](llvm::Value* a) { return builder.CreateAdd(builder.CreateAdd(a, b), Resize(GetFlag(Cf), bits)); }; break;
        case X86_INS_SBB: update = [&](llvm::Value* a) { return builder.CreateSub(builder.CreateSub(a, b), Resize(GetFlag(Cf), bits)); }; break;
        default: throw Unsupported{"lock " + instruction.mnemonic};
        }
        std::function<llvm::Value*(llvm::Value*)> native;
        if (operation) native = [&](llvm::Value* pointer) -> llvm::Value* { return builder.CreateAtomicRMW(*operation, pointer, b, llvm::Align(bits / 8), llvm::AtomicOrdering::SequentiallyConsistent); };
        compute(LockedUpdate(Address(instruction, instruction.Op(0).mem), bits, native, update));
        return;
    }
    auto* result = compute(Read(instruction, 0));
    if (id != X86_INS_CMP && id != X86_INS_TEST) Write(instruction, 0, result);
}

void Lifter::Impl::Unary(const Instruction& instruction) {
    const auto id = instruction.id;
    const auto bits = instruction.Bits(0);
    auto* one = Const(bits, 1);
    auto* minimum = Const(bits, 1ull << (bits - 1));
    auto flags = [&](llvm::Value* a, llvm::Value* result) {
        if (id == X86_INS_INC) SetFlag(Of, builder.CreateICmpEQ(result, minimum));
        else SetFlag(Of, builder.CreateICmpEQ(a, minimum));
        AuxiliaryFlag(a, one, result);
        ResultFlags(result);
    };
    if ((id == X86_INS_INC || id == X86_INS_DEC) && instruction.Prefixed(X86_PREFIX_LOCK) && instruction.Memory(0)) {
        const auto operation = id == X86_INS_INC ? llvm::AtomicRMWInst::Add : llvm::AtomicRMWInst::Sub;
        auto* old = LockedUpdate(Address(instruction, instruction.Op(0).mem), bits,
            [&](llvm::Value* pointer) -> llvm::Value* { return builder.CreateAtomicRMW(operation, pointer, one, llvm::Align(bits / 8), llvm::AtomicOrdering::SequentiallyConsistent); },
            [&](llvm::Value* a) { return id == X86_INS_INC ? builder.CreateAdd(a, one) : builder.CreateSub(a, one); });
        flags(old, id == X86_INS_INC ? builder.CreateAdd(old, one) : builder.CreateSub(old, one));
        return;
    }
    auto* a = Read(instruction, 0);
    llvm::Value* result = nullptr;
    switch (id) {
    case X86_INS_INC: result = builder.CreateAdd(a, one); flags(a, result); break;
    case X86_INS_DEC: result = builder.CreateSub(a, one); flags(a, result); break;
    case X86_INS_NOT: result = builder.CreateNot(a); break;
    case X86_INS_NEG:
        result = builder.CreateNeg(a);
        SetFlag(Cf, builder.CreateICmpNE(a, Const(bits, 0)));
        SetFlag(Of, builder.CreateICmpEQ(a, minimum));
        AuxiliaryFlag(Const(bits, 0), a, result);
        ResultFlags(result);
        break;
    default: throw Unsupported{instruction.mnemonic};
    }
    Write(instruction, 0, result);
}

// Shifts and rotates. The count is masked to 5 bits (6 for 64-bit operands) and a zero count leaves
// the flags alone. The work happens in a type wide enough that no shift amount is out of range.
void Lifter::Impl::Shift(const Instruction& instruction) {
    const auto id = instruction.id;
    const auto bits = instruction.Bits(0);
    const unsigned wide = bits == 64 ? 128 : 64;
    auto* a = Read(instruction, 0);
    llvm::Value* count = instruction.x86.op_count == 1 ? Const(bits, 1) : Resize(Read(instruction, 1), bits);
    count = builder.CreateAnd(count, Const(bits, bits == 64 ? 63 : 31));
    auto* nonzero = builder.CreateICmpNE(count, Const(bits, 0));
    auto* wideCount = Resize(count, wide);
    llvm::Value* result = nullptr;
    llvm::Value* carry = nullptr;
    llvm::Value* overflow = nullptr;
    auto bit = [&](llvm::Value* value, llvm::Value* position) { return builder.CreateTrunc(builder.CreateLShr(value, position), builder.getInt1Ty()); };
    switch (id) {
    case X86_INS_SHL: case X86_INS_SAL: {
        auto* shifted = builder.CreateShl(Resize(a, wide), wideCount);
        result = Resize(shifted, bits);
        carry = bit(shifted, llvm::ConstantInt::get(Int(wide), bits));
        overflow = builder.CreateXor(SignBit(result), carry);
        break;
    }
    case X86_INS_SHR: {
        result = Resize(builder.CreateLShr(Resize(a, wide), wideCount), bits);
        carry = bit(Resize(a, wide), builder.CreateSub(wideCount, llvm::ConstantInt::get(Int(wide), 1)));
        overflow = SignBit(a);
        break;
    }
    case X86_INS_SAR: {
        result = Resize(builder.CreateAShr(Resize(a, wide, true), wideCount), bits);
        carry = bit(Resize(a, wide, true), builder.CreateSub(wideCount, llvm::ConstantInt::get(Int(wide), 1)));
        overflow = builder.getFalse();
        break;
    }
    case X86_INS_ROL: case X86_INS_ROR: {
        auto* rotation = builder.CreateURem(count, Const(bits, bits));
        const auto intrinsic = id == X86_INS_ROL ? llvm::Intrinsic::fshl : llvm::Intrinsic::fshr;
        result = builder.CreateIntrinsic(intrinsic, {Int(bits)}, {a, a, rotation});
        if (id == X86_INS_ROL) {
            carry = builder.CreateTrunc(result, builder.getInt1Ty());
            overflow = builder.CreateXor(SignBit(result), carry);
        } else {
            carry = SignBit(result);
            overflow = builder.CreateXor(carry, bit(result, Const(bits, bits - 2)));
        }
        Write(instruction, 0, result);
        SetFlag(Cf, builder.CreateSelect(nonzero, carry, GetFlag(Cf)));
        SetFlag(Of, builder.CreateSelect(nonzero, overflow, GetFlag(Of)));
        return;
    }
    default: throw Unsupported{instruction.mnemonic};
    }
    Write(instruction, 0, result);
    SetFlag(Cf, builder.CreateSelect(nonzero, carry, GetFlag(Cf)));
    SetFlag(Of, builder.CreateSelect(nonzero, overflow, GetFlag(Of)));
    SetFlag(Zf, builder.CreateSelect(nonzero, builder.CreateICmpEQ(result, Const(bits, 0)), GetFlag(Zf)));
    SetFlag(Sf, builder.CreateSelect(nonzero, SignBit(result), GetFlag(Sf)));
    auto* parity = builder.CreateUnaryIntrinsic(llvm::Intrinsic::ctpop, Resize(result, 8));
    auto* even = builder.CreateICmpEQ(builder.CreateAnd(parity, builder.getInt8(1)), builder.getInt8(0));
    SetFlag(Pf, builder.CreateSelect(nonzero, even, GetFlag(Pf)));
}

void Lifter::Impl::Multiply(const Instruction& instruction) {
    const bool isSigned = instruction.id == X86_INS_IMUL;
    const auto count = instruction.x86.op_count;
    if (count >= 2) {
        const auto bits = instruction.Bits(0);
        auto* a = count == 3 ? Read(instruction, 1) : Read(instruction, 0);
        auto* b = count == 3 ? Read(instruction, 2, bits) : Read(instruction, 1, bits);
        auto* product = builder.CreateMul(Resize(a, bits * 2, true), Resize(b, bits * 2, true));
        auto* result = Resize(product, bits);
        auto* overflow = builder.CreateICmpNE(Resize(result, bits * 2, true), product);
        Write(instruction, 0, result);
        SetFlag(Cf, overflow);
        SetFlag(Of, overflow);
        return;
    }
    const auto bits = instruction.Bits(0);
    auto* a = ReadPart(Rax, bits);
    auto* b = Read(instruction, 0);
    auto* product = builder.CreateMul(Resize(a, bits * 2, isSigned), Resize(b, bits * 2, isSigned));
    auto* low = Resize(product, bits);
    auto* high = Resize(builder.CreateLShr(product, bits), bits);
    if (bits == 8) {
        WritePart(Rax, 16, product);
    } else {
        WritePart(Rax, bits, low);
        WritePart(Rdx, bits, high);
    }
    auto* overflow = isSigned ? builder.CreateICmpNE(Resize(low, bits * 2, true), product) : builder.CreateICmpNE(high, Const(bits, 0));
    SetFlag(Cf, overflow);
    SetFlag(Of, overflow);
}

// A zero divisor or a quotient that does not fit is #DE on x86; here it traps through the runtime.
void Lifter::Impl::Divide(const Instruction& instruction) {
    const bool isSigned = instruction.id == X86_INS_IDIV;
    const auto bits = instruction.Bits(0);
    const auto wide = bits * 2;
    llvm::Value* dividend = nullptr;
    if (bits == 8) {
        dividend = ReadPart(Rax, 16);
    } else {
        auto* high = builder.CreateShl(Resize(ReadPart(Rdx, bits), wide), bits);
        dividend = builder.CreateOr(high, Resize(ReadPart(Rax, bits), wide));
    }
    auto* divisor = Resize(Read(instruction, 0), wide, isSigned);
    auto* fault = builder.CreateICmpEQ(divisor, llvm::ConstantInt::get(Int(wide), 0));
    if (isSigned) {
        auto* minimum = llvm::ConstantInt::get(context, llvm::APInt::getSignedMinValue(wide));
        auto* minusOne = llvm::ConstantInt::get(context, llvm::APInt::getAllOnes(wide));
        fault = builder.CreateOr(fault, builder.CreateAnd(builder.CreateICmpEQ(dividend, minimum), builder.CreateICmpEQ(divisor, minusOne)));
    }
    auto* trap = NewBlock("divide-error");
    auto* divide = NewBlock("divide");
    auto* done = NewBlock("divided");
    BranchIf(fault, trap, divide);
    builder.SetInsertPoint(trap);
    Trap(trapRuntime, instruction.address);
    builder.SetInsertPoint(divide);
    auto* quotient = isSigned ? builder.CreateSDiv(dividend, divisor) : builder.CreateUDiv(dividend, divisor);
    auto* remainder = isSigned ? builder.CreateSRem(dividend, divisor) : builder.CreateURem(dividend, divisor);
    auto* narrow = Resize(quotient, bits);
    auto* fits = builder.CreateICmpEQ(Resize(narrow, wide, isSigned), quotient);
    auto* store = NewBlock("divide-store");
    BranchIf(fits, store, trap);
    builder.SetInsertPoint(store);
    if (bits == 8) {
        WritePart(Rax, 8, narrow);
        WritePart(Rax, 8, Resize(remainder, 8), 8);
    } else {
        WritePart(Rax, bits, narrow);
        WritePart(Rdx, bits, Resize(remainder, bits));
    }
    builder.CreateBr(done);
    builder.SetInsertPoint(done);
}

void Lifter::Impl::BitTest(const Instruction& instruction) {
    const auto id = instruction.id;
    const auto bits = instruction.Bits(0);
    llvm::Value* offset = Read(instruction, 1, bits);
    if (instruction.Prefixed(X86_PREFIX_LOCK)) {
        if (!instruction.Memory(0) || id == X86_INS_BT) throw Unsupported{"lock " + instruction.mnemonic};
        auto* position = instruction.Op(1).type == X86_OP_REG ? Resize(offset, 64, true) : builder.CreateAnd(Resize(offset, 64), builder.getInt64(bits - 1));
        auto* address = builder.CreateAdd(Address(instruction, instruction.Op(0).mem), builder.CreateAShr(position, 3));
        auto* mask = builder.CreateShl(builder.getInt8(1), Resize(builder.CreateAnd(position, builder.getInt64(7)), 8));
        llvm::AtomicRMWInst::BinOp operation = llvm::AtomicRMWInst::Xor;
        llvm::Value* operand = mask;
        if (id == X86_INS_BTS) operation = llvm::AtomicRMWInst::Or;
        if (id == X86_INS_BTR) {
            operation = llvm::AtomicRMWInst::And;
            operand = builder.CreateNot(mask);
        }
        auto* old = builder.CreateAtomicRMW(operation, Pointer(address), operand, llvm::Align(1), llvm::AtomicOrdering::SequentiallyConsistent);
        SetFlag(Cf, builder.CreateICmpNE(builder.CreateAnd(old, mask), builder.getInt8(0)));
        return;
    }
    auto apply = [&](llvm::Value* value, llvm::Value* position) -> llvm::Value* {
        auto* mask = builder.CreateShl(llvm::ConstantInt::get(value->getType(), 1), position);
        SetFlag(Cf, builder.CreateICmpNE(builder.CreateAnd(value, mask), llvm::ConstantInt::get(value->getType(), 0)));
        switch (id) {
        case X86_INS_BTS: return builder.CreateOr(value, mask);
        case X86_INS_BTR: return builder.CreateAnd(value, builder.CreateNot(mask));
        case X86_INS_BTC: return builder.CreateXor(value, mask);
        default: return nullptr;
        }
    };
    if (instruction.Memory(0) && instruction.Op(1).type == X86_OP_REG) {
        // A register bit offset addresses memory beyond the operand: byte (offset >> 3), bit (offset & 7).
        auto* wideOffset = Resize(offset, 64, true);
        auto* address = builder.CreateAdd(Address(instruction, instruction.Op(0).mem), builder.CreateAShr(wideOffset, 3));
        auto* byte = Load(builder.getInt8Ty(), address);
        auto* result = apply(byte, Resize(builder.CreateAnd(wideOffset, builder.getInt64(7)), 8));
        if (result != nullptr) Store(result, address);
        return;
    }
    auto* value = Read(instruction, 0);
    auto* result = apply(value, builder.CreateAnd(offset, Const(bits, bits - 1)));
    if (result != nullptr) Write(instruction, 0, result);
}

void Lifter::Impl::BitScan(const Instruction& instruction) {
    const auto id = instruction.id;
    const auto bits = instruction.Bits(0);
    auto* source = Read(instruction, 1);
    auto* zero = builder.CreateICmpEQ(source, Const(bits, 0));
    switch (id) {
    case X86_INS_BSF: case X86_INS_BSR: {
        llvm::Value* index = nullptr;
        if (id == X86_INS_BSF) index = builder.CreateBinaryIntrinsic(llvm::Intrinsic::cttz, source, builder.getFalse());
        else index = builder.CreateSub(Const(bits, bits - 1), builder.CreateBinaryIntrinsic(llvm::Intrinsic::ctlz, source, builder.getFalse()));
        if (bits == 32) {
            const auto destination = RegisterOf(instruction.Op(0).reg).index;
            SetGpr64(destination, builder.CreateSelect(zero, Gpr64(destination), Resize(index, 64)));
        } else {
            Write(instruction, 0, builder.CreateSelect(zero, Read(instruction, 0), index));
        }
        SetFlag(Zf, zero);
        return;
    }
    case X86_INS_TZCNT: case X86_INS_LZCNT: {
        const auto intrinsic = id == X86_INS_TZCNT ? llvm::Intrinsic::cttz : llvm::Intrinsic::ctlz;
        auto* result = builder.CreateBinaryIntrinsic(intrinsic, source, builder.getFalse());
        Write(instruction, 0, result);
        SetFlag(Cf, zero);
        SetFlag(Zf, builder.CreateICmpEQ(result, Const(bits, 0)));
        return;
    }
    case X86_INS_POPCNT: {
        Write(instruction, 0, builder.CreateUnaryIntrinsic(llvm::Intrinsic::ctpop, source));
        for (const auto flag : {Cf, Pf, Af, Sf, Of}) SetFlag(flag, builder.getFalse());
        SetFlag(Zf, zero);
        return;
    }
    default: throw Unsupported{instruction.mnemonic};
    }
}

// xchg with memory is implicitly locked; cmpxchg and xadd on memory are emitted atomic as well.
void Lifter::Impl::Exchange(const Instruction& instruction) {
    const auto id = instruction.id;
    const auto bits = instruction.Bits(0);
    const auto ordering = llvm::AtomicOrdering::SequentiallyConsistent;
    if (id == X86_INS_XCHG) {
        const unsigned memory = instruction.Memory(0) ? 0 : instruction.Memory(1) ? 1 : 2;
        if (memory == 2) {
            auto* a = Read(instruction, 0);
            auto* b = Read(instruction, 1);
            Write(instruction, 0, b);
            Write(instruction, 1, a);
            return;
        }
        const unsigned reg = 1 - memory;
        auto* value = Read(instruction, reg);
        auto* old = LockedUpdate(Address(instruction, instruction.Op(memory).mem), bits,
            [&](llvm::Value* pointer) -> llvm::Value* { return builder.CreateAtomicRMW(llvm::AtomicRMWInst::Xchg, pointer, value, llvm::Align(bits / 8), ordering); },
            [&](llvm::Value*) { return value; });
        Write(instruction, reg, old);
        return;
    }
    if (id == X86_INS_XADD) {
        auto* source = Read(instruction, 1);
        if (instruction.Memory(0)) {
            auto* old = LockedUpdate(Address(instruction, instruction.Op(0).mem), bits,
                [&](llvm::Value* pointer) -> llvm::Value* { return builder.CreateAtomicRMW(llvm::AtomicRMWInst::Add, pointer, source, llvm::Align(bits / 8), ordering); },
                [&](llvm::Value* a) { return builder.CreateAdd(a, source); });
            Add(old, source, builder.getFalse());
            Write(instruction, 1, old);
            return;
        }
        auto* old = Read(instruction, 0);
        auto* sum = Add(old, source, builder.getFalse());
        Write(instruction, 1, old);
        Write(instruction, 0, sum);
        return;
    }
    // cmpxchg: compare the accumulator with the destination; equal stores the source, otherwise the
    // accumulator receives the destination. A 32-bit accumulator is only written (and zero-extended) on failure.
    auto* expected = ReadPart(Rax, bits);
    auto* source = Read(instruction, 1);
    llvm::Value* old = nullptr;
    llvm::Value* equal = nullptr;
    if (instruction.Memory(0)) {
        old = LockedUpdate(Address(instruction, instruction.Op(0).mem), bits,
            [&](llvm::Value* pointer) -> llvm::Value* { return builder.CreateExtractValue(builder.CreateAtomicCmpXchg(pointer, expected, source, llvm::Align(bits / 8), ordering, ordering), 0); },
            [&](llvm::Value* a) { return builder.CreateSelect(builder.CreateICmpEQ(a, expected), source, a); });
        equal = builder.CreateICmpEQ(old, expected);
    } else {
        old = Read(instruction, 0);
        equal = builder.CreateICmpEQ(old, expected);
        if (bits == 32) {
            const auto destination = RegisterOf(instruction.Op(0).reg).index;
            SetGpr64(destination, builder.CreateSelect(equal, Resize(source, 64), Gpr64(destination)));
        } else {
            Write(instruction, 0, builder.CreateSelect(equal, source, old));
        }
    }
    Sub(expected, old, builder.getFalse());
    if (bits == 32) SetGpr64(Rax, builder.CreateSelect(equal, Gpr64(Rax), Resize(old, 64)));
    else WritePart(Rax, bits, builder.CreateSelect(equal, expected, old));
}

// stos and movs, with or without rep; the direction flag picks the step sign.
void Lifter::Impl::String(const Instruction& instruction) {
    const bool move = instruction.id == X86_INS_MOVSB || instruction.id == X86_INS_MOVSW || instruction.id == X86_INS_MOVSD || instruction.id == X86_INS_MOVSQ;
    const auto bytes = instruction.Op(0).size;
    auto step = [&]() {
        auto* delta = builder.CreateSelect(GetFlag(Df), builder.getInt64(0 - static_cast<std::uint64_t>(bytes)), builder.getInt64(bytes));
        auto* rdi = Gpr64(Rdi);
        if (move) {
            auto* rsi = Gpr64(Rsi);
            Store(Load(Int(bytes * 8), rsi), rdi);
            SetGpr64(Rsi, builder.CreateAdd(rsi, delta));
        } else {
            Store(ReadPart(Rax, bytes * 8), rdi);
        }
        SetGpr64(Rdi, builder.CreateAdd(rdi, delta));
    };
    if (!instruction.Prefixed(X86_PREFIX_REP) && !instruction.Prefixed(X86_PREFIX_REPNE)) {
        step();
        return;
    }
    auto* header = NewBlock("rep");
    auto* body = NewBlock("rep-body");
    auto* done = NewBlock("rep-done");
    builder.CreateBr(header);
    builder.SetInsertPoint(header);
    BranchIf(builder.CreateICmpEQ(Gpr64(Rcx), builder.getInt64(0)), done, body);
    builder.SetInsertPoint(body);
    step();
    SetGpr64(Rcx, builder.CreateSub(Gpr64(Rcx), builder.getInt64(1)));
    builder.CreateBr(header);
    builder.SetInsertPoint(done);
}

void Lifter::Impl::VectorMove(const Instruction& instruction) {
    const auto id = instruction.id;
    const bool vex = instruction.mnemonic.front() == 'v';
    if (id == X86_INS_MOVD || id == X86_INS_MOVQ || id == X86_INS_VMOVD || id == X86_INS_VMOVQ) {
        const auto& destination = instruction.Op(0);
        if (destination.type == X86_OP_REG && RegisterOf(destination.reg).kind == Register::Vector) {
            // To xmm: the low 32 or 64 bits, zero-extended to 128.
            const unsigned bits = id == X86_INS_MOVD || id == X86_INS_VMOVD ? 32 : 64;
            WriteRegister(destination.reg, Resize(Resize(Read(instruction, 1, bits), bits), 128), vex);
        } else {
            Write(instruction, 0, Resize(Read(instruction, 1), instruction.Bits(0)));
        }
        return;
    }
    Write(instruction, 0, Read(instruction, 1), vex);
}

void Lifter::Impl::VectorLogic(const Instruction& instruction) {
    const auto id = instruction.id;
    const bool vex = instruction.x86.op_count == 3;
    auto* a = Read(instruction, vex ? 1 : 0);
    auto* b = Read(instruction, vex ? 2 : 1);
    llvm::Value* result = nullptr;
    switch (id) {
    case X86_INS_PXOR: case X86_INS_XORPS: case X86_INS_XORPD: case X86_INS_VPXOR: case X86_INS_VXORPS: case X86_INS_VXORPD:
        result = builder.CreateXor(a, b);
        break;
    case X86_INS_PAND: case X86_INS_ANDPS: case X86_INS_ANDPD: case X86_INS_VPAND: case X86_INS_VANDPS: case X86_INS_VANDPD:
        result = builder.CreateAnd(a, b);
        break;
    case X86_INS_POR: case X86_INS_ORPS: case X86_INS_ORPD: case X86_INS_VPOR: case X86_INS_VORPS: case X86_INS_VORPD:
        result = builder.CreateOr(a, b);
        break;
    case X86_INS_PANDN: case X86_INS_ANDNPS: case X86_INS_ANDNPD: case X86_INS_VPANDN: case X86_INS_VANDNPS: case X86_INS_VANDNPD:
        result = builder.CreateAnd(builder.CreateNot(a), b);
        break;
    default: throw Unsupported{instruction.mnemonic};
    }
    Write(instruction, 0, result, vex);
}

bool Lifter::Impl::ReplacesStack(const std::set<std::uint64_t>& addresses) const {
    for (const auto address : addresses) {
        const auto& instruction = Decode(address);
        if (instruction.size == 0 || instruction.x86.op_count == 0 || instruction.Op(0).type != X86_OP_REG || instruction.Op(0).reg != X86_REG_RSP) continue;
        if (instruction.id == X86_INS_POP || instruction.id == X86_INS_XCHG) return true;
        if (instruction.id != X86_INS_MOV && instruction.id != X86_INS_LEA) continue;
        const auto base = instruction.Memory(1) ? instruction.Op(1).mem.base : instruction.Op(1).reg;
        if (instruction.id == X86_INS_MOV && instruction.Memory(1)) return true;
        if (base != X86_REG_RBP && base != X86_REG_RSP) return true;
    }
    return false;
}

bool Lifter::Impl::UsesStack(const std::set<std::uint64_t>& addresses) const {
    return std::any_of(addresses.begin(), addresses.end(), [&](std::uint64_t address) {
        const auto& instruction = Decode(address);
        if (instruction.size == 0) return false;
        if (instruction.id == X86_INS_PUSH || instruction.id == X86_INS_POP || instruction.id == X86_INS_LEAVE || instruction.id == X86_INS_ENTER) return true;
        return instruction.id != X86_INS_CMP && instruction.id != X86_INS_TEST && instruction.x86.op_count != 0 && instruction.Op(0).type == X86_OP_REG && instruction.Op(0).reg == X86_REG_RSP;
    });
}

void Lifter::Impl::LeaveTo(llvm::FunctionCallee callee, llvm::ArrayRef<llvm::Value*> arguments, llvm::Value* target) {
    if (entryRsp != nullptr) {
        auto* rsp = Gpr64(Rsp);
        auto* resumed = builder.CreateLoad(builder.getInt64Ty(), Pointer(rsp));
        auto* tail = NewBlock("tail");
        auto* moved = NewBlock("moved");
        auto* pushed = NewBlock("pushed");
        auto* abandoned = NewBlock("abandoned");
        builder.CreateCondBr(builder.CreateICmpEQ(resumed, entryReturn), tail, moved);
        builder.SetInsertPoint(moved);
        builder.CreateCondBr(builder.CreateICmpULT(rsp, entryRsp), pushed, abandoned);
        builder.SetInsertPoint(pushed);
        builder.CreateCall(callee, arguments);
        builder.CreateCall(returnRuntime, {state, resumed})->setTailCall();
        builder.CreateRetVoid();
        builder.SetInsertPoint(abandoned);
        builder.CreateCall(leaveRuntime, {state, target})->setTailCall();
        builder.CreateRetVoid();
        builder.SetInsertPoint(tail);
    }
    builder.CreateCall(callee, arguments)->setTailCall();
    builder.CreateRetVoid();
}

void Lifter::Impl::EmitReturn(std::uint64_t release) {
    auto* rsp = Gpr64(Rsp);
    if (entryRsp != nullptr) {
        auto* target = builder.CreateLoad(builder.getInt64Ty(), Pointer(rsp));
        auto* leaves = builder.CreateICmpNE(target, entryReturn);
        if (!routine) leaves = builder.CreateOr(builder.CreateICmpNE(rsp, entryRsp), leaves);
        auto* elsewhere = NewBlock("elsewhere");
        auto* returned = NewBlock("return");
        builder.CreateCondBr(leaves, elsewhere, returned);
        builder.SetInsertPoint(elsewhere);
        SetGpr64(Rsp, builder.CreateAdd(rsp, builder.getInt64(release)));
        builder.CreateCall(returnRuntime, {state, target})->setTailCall();
        builder.CreateRetVoid();
        builder.SetInsertPoint(returned);
    }
    SetGpr64(Rsp, builder.CreateAdd(rsp, builder.getInt64(release)));
    builder.CreateRetVoid();
}

bool Lifter::Impl::CountedLoop(std::uint64_t head, std::uint64_t jump, const std::set<std::uint64_t>& addresses) const {
    std::vector<const Instruction*> body;
    std::set<std::uint64_t> targets;
    for (auto address = head;;) {
        const auto& instruction = Decode(address);
        if (instruction.size == 0 || addresses.count(address) == 0 || address > jump) return false;
        body.push_back(&instruction);
        if (address == jump) break;
        if (instruction.id == X86_INS_CALL || instruction.id == X86_INS_PAUSE || instruction.id == X86_INS_SYSCALL) return false;
        if (instruction.id == X86_INS_JMP || IsConditionalJump(instruction.id)) {
            const auto target = instruction.DirectTarget();
            if (!target || *target <= address) return false;
            targets.insert(*target);
        }
        address = instruction.Next();
    }
    auto branches = [](const Instruction& instruction) { return EndsPath(instruction.id) || IsConditionalJump(instruction.id); };
    const std::size_t last = body.size() - 1;
    std::size_t opening = 0;
    while (opening < last && !branches(*body[opening]) && (opening == 0 || targets.count(body[opening]->address) == 0)) ++opening;
    std::size_t closing = last;
    while (closing > 0 && targets.count(body[closing]->address) == 0 && !branches(*body[closing - 1])) --closing;
    constexpr std::uint64_t Flags = X86_EFLAGS_MODIFY_ZF | X86_EFLAGS_MODIFY_CF | X86_EFLAGS_MODIFY_SF | X86_EFLAGS_MODIFY_OF;
    const Instruction* setter = nullptr;
    for (std::size_t at = last; at > closing && setter == nullptr; --at) {
        if ((body[at - 1]->x86.eflags & Flags) != 0) setter = body[at - 1];
    }
    if (setter == nullptr) return false;
    auto constantStep = [](const Instruction& instruction, unsigned index) {
        if (instruction.Op(0).type != X86_OP_REG || RegisterOf(instruction.Op(0).reg).index != index || instruction.Bits(0) < 32) return false;
        if (instruction.id == X86_INS_INC || instruction.id == X86_INS_DEC) return true;
        if (instruction.id == X86_INS_ADD || instruction.id == X86_INS_SUB) return instruction.Op(1).type == X86_OP_IMM && instruction.Op(1).imm != 0;
        if (instruction.id != X86_INS_LEA || instruction.Op(1).mem.index != X86_REG_INVALID || instruction.Op(1).mem.disp == 0) return false;
        const auto base = RegisterOf(instruction.Op(1).mem.base);
        return base.kind == Register::Gpr && base.index == index;
    };
    auto writers = [&](unsigned index) {
        std::vector<std::size_t> found;
        for (std::size_t at = 0; at < last; ++at) {
            if ((WrittenRegisters(*body[at]) >> index & 1) != 0) found.push_back(at);
        }
        return found;
    };
    auto counts = [&](const cs_x86_op& operand) {
        if (operand.type != X86_OP_REG || RegisterOf(operand.reg).kind != Register::Gpr) return false;
        const auto index = RegisterOf(operand.reg).index;
        const auto found = writers(index);
        return found.size() == 1 && (found[0] < opening || found[0] >= closing) && constantStep(*body[found[0]], index);
    };
    auto fixed = [&](const cs_x86_op& operand) {
        if (operand.type == X86_OP_IMM) return true;
        return operand.type == X86_OP_REG && RegisterOf(operand.reg).kind == Register::Gpr && writers(RegisterOf(operand.reg).index).empty();
    };
    switch (setter->id) {
    case X86_INS_CMP: return (counts(setter->Op(0)) && fixed(setter->Op(1))) || (counts(setter->Op(1)) && fixed(setter->Op(0)));
    case X86_INS_TEST: return setter->Op(0).type == X86_OP_REG && setter->Op(1).type == X86_OP_REG && setter->Op(0).reg == setter->Op(1).reg && counts(setter->Op(0));
    case X86_INS_ADD: case X86_INS_SUB: return counts(setter->Op(0));
    case X86_INS_INC: case X86_INS_DEC: {
        const auto condition = ConditionOf(body[last]->id);
        return condition != Condition::B && condition != Condition::Ae && condition != Condition::Be && condition != Condition::A && counts(setter->Op(0));
    }
    default: return false;
    }
}

std::set<std::uint64_t> Lifter::Impl::PollAddresses(const std::set<std::uint64_t>& addresses) const {
    std::set<std::uint64_t> polls;
    for (const auto address : addresses) {
        const auto& instruction = Decode(address);
        const bool jump = instruction.id == X86_INS_JMP;
        if (instruction.size == 0 || (!jump && !IsConditionalJump(instruction.id))) continue;
        if (const auto target = instruction.DirectTarget()) {
            if (*target > address || (!jump && CountedLoop(*target, address, addresses))) continue;
            const bool otherFunction = *target != currentEntry && lifted.count(*target) != 0;
            polls.insert(blocks.count(*target) != 0 && !otherFunction ? *target : address);
            continue;
        }
        const auto proven = provenSwitches.find(address);
        if (proven == provenSwitches.end() || std::any_of(proven->second.begin(), proven->second.end(), [&](std::uint64_t target) { return target <= address; })) polls.insert(address);
    }
    return polls;
}

void Lifter::Impl::EmitPoll(std::uint64_t address) {
    auto* request = builder.CreateAlignedLoad(builder.getInt32Ty(), Field(StateLayout::Interrupt), llvm::Align(4));
    request->setAtomic(llvm::AtomicOrdering::Monotonic);
    auto* interrupted = NewBlock("interrupted");
    auto* resumed = NewBlock("resumed");
    builder.CreateCondBr(builder.CreateICmpNE(request, builder.getInt32(0)), interrupted, resumed, llvm::MDBuilder(context).createUnlikelyBranchWeights());
    builder.SetInsertPoint(interrupted);
    auto poll = module->getOrInsertFunction("aps5_guest_poll", llvm::FunctionType::get(builder.getVoidTy(), {builder.getPtrTy(), builder.getInt64Ty()}, false));
    builder.CreateCall(poll, {state, Host(address)})->addFnAttr(llvm::Attribute::Cold);
    builder.CreateBr(resumed);
    builder.SetInsertPoint(resumed);
}

void Lifter::Impl::Emit(const Instruction& instruction) {
    const auto id = instruction.id;
    const auto& x86 = instruction.x86;
    if (EmitX87(instruction) || EmitMmx(instruction) || EmitStringCompare(instruction)) return;
    const bool loop = id == X86_INS_LOOP || id == X86_INS_LOOPE || id == X86_INS_LOOPNE;
    if (const auto condition = ConditionOf(id); condition != Condition::None || loop || id == X86_INS_XBEGIN) {
        if (IsConditionalJump(id)) {
            llvm::Value* loopTaken = nullptr;
            if (loop) {
                if (x86.addr_size != 8) throw Unsupported{"loop with a 32-bit count"};
                auto* count = builder.CreateSub(Gpr64(Rcx), builder.getInt64(1));
                SetGpr64(Rcx, count);
                loopTaken = builder.CreateICmpNE(count, builder.getInt64(0));
                if (id == X86_INS_LOOPE) loopTaken = builder.CreateAnd(loopTaken, GetFlag(Zf));
                if (id == X86_INS_LOOPNE) loopTaken = builder.CreateAnd(loopTaken, builder.CreateNot(GetFlag(Zf)));
            }
            if (id == X86_INS_XBEGIN) {
                SetGpr64(Rax, builder.getInt64(0));
                loopTaken = builder.getTrue();
            }
            const auto target = *instruction.DirectTarget();
            auto* fallthrough = NewBlock("fallthrough");
            llvm::BasicBlock* taken = nullptr;
            const bool otherFunction = target != currentEntry && lifted.count(target) != 0;
            if (const auto found = blocks.find(target); found != blocks.end() && !otherFunction) {
                taken = found->second;
            } else {
                taken = NewBlock("tail");
                llvm::IRBuilderBase::InsertPointGuard guard(builder);
                builder.SetInsertPoint(taken);
                TailCall(target);
            }
            BranchIf(loopTaken != nullptr ? loopTaken : Test(condition), taken, fallthrough);
            builder.SetInsertPoint(fallthrough);
            return;
        }
        if (instruction.mnemonic.rfind("set", 0) == 0) {
            Write(instruction, 0, Resize(Test(condition), 8));
            return;
        }
        auto* chosen = builder.CreateSelect(Test(condition), Read(instruction, 1), Read(instruction, 0));
        Write(instruction, 0, chosen);
        return;
    }
    switch (id) {
    case X86_INS_NOP: case X86_INS_ENDBR64: case X86_INS_PAUSE: case X86_INS_CLDEMOTE: case X86_INS_XABORT: case X86_INS_MONITORX: case X86_INS_MWAITX:
    case X86_INS_BNDLDX: case X86_INS_BNDSTX: case X86_INS_BNDCL: case X86_INS_BNDCU: case X86_INS_BNDCN: case X86_INS_BNDMK: case X86_INS_BNDMOV:
    case X86_INS_PREFETCH: case X86_INS_PREFETCHW: case X86_INS_PREFETCHT0: case X86_INS_PREFETCHT1: case X86_INS_PREFETCHT2: case X86_INS_PREFETCHNTA: case X86_INS_PREFETCHWT1:
        return;
    case X86_INS_XTEST:
        for (const auto flag : {Cf, Pf, Af, Sf, Of}) SetFlag(flag, builder.getFalse());
        SetFlag(Zf, builder.getTrue());
        return;
    case X86_INS_LFENCE: case X86_INS_MFENCE: case X86_INS_SFENCE:
        builder.CreateFence(llvm::AtomicOrdering::SequentiallyConsistent);
        return;
    case X86_INS_MOV: case X86_INS_MOVABS: case X86_INS_MOVNTI:
        Write(instruction, 0, Read(instruction, 1, instruction.Bits(0)));
        return;
    case X86_INS_MOVZX:
        Write(instruction, 0, Resize(Read(instruction, 1), instruction.Bits(0)));
        return;
    case X86_INS_MOVSX: case X86_INS_MOVSXD:
        Write(instruction, 0, Resize(Read(instruction, 1), instruction.Bits(0), true));
        return;
    case X86_INS_LEA:
        Write(instruction, 0, Resize(Address(instruction, instruction.Op(1).mem, false), instruction.Bits(0)));
        return;
    case X86_INS_ADD: case X86_INS_ADC: case X86_INS_SUB: case X86_INS_SBB: case X86_INS_CMP:
    case X86_INS_AND: case X86_INS_OR: case X86_INS_XOR: case X86_INS_TEST:
        Arithmetic(instruction);
        return;
    case X86_INS_INC: case X86_INS_DEC: case X86_INS_NEG: case X86_INS_NOT:
        Unary(instruction);
        return;
    case X86_INS_SHL: case X86_INS_SAL: case X86_INS_SHR: case X86_INS_SAR: case X86_INS_ROL: case X86_INS_ROR:
        Shift(instruction);
        return;
    case X86_INS_IMUL: case X86_INS_MUL:
        Multiply(instruction);
        return;
    case X86_INS_DIV: case X86_INS_IDIV:
        Divide(instruction);
        return;
    case X86_INS_BT: case X86_INS_BTS: case X86_INS_BTR: case X86_INS_BTC:
        BitTest(instruction);
        return;
    case X86_INS_BSF: case X86_INS_BSR: case X86_INS_TZCNT: case X86_INS_LZCNT: case X86_INS_POPCNT:
        BitScan(instruction);
        return;
    case X86_INS_BSWAP: {
        auto* value = Read(instruction, 0);
        Write(instruction, 0, builder.CreateUnaryIntrinsic(llvm::Intrinsic::bswap, value));
        return;
    }
    case X86_INS_XCHG: case X86_INS_XADD: case X86_INS_CMPXCHG:
        Exchange(instruction);
        return;
    case X86_INS_CBW: WritePart(Rax, 16, Resize(ReadPart(Rax, 8), 16, true)); return;
    case X86_INS_CWDE: WritePart(Rax, 32, Resize(ReadPart(Rax, 16), 32, true)); return;
    case X86_INS_CDQE: SetGpr64(Rax, Resize(ReadPart(Rax, 32), 64, true)); return;
    case X86_INS_CWD: WritePart(Rdx, 16, builder.CreateAShr(ReadPart(Rax, 16), 15)); return;
    case X86_INS_CDQ: WritePart(Rdx, 32, builder.CreateAShr(ReadPart(Rax, 32), 31)); return;
    case X86_INS_CQO: SetGpr64(Rdx, builder.CreateAShr(Gpr64(Rax), 63)); return;
    case X86_INS_CLC: SetFlag(Cf, builder.getFalse()); return;
    case X86_INS_STC: SetFlag(Cf, builder.getTrue()); return;
    case X86_INS_CMC: SetFlag(Cf, builder.CreateNot(GetFlag(Cf))); return;
    case X86_INS_CLD: SetFlag(Df, builder.getFalse()); return;
    case X86_INS_STD: SetFlag(Df, builder.getTrue()); return;
    case X86_INS_PUSH:
        if (instruction.Op(0).size != 8) throw Unsupported{"16-bit push"};
        Push(Read(instruction, 0, 64));
        return;
    case X86_INS_POP:
        if (instruction.Op(0).size != 8) throw Unsupported{"16-bit pop"};
        Write(instruction, 0, Pop());
        return;
    case X86_INS_ENTER: {
        if (instruction.Prefixed(0x66)) throw Unsupported{"16-bit enter"};
        const auto size = static_cast<std::uint64_t>(instruction.Op(0).imm) & 0xFFFF;
        const auto level = static_cast<unsigned>(instruction.Op(1).imm) & 31;
        Push(Gpr64(Rbp));
        auto* frame = Gpr64(Rsp);
        if (level > 0) {
            auto* outer = Gpr64(Rbp);
            for (unsigned index = 1; index < level; ++index) {
                outer = builder.CreateSub(outer, builder.getInt64(8));
                Push(Load(builder.getInt64Ty(), outer));
            }
            Push(frame);
        }
        SetGpr64(Rbp, frame);
        SetGpr64(Rsp, builder.CreateSub(Gpr64(Rsp), builder.getInt64(size)));
        return;
    }
    case X86_INS_LEAVE:
        SetGpr64(Rsp, Gpr64(Rbp));
        SetGpr64(Rbp, Pop());
        return;
    case X86_INS_CALL:
        if (const auto target = instruction.DirectTarget()) CallGuest(*target, instruction.Next());
        else CallIndirect(Read(instruction, 0, 64), instruction.Next());
        return;
    case X86_INS_JMP:
        if (const auto target = instruction.DirectTarget()) Jump(*target);
        else if (const auto proven = provenSwitches.find(instruction.address); proven != provenSwitches.end()) JumpSwitch(Read(instruction, 0, 64), proven->second);
        else JumpIndirect(Read(instruction, 0, 64));
        return;
    case X86_INS_RET: {
        const std::uint64_t release = 8 + (x86.op_count == 1 ? static_cast<std::uint64_t>(x86.operands[0].imm) : 0);
        EmitReturn(release);
        return;
    }
    case X86_INS_XLATB: {
        auto* offset = builder.CreateAdd(Gpr64(Rbx), Resize(ReadPart(Rax, 8), 64));
        if (instruction.x86.addr_size == 4) offset = builder.CreateZExt(builder.CreateTrunc(offset, builder.getInt32Ty()), builder.getInt64Ty());
        if (instruction.Prefixed(X86_PREFIX_FS)) offset = builder.CreateAdd(offset, builder.CreateLoad(builder.getInt64Ty(), Field(StateLayout::FsBase)));
        if (instruction.Prefixed(X86_PREFIX_GS)) offset = builder.CreateAdd(offset, builder.CreateLoad(builder.getInt64Ty(), Field(StateLayout::GsBase)));
        WritePart(Rax, 8, Load(builder.getInt8Ty(), offset));
        return;
    }
    case X86_INS_CLZERO: {
        auto* address = Gpr64(Rax);
        if (instruction.x86.addr_size == 4) address = builder.CreateZExt(builder.CreateTrunc(address, builder.getInt32Ty()), builder.getInt64Ty());
        address = builder.CreateAnd(address, builder.getInt64(~std::uint64_t{63}));
        builder.CreateMemSet(Pointer(address), builder.getInt8(0), 64, llvm::MaybeAlign(64));
        return;
    }
    case X86_INS_RDFSBASE: case X86_INS_RDGSBASE: {
        const auto field = id == X86_INS_RDFSBASE ? StateLayout::FsBase : StateLayout::GsBase;
        Write(instruction, 0, Resize(builder.CreateLoad(builder.getInt64Ty(), Field(field)), instruction.Op(0).size * 8));
        return;
    }
    case X86_INS_WRFSBASE: case X86_INS_WRGSBASE: {
        const auto field = id == X86_INS_WRFSBASE ? StateLayout::FsBase : StateLayout::GsBase;
        builder.CreateStore(Resize(Read(instruction, 0, instruction.Op(0).size * 8), 64), Field(field));
        return;
    }
    case X86_INS_RDTSC: case X86_INS_RDTSCP: {
        auto* name = llvm::MetadataAsValue::get(context, llvm::MDNode::get(context, {llvm::MDString::get(context, "cntvct_el0")}));
        auto* counter = builder.CreateIntrinsic(llvm::Intrinsic::read_volatile_register, {builder.getInt64Ty()}, {name});
        SetGpr64(Rax, builder.CreateAnd(counter, builder.getInt64(0xFFFFFFFFull)));
        SetGpr64(Rdx, builder.CreateLShr(counter, 32));
        if (id == X86_INS_RDTSCP) SetGpr64(Rcx, builder.getInt64(0));
        return;
    }
    case X86_INS_XGETBV: {
        auto* known = builder.CreateICmpULE(ReadPart(Rcx, 32), builder.getInt32(1));
        SetGpr64(Rax, builder.CreateSelect(known, builder.getInt64(7), builder.getInt64(0)));
        SetGpr64(Rdx, builder.getInt64(0));
        return;
    }
    case X86_INS_RDRAND: case X86_INS_RDSEED: {
        const auto bits = instruction.Bits(0);
        auto random = module->getOrInsertFunction("aps5_random64", llvm::FunctionType::get(builder.getInt64Ty(), {}, false));
        Write(instruction, 0, Resize(builder.CreateCall(random), bits));
        SetFlag(Cf, builder.getTrue());
        for (const auto flag : {Pf, Af, Zf, Sf, Of}) SetFlag(flag, builder.getFalse());
        return;
    }
    case X86_INS_CMPXCHG8B: {
        auto* expected = builder.CreateOr(builder.CreateAnd(Gpr64(Rax), builder.getInt64(0xFFFFFFFFull)), builder.CreateShl(Gpr64(Rdx), 32));
        auto* desired = builder.CreateOr(builder.CreateAnd(Gpr64(Rbx), builder.getInt64(0xFFFFFFFFull)), builder.CreateShl(Gpr64(Rcx), 32));
        const auto ordering = llvm::AtomicOrdering::SequentiallyConsistent;
        auto* old = LockedUpdate(Address(instruction, instruction.Op(0).mem), 64,
            [&](llvm::Value* pointer) -> llvm::Value* { return builder.CreateExtractValue(builder.CreateAtomicCmpXchg(pointer, expected, desired, llvm::Align(8), ordering, ordering), 0); },
            [&](llvm::Value* value) { return builder.CreateSelect(builder.CreateICmpEQ(value, expected), desired, value); });
        auto* equal = builder.CreateICmpEQ(old, expected);
        SetFlag(Zf, equal);
        SetGpr64(Rax, builder.CreateSelect(equal, Gpr64(Rax), builder.CreateAnd(old, builder.getInt64(0xFFFFFFFFull))));
        SetGpr64(Rdx, builder.CreateSelect(equal, Gpr64(Rdx), builder.CreateLShr(old, 32)));
        return;
    }
    case X86_INS_CPUID:
        builder.CreateCall(cpuidRuntime, {state});
        return;
    case X86_INS_UD2: case X86_INS_INT3: case X86_INS_HLT: case X86_INS_INT: case X86_INS_INT1: case X86_INS_INTO:
    case X86_INS_STI: case X86_INS_CLI: case X86_INS_WBINVD: case X86_INS_INVD: case X86_INS_XEND:
        Trap(trapRuntime, instruction.address);
        return;
    case X86_INS_STOSB: case X86_INS_STOSW: case X86_INS_STOSD: case X86_INS_STOSQ:
    case X86_INS_MOVSB: case X86_INS_MOVSW: case X86_INS_MOVSQ:
        String(instruction);
        return;
    case X86_INS_MOVSD:
        // movsd is both the string move and the scalar double move; only the string form is lifted.
        if (x86.op_count == 2 && instruction.Memory(0) && instruction.Memory(1)) {
            String(instruction);
            return;
        }
        if (EmitVectorFloat(instruction)) return;
        throw Unsupported{instruction.mnemonic};
    case X86_INS_MOVAPS: case X86_INS_MOVUPS: case X86_INS_MOVAPD: case X86_INS_MOVUPD: case X86_INS_MOVDQA: case X86_INS_MOVDQU:
    case X86_INS_LDDQU: case X86_INS_MOVNTDQ: case X86_INS_MOVNTPS: case X86_INS_MOVNTPD: case X86_INS_MOVD: case X86_INS_MOVQ:
    case X86_INS_MOVNTDQA: case X86_INS_VMOVNTDQ: case X86_INS_VMOVNTDQA: case X86_INS_VMOVNTPS: case X86_INS_VMOVNTPD:
    case X86_INS_VMOVAPS: case X86_INS_VMOVUPS: case X86_INS_VMOVAPD: case X86_INS_VMOVUPD: case X86_INS_VMOVDQA: case X86_INS_VMOVDQU:
    case X86_INS_VMOVD: case X86_INS_VMOVQ:
        VectorMove(instruction);
        return;
    case X86_INS_PXOR: case X86_INS_XORPS: case X86_INS_XORPD: case X86_INS_PAND: case X86_INS_ANDPS: case X86_INS_ANDPD:
    case X86_INS_POR: case X86_INS_ORPS: case X86_INS_ORPD: case X86_INS_PANDN: case X86_INS_ANDNPS: case X86_INS_ANDNPD:
    case X86_INS_VPXOR: case X86_INS_VXORPS: case X86_INS_VXORPD: case X86_INS_VPAND: case X86_INS_VANDPS: case X86_INS_VANDPD:
    case X86_INS_VPOR: case X86_INS_VORPS: case X86_INS_VORPD: case X86_INS_VPANDN: case X86_INS_VANDNPS: case X86_INS_VANDNPD:
        VectorLogic(instruction);
        return;
    case X86_INS_VZEROUPPER: case X86_INS_VZEROALL:
        for (unsigned i = 0; i < 16; ++i) {
            if (id == X86_INS_VZEROALL) builder.CreateStore(Const(256, 0), Field(StateLayout::Ymm + i * 32));
            else builder.CreateStore(Const(128, 0), Field(StateLayout::Ymm + i * 32 + 16));
        }
        return;
    default:
        if (id == X86_INS_CMPSD && x86.op_count == 2 && instruction.Memory(0) && instruction.Memory(1) && EmitExtra(instruction)) return;
        if (EmitVectorInteger(instruction) || EmitVectorFloat(instruction) || EmitBits(instruction) || EmitExtra(instruction)) return;
        throw Unsupported{instruction.mnemonic};
    }
}

// Removes what a failed instruction emitted: its own block's instructions and the blocks it appended.
void Lifter::Impl::Discard(llvm::BasicBlock* block, std::size_t keepBlocks) {
    std::vector<llvm::BasicBlock*> appended;
    for (auto it = std::next(current->begin(), static_cast<std::ptrdiff_t>(keepBlocks)); it != current->end(); ++it) appended.push_back(&*it);
    for (auto* extra : appended) extra->dropAllReferences();
    while (!block->empty()) block->back().eraseFromParent();
    for (auto* extra : appended) {
        if (extra == dispatchBlock) {
            dispatchBlock = nullptr;
            dispatchTarget = nullptr;
        }
        extra->eraseFromParent();
    }
}

void Lifter::Impl::LiftFunction(std::uint64_t entry, const std::set<std::uint64_t>& addresses, Statistics& stats) {
    current = lifted.at(entry);
    currentEntry = entry;
    returnsTwiceReturns.clear();
    for (const auto address : addresses) {
        const auto& instruction = Decode(address);
        if (CallsReturnsTwice(instruction) && addresses.count(instruction.Next()) != 0) returnsTwiceReturns.push_back(instruction.Next());
    }
    routine = routines.count(entry) != 0;
    const bool calls = std::any_of(addresses.begin(), addresses.end(), [&](std::uint64_t address) { return Decode(address).id == X86_INS_CALL; });
    unwinds = landingPadFunctions.count(entry) != 0 || !returnsTwiceReturns.empty() || (routine && calls);
    if (unwinds) current->setPersonalityFn(personality);
    state = current->getArg(0);
    blocks.clear();
    branchTargets.clear();
    dispatchBlock = nullptr;
    dispatchTarget = nullptr;
    auto* prologue = NewBlock("entry");
    for (const auto address : addresses) blocks[address] = llvm::BasicBlock::Create(context, "x" + Hex(address - imageBegin), current);
    for (const auto address : addresses) {
        const auto& instruction = Decode(address);
        const auto target = instruction.DirectTarget();
        if (target && (instruction.id == X86_INS_JMP || IsConditionalJump(instruction.id)) && blocks.count(*target) != 0) branchTargets.insert(*target);
    }
    provenSwitches = ProvenSwitches(entry, addresses);
    stats.provenSwitches += provenSwitches.size();
    for (const auto& [jump, targets] : provenSwitches) stats.provenTargets += targets.size();
    branchTargets.insert(entry);
    if (const auto found = tableTargets.find(entry); found != tableTargets.end()) {
        for (const auto target : found->second) {
            if (blocks.count(target) != 0) branchTargets.insert(target);
        }
    }
    functionSetsFrame = SetsFramePointer(addresses);
    if (ordering == Ordering::Branch) FindBranchLoads(addresses);
    builder.SetInsertPoint(prologue);
    frameTop = unwinds ? builder.CreateAdd(Gpr64(Rsp), builder.getInt64(8)) : nullptr;
    entryRsp = nullptr;
    entryReturn = nullptr;
    if (routine ? UsesStack(addresses) : ReplacesStack(addresses)) {
        entryRsp = Gpr64(Rsp);
        entryReturn = builder.CreateLoad(builder.getInt64Ty(), Pointer(entryRsp));
    }
    localFlags = nullptr;
    if (localFlagsEnabled) {
        localFlags = builder.CreateAlloca(llvm::ArrayType::get(builder.getInt8Ty(), 8), nullptr, "flags");
        builder.CreateStore(llvm::ConstantAggregateZero::get(llvm::ArrayType::get(builder.getInt8Ty(), 8)), localFlags);
    }
    static const std::set<std::uint64_t> probes = [] {
        std::set<std::uint64_t> listed;
        if (const char* text = std::getenv("APS5_TRANSLATOR_ENTRY_PROBES")) {
            std::string list(text);
            std::size_t at = 0;
            while (at < list.size()) {
                const auto comma = list.find(',', at);
                listed.insert(std::stoull(list.substr(at, comma == std::string::npos ? std::string::npos : comma - at), nullptr, 16));
                if (comma == std::string::npos) break;
                at = comma + 1;
            }
        }
        return listed;
    }();
    if (probes.count(entry - imageBegin) != 0) {
        auto probe = module->getOrInsertFunction("aps5_probe", llvm::FunctionType::get(builder.getVoidTy(), {builder.getPtrTy(), builder.getInt64Ty()}, false));
        builder.CreateCall(probe, {state, builder.getInt64(entry - imageBegin)});
    }
    builder.CreateBr(blocks.at(entry));
    const auto polls = PollAddresses(addresses);
    for (const auto address : addresses) {
        const auto& instruction = Decode(address);
        auto* block = blocks.at(address);
        builder.SetInsertPoint(block);
        const auto keep = current->size();
        try {
            if (instruction.size == 0) throw Unsupported{"(undecodable)"};
            currentAddress = address;
            if (polls.count(address) != 0) EmitPoll(address);
            Emit(instruction);
            ++stats.instructions;
            if (!builder.GetInsertBlock()->hasTerminator()) {
                if (const auto next = blocks.find(instruction.Next()); next != blocks.end()) builder.CreateBr(next->second);
                else Trap(unsupportedRuntime, instruction.Next());
            }
        } catch (const Unsupported& unsupported) {
            Discard(block, keep);
            builder.SetInsertPoint(block);
            ++stats.unsupported[unsupported.what];
            stats.unsupportedFirst.emplace(unsupported.what, address - imageBegin);
            Trap(unsupportedRuntime, address);
        }
    }
    if (aliasTagsEnabled) TagAccesses();
    std::string problem;
    llvm::raw_string_ostream report(problem);
    if (llvm::verifyFunction(*current, &report)) {
        ++stats.unsupported["invalid IR"];
        stats.unsupportedFirst.emplace("invalid IR", entry - imageBegin);
        if (std::getenv("APS5_TRANSLATOR_REPORT_INVALID") != nullptr) {
            std::fprintf(stderr, "invalid IR in g_%s: %s\n", Hex(entry - imageBegin).c_str(), problem.substr(0, 300).c_str());
            for (auto& block : *current) {
                for (auto& instruction : block) {
                    if (!llvm::isa<llvm::BitCastInst>(&instruction)) continue;
                    auto* cast = llvm::cast<llvm::BitCastInst>(&instruction);
                    if (cast->getSrcTy()->getPrimitiveSizeInBits() != cast->getDestTy()->getPrimitiveSizeInBits()) std::fprintf(stderr, "  in block %s\n", block.getName().str().c_str());
                }
            }
        }
        current->deleteBody();
        auto* body = llvm::BasicBlock::Create(context, "invalid", current);
        builder.SetInsertPoint(body);
        Trap(unsupportedRuntime, entry);
    }
}

bool Lifter::Impl::SetsFramePointer(const std::set<std::uint64_t>& addresses) const {
    for (const auto address : addresses) {
        const auto& instruction = Decode(address);
        if (instruction.size == 0 || instruction.x86.op_count != 2 || instruction.Op(0).type != X86_OP_REG || instruction.Op(0).reg != X86_REG_RBP) continue;
        if (instruction.id == X86_INS_MOV && instruction.Op(1).type == X86_OP_REG && instruction.Op(1).reg == X86_REG_RSP) return true;
        if (instruction.id == X86_INS_LEA && instruction.Op(1).mem.base == X86_REG_RSP && instruction.Op(1).mem.index == X86_REG_INVALID) return true;
    }
    return false;
}

void Lifter::Impl::FindBranchLoads(const std::set<std::uint64_t>& addresses) {
    branchLoads.clear();
    const std::vector<std::uint64_t> order(addresses.begin(), addresses.end());
    constexpr std::uint64_t FlagBits = X86_EFLAGS_MODIFY_ZF | X86_EFLAGS_MODIFY_CF | X86_EFLAGS_MODIFY_SF | X86_EFLAGS_MODIFY_OF;
    auto memoryOperand = [](const Instruction& instruction) {
        for (unsigned i = 0; i < instruction.x86.op_count; ++i) {
            if (instruction.Memory(i)) return true;
        }
        return false;
    };
    for (std::size_t at = 0; at < order.size(); ++at) {
        const auto& consumer = Decode(order[at]);
        if (ConditionOf(consumer.id) == Condition::None) continue;
        std::size_t setter = at;
        bool found = false;
        for (std::size_t back = 1; back <= 4 && back <= at; ++back) {
            const auto& candidate = Decode(order[at - back]);
            if (candidate.size == 0 || candidate.Next() != Decode(order[at - back + 1]).address) break;
            if (candidate.x86.eflags & FlagBits) {
                setter = at - back;
                found = true;
                break;
            }
        }
        if (!found) continue;
        const auto& flags = Decode(order[setter]);
        if (memoryOperand(flags) && flags.id != X86_INS_LEA) branchLoads.insert(flags.address);
        for (unsigned i = 0; i < flags.x86.op_count; ++i) {
            if (flags.Op(i).type != X86_OP_REG) continue;
            const auto wanted = RegisterOf(flags.Op(i).reg);
            if (wanted.kind != Register::Gpr) continue;
            for (std::size_t back = 1; back <= 8 && back <= setter; ++back) {
                const auto& source = Decode(order[setter - back]);
                if (source.size == 0 || source.Next() != Decode(order[setter - back + 1]).address) break;
                if (source.x86.op_count == 0 || source.Op(0).type != X86_OP_REG) continue;
                const auto written = RegisterOf(source.Op(0).reg);
                if (written.kind != Register::Gpr || written.index != wanted.index) continue;
                const bool move = source.id == X86_INS_MOV || source.id == X86_INS_MOVZX || source.id == X86_INS_MOVSX || source.id == X86_INS_MOVSXD;
                if (move && source.Memory(1)) branchLoads.insert(source.address);
                break;
            }
        }
    }
}

void Lifter::Impl::TagAccesses() {
    if (stateAccess == nullptr) {
        llvm::MDBuilder metadata(context);
        auto* root = metadata.createTBAARoot("aps5 translated");
        stateAccess = metadata.createTBAAStructTagNode(metadata.createTBAAScalarTypeNode("guest state", root), metadata.createTBAAScalarTypeNode("guest state", root), 0);
        guestAccess = metadata.createTBAAStructTagNode(metadata.createTBAAScalarTypeNode("guest memory", root), metadata.createTBAAScalarTypeNode("guest memory", root), 0);
    }
    auto basedOnState = [&](llvm::Value* pointer) {
        pointer = pointer->stripInBoundsConstantOffsets();
        return pointer == state;
    };
    for (auto& block : *current) {
        for (auto& instruction : block) {
            llvm::Value* pointer = nullptr;
            if (auto* load = llvm::dyn_cast<llvm::LoadInst>(&instruction)) pointer = load->getPointerOperand();
            else if (auto* store = llvm::dyn_cast<llvm::StoreInst>(&instruction)) pointer = store->getPointerOperand();
            else continue;
            if (llvm::isa<llvm::AllocaInst>(pointer->stripInBoundsConstantOffsets())) continue;
            instruction.setMetadata(llvm::LLVMContext::MD_tbaa, basedOnState(pointer) ? stateAccess : guestAccess);
        }
    }
}

// The guest image: the loaded segments at their offsets from the lowest one, with each 8-byte slot a
// supported relocation targets replaced by a symbolic pointer the host linker resolves. Imports bind
// to the host libraries by their NID ("<nid>#<library>#<module>" exports as "<nid>").
void Lifter::Impl::EmitImage(Statistics& stats) {
    const auto size = elf.ImageEnd() - imageBegin;
    std::vector<std::uint8_t> bytes(size);
    for (const auto& segment : elf.Loads()) std::memcpy(bytes.data() + (segment.vaddr - imageBegin), elf.Bytes().data() + segment.fileOffset, segment.fileSize);
    std::map<std::uint64_t, const Relocation*> slots;
    for (const auto& relocation : elf.Relocations()) {
        const auto type = relocation.type;
        const bool ownTlsModule = type == RelocationTlsModule && !moduleName.empty() && elf.Tls().memorySize != 0 &&
            (relocation.symbol == 0 || (relocation.symbol < elf.Symbols().size() && elf.Symbols()[relocation.symbol].section != 0));
        if (type != RelocationAbsolute64 && type != RelocationGlobDat && type != RelocationJumpSlot && type != RelocationRelative && !ownTlsModule) {
            ++stats.unsupported["relocation type " + std::to_string(type)];
            continue;
        }
        if (relocation.offset < imageBegin || relocation.offset + 8 > imageBegin + size) continue;
        slots[relocation.offset - imageBegin] = &relocation;
    }
    std::vector<llvm::Type*> types;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> pieces; // offset, size; size 0 is a relocated slot
    std::uint64_t at = 0;
    std::map<std::uint64_t, const Relocation*> unaligned;
    for (auto it = slots.begin(); it != slots.end();) {
        if (it->first % 8 == 0) {
            ++it;
            continue;
        }
        unaligned.insert(*it);
        it = slots.erase(it);
    }
    for (const auto& [offset, relocation] : slots) {
        if (offset < at) continue;
        if (offset > at) pieces.emplace_back(at, offset - at);
        pieces.emplace_back(offset, 0);
        at = offset + 8;
    }
    if (at < size) pieces.emplace_back(at, size - at);
    for (const auto& [offset, length] : pieces) types.push_back(length == 0 ? static_cast<llvm::Type*>(builder.getPtrTy()) : llvm::ArrayType::get(builder.getInt8Ty(), length));
    auto* type = llvm::StructType::get(context, types, true);
    image = new llvm::GlobalVariable(*module, type, false, llvm::GlobalValue::ExternalLinkage, nullptr, GlobalName("aps5_guest_image"));
    image->setAlignment(llvm::Align(0x4000));
    std::vector<llvm::Constant*> values;
    for (const auto& [offset, length] : pieces) {
        if (length == 0) {
            values.push_back(SlotValue(*slots.at(offset)));
            continue;
        }
        const auto* begin = bytes.data() + offset;
        if (std::all_of(begin, begin + length, [](std::uint8_t byte) { return byte == 0; })) values.push_back(llvm::ConstantAggregateZero::get(llvm::ArrayType::get(builder.getInt8Ty(), length)));
        else values.push_back(llvm::ConstantDataArray::get(context, llvm::ArrayRef<std::uint8_t>(begin, length)));
    }
    image->setInitializer(llvm::ConstantStruct::get(type, values));
    if (!unaligned.empty()) {
        auto* rowType = llvm::StructType::get(context, {builder.getInt64Ty(), builder.getPtrTy()});
        std::vector<llvm::Constant*> rows;
        for (const auto& [offset, relocation] : unaligned) rows.push_back(llvm::ConstantStruct::get(rowType, {builder.getInt64(offset), SlotValue(*relocation)}));
        auto* tableType = llvm::ArrayType::get(rowType, rows.size());
        fixups = new llvm::GlobalVariable(*module, tableType, true, llvm::GlobalValue::ExternalLinkage, llvm::ConstantArray::get(tableType, rows), GlobalName("aps5_guest_fixups"));
        fixupCount = rows.size();
        new llvm::GlobalVariable(*module, builder.getInt64Ty(), true, llvm::GlobalValue::ExternalLinkage, builder.getInt64(fixupCount), GlobalName("aps5_guest_fixup_count"));
    }
    std::uint64_t zeroTail = size;
    while (zeroTail > 0 && bytes[zeroTail - 1] == 0) --zeroTail;
    for (const auto& [offset, relocation] : slots) zeroTail = std::max<std::uint64_t>(zeroTail, offset + 8);
    for (const auto& [offset, relocation] : unaligned) zeroTail = std::max<std::uint64_t>(zeroTail, offset + 8);
    new llvm::GlobalVariable(*module, builder.getInt64Ty(), true, llvm::GlobalValue::ExternalLinkage, builder.getInt64(zeroTail), GlobalName("aps5_guest_zero_tail"));
    std::uint64_t writable = size;
    for (const auto& segment : elf.Loads()) {
        if ((segment.flags & 2u) != 0) writable = std::min(writable, segment.vaddr - imageBegin);
    }
    new llvm::GlobalVariable(*module, builder.getInt64Ty(), true, llvm::GlobalValue::ExternalLinkage, builder.getInt64(std::min(writable, zeroTail)), GlobalName("aps5_guest_writable_start"));
}

llvm::Constant* Lifter::Impl::SlotValue(const Relocation& relocation) {
    auto offsetFrom = [&](llvm::Constant* base, std::int64_t offset) -> llvm::Constant* {
        if (offset == 0) return base;
        return llvm::ConstantExpr::getGetElementPtr(builder.getInt8Ty(), base, builder.getInt64(static_cast<std::uint64_t>(offset)));
    };
    if (relocation.type == RelocationRelative) return offsetFrom(image, relocation.addend - static_cast<std::int64_t>(imageBegin));
    if (relocation.type == RelocationTlsModule) return tlsDescriptor;
    const auto& symbol = elf.Symbols().at(relocation.symbol);
    if (symbol.section != 0) return offsetFrom(image, static_cast<std::int64_t>(symbol.value - imageBegin) + relocation.addend);
    const auto name = symbol.name.substr(0, symbol.name.find('#'));
    llvm::GlobalValue* import = module->getNamedValue(name);
    if (import == nullptr) {
        if ((symbol.info & 0xf) == SymbolTypeFunction) import = llvm::Function::Create(llvm::FunctionType::get(builder.getVoidTy(), false), llvm::GlobalValue::ExternalLinkage, name, module);
        else import = new llvm::GlobalVariable(*module, builder.getInt8Ty(), false, llvm::GlobalValue::ExternalLinkage, nullptr, name);
        if ((symbol.info >> 4) == SymbolBindingWeak) import->setLinkage(llvm::GlobalValue::ExternalWeakLinkage);
    }
    return offsetFrom(import, relocation.addend);
}

void Lifter::Impl::EmitTables() {
    auto* rowType = llvm::StructType::get(context, {builder.getInt64Ty(), builder.getPtrTy()});
    std::vector<llvm::Constant*> rows;
    for (const auto& [entry, function] : lifted) rows.push_back(llvm::ConstantStruct::get(rowType, {builder.getInt64(entry - imageBegin), function}));
    auto* tableType = llvm::ArrayType::get(rowType, rows.size());
    auto constant = [&](llvm::Type* type, llvm::Constant* value, const std::string& name) {
        new llvm::GlobalVariable(*module, type, true, llvm::GlobalValue::ExternalLinkage, value, name);
    };
    constant(tableType, llvm::ConstantArray::get(tableType, rows), GlobalName("aps5_guest_functions"));
    constant(builder.getInt64Ty(), builder.getInt64(rows.size()), GlobalName("aps5_guest_function_count"));
    constant(builder.getInt64Ty(), builder.getInt64(elf.ImageEnd() - imageBegin), GlobalName("aps5_guest_image_size"));
    constant(builder.getInt64Ty(), builder.getInt64(elf.Entry() - imageBegin), GlobalName("aps5_guest_entry"));
    const auto& tls = elf.Tls();
    auto* tlsType = llvm::ArrayType::get(builder.getInt64Ty(), 4);
    constant(tlsType, llvm::ConstantDataArray::get(context, llvm::ArrayRef<std::uint64_t>{tls.memorySize != 0 ? tls.vaddr - imageBegin : 0, tls.fileSize, tls.memorySize, elf.TlsAlign()}),
             GlobalName("aps5_guest_tls"));
}

// __APS5DATA,__meta, as the relinker writes it for the Rosetta mode (MacOsImage.cpp): libc emulates
// dl_iterate_phdr from the load bias and the original program headers, which is how the guest finds
// its PT_SCE_PROCPARAM. The TLS slots stay zero; the translator runtime sets up guest TLS itself.
void Lifter::Impl::EmitImageMetadata() {
    constexpr std::uint64_t Version = 2, ReservedWords = 9;
    const auto& headers = elf.ProgramHeaders();
    auto* i64 = builder.getInt64Ty();
    auto* headerBytes = llvm::ArrayType::get(builder.getInt8Ty(), headers.size());
    auto* type = llvm::StructType::get(context, {i64, builder.getPtrTy(), llvm::ArrayType::get(i64, ReservedWords), i64, headerBytes}, true);
    auto* loadBias = llvm::ConstantExpr::getGetElementPtr(builder.getInt8Ty(), image, builder.getInt64(0 - imageBegin));
    auto* value = llvm::ConstantStruct::get(type, {builder.getInt64(Version), loadBias, llvm::ConstantAggregateZero::get(llvm::ArrayType::get(i64, ReservedWords)),
                                                   builder.getInt64(headers.size() / 56), llvm::ConstantDataArray::get(context, llvm::ArrayRef<std::uint8_t>(headers))});
    auto* meta = new llvm::GlobalVariable(*module, type, false, llvm::GlobalValue::InternalLinkage, value, "aps5_guest_meta");
    meta->setSection("__APS5DATA,__meta");
    meta->setAlignment(llvm::Align(8));
    llvm::appendToUsed(*module, {meta});
}

void Lifter::Impl::EmitLinkedModule() {
    auto* i64 = builder.getInt64Ty();
    auto* ptr = builder.getPtrTy();
    const auto& headers = elf.ProgramHeaders();
    auto* bytes = llvm::ConstantDataArray::get(context, llvm::ArrayRef<std::uint8_t>(headers));
    auto* table = new llvm::GlobalVariable(*module, bytes->getType(), true, llvm::GlobalValue::InternalLinkage, bytes, "aps5_module_headers");
    table->setAlignment(llvm::Align(8));
    auto* loadBias = llvm::ConstantExpr::getGetElementPtr(builder.getInt8Ty(), image, builder.getInt64(0 - imageBegin));
    auto* type = llvm::StructType::get(context, {ptr, ptr, ptr, i64});
    auto* value = llvm::ConstantStruct::get(type, {loadBias, builder.CreateGlobalString(elf.FileName() + ".guest.prx", "", 0, module), table, builder.getInt64(headers.size() / 56)});
    auto* linked = new llvm::GlobalVariable(*module, type, false, llvm::GlobalValue::InternalLinkage, value, "aps5_linked_module");
    linked->setSection("__APS5DATA,__modules");
    linked->setAlignment(llvm::Align(8));
    llvm::appendToUsed(*module, {linked});
}

std::string Lifter::Impl::GlobalName(const std::string& name) const {
    if (moduleName.empty()) return name;
    constexpr std::string_view guest = "aps5_guest_";
    if (name.starts_with(guest)) return "aps5_module_" + moduleName + "_" + name.substr(guest.size());
    return moduleName + "_" + name;
}

void Lifter::Impl::EmitDependencies() {
    auto* ptr = builder.getPtrTy();
    std::vector<llvm::Constant*> needed;
    for (const auto& name : elf.Needed()) needed.push_back(builder.CreateGlobalString(name, "", 0, module));
    auto* neededType = llvm::ArrayType::get(ptr, needed.size());
    auto* names = new llvm::GlobalVariable(*module, neededType, true, llvm::GlobalValue::InternalLinkage, llvm::ConstantArray::get(neededType, needed));
    auto* type = llvm::StructType::get(context, {ptr, ptr, builder.getInt64Ty(), builder.getInt64Ty()});
    auto* value = llvm::ConstantStruct::get(type, {builder.CreateGlobalString(elf.FileName(), "", 0, module), names, builder.getInt64(needed.size()), builder.getInt64(elf.HasInitEntry() ? 1 : 0)});
    new llvm::GlobalVariable(*module, type, true, llvm::GlobalValue::ExternalLinkage, value, GlobalName("aps5_guest_dependencies"));
}

void Lifter::Impl::EmitModule() {
    auto* i64 = builder.getInt64Ty();
    auto* ptr = builder.getPtrTy();
    auto at = [&](std::uint64_t offset) -> llvm::Constant* {
        return offset == 0 ? static_cast<llvm::Constant*>(image) : llvm::ConstantExpr::getGetElementPtr(builder.getInt8Ty(), image, builder.getInt64(offset));
    };
    if (tlsDescriptor != nullptr) {
        const auto& tls = elf.Tls();
        const auto alignment = std::max<std::uint64_t>(elf.TlsAlign(), 1);
        const auto blockSize = (tls.memorySize + alignment - 1) / alignment * alignment;
        auto* type = llvm::cast<llvm::StructType>(tlsDescriptor->getValueType());
        tlsDescriptor->setInitializer(llvm::ConstantStruct::get(type, {builder.getInt64(1), tls.fileSize != 0 ? at(tls.vaddr - imageBegin) : llvm::ConstantPointerNull::get(ptr),
                                                                       builder.getInt64(tls.fileSize), builder.getInt64(blockSize), builder.getInt64(alignment), builder.getInt64(0)}));
    }
    std::set<std::string> exported;
    if (const char* skip = std::getenv("APS5_TRANSLATOR_MODULE_SKIP")) {
        std::ifstream list(skip);
        for (std::string line; std::getline(list, line);) {
            if (!line.empty()) exported.insert(line);
        }
    }
    for (const auto& symbol : elf.Symbols()) {
        const auto binding = symbol.info >> 4, visibility = symbol.other & 3;
        if (symbol.section == 0 || symbol.section >= 0xff00 || (binding != 1 && binding != SymbolBindingWeak) || visibility == 1 || visibility == 2) continue;
        if ((symbol.info & 0xf) == SymbolTypeTls) continue;
        const auto name = symbol.name.substr(0, symbol.name.find('#'));
        if (name.size() != 11 || name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-") != std::string::npos) continue;
        if (!exported.insert(name).second || module->getNamedValue(name) != nullptr) continue;
        llvm::GlobalAlias::create(builder.getInt8Ty(), 0, llvm::GlobalValue::ExternalLinkage, name, at(symbol.value - imageBegin), module);
    }
    std::vector<std::uint64_t> initializers;
    for (const auto address : elf.InitFunctions()) initializers.push_back(address - imageBegin);
    auto* initType = llvm::ArrayType::get(i64, initializers.size());
    auto* inits = new llvm::GlobalVariable(*module, initType, true, llvm::GlobalValue::InternalLinkage, llvm::ConstantDataArray::get(context, llvm::ArrayRef<std::uint64_t>(initializers)),
                                           GlobalName("aps5_guest_initializers"));
    auto* functions = module->getNamedGlobal(GlobalName("aps5_guest_functions"));
    auto* count = llvm::cast<llvm::GlobalVariable>(module->getNamedGlobal(GlobalName("aps5_guest_function_count")))->getInitializer();
    auto* recordType = llvm::StructType::get(context, {ptr, i64, ptr, i64, ptr, i64, ptr, ptr, i64});
    auto* record = llvm::ConstantStruct::get(recordType, {image, builder.getInt64(elf.ImageEnd() - imageBegin), functions, count, inits, builder.getInt64(initializers.size()),
                                                          tlsDescriptor != nullptr ? static_cast<llvm::Constant*>(tlsDescriptor) : llvm::ConstantPointerNull::get(ptr),
                                                          fixups != nullptr ? static_cast<llvm::Constant*>(fixups) : llvm::ConstantPointerNull::get(ptr), builder.getInt64(fixupCount)});
    new llvm::GlobalVariable(*module, recordType, true, llvm::GlobalValue::ExternalLinkage, record, "aps5_record_" + moduleName);
}

void Lifter::Impl::Census(const Instruction& instruction, Statistics& stats) {
    if (instruction.size == 0) return;
    ++stats.mnemonics[instruction.mnemonic];
    const auto id = instruction.id;
    if (instruction.Prefixed(X86_PREFIX_LOCK)) ++stats.locked;
    if (id == X86_INS_MFENCE || id == X86_INS_LFENCE || id == X86_INS_SFENCE) ++stats.fences;
    if (instruction.Prefixed(X86_PREFIX_REP) || instruction.Prefixed(X86_PREFIX_REPNE)) ++stats.strings;
    if ((id == X86_INS_CALL || id == X86_INS_JMP) && !instruction.DirectTarget()) ++(id == X86_INS_CALL ? stats.indirectCalls : stats.indirectJumps);
    if (id == X86_INS_LEA || id == X86_INS_NOP || id == X86_INS_PREFETCHT0 || id == X86_INS_PREFETCHT1 || id == X86_INS_PREFETCHT2 || id == X86_INS_PREFETCHNTA) return;
    if (id == X86_INS_PUSH || id == X86_INS_POP || id == X86_INS_CALL || id == X86_INS_RET) {
        bool memory = false;
        for (unsigned i = 0; i < instruction.x86.op_count; ++i) memory = memory || instruction.Memory(i);
        if (!memory) {
            ++stats.memoryStack;
            return;
        }
    }
    for (unsigned i = 0; i < instruction.x86.op_count; ++i) {
        if (!instruction.Memory(i)) continue;
        const auto& op = instruction.Op(i);
        const auto base = op.mem.base;
        if (base == X86_REG_RBP && !functionSetsFrame) {
            ++stats.memoryRbpGeneral;
            if (op.access & CS_AC_READ || op.access == 0) ++stats.memoryRbpGeneralLoads;
        }
        if (base == X86_REG_RSP || base == X86_REG_RBP) ++stats.memoryStack;
        else if (base == X86_REG_RIP) ++stats.memoryRip;
        else {
            ++stats.memoryOther;
            if (op.access & CS_AC_WRITE) ++stats.memoryStoresOther;
            if (op.access & CS_AC_READ || op.access == 0) ++stats.memoryLoadsOther;
        }
        if (id == X86_INS_XCHG) ++stats.xchgMemory;
        break;
    }
}

Lifter::Lifter(const Elf& elf, llvm::LLVMContext& context) : impl(std::make_unique<Impl>(elf, context)) {}

Lifter::~Lifter() = default;

namespace {

std::optional<std::uint64_t> FdeLsda(const Elf& elf, std::uint64_t fdeAddress);
std::vector<CallSite> CallSites(const Elf& elf, std::uint64_t functionStart, std::uint64_t lsda);

std::map<std::uint64_t, std::uint64_t> UnwindRanges(const Elf& elf, std::map<std::uint64_t, std::vector<CallSite>>& sites) {
    std::map<std::uint64_t, std::uint64_t> starts;
    const auto& headers = elf.ProgramHeaders();
    for (std::size_t offset = 0; offset + 56 <= headers.size(); offset += 56) {
        std::uint32_t type = 0;
        std::uint64_t vaddr = 0;
        std::memcpy(&type, headers.data() + offset, 4);
        std::memcpy(&vaddr, headers.data() + offset + 16, 8);
        if (type != 0x6474e550u) continue;
        const auto* header = elf.At(vaddr, 12);
        if (header == nullptr || header[0] != 1 || header[2] != 0x03 || header[3] != 0x3b) return starts;
        std::uint32_t count = 0;
        std::memcpy(&count, header + 8, 4);
        const auto* table = elf.At(vaddr + 12, std::uint64_t{count} * 8);
        if (table == nullptr) return starts;
        for (std::uint32_t i = 0; i < count; ++i) {
            std::int32_t location = 0, fde = 0;
            std::memcpy(&location, table + i * 8, 4);
            std::memcpy(&fde, table + i * 8 + 4, 4);
            const auto start = vaddr + static_cast<std::uint64_t>(static_cast<std::int64_t>(location));
            const auto fdeAddress = vaddr + static_cast<std::uint64_t>(static_cast<std::int64_t>(fde));
            std::uint64_t end = 0;
            if (const auto* entry = elf.At(fdeAddress, 16)) {
                std::uint32_t range = 0;
                std::memcpy(&range, entry + 12, 4);
                end = start + range;
            }
            starts[start] = end;
            if (const auto lsda = FdeLsda(elf, fdeAddress)) {
                auto found = CallSites(elf, start, *lsda);
                if (!found.empty()) sites[start] = std::move(found);
            }
        }
    }
    return starts;
}

}

namespace {

class EhReader {
public:
    EhReader(const Elf& elf, std::uint64_t at) : elf(elf), at(at) {}

    std::uint64_t Where() const { return at; }
    void Seek(std::uint64_t address) { at = address; }
    bool Good() const { return good; }

    std::uint64_t Fixed(unsigned bytes) {
        const auto* data = elf.At(at, bytes);
        if (data == nullptr) {
            good = false;
            return 0;
        }
        std::uint64_t value = 0;
        std::memcpy(&value, data, bytes);
        at += bytes;
        return value;
    }

    std::int64_t Signed(unsigned bytes) {
        const auto value = Fixed(bytes);
        const unsigned shift = 64 - bytes * 8;
        return static_cast<std::int64_t>(value << shift) >> shift;
    }

    std::uint64_t Uleb() {
        std::uint64_t value = 0;
        for (unsigned shift = 0; good; shift += 7) {
            const auto byte = Fixed(1);
            if (shift < 64) value |= (byte & 0x7f) << shift;
            if ((byte & 0x80) == 0) break;
        }
        return value;
    }

    std::int64_t Sleb() {
        std::uint64_t value = 0;
        unsigned shift = 0;
        std::uint64_t byte = 0;
        do {
            byte = Fixed(1);
            if (shift < 64) value |= (byte & 0x7f) << shift;
            shift += 7;
        } while (good && (byte & 0x80) != 0);
        if (shift < 64 && (byte & 0x40) != 0) value |= ~std::uint64_t{0} << shift;
        return static_cast<std::int64_t>(value);
    }

    std::optional<std::uint64_t> Encoded(std::uint8_t encoding) {
        if (encoding == 0xff) return std::nullopt;
        const auto place = at;
        std::uint64_t value = 0;
        switch (encoding & 0x0f) {
        case 0x00: value = Fixed(8); break;
        case 0x01: value = Uleb(); break;
        case 0x02: value = Fixed(2); break;
        case 0x03: value = Fixed(4); break;
        case 0x04: value = Fixed(8); break;
        case 0x09: value = static_cast<std::uint64_t>(Sleb()); break;
        case 0x0a: value = static_cast<std::uint64_t>(Signed(2)); break;
        case 0x0b: value = static_cast<std::uint64_t>(Signed(4)); break;
        case 0x0c: value = Fixed(8); break;
        default: good = false; return std::nullopt;
        }
        switch (encoding & 0x70) {
        case 0x00: break;
        case 0x10: value += place; break;
        default: good = false; return std::nullopt;
        }
        if ((encoding & 0x80) != 0) {
            good = false;
            return std::nullopt;
        }
        return value;
    }

    std::string String() {
        std::string text;
        while (good) {
            const auto byte = Fixed(1);
            if (byte == 0) break;
            text.push_back(static_cast<char>(byte));
        }
        return text;
    }

private:
    const Elf& elf;
    std::uint64_t at;
    bool good = true;
};

std::optional<std::uint64_t> FdeLsda(const Elf& elf, std::uint64_t fdeAddress) {
    EhReader fde(elf, fdeAddress);
    const auto length = fde.Fixed(4);
    if (length == 0 || length == 0xffffffffu) return std::nullopt;
    const auto pointerField = fde.Where();
    const auto cieOffset = fde.Fixed(4);
    if (!fde.Good() || cieOffset == 0) return std::nullopt;
    EhReader cie(elf, pointerField - cieOffset);
    if (cie.Fixed(4) == 0xffffffffu || cie.Fixed(4) != 0) return std::nullopt;
    const auto version = cie.Fixed(1);
    const auto augmentation = cie.String();
    if (augmentation.empty() || augmentation[0] != 'z') return std::nullopt;
    cie.Uleb();
    cie.Sleb();
    if (version == 1) cie.Fixed(1);
    else cie.Uleb();
    cie.Uleb();
    std::uint8_t lsdaEncoding = 0xff, pointerEncoding = 0;
    for (std::size_t i = 1; i < augmentation.size() && cie.Good(); ++i) {
        switch (augmentation[i]) {
        case 'L': lsdaEncoding = static_cast<std::uint8_t>(cie.Fixed(1)); break;
        case 'R': pointerEncoding = static_cast<std::uint8_t>(cie.Fixed(1)); break;
        case 'P': {
            const auto encoding = static_cast<std::uint8_t>(cie.Fixed(1));
            if ((encoding & 0x80) != 0) {
                EhReader skip = cie;
                skip.Encoded(static_cast<std::uint8_t>(encoding & 0x7f));
                cie.Seek(skip.Where());
            } else {
                cie.Encoded(encoding);
            }
            break;
        }
        case 'S': case 'B': break;
        default: return std::nullopt;
        }
    }
    if (!cie.Good() || lsdaEncoding == 0xff) return std::nullopt;
    fde.Encoded(pointerEncoding);
    fde.Encoded(static_cast<std::uint8_t>(pointerEncoding & 0x0f));
    fde.Uleb();
    const auto lsda = fde.Encoded(lsdaEncoding);
    if (!fde.Good() || !lsda || *lsda == 0) return std::nullopt;
    return lsda;
}

std::vector<CallSite> CallSites(const Elf& elf, std::uint64_t functionStart, std::uint64_t lsda) {
    std::vector<CallSite> sites;
    EhReader reader(elf, lsda);
    const auto startEncoding = static_cast<std::uint8_t>(reader.Fixed(1));
    std::uint64_t base = functionStart;
    if (const auto start = reader.Encoded(startEncoding)) base = *start;
    const auto typeEncoding = static_cast<std::uint8_t>(reader.Fixed(1));
    if (typeEncoding != 0xff) reader.Uleb();
    const auto siteEncoding = static_cast<std::uint8_t>(reader.Fixed(1));
    const auto tableLength = reader.Uleb();
    const auto tableEnd = reader.Where() + tableLength;
    while (reader.Good() && reader.Where() < tableEnd) {
        const auto begin = reader.Encoded(static_cast<std::uint8_t>(siteEncoding & 0x0f));
        const auto length = reader.Encoded(static_cast<std::uint8_t>(siteEncoding & 0x0f));
        const auto pad = reader.Encoded(static_cast<std::uint8_t>(siteEncoding & 0x0f));
        reader.Uleb();
        if (reader.Good() && begin && length && pad && *pad != 0) sites.push_back({functionStart + *begin, functionStart + *begin + *length, base + *pad});
    }
    std::sort(sites.begin(), sites.end(), [](const auto& left, const auto& right) { return left.begin < right.begin; });
    return sites;
}

}

void Lifter::Discover() {
    auto& lifter = *impl;
    const auto& elf = lifter.elf;
    std::deque<std::uint64_t> pending;
    lifter.unwindRanges = UnwindRanges(elf, lifter.callSites);
    for (const auto& [start, end] : lifter.unwindRanges) lifter.unwindStarts.insert(start);
    for (const auto& [start, sites] : lifter.callSites) {
        for (const auto& site : sites) {
            if (!elf.InExecutable(site.pad)) continue;
            lifter.interiorTargets[start].insert(site.pad);
            lifter.landingPadFunctions.insert(start);
        }
        stats.landingPads += sites.size();
    }
    lifter.trustUnwind = !lifter.unwindStarts.empty() && std::getenv("APS5_TRANSLATOR_ALL_SEEDS") == nullptr;
    const auto& unwindStarts = lifter.unwindStarts;
    const bool trustUnwind = lifter.trustUnwind;
    stats.unwindFunctions = unwindStarts.size();
    lifter.AddRoutines();
    stats.routines = lifter.routines.size();
    for (const auto& [start, end] : lifter.routines) {
        lifter.unwindStarts.insert(start);
        lifter.unwindRanges[start] = end;
    }
    for (const auto address : unwindStarts) {
        if (elf.InExecutable(address)) pending.push_back(address);
    }
    auto seed = [&](std::uint64_t address) {
        if (!elf.InExecutable(address)) return;
        if (!lifter.PlausibleStart(address)) {
            ++stats.seedsRejected;
            if (const auto start = lifter.EnclosingStart(address)) lifter.interiorTargets[*start].insert(address);
            return;
        }
        pending.push_back(address);
    };
    if (lifter.moduleName.empty()) seed(elf.Entry());
    for (const auto address : elf.InitFunctions()) seed(address);
    for (const auto& symbol : elf.Symbols()) {
        if ((symbol.info & 0xf) == SymbolTypeFunction && symbol.section != 0) seed(symbol.value);
    }
    for (const auto& relocation : elf.Relocations()) {
        if (relocation.type == RelocationRelative) seed(static_cast<std::uint64_t>(relocation.addend));
        if (relocation.type == RelocationAbsolute64 && relocation.symbol < elf.Symbols().size() && elf.Symbols()[relocation.symbol].section != 0)
            seed(elf.Symbols()[relocation.symbol].value + static_cast<std::uint64_t>(relocation.addend));
    }
    while (!pending.empty()) {
        const auto address = pending.front();
        pending.pop_front();
        if (lifter.functions.count(address) == 0) lifter.Explore(address, pending);
        if (lifter.decoded.size() > lifter.DecodeCacheLimit) lifter.decoded.clear();
    }
    stats.functions = lifter.functions.size();
    for (const auto& [entry, addresses] : lifter.functions) stats.largest.emplace_back(addresses.size(), entry - lifter.imageBegin);
    std::sort(stats.largest.rbegin(), stats.largest.rend());
    if (stats.largest.size() > 15) stats.largest.resize(15);
}

bool Lifter::Owns(std::uint64_t before, std::uint64_t total, std::uint64_t offset) const {
    if (const char* only = std::getenv("APS5_TRANSLATOR_ONLY")) return offset == std::stoull(only, nullptr, 16);
    return shardCount <= 1 || before * shardCount / total == shardIndex;
}

namespace {

constexpr std::uint64_t DiscoveryMagic = 0x3353494435535041ull;

void Put(std::ofstream& out, std::uint64_t value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof(value));
}

std::uint64_t Get(std::ifstream& in) {
    std::uint64_t value = 0;
    in.read(reinterpret_cast<char*>(&value), sizeof(value));
    if (!in) throw std::runtime_error("truncated discovery file");
    return value;
}

}

void Lifter::SaveDiscovery(const std::string& path) const {
    const auto& lifter = *impl;
    const auto temporary = path + ".partial";
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("cannot write " + temporary);
    Put(out, DiscoveryMagic);
    Put(out, lifter.elf.Bytes().size());
    Put(out, lifter.elf.Entry());
    Put(out, lifter.imageBegin);
    Put(out, stats.unwindFunctions);
    Put(out, stats.seedsRejected);
    Put(out, stats.landingPads);
    Put(out, lifter.functions.size());
    std::uint64_t instructions = 0;
    for (const auto& [entry, addresses] : lifter.functions) instructions += addresses.size();
    Put(out, instructions);
    for (const auto& [entry, addresses] : lifter.functions) {
        Put(out, entry);
        Put(out, addresses.size());
        for (const auto address : addresses) Put(out, address);
    }
    Put(out, lifter.tableTargets.size());
    for (const auto& [entry, targets] : lifter.tableTargets) {
        Put(out, entry);
        Put(out, targets.size());
        for (const auto target : targets) Put(out, target);
    }
    Put(out, lifter.landingPadFunctions.size());
    for (const auto entry : lifter.landingPadFunctions) Put(out, entry);
    out.close();
    if (!out || std::rename(temporary.c_str(), path.c_str()) != 0) throw std::runtime_error("cannot write " + path);
}

void Lifter::LoadDiscovery(const std::string& path) {
    auto& lifter = *impl;
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path);
    if (Get(in) != DiscoveryMagic || Get(in) != lifter.elf.Bytes().size() || Get(in) != lifter.elf.Entry() || Get(in) != lifter.imageBegin)
        throw std::runtime_error(path + " was not discovered from this ELF");
    stats.unwindFunctions = Get(in);
    stats.seedsRejected = Get(in);
    stats.landingPads = Get(in);
    const auto total = Get(in);
    const auto instructions = Get(in);
    std::uint64_t before = 0;
    for (std::uint64_t index = 0; index < total; ++index) {
        const auto entry = Get(in);
        const auto count = Get(in);
        auto& addresses = lifter.functions[entry];
        const bool owns = Owns(before, instructions, entry - lifter.imageBegin);
        before += count;
        if (owns) {
            loadedOwned.insert(entry);
            for (std::uint64_t i = 0; i < count; ++i) addresses.insert(addresses.end(), Get(in));
        } else {
            in.seekg(static_cast<std::streamoff>(count * sizeof(std::uint64_t)), std::ios::cur);
        }
        stats.largest.emplace_back(count, entry - lifter.imageBegin);
    }
    for (auto count = Get(in); count != 0; --count) {
        const auto entry = Get(in);
        auto& targets = lifter.tableTargets[entry];
        for (auto n = Get(in); n != 0; --n) targets.insert(Get(in));
    }
    for (auto count = Get(in); count != 0; --count) lifter.landingPadFunctions.insert(Get(in));
    UnwindRanges(lifter.elf, lifter.callSites);
    lifter.AddRoutines();
    stats.routines = lifter.routines.size();
    loaded = true;
    stats.functions = lifter.functions.size();
    std::sort(stats.largest.rbegin(), stats.largest.rend());
    if (stats.largest.size() > 15) stats.largest.resize(15);
}

std::unique_ptr<llvm::Module> Lifter::Lift(bool censusOnly) {
    auto& lifter = *impl;
    if (lifter.functions.empty()) Discover();
    auto module = std::make_unique<llvm::Module>("guest", lifter.context);
    lifter.module = module.get();
    auto& builder = lifter.builder;
    auto* ptr = builder.getPtrTy();
    lifter.callRuntime = module->getOrInsertFunction("aps5_call", llvm::FunctionType::get(builder.getVoidTy(), {ptr, builder.getInt64Ty()}, false));
    lifter.leaveRuntime = module->getOrInsertFunction("aps5_guest_leave", llvm::FunctionType::get(builder.getVoidTy(), {ptr, builder.getInt64Ty()}, false));
    for (auto* callee : {&lifter.jumpRuntime, &lifter.returnRuntime}) {
        *callee = module->getOrInsertFunction(callee == &lifter.jumpRuntime ? "aps5_guest_jump" : "aps5_guest_return", llvm::FunctionType::get(builder.getVoidTy(), {ptr, builder.getInt64Ty()}, false));
    }
    lifter.unwindCatchRuntime = module->getOrInsertFunction("aps5_guest_unwind_catch", llvm::FunctionType::get(builder.getInt64Ty(), {ptr, builder.getInt64Ty(), builder.getInt64Ty()}, false));
    lifter.personality = llvm::cast<llvm::Function>(module->getOrInsertFunction("__gxx_personality_v0", llvm::FunctionType::get(builder.getInt32Ty(), true)).getCallee());
    lifter.cpuidRuntime = module->getOrInsertFunction("aps5_cpuid", llvm::FunctionType::get(builder.getVoidTy(), {ptr}, false));
    for (auto* callee : {&lifter.trapRuntime, &lifter.unsupportedRuntime}) {
        const char* name = callee == &lifter.trapRuntime ? "aps5_trap" : "aps5_unsupported";
        *callee = module->getOrInsertFunction(name, llvm::FunctionType::get(builder.getVoidTy(), {ptr, builder.getInt64Ty()}, false));
        llvm::cast<llvm::Function>(callee->getCallee())->setDoesNotReturn();
    }
    const bool sharded = shardCount > 1 || std::getenv("APS5_TRANSLATOR_ONLY") != nullptr;
    const bool primary = shardIndex == 0 && std::getenv("APS5_TRANSLATOR_ONLY") == nullptr;
    if (primary) {
        if (!lifter.moduleName.empty() && lifter.elf.Tls().memorySize != 0) {
            auto* i64 = builder.getInt64Ty();
            lifter.tlsDescriptor = new llvm::GlobalVariable(*module, llvm::StructType::get(lifter.context, {i64, builder.getPtrTy(), i64, i64, i64, i64}), false, llvm::GlobalValue::ExternalLinkage, nullptr, lifter.GlobalName("aps5_guest_tls_descriptor"));
            lifter.tlsDescriptor->setAlignment(llvm::Align(8));
        }
        lifter.EmitImage(stats);
    } else {
        lifter.image = new llvm::GlobalVariable(*module, builder.getInt8Ty(), false, llvm::GlobalValue::ExternalLinkage, nullptr, lifter.GlobalName("aps5_guest_image"));
        lifter.image->setAlignment(llvm::Align(0x4000));
    }
    std::set<std::uint64_t> owned = loadedOwned;
    if (!loaded) {
        std::uint64_t total = 0, before = 0;
        for (const auto& [entry, addresses] : lifter.functions) total += addresses.size();
        for (const auto& [entry, addresses] : lifter.functions) {
            if (Owns(before, total, entry - lifter.imageBegin)) owned.insert(entry);
            before += addresses.size();
        }
    }
    lifter.decoded.clear();
    auto* functionType = llvm::FunctionType::get(builder.getVoidTy(), {ptr}, false);
    for (const auto& [entry, addresses] : lifter.functions) {
        const auto linkage = sharded ? llvm::GlobalValue::ExternalLinkage : llvm::GlobalValue::InternalLinkage;
        auto* function = llvm::Function::Create(functionType, linkage, lifter.GlobalName("g_" + Hex(entry - lifter.imageBegin)), module.get());
        if (sharded) function->setVisibility(llvm::GlobalValue::HiddenVisibility);
        if (std::getenv("APS5_TRANSLATOR_NO_INLINE") != nullptr) function->addFnAttr(llvm::Attribute::NoInline);
        // Guest code never holds a pointer to its GuestState, so guest memory accesses cannot alias it.
        function->addParamAttr(0, llvm::Attribute::NoAlias);
        function->setUWTableKind(llvm::UWTableKind::Default);
        function->addFnAttr("frame-pointer", "non-leaf");
        lifter.lifted[entry] = function;
    }
    for (const auto& [entry, addresses] : lifter.functions) {
        if (owned.count(entry) == 0) continue;
        const auto before = stats.unsupported;
        std::size_t failed = 0;
        lifter.LiftFunction(entry, addresses, stats);
        for (const auto& [what, count] : stats.unsupported) {
            const auto found = before.find(what);
            failed += count - (found == before.end() ? 0 : found->second);
        }
        if (failed != 0) {
            for (const auto& [what, count] : stats.unsupported) {
                const auto found = before.find(what);
                if (count != (found == before.end() ? 0 : found->second)) stats.unsupportedByFunction[entry - lifter.imageBegin].insert(what);
            }
            ++stats.functionsWithUnsupported;
            stats.instructionsInFunctionsWithUnsupported += addresses.size();
        }
        if (censusOnly) {
            if (!lifter.functionSetsFrame) ++stats.functionsWithoutFrame;
            for (const auto address : addresses) lifter.Census(lifter.Decode(address), stats);
            lifter.lifted.at(entry)->deleteBody();
        }
        if (lifter.decoded.size() > lifter.DecodeCacheLimit) lifter.decoded.clear();
    }
    if (censusOnly) {
        lifter.module = nullptr;
        return module;
    }
    if (primary) {
        lifter.EmitTables();
        lifter.EmitDependencies();
        if (lifter.moduleName.empty()) lifter.EmitImageMetadata();
        else {
            lifter.EmitLinkedModule();
            lifter.EmitModule();
        }
    }
    lifter.module = nullptr;
    return module;
}

}
