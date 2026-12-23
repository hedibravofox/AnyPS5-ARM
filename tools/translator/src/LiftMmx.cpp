#include "LifterImpl.hpp"

#include <llvm/IR/IntrinsicsAArch64.h>

namespace Translator {

llvm::Value* Lifter::Impl::ReadMmx(unsigned index) {
    auto* slot = Field(StateLayout::St + index * 8);
    auto* tag = builder.CreateLoad(builder.getInt8Ty(), Field(StateLayout::Mmx + index));
    auto* before = builder.GetInsertBlock();
    auto* convert = NewBlock("mmx_from_x87");
    auto* done = NewBlock("mmx_read");
    auto* raw = builder.CreateLoad(builder.getInt64Ty(), slot);
    builder.CreateCondBr(builder.CreateICmpNE(tag, builder.getInt8(0)), done, convert, llvm::MDBuilder(context).createBranchWeights(1u << 20, 1));
    builder.SetInsertPoint(convert);
    auto callee = module->getOrInsertFunction("aps5_x87_mantissa", llvm::FunctionType::get(builder.getInt64Ty(), {builder.getInt64Ty()}, false));
    if (auto* function = llvm::dyn_cast<llvm::Function>(callee.getCallee())) {
        function->setDoesNotAccessMemory();
        function->setDoesNotThrow();
        function->setWillReturn();
    }
    auto* mantissa = builder.CreateCall(callee, {raw});
    builder.CreateBr(done);
    builder.SetInsertPoint(done);
    auto* value = builder.CreatePHI(builder.getInt64Ty(), 2);
    value->addIncoming(raw, before);
    value->addIncoming(mantissa, convert);
    return value;
}

void Lifter::Impl::WriteMmx(unsigned index, llvm::Value* value) {
    builder.CreateStore(value, Field(StateLayout::St + index * 8));
    builder.CreateStore(builder.getInt8(1), Field(StateLayout::Mmx + index));
}

bool Lifter::Impl::EmitMmx(const Instruction& instruction) {
    const auto id = instruction.id;
    const auto& op = instruction.mnemonic;
    auto enter = [&]() { builder.CreateStore(builder.getInt32(0), Field(StateLayout::X87Top)); };
    if (id == X86_INS_EMMS) {
        enter();
        return true;
    }
    const bool maskedMove = id == X86_INS_MASKMOVQ || id == X86_INS_MASKMOVDQU;
    std::vector<unsigned> registers;
    bool mmx = id == X86_INS_CVTPI2PS;
    for (unsigned i = 0; i < instruction.x86.op_count; ++i) {
        if (instruction.Op(i).type != X86_OP_REG) continue;
        const auto reg = RegisterOf(instruction.Op(i).reg);
        mmx |= reg.kind == Register::Mmx;
        if (reg.kind == Register::Mmx || reg.kind == Register::Vector) registers.push_back(instruction.Op(i).reg);
    }
    if (!mmx && !maskedMove && id != X86_INS_CVTPI2PD) return false;
    if (mmx) enter();

    if (maskedMove) {
        if (registers.size() != 2) throw Unsupported{op};
        auto* value = Lanes(ReadRegister(registers[0]), 8);
        auto* mask = Lanes(ReadRegister(registers[1]), 8);
        auto* address = Gpr64(Rdi);
        if (instruction.x86.addr_size == 4) address = Resize(Resize(address, 32), 64);
        if (instruction.Prefixed(X86_PREFIX_FS)) address = builder.CreateAdd(address, builder.CreateLoad(builder.getInt64Ty(), Field(StateLayout::FsBase)));
        if (instruction.Prefixed(X86_PREFIX_GS)) address = builder.CreateAdd(address, builder.CreateLoad(builder.getInt64Ty(), Field(StateLayout::GsBase)));
        builder.CreateMaskedStore(value, Pointer(address), llvm::Align(1), builder.CreateICmpSLT(mask, llvm::Constant::getNullValue(mask->getType())));
        return true;
    }
    if (id == X86_INS_MOVNTQ) {
        Write(instruction, 0, Read(instruction, 1));
        return true;
    }
    if (id == X86_INS_MOVQ2DQ || id == X86_INS_MOVDQ2Q) {
        Write(instruction, 0, Resize(Read(instruction, 1), id == X86_INS_MOVQ2DQ ? 128 : 64));
        return true;
    }
    if (id == X86_INS_CVTPI2PS || id == X86_INS_CVTPI2PD) {
        auto* element = id == X86_INS_CVTPI2PS ? builder.getFloatTy() : builder.getDoubleTy();
        auto* integers = Lanes(Read(instruction, 1, 64), 32);
        auto* converted = Flat(builder.CreateSIToFP(integers, llvm::FixedVectorType::get(element, 2)));
        if (id == X86_INS_CVTPI2PS) converted = Flat(builder.CreateInsertElement(Lanes(Read(instruction, 0), 64), converted, std::uint64_t{0}));
        Write(instruction, 0, converted);
        return true;
    }
    if (id == X86_INS_CVTPS2PI || id == X86_INS_CVTTPS2PI || id == X86_INS_CVTPD2PI || id == X86_INS_CVTTPD2PI) {
        const bool single = id == X86_INS_CVTPS2PI || id == X86_INS_CVTTPS2PI;
        const bool truncate = id == X86_INS_CVTTPS2PI || id == X86_INS_CVTTPD2PI;
        const unsigned bits = single ? 64 : 128;
        auto* source = Lanes(Resize(Read(instruction, 1, bits), bits), single ? builder.getFloatTy() : builder.getDoubleTy());
        llvm::Value* value = truncate ? source : builder.CreateUnaryIntrinsic(llvm::Intrinsic::rint, source);
        auto* target = llvm::FixedVectorType::get(builder.getInt32Ty(), 2);
        auto* converted = builder.CreateIntrinsic(llvm::Intrinsic::fptosi_sat, {target, source->getType()}, {value});
        auto* inRange = builder.CreateAnd(builder.CreateFCmpOGE(value, llvm::ConstantFP::get(source->getType(), -2147483648.0)),
                                          builder.CreateFCmpOLT(value, llvm::ConstantFP::get(source->getType(), 2147483648.0)));
        Write(instruction, 0, Flat(builder.CreateSelect(inRange, converted, llvm::ConstantInt::get(target, 0x80000000u))));
        return true;
    }
    if (id == X86_INS_PSHUFW) {
        const auto control = Immediate(instruction);
        auto* source = Read(instruction, 1, 64);
        Write(instruction, 0, LaneShuffle(source, source, 16, [control](unsigned j, unsigned) { return static_cast<int>((control >> (2 * j)) & 3); }));
        return true;
    }
    if (id == X86_INS_PSHUFB) {
        auto* table = Lanes(Resize(Read(instruction, 0), 128), 8);
        auto* indices = Lanes(Resize(Read(instruction, 1, 64), 128), 8);
        indices = builder.CreateAnd(indices, llvm::ConstantInt::get(indices->getType(), 0x87));
        Write(instruction, 0, Resize(Flat(builder.CreateIntrinsic(llvm::Intrinsic::aarch64_neon_tbl1, {indices->getType()}, {table, indices})), 64));
        return true;
    }
    return false;
}

}
