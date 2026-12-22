#include "LifterImpl.hpp"

namespace Translator {

bool Lifter::Impl::EmitStringCompare(const Instruction& instruction) {
    const auto id = instruction.id;
    const bool index = id == X86_INS_PCMPISTRI || id == X86_INS_VPCMPISTRI || id == X86_INS_PCMPESTRI || id == X86_INS_VPCMPESTRI;
    const bool mask = id == X86_INS_PCMPISTRM || id == X86_INS_VPCMPISTRM || id == X86_INS_PCMPESTRM || id == X86_INS_VPCMPESTRM;
    if (!index && !mask) return false;
    const bool explicitLength = id == X86_INS_PCMPESTRI || id == X86_INS_VPCMPESTRI || id == X86_INS_PCMPESTRM || id == X86_INS_VPCMPESTRM;
    const bool vex = instruction.mnemonic.front() == 'v';
    const bool wide = (instruction.x86.rex & 8) != 0;
    auto* i128 = Int(128);
    auto* a = EntryAlloca(i128);
    auto* b = EntryAlloca(i128);
    auto* out = EntryAlloca(i128);
    builder.CreateStore(Resize(Read(instruction, 0), 128), a);
    builder.CreateStore(Resize(Read(instruction, 1, 128), 128), b);
    const auto immediate = static_cast<std::uint32_t>(instruction.Op(2).imm) & 0xFF;
    const std::uint32_t control = immediate | (explicitLength ? 0x100u : 0u) | (mask ? 0x200u : 0u);
    llvm::Value* la = builder.getInt64(0);
    llvm::Value* lb = builder.getInt64(0);
    if (explicitLength) {
        la = wide ? Gpr64(Rax) : builder.CreateSExt(ReadPart(Rax, 32), builder.getInt64Ty());
        lb = wide ? Gpr64(Rdx) : builder.CreateSExt(ReadPart(Rdx, 32), builder.getInt64Ty());
    }
    auto callee = module->getOrInsertFunction("aps5_pcmpstr", llvm::FunctionType::get(builder.getInt32Ty(), {builder.getPtrTy(), builder.getPtrTy(), builder.getInt32Ty(), builder.getInt64Ty(), builder.getInt64Ty(), builder.getPtrTy()}, false));
    auto* result = builder.CreateCall(callee, {a, b, builder.getInt32(control), la, lb, out});
    auto bit = [&](unsigned position) { return builder.CreateTrunc(builder.CreateLShr(result, position), builder.getInt1Ty()); };
    if (index) WritePart(Rcx, 32, builder.CreateAnd(result, builder.getInt32(0xFF)));
    else WriteRegister(X86_REG_XMM0, builder.CreateLoad(i128, out), vex);
    SetFlag(Cf, bit(8));
    SetFlag(Zf, bit(9));
    SetFlag(Sf, bit(10));
    SetFlag(Of, bit(11));
    SetFlag(Af, builder.getFalse());
    SetFlag(Pf, builder.getFalse());
    return true;
}

}
