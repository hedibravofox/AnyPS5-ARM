#ifndef TOOLS_TRANSLATOR_SRC_LIFTERIMPL_HPP
#define TOOLS_TRANSLATOR_SRC_LIFTERIMPL_HPP

// The lifter's internals, shared by the files that lift each instruction group.
#include "Lifter.hpp"

#include "../runtime/GuestState.hpp"

#include <capstone/capstone.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/MDBuilder.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <iterator>
#include <optional>
#include <stdexcept>

namespace Translator {

namespace StateLayout = GuestStateLayout;

constexpr std::uint32_t RelocationAbsolute64 = 1, RelocationGlobDat = 6, RelocationJumpSlot = 7, RelocationRelative = 8, RelocationTlsModule = 16;
constexpr std::uint8_t SymbolTypeFunction = 2, SymbolTypeTls = 6, SymbolBindingWeak = 2;

enum Flag : unsigned { Cf, Pf, Af, Zf, Sf, Of, Df };

enum class Condition { O, No, B, Ae, E, Ne, Be, A, S, Ns, P, Np, L, Ge, Le, G, RcxZero, EcxZero, None };

// An instruction the lifter cannot express. The guest instruction is replaced by a call to aps5_unsupported.
struct Unsupported {
    std::string what;
};

struct Instruction {
    std::uint64_t address = 0;
    std::uint16_t size = 0; // 0: the bytes do not decode
    std::uint16_t implicitWrites = 0;
    unsigned id = X86_INS_INVALID;
    std::string mnemonic;
    cs_x86 x86{};

    std::uint64_t Next() const { return address + size; }
    const cs_x86_op& Op(unsigned index) const { return x86.operands[index]; }
    unsigned Bits(unsigned index) const { return x86.operands[index].size * 8u; }
    bool Prefixed(std::uint8_t prefix) const { return std::find(std::begin(x86.prefix), std::end(x86.prefix), prefix) != std::end(x86.prefix); }
    bool Memory(unsigned index) const { return x86.op_count > index && x86.operands[index].type == X86_OP_MEM; }

    std::optional<std::uint64_t> DirectTarget() const {
        if (x86.op_count != 1 || x86.operands[0].type != X86_OP_IMM) return std::nullopt;
        return static_cast<std::uint64_t>(x86.operands[0].imm);
    }
};

struct Register {
    enum Kind { Invalid, Gpr, Vector, Mmx, Rip } kind = Invalid;
    unsigned index = 0;
    unsigned bits = 0;
    unsigned shift = 0;
};

inline Register RegisterOf(unsigned reg) {
    static const unsigned gpr64[] = {X86_REG_RAX, X86_REG_RCX, X86_REG_RDX, X86_REG_RBX, X86_REG_RSP, X86_REG_RBP, X86_REG_RSI, X86_REG_RDI,
                                     X86_REG_R8,  X86_REG_R9,  X86_REG_R10, X86_REG_R11, X86_REG_R12, X86_REG_R13, X86_REG_R14, X86_REG_R15};
    static const unsigned gpr32[] = {X86_REG_EAX, X86_REG_ECX, X86_REG_EDX,  X86_REG_EBX,  X86_REG_ESP,  X86_REG_EBP,  X86_REG_ESI,  X86_REG_EDI,
                                     X86_REG_R8D, X86_REG_R9D, X86_REG_R10D, X86_REG_R11D, X86_REG_R12D, X86_REG_R13D, X86_REG_R14D, X86_REG_R15D};
    static const unsigned gpr16[] = {X86_REG_AX,  X86_REG_CX,  X86_REG_DX,   X86_REG_BX,   X86_REG_SP,   X86_REG_BP,   X86_REG_SI,   X86_REG_DI,
                                     X86_REG_R8W, X86_REG_R9W, X86_REG_R10W, X86_REG_R11W, X86_REG_R12W, X86_REG_R13W, X86_REG_R14W, X86_REG_R15W};
    static const unsigned gpr8[] = {X86_REG_AL,  X86_REG_CL,  X86_REG_DL,   X86_REG_BL,   X86_REG_SPL,  X86_REG_BPL,  X86_REG_SIL,  X86_REG_DIL,
                                    X86_REG_R8B, X86_REG_R9B, X86_REG_R10B, X86_REG_R11B, X86_REG_R12B, X86_REG_R13B, X86_REG_R14B, X86_REG_R15B};
    static const unsigned high8[] = {X86_REG_AH, X86_REG_CH, X86_REG_DH, X86_REG_BH};
    for (unsigned i = 0; i < 16; ++i) {
        if (reg == gpr64[i]) return {Register::Gpr, i, 64, 0};
        if (reg == gpr32[i]) return {Register::Gpr, i, 32, 0};
        if (reg == gpr16[i]) return {Register::Gpr, i, 16, 0};
        if (reg == gpr8[i]) return {Register::Gpr, i, 8, 0};
    }
    for (unsigned i = 0; i < 4; ++i) {
        if (reg == high8[i]) return {Register::Gpr, i, 8, 8};
    }
    if (reg >= X86_REG_XMM0 && reg <= X86_REG_XMM15) return {Register::Vector, reg - X86_REG_XMM0, 128, 0};
    if (reg >= X86_REG_YMM0 && reg <= X86_REG_YMM15) return {Register::Vector, reg - X86_REG_YMM0, 256, 0};
    if (reg >= X86_REG_MM0 && reg <= X86_REG_MM7) return {Register::Mmx, reg - X86_REG_MM0, 64, 0};
    if (reg == X86_REG_RIP) return {Register::Rip, 0, 64, 0};
    return {};
}

std::uint16_t WrittenRegisters(const Instruction& instruction);

inline Condition ConditionOf(unsigned id) {
    switch (id) {
    case X86_INS_JO: case X86_INS_SETO: case X86_INS_CMOVO: return Condition::O;
    case X86_INS_JNO: case X86_INS_SETNO: case X86_INS_CMOVNO: return Condition::No;
    case X86_INS_JB: case X86_INS_SETB: case X86_INS_CMOVB: return Condition::B;
    case X86_INS_JAE: case X86_INS_SETAE: case X86_INS_CMOVAE: return Condition::Ae;
    case X86_INS_JE: case X86_INS_SETE: case X86_INS_CMOVE: return Condition::E;
    case X86_INS_JNE: case X86_INS_SETNE: case X86_INS_CMOVNE: return Condition::Ne;
    case X86_INS_JBE: case X86_INS_SETBE: case X86_INS_CMOVBE: return Condition::Be;
    case X86_INS_JA: case X86_INS_SETA: case X86_INS_CMOVA: return Condition::A;
    case X86_INS_JS: case X86_INS_SETS: case X86_INS_CMOVS: return Condition::S;
    case X86_INS_JNS: case X86_INS_SETNS: case X86_INS_CMOVNS: return Condition::Ns;
    case X86_INS_JP: case X86_INS_SETP: case X86_INS_CMOVP: return Condition::P;
    case X86_INS_JNP: case X86_INS_SETNP: case X86_INS_CMOVNP: return Condition::Np;
    case X86_INS_JL: case X86_INS_SETL: case X86_INS_CMOVL: return Condition::L;
    case X86_INS_JGE: case X86_INS_SETGE: case X86_INS_CMOVGE: return Condition::Ge;
    case X86_INS_JLE: case X86_INS_SETLE: case X86_INS_CMOVLE: return Condition::Le;
    case X86_INS_JG: case X86_INS_SETG: case X86_INS_CMOVG: return Condition::G;
    case X86_INS_JRCXZ: return Condition::RcxZero;
    case X86_INS_JECXZ: return Condition::EcxZero;
    default: return Condition::None;
    }
}

inline bool IsConditionalJump(unsigned id) {
    switch (id) {
    case X86_INS_JO: case X86_INS_JNO: case X86_INS_JB: case X86_INS_JAE: case X86_INS_JE: case X86_INS_JNE: case X86_INS_JBE: case X86_INS_JA:
    case X86_INS_JS: case X86_INS_JNS: case X86_INS_JP: case X86_INS_JNP: case X86_INS_JL: case X86_INS_JGE: case X86_INS_JLE: case X86_INS_JG:
    case X86_INS_JRCXZ: case X86_INS_JECXZ: case X86_INS_LOOP: case X86_INS_LOOPE: case X86_INS_LOOPNE: case X86_INS_XBEGIN:
        return true;
    default:
        return false;
    }
}

// Instructions after which a path through the function does not continue.
inline bool EndsPath(unsigned id) {
    return id == X86_INS_JMP || id == X86_INS_RET || id == X86_INS_UD2 || id == X86_INS_INT3 || id == X86_INS_HLT;
}

inline std::string Hex(std::uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof(text), "%llx", static_cast<unsigned long long>(value));
    return text;
}


struct CallSite {
    std::uint64_t begin = 0, end = 0, pad = 0;
};

struct Lifter::Impl {
    Impl(const Elf& elf, llvm::LLVMContext& context);
    ~Impl() { cs_close(&capstone); }

    const Instruction& Decode(std::uint64_t address) const;
    void Explore(std::uint64_t entry, std::deque<std::uint64_t>& pending);
    std::vector<std::uint64_t> JumpTable(const std::vector<std::uint64_t>& path, const std::set<std::uint64_t>& function);

    void EmitImage(Statistics& stats);
    llvm::Constant* SlotValue(const Relocation& relocation);
    void EmitTables();
    void EmitImageMetadata();
    void EmitModule();
    void EmitDependencies();
    std::string GlobalName(const std::string& name) const;
    void SetMxcsr(llvm::Value* value) {
        builder.CreateStore(value, Field(StateLayout::Mxcsr));
        auto callee = module->getOrInsertFunction("aps5_set_mxcsr", llvm::FunctionType::get(builder.getVoidTy(), {builder.getInt32Ty()}, false));
        builder.CreateCall(callee, {value});
    }
    llvm::Value* MxcsrValue() {
        auto callee = module->getOrInsertFunction("aps5_get_mxcsr", llvm::FunctionType::get(builder.getInt32Ty(), {builder.getInt32Ty()}, false));
        return builder.CreateCall(callee, {builder.CreateLoad(builder.getInt32Ty(), Field(StateLayout::Mxcsr))});
    }
    void Census(const Instruction& instruction, Statistics& stats);
    void LiftFunction(std::uint64_t entry, const std::set<std::uint64_t>& addresses, Statistics& stats);
    void Emit(const Instruction& instruction);
    void EmitPoll(std::uint64_t address);
    bool ReplacesStack(const std::set<std::uint64_t>& addresses) const;
    void EmitReturn(std::uint64_t release);
    bool UsesStack(const std::set<std::uint64_t>& addresses) const;
    void LeaveTo(llvm::FunctionCallee callee, llvm::ArrayRef<llvm::Value*> arguments, llvm::Value* target);
    void AddRoutines();
    void Dispatch(llvm::Value* target, const std::vector<std::uint64_t>& destinations, llvm::BasicBlock* outside);
    void EmitLinkedModule();
    bool CountedLoop(std::uint64_t head, std::uint64_t jump, const std::set<std::uint64_t>& addresses) const;
    std::set<std::uint64_t> PollAddresses(const std::set<std::uint64_t>& addresses) const;
    void Discard(llvm::BasicBlock* block, std::size_t keepBlocks);

    // Values
    llvm::IntegerType* Int(unsigned bits) { return builder.getIntNTy(bits); }
    llvm::ConstantInt* Const(unsigned bits, std::uint64_t value);
    llvm::Constant* Host(std::uint64_t vaddr);
    llvm::Value* Resize(llvm::Value* value, unsigned bits, bool isSigned = false);
    llvm::Value* Field(unsigned offset) { return builder.CreateConstInBoundsGEP1_64(builder.getInt8Ty(), state, offset); }
    llvm::Value* Gpr64(unsigned index) { return builder.CreateLoad(builder.getInt64Ty(), Field(StateLayout::Gpr + index * 8)); }
    void SetGpr64(unsigned index, llvm::Value* value) { builder.CreateStore(value, Field(StateLayout::Gpr + index * 8)); }
    llvm::Value* ReadPart(unsigned index, unsigned bits, unsigned shift = 0);
    void WritePart(unsigned index, unsigned bits, llvm::Value* value, unsigned shift = 0);
    llvm::Value* ReadRegister(unsigned reg);
    void WriteRegister(unsigned reg, llvm::Value* value, bool vex = false);
    bool pointerAddressing = std::getenv("APS5_TRANSLATOR_INTEGER_ADDRESSES") == nullptr;
    llvm::Value* Pointer(llvm::Value* address) {
        if (!pointerAddressing) return builder.CreateIntToPtr(address, builder.getPtrTy());
        std::vector<llvm::Value*> terms;
        std::uint64_t displacement = 0;
        std::vector<llvm::Value*> pending{address};
        while (!pending.empty()) {
            auto* term = pending.back();
            pending.pop_back();
            if (auto* constant = llvm::dyn_cast<llvm::ConstantInt>(term)) {
                displacement += constant->getZExtValue();
                continue;
            }
            auto* add = llvm::dyn_cast<llvm::BinaryOperator>(term);
            if (add != nullptr && add->getOpcode() == llvm::Instruction::Add && terms.size() + pending.size() < 4) {
                pending.push_back(add->getOperand(1));
                pending.push_back(add->getOperand(0));
                continue;
            }
            terms.push_back(term);
        }
        if (terms.empty()) return builder.CreateIntToPtr(builder.getInt64(displacement), builder.getPtrTy());
        llvm::Value* pointer = builder.CreateIntToPtr(terms.front(), builder.getPtrTy());
        for (std::size_t i = 1; i < terms.size(); ++i) pointer = builder.CreateGEP(builder.getInt8Ty(), pointer, terms[i]);
        if (displacement != 0) pointer = builder.CreateGEP(builder.getInt8Ty(), pointer, builder.getInt64(displacement));
        return pointer;
    }
    enum class Ordering { None, Rcpc, RcpcScalar, Branch, Volatile };
    Ordering ordering = [] {
        const char* mode = std::getenv("APS5_TRANSLATOR_ORDERING");
        if (mode == nullptr || std::string(mode) == "rcpc") return Ordering::Rcpc;
        if (std::string(mode) == "none") return Ordering::None;
        if (std::string(mode) == "rcpc-scalar") return Ordering::RcpcScalar;
        if (std::string(mode) == "branch") return Ordering::Branch;
        if (std::string(mode) == "volatile") return Ordering::Volatile;
        throw std::runtime_error("APS5_TRANSLATOR_ORDERING must be rcpc, rcpc-scalar, branch, volatile or none, not \"" + std::string(mode) + "\"");
    }();
    bool orderStack = std::getenv("APS5_TRANSLATOR_ORDER_STACK") != nullptr;
    bool rbpFrameOnly = [] {
        const char* rule = std::getenv("APS5_TRANSLATOR_RBP_STACK");
        if (rule == nullptr || std::string(rule) == "frame") return true;
        if (std::string(rule) == "all") return false;
        throw std::runtime_error("APS5_TRANSLATOR_RBP_STACK must be frame or all, not \"" + std::string(rule) + "\"");
    }();
    bool functionSetsFrame = true;
    bool RbpIsStack() const { return !rbpFrameOnly || functionSetsFrame; }
    bool SetsFramePointer(const std::set<std::uint64_t>& addresses) const;
    bool StackAddress(llvm::Value* address) const {
        for (int depth = 0; depth < 8; ++depth) {
            if (auto* binary = llvm::dyn_cast<llvm::BinaryOperator>(address)) {
                if (binary->getOpcode() != llvm::Instruction::Add && binary->getOpcode() != llvm::Instruction::Sub) return false;
                if (llvm::isa<llvm::ConstantInt>(binary->getOperand(1))) address = binary->getOperand(0);
                else if (llvm::isa<llvm::ConstantInt>(binary->getOperand(0))) address = binary->getOperand(1);
                else return false;
                continue;
            }
            auto* load = llvm::dyn_cast<llvm::LoadInst>(address);
            if (load == nullptr) return false;
            auto* field = llvm::dyn_cast<llvm::GetElementPtrInst>(load->getPointerOperand());
            if (field == nullptr || field->getPointerOperand() != state || field->getNumIndices() != 1) return false;
            auto* offset = llvm::dyn_cast<llvm::ConstantInt>(field->getOperand(1));
            return offset != nullptr && (offset->getZExtValue() == StateLayout::Gpr + 4 * 8 || (RbpIsStack() && offset->getZExtValue() == StateLayout::Gpr + 5 * 8));
        }
        return false;
    }
    std::uint64_t currentAddress = 0;
    std::set<std::uint64_t> unwindStarts;
    std::uint64_t exploreStart = 0, exploreEnd = ~0ull;
    std::map<std::uint64_t, std::uint64_t> unwindRanges;
    bool PlausibleStart(std::uint64_t address) const {
        if (unwindStarts.count(address) != 0) return true;
        auto after = unwindRanges.upper_bound(address);
        if (after == unwindRanges.begin()) return true;
        const auto& [start, end] = *std::prev(after);
        if (!trustUnwind && routines.count(start) == 0) return true;
        return !(address >= start && address < end);
    }
    std::optional<std::uint64_t> EnclosingStart(std::uint64_t address) const {
        auto after = unwindRanges.upper_bound(address);
        if (after == unwindRanges.begin()) return std::nullopt;
        const auto& [start, end] = *std::prev(after);
        if (address > start && address < end) return start;
        return std::nullopt;
    }
    std::map<std::uint64_t, std::set<std::uint64_t>> interiorTargets;
    std::map<std::uint64_t, std::uint64_t> routines;
    std::set<std::uint64_t> landingPadFunctions;
    std::map<std::uint64_t, std::vector<CallSite>> callSites;
    std::optional<std::uint64_t> LandingPadOf(std::uint64_t returnAddress) const;
    bool unwinds = false;
    std::set<std::uint64_t> returnsTwiceSlots;
    std::vector<std::uint64_t> returnsTwiceReturns;
    llvm::Value* frameTop = nullptr;
    std::optional<std::uint64_t> SlotOf(const Instruction& instruction) const;
    bool CallsReturnsTwice(const Instruction& instruction) const;
    bool trustUnwind = false;
    std::set<std::uint64_t> branchLoads;
    void FindBranchLoads(const std::set<std::uint64_t>& addresses);
    bool Ordered(llvm::Type* type, llvm::Value* address, bool load) const {
        if (ordering == Ordering::None) return false;
        if (!orderStack && StackAddress(address)) return false;
        if (ordering == Ordering::Branch && load) return branchLoads.count(currentAddress) != 0;
        return true;
    }
    bool splitOrdered = std::getenv("APS5_TRANSLATOR_NO_SPLIT_ORDERED") == nullptr;
    llvm::Value* CrossesSixteen(llvm::Value* address, unsigned bytes) {
        auto* offset = builder.CreateAnd(address, builder.getInt64(15));
        return builder.CreateICmpUGT(offset, builder.getInt64(16 - bytes));
    }
    static bool ScalarAtomic(llvm::Type* type) { return type->isIntegerTy(8) || type->isIntegerTy(16) || type->isIntegerTy(32) || type->isIntegerTy(64); }
    llvm::Value* Load(llvm::Type* type, llvm::Value* address) {
        if (ordering == Ordering::Volatile && !StackAddress(address)) {
            auto* load = builder.CreateAlignedLoad(type, Pointer(address), llvm::Align(1));
            load->setVolatile(true);
            return load;
        }
        const bool ordered = Ordered(type, address, true);
        if (ordered && ScalarAtomic(type)) {
            const auto bytes = type->getPrimitiveSizeInBits() / 8;
            if (bytes == 1 || !splitOrdered) {
                auto* load = builder.CreateAlignedLoad(type, Pointer(address), llvm::Align(bytes));
                load->setAtomic(llvm::AtomicOrdering::Acquire);
                return load;
            }
            auto* pointer = Pointer(address);
            auto* fast = NewBlock("ordered_load");
            auto* slow = NewBlock("ordered_load_split");
            auto* done = NewBlock("ordered_load_done");
            builder.CreateCondBr(CrossesSixteen(address, bytes), slow, fast);
            builder.SetInsertPoint(fast);
            auto* atomic = builder.CreateAlignedLoad(type, pointer, llvm::Align(bytes));
            atomic->setAtomic(llvm::AtomicOrdering::Acquire);
            builder.CreateBr(done);
            builder.SetInsertPoint(slow);
            auto* plain = builder.CreateAlignedLoad(type, pointer, llvm::Align(1));
            builder.CreateFence(llvm::AtomicOrdering::Acquire);
            builder.CreateBr(done);
            builder.SetInsertPoint(done);
            auto* merged = builder.CreatePHI(type, 2);
            merged->addIncoming(atomic, fast);
            merged->addIncoming(plain, slow);
            return merged;
        }
        auto* load = builder.CreateAlignedLoad(type, Pointer(address), llvm::Align(1));
        if (ordered && ordering == Ordering::Rcpc) builder.CreateFence(llvm::AtomicOrdering::Acquire);
        return load;
    }
    void Store(llvm::Value* value, llvm::Value* address) {
        if (ordering == Ordering::Volatile && !StackAddress(address)) {
            builder.CreateAlignedStore(value, Pointer(address), llvm::Align(1))->setVolatile(true);
            return;
        }
        auto* type = value->getType();
        const bool ordered = Ordered(type, address, false);
        if (ordered && ScalarAtomic(type)) {
            const auto bytes = type->getPrimitiveSizeInBits() / 8;
            if (bytes == 1 || !splitOrdered) {
                auto* store = builder.CreateAlignedStore(value, Pointer(address), llvm::Align(bytes));
                store->setAtomic(llvm::AtomicOrdering::Release);
                return;
            }
            auto* pointer = Pointer(address);
            auto* fast = NewBlock("ordered_store");
            auto* slow = NewBlock("ordered_store_split");
            auto* done = NewBlock("ordered_store_done");
            builder.CreateCondBr(CrossesSixteen(address, bytes), slow, fast);
            builder.SetInsertPoint(fast);
            builder.CreateAlignedStore(value, pointer, llvm::Align(bytes))->setAtomic(llvm::AtomicOrdering::Release);
            builder.CreateBr(done);
            builder.SetInsertPoint(slow);
            builder.CreateFence(llvm::AtomicOrdering::Release);
            builder.CreateAlignedStore(value, pointer, llvm::Align(1));
            builder.CreateBr(done);
            builder.SetInsertPoint(done);
            return;
        }
        if (ordered && ordering == Ordering::Rcpc) builder.CreateFence(llvm::AtomicOrdering::Release);
        builder.CreateAlignedStore(value, Pointer(address), llvm::Align(1));
    }
    llvm::Value* LockedUpdate(llvm::Value* address, unsigned bits, const std::function<llvm::Value*(llvm::Value*)>& native, const std::function<llvm::Value*(llvm::Value*)>& update) {
        const auto bytes = bits / 8;
        auto* pointer = Pointer(address);
        if (bytes == 1 && native) return native(pointer);
        const auto seqCst = llvm::AtomicOrdering::SequentiallyConsistent;
        auto* inLine = NewBlock("locked_line");
        auto* split = NewBlock("locked_split");
        auto* done = NewBlock("locked_done");
        builder.CreateCondBr(CrossesSixteen(address, bytes), split, inLine);
        builder.SetInsertPoint(inLine);
        llvm::Value* lineOld = nullptr;
        if (native) {
            lineOld = native(pointer);
        } else {
            auto* i128 = builder.getInt128Ty();
            auto* base = Pointer(builder.CreateAnd(address, builder.getInt64(~15ull)));
            auto* shift = builder.CreateZExt(builder.CreateShl(builder.CreateAnd(address, builder.getInt64(15)), 3), i128);
            auto* mask = builder.CreateShl(llvm::ConstantInt::get(i128, llvm::APInt::getLowBitsSet(128, bits)), shift);
            auto* initial = builder.CreateAlignedLoad(i128, base, llvm::Align(16));
            auto* entry = builder.GetInsertBlock();
            auto* loop = NewBlock("locked_line_loop");
            builder.CreateBr(loop);
            builder.SetInsertPoint(loop);
            auto* current = builder.CreatePHI(i128, 2);
            current->addIncoming(initial, entry);
            lineOld = Resize(builder.CreateLShr(current, shift), bits);
            auto* next = builder.CreateOr(builder.CreateAnd(current, builder.CreateNot(mask)), builder.CreateShl(builder.CreateZExt(update(lineOld), i128), shift));
            auto* exchange = builder.CreateAtomicCmpXchg(base, current, next, llvm::Align(16), seqCst, seqCst);
            current->addIncoming(builder.CreateExtractValue(exchange, 0), loop);
            auto* retry = builder.CreateNot(builder.CreateExtractValue(exchange, 1));
            auto* exit = NewBlock("locked_line_exit");
            builder.CreateCondBr(retry, loop, exit);
            builder.SetInsertPoint(exit);
        }
        auto* lineEnd = builder.GetInsertBlock();
        builder.CreateBr(done);
        builder.SetInsertPoint(split);
        auto lock = module->getOrInsertFunction("aps5_split_lock", llvm::FunctionType::get(builder.getVoidTy(), {builder.getInt32Ty()}, false));
        builder.CreateCall(lock, {builder.getInt32(1)});
        builder.CreateFence(seqCst);
        auto* splitOld = builder.CreateAlignedLoad(Int(bits), pointer, llvm::Align(1));
        builder.CreateAlignedStore(update(splitOld), pointer, llvm::Align(1));
        builder.CreateFence(seqCst);
        builder.CreateCall(lock, {builder.getInt32(0)});
        builder.CreateBr(done);
        builder.SetInsertPoint(done);
        auto* old = builder.CreatePHI(Int(bits), 2);
        old->addIncoming(lineOld, lineEnd);
        old->addIncoming(splitOld, split);
        return old;
    }
    llvm::Value* Address(const Instruction& instruction, const x86_op_mem& memory, bool segment = true);
    llvm::Value* Read(const Instruction& instruction, unsigned index, unsigned bits = 0);
    void Write(const Instruction& instruction, unsigned index, llvm::Value* value, bool vex = false);

    // Flags
    llvm::Value* FlagSlot(Flag flag) {
        if (localFlags == nullptr) return Field(StateLayout::Flags + flag);
        return builder.CreateConstInBoundsGEP1_64(builder.getInt8Ty(), localFlags, flag);
    }
    llvm::Value* GetFlag(Flag flag) { return builder.CreateICmpNE(builder.CreateLoad(builder.getInt8Ty(), FlagSlot(flag)), builder.getInt8(0)); }
    void SetFlag(Flag flag, llvm::Value* bit) { builder.CreateStore(builder.CreateZExt(bit, builder.getInt8Ty()), FlagSlot(flag)); }
    void ResultFlags(llvm::Value* result);
    void AuxiliaryFlag(llvm::Value* a, llvm::Value* b, llvm::Value* result);
    llvm::Value* Add(llvm::Value* a, llvm::Value* b, llvm::Value* carry);
    llvm::Value* Sub(llvm::Value* a, llvm::Value* b, llvm::Value* borrow);
    llvm::Value* Logic(llvm::Value* result);
    llvm::Value* Test(Condition condition);
    llvm::Value* SignBit(llvm::Value* value) { return builder.CreateICmpSLT(value, llvm::ConstantInt::get(value->getType(), 0)); }

    // Control flow
    void Push(llvm::Value* value);
    llvm::Value* Pop();
    void CallGuest(std::uint64_t target, std::uint64_t returnAddress);
    void CallIndirect(llvm::Value* target, std::uint64_t returnAddress);
    void EmitGuestCall(llvm::FunctionCallee callee, llvm::ArrayRef<llvm::Value*> arguments, llvm::Value* rspAfter, std::uint64_t returnAddress);
    void Jump(std::uint64_t target);
    void JumpIndirect(llvm::Value* target);
    void JumpSwitch(llvm::Value* target, const std::vector<std::uint64_t>& destinations);
    std::map<std::uint64_t, std::vector<std::uint64_t>> ProvenSwitches(std::uint64_t entry, const std::set<std::uint64_t>& addresses) const;
    void TailCall(std::uint64_t target);
    void Trap(llvm::FunctionCallee callee, std::uint64_t address);
    llvm::BasicBlock* NewBlock(const char* name) { return llvm::BasicBlock::Create(context, name, current); }
    void BranchIf(llvm::Value* condition, llvm::BasicBlock* taken, llvm::BasicBlock* fallthrough) { builder.CreateCondBr(condition, taken, fallthrough); }

    // Instruction groups
    void Arithmetic(const Instruction& instruction);
    void Unary(const Instruction& instruction);
    void Shift(const Instruction& instruction);
    void Multiply(const Instruction& instruction);
    void Divide(const Instruction& instruction);
    void BitTest(const Instruction& instruction);
    void BitScan(const Instruction& instruction);
    void Exchange(const Instruction& instruction);
    void String(const Instruction& instruction);
    void VectorMove(const Instruction& instruction);
    void VectorLogic(const Instruction& instruction);
    // The SIMD and BMI groups; each returns false for a mnemonic it does not lift.
    bool EmitVectorInteger(const Instruction& instruction); // LiftVector.cpp
    bool EmitVectorFloat(const Instruction& instruction);   // LiftFloat.cpp
    bool EmitExtra(const Instruction& instruction);
    bool EmitCrypto(const Instruction& instruction);
    bool EmitBits(const Instruction& instruction);          // LiftBits.cpp
    bool EmitX87(const Instruction& instruction);
    bool EmitMmx(const Instruction& instruction);
    llvm::Value* ReadMmx(unsigned index);
    void WriteMmx(unsigned index, llvm::Value* value);
    llvm::AllocaInst* EntryAlloca(llvm::Type* type) {
        llvm::IRBuilder<> entry(&current->getEntryBlock(), current->getEntryBlock().begin());
        return entry.CreateAlloca(type);
    }
    bool EmitStringCompare(const Instruction& instruction);
    llvm::Value* X87Top();
    llvm::Value* X87Slot(llvm::Value* top, unsigned index);
    llvm::Value* St(unsigned index);
    void SetSt(unsigned index, llvm::Value* value);
    llvm::Value* X87Physical(llvm::Value* top, unsigned index);
    llvm::Value* X87MmxTag(llvm::Value* top, unsigned index);
    void X87Write(llvm::Value* top, unsigned index, llvm::Value* value);
    void X87Push(llvm::Value* value);
    void X87Pop();
    void X87Conditions(llvm::Value* c0, llvm::Value* c1, llvm::Value* c2, llvm::Value* c3);
    llvm::Value* X87StatusWord();
    llvm::Value* X87Round(llvm::Value* value);
    llvm::Value* X87ToInteger(llvm::Value* value, unsigned bits, bool truncate);
    llvm::Value* X87LoadReal(llvm::Value* address, unsigned bytes);
    void X87StoreReal(llvm::Value* address, unsigned bytes, llvm::Value* value);
    llvm::Value* X87Libm(const char* name, std::initializer_list<llvm::Value*> arguments);

    // Vector helpers (LiftVector.cpp). Registers and memory hold vectors as iN; Lanes views one as
    // N/elementBits lanes of the element type and Flat turns it back.
    llvm::Value* Lanes(llvm::Value* value, llvm::Type* element);
    llvm::Value* Lanes(llvm::Value* value, unsigned elementBits) { return Lanes(value, Int(elementBits)); }
    llvm::Value* Flat(llvm::Value* vector);
    // A shuffle repeated in every 128-bit lane: pick(lane element index, elements per 128 bits)
    // returns the source element within the same 128-bit lane, counting b's elements after a's.
    llvm::Value* LaneShuffle(llvm::Value* a, llvm::Value* b, unsigned elementBits, const std::function<int(unsigned, unsigned)>& pick);
    std::uint64_t Immediate(const Instruction& instruction) const { return static_cast<std::uint64_t>(instruction.Op(instruction.x86.op_count - 1u).imm); }

    const Elf& elf;
    llvm::LLVMContext& context;
    llvm::IRBuilder<> builder;
    csh capstone = 0;
    std::uint64_t imageBegin = 0;
    std::string moduleName = std::getenv("APS5_TRANSLATOR_MODULE") != nullptr ? std::getenv("APS5_TRANSLATOR_MODULE") : "";
    llvm::GlobalVariable* tlsDescriptor = nullptr;
    mutable std::map<std::uint64_t, Instruction> decoded;
    static constexpr std::size_t DecodeCacheLimit = std::size_t{1} << 16;
    std::map<std::uint64_t, std::set<std::uint64_t>> functions;
    std::map<std::uint64_t, std::set<std::uint64_t>> tableTargets; // per function: its jump table targets

    llvm::Module* module = nullptr;
    llvm::GlobalVariable* image = nullptr;
    llvm::GlobalVariable* fixups = nullptr;
    std::uint64_t fixupCount = 0;
    std::map<std::uint64_t, llvm::Function*> lifted;
    llvm::FunctionCallee callRuntime, jumpRuntime, returnRuntime, leaveRuntime, trapRuntime, unsupportedRuntime, cpuidRuntime, unwindCatchRuntime;
    llvm::Function* personality = nullptr;

    llvm::Function* current = nullptr;
    std::uint64_t currentEntry = 0;
    llvm::Value* state = nullptr;
    bool routine = false;
    llvm::Value* entryRsp = nullptr;
    llvm::Value* entryReturn = nullptr;
    llvm::Value* localFlags = nullptr;
    llvm::BasicBlock* dispatchBlock = nullptr;
    llvm::PHINode* dispatchTarget = nullptr;
    llvm::MDNode* stateAccess = nullptr;
    llvm::MDNode* guestAccess = nullptr;
    bool localFlagsEnabled = std::getenv("APS5_TRANSLATOR_STATE_FLAGS") == nullptr;
    bool aliasTagsEnabled = std::getenv("APS5_TRANSLATOR_NO_ALIAS_TAGS") == nullptr;
    void TagAccesses();
    std::map<std::uint64_t, llvm::BasicBlock*> blocks;
    std::set<std::uint64_t> branchTargets;
    std::map<std::uint64_t, std::vector<std::uint64_t>> provenSwitches;
};

}

#endif
