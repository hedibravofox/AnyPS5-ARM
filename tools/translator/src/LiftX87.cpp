#include "LifterImpl.hpp"

#include <cmath>
#include <limits>
#include <numbers>

namespace Translator {

namespace {

bool Prefix(std::uint8_t byte) {
    return byte == 0x66 || byte == 0x67 || byte == 0xF2 || byte == 0xF3 || byte == 0x2E || byte == 0x3E || byte == 0x26 || byte == 0x64 || byte == 0x65 ||
           byte == 0x36 || byte == 0xF0 || (byte >= 0x40 && byte <= 0x4F);
}

}

llvm::Value* Lifter::Impl::X87Top() {
    return builder.CreateLoad(builder.getInt32Ty(), Field(StateLayout::X87Top));
}

llvm::Value* Lifter::Impl::X87Physical(llvm::Value* top, unsigned index) {
    return builder.CreateZExt(builder.CreateAnd(builder.CreateAdd(top, builder.getInt32(index)), builder.getInt32(7)), builder.getInt64Ty());
}

llvm::Value* Lifter::Impl::X87Slot(llvm::Value* top, unsigned index) {
    return builder.CreateInBoundsGEP(builder.getDoubleTy(), Field(StateLayout::St), X87Physical(top, index));
}

llvm::Value* Lifter::Impl::X87MmxTag(llvm::Value* top, unsigned index) {
    return builder.CreateInBoundsGEP(builder.getInt8Ty(), Field(StateLayout::Mmx), X87Physical(top, index));
}

void Lifter::Impl::X87Write(llvm::Value* top, unsigned index, llvm::Value* value) {
    builder.CreateStore(value, X87Slot(top, index));
    builder.CreateStore(builder.getInt8(0), X87MmxTag(top, index));
}

llvm::Value* Lifter::Impl::St(unsigned index) {
    return builder.CreateLoad(builder.getDoubleTy(), X87Slot(X87Top(), index));
}

void Lifter::Impl::SetSt(unsigned index, llvm::Value* value) {
    X87Write(X87Top(), index, value);
}

void Lifter::Impl::X87Push(llvm::Value* value) {
    auto* top = builder.CreateAnd(builder.CreateSub(X87Top(), builder.getInt32(1)), builder.getInt32(7));
    builder.CreateStore(top, Field(StateLayout::X87Top));
    X87Write(top, 0, value);
}

void Lifter::Impl::X87Pop() {
    builder.CreateStore(builder.CreateAnd(builder.CreateAdd(X87Top(), builder.getInt32(1)), builder.getInt32(7)), Field(StateLayout::X87Top));
}

void Lifter::Impl::X87Conditions(llvm::Value* c0, llvm::Value* c1, llvm::Value* c2, llvm::Value* c3) {
    auto* i16 = builder.getInt16Ty();
    auto* fsw = builder.CreateAnd(builder.CreateLoad(i16, Field(StateLayout::Fsw)), builder.getInt16(static_cast<std::uint16_t>(~0x4700u)));
    auto bit = [&](llvm::Value* value, unsigned position) { return builder.CreateShl(builder.CreateZExt(value, i16), position); };
    fsw = builder.CreateOr(fsw, builder.CreateOr(builder.CreateOr(bit(c0, 8), bit(c1, 9)), builder.CreateOr(bit(c2, 10), bit(c3, 14))));
    builder.CreateStore(fsw, Field(StateLayout::Fsw));
}

llvm::Value* Lifter::Impl::X87StatusWord() {
    auto* i16 = builder.getInt16Ty();
    auto* fsw = builder.CreateAnd(builder.CreateLoad(i16, Field(StateLayout::Fsw)), builder.getInt16(static_cast<std::uint16_t>(~0x3800u)));
    return builder.CreateOr(fsw, builder.CreateShl(builder.CreateTrunc(X87Top(), i16), 11));
}

llvm::Value* Lifter::Impl::X87Round(llvm::Value* value) {
    auto* mode = builder.CreateAnd(builder.CreateLShr(builder.CreateLoad(builder.getInt16Ty(), Field(StateLayout::Fcw)), 10), builder.getInt16(3));
    auto* nearest = builder.CreateUnaryIntrinsic(llvm::Intrinsic::roundeven, value);
    auto* down = builder.CreateUnaryIntrinsic(llvm::Intrinsic::floor, value);
    auto* up = builder.CreateUnaryIntrinsic(llvm::Intrinsic::ceil, value);
    auto* toward = builder.CreateUnaryIntrinsic(llvm::Intrinsic::trunc, value);
    auto* result = builder.CreateSelect(builder.CreateICmpEQ(mode, builder.getInt16(1)), down, nearest);
    result = builder.CreateSelect(builder.CreateICmpEQ(mode, builder.getInt16(2)), up, result);
    return builder.CreateSelect(builder.CreateICmpEQ(mode, builder.getInt16(3)), toward, result);
}

llvm::Value* Lifter::Impl::X87ToInteger(llvm::Value* value, unsigned bits, bool truncate) {
    auto* rounded = truncate ? builder.CreateUnaryIntrinsic(llvm::Intrinsic::trunc, value) : X87Round(value);
    const double limit = std::ldexp(1.0, static_cast<int>(bits) - 1);
    auto* fits = builder.CreateAnd(builder.CreateFCmpOGE(rounded, llvm::ConstantFP::get(builder.getDoubleTy(), -limit)),
                                   builder.CreateFCmpOLT(rounded, llvm::ConstantFP::get(builder.getDoubleTy(), limit)));
    auto* safe = builder.CreateSelect(fits, rounded, llvm::ConstantFP::get(builder.getDoubleTy(), 0.0));
    return builder.CreateSelect(fits, builder.CreateFPToSI(safe, Int(bits)), Const(bits, std::uint64_t{1} << (bits - 1)));
}

llvm::Value* Lifter::Impl::X87LoadReal(llvm::Value* address, unsigned bytes) {
    if (bytes == 4) return builder.CreateFPExt(Load(builder.getFloatTy(), address), builder.getDoubleTy());
    if (bytes == 8) return Load(builder.getDoubleTy(), address);
    auto callee = module->getOrInsertFunction("aps5_x87_load80", llvm::FunctionType::get(builder.getDoubleTy(), {builder.getPtrTy()}, false));
    return builder.CreateCall(callee, {Pointer(address)});
}

void Lifter::Impl::X87StoreReal(llvm::Value* address, unsigned bytes, llvm::Value* value) {
    if (bytes == 4) {
        Store(builder.CreateFPTrunc(value, builder.getFloatTy()), address);
        return;
    }
    if (bytes == 8) {
        Store(value, address);
        return;
    }
    auto callee = module->getOrInsertFunction("aps5_x87_store80", llvm::FunctionType::get(builder.getVoidTy(), {builder.getPtrTy(), builder.getDoubleTy()}, false));
    builder.CreateCall(callee, {Pointer(address), value});
}

llvm::Value* Lifter::Impl::X87Libm(const char* name, std::initializer_list<llvm::Value*> arguments) {
    std::vector<llvm::Type*> types(arguments.size(), builder.getDoubleTy());
    auto callee = module->getOrInsertFunction(name, llvm::FunctionType::get(builder.getDoubleTy(), types, false));
    return builder.CreateCall(callee, arguments);
}

bool Lifter::Impl::EmitX87(const Instruction& instruction) {
    const auto id = instruction.id;
    if (id == X86_INS_WAIT) return true;
    const bool fxsave = id == X86_INS_FXSAVE || id == X86_INS_FXSAVE64;
    const bool fxrstor = id == X86_INS_FXRSTOR || id == X86_INS_FXRSTOR64;
    const auto* bytes = elf.At(instruction.address, instruction.size);
    if (bytes == nullptr || instruction.size == 0) return false;
    unsigned at = 0;
    while (at < instruction.size && Prefix(bytes[at])) ++at;
    if (!fxsave && !fxrstor && (at + 1 >= instruction.size || bytes[at] < 0xD8 || bytes[at] > 0xDF)) return false;
    auto* f64 = builder.getDoubleTy();
    auto fp = [&](double value) { return llvm::ConstantFP::get(f64, value); };
    auto memory = [&]() -> llvm::Value* {
        for (unsigned i = 0; i < instruction.x86.op_count; ++i) {
            if (instruction.Memory(i)) return Address(instruction, instruction.Op(i).mem);
        }
        throw Unsupported{instruction.mnemonic};
    };
    if (fxsave || fxrstor) {
        auto* area = memory();
        auto offset = [&](std::uint64_t value) { return builder.CreateAdd(area, builder.getInt64(value)); };
        if (fxsave) {
            Store(builder.CreateLoad(builder.getInt16Ty(), Field(StateLayout::Fcw)), offset(0));
            Store(X87StatusWord(), offset(2));
            Store(builder.getInt8(0xFF), offset(4));
            Store(builder.getInt8(0), offset(5));
            Store(builder.getInt16(0), offset(6));
            Store(builder.getInt64(0), offset(8));
            Store(builder.getInt64(0), offset(16));
            Store(MxcsrValue(), offset(24));
            Store(builder.getInt32(0xFFFF), offset(28));
            for (unsigned i = 0; i < 8; ++i) {
                Store(builder.getInt64(0), offset(40 + 16 * i));
                auto callee = module->getOrInsertFunction("aps5_fxsave_slot", llvm::FunctionType::get(builder.getVoidTy(), {builder.getPtrTy(), builder.getDoubleTy(), builder.getInt8Ty()}, false));
                auto* top = X87Top();
                builder.CreateCall(callee, {Pointer(offset(32 + 16 * i)), builder.CreateLoad(f64, X87Slot(top, i)), builder.CreateLoad(builder.getInt8Ty(), X87MmxTag(top, i))});
            }
            for (unsigned i = 0; i < 16; ++i) Store(builder.CreateLoad(Int(128), Field(StateLayout::Ymm + i * 32)), offset(160 + 16 * i));
        } else {
            builder.CreateStore(Load(builder.getInt16Ty(), offset(0)), Field(StateLayout::Fcw));
            auto* fsw = Load(builder.getInt16Ty(), offset(2));
            builder.CreateStore(fsw, Field(StateLayout::Fsw));
            builder.CreateStore(builder.CreateAnd(builder.CreateZExt(builder.CreateLShr(fsw, 11), builder.getInt32Ty()), builder.getInt32(7)), Field(StateLayout::X87Top));
            SetMxcsr(Load(builder.getInt32Ty(), offset(24)));
            auto callee = module->getOrInsertFunction("aps5_fxrstor_slot", llvm::FunctionType::get(builder.getVoidTy(), {builder.getPtrTy(), builder.getPtrTy(), builder.getPtrTy()}, false));
            for (unsigned i = 0; i < 8; ++i) {
                auto* top = X87Top();
                builder.CreateCall(callee, {Pointer(offset(32 + 16 * i)), X87Slot(top, i), X87MmxTag(top, i)});
            }
            for (unsigned i = 0; i < 16; ++i) builder.CreateStore(Load(Int(128), offset(160 + 16 * i)), Field(StateLayout::Ymm + i * 32));
        }
        return true;
    }
    const unsigned escape = bytes[at];
    const unsigned modrm = bytes[at + 1];
    const unsigned reg = (modrm >> 3) & 7, rm = modrm & 7;
    const bool registerForm = (modrm >> 6) == 3;
    auto arithmetic = [&](unsigned operation, llvm::Value* destination, llvm::Value* source) -> llvm::Value* {
        switch (operation) {
        case 0: return builder.CreateFAdd(destination, source);
        case 1: return builder.CreateFMul(destination, source);
        case 4: return builder.CreateFSub(destination, source);
        case 5: return builder.CreateFSub(source, destination);
        case 6: return builder.CreateFDiv(destination, source);
        case 7: return builder.CreateFDiv(source, destination);
        default: return nullptr;
        }
    };
    auto compareCodes = [&](llvm::Value* a, llvm::Value* b) {
        auto* unordered = builder.CreateFCmpUNO(a, b);
        auto* less = builder.CreateFCmpOLT(a, b);
        auto* equal = builder.CreateFCmpOEQ(a, b);
        X87Conditions(builder.CreateOr(less, unordered), builder.getFalse(), unordered, builder.CreateOr(equal, unordered));
    };
    auto compareFlags = [&](llvm::Value* a, llvm::Value* b) {
        auto* unordered = builder.CreateFCmpUNO(a, b);
        SetFlag(Zf, builder.CreateOr(builder.CreateFCmpOEQ(a, b), unordered));
        SetFlag(Pf, unordered);
        SetFlag(Cf, builder.CreateOr(builder.CreateFCmpOLT(a, b), unordered));
        SetFlag(Of, builder.getFalse());
        SetFlag(Sf, builder.getFalse());
        SetFlag(Af, builder.getFalse());
    };
    auto conditionalMove = [&](llvm::Value* condition) { SetSt(0, builder.CreateSelect(condition, St(rm), St(0))); };
    auto loadInteger = [&](llvm::Value* address, unsigned bits) { return builder.CreateSIToFP(Load(Int(bits), address), f64); };

    if (!registerForm) {
        switch (escape) {
        case 0xD8: case 0xDC: case 0xDA: case 0xDE: {
            auto* address = memory();
            llvm::Value* source = escape == 0xD8 ? X87LoadReal(address, 4) : escape == 0xDC ? X87LoadReal(address, 8) : loadInteger(address, escape == 0xDA ? 32 : 16);
            if (reg == 2 || reg == 3) {
                compareCodes(St(0), source);
                if (reg == 3) X87Pop();
                return true;
            }
            SetSt(0, arithmetic(reg, St(0), source));
            return true;
        }
        case 0xD9:
            switch (reg) {
            case 0: X87Push(X87LoadReal(memory(), 4)); return true;
            case 2: X87StoreReal(memory(), 4, St(0)); return true;
            case 3: X87StoreReal(memory(), 4, St(0)); X87Pop(); return true;
            case 4: {
                auto* area = memory();
                builder.CreateStore(Load(builder.getInt16Ty(), area), Field(StateLayout::Fcw));
                auto* fsw = Load(builder.getInt16Ty(), builder.CreateAdd(area, builder.getInt64(4)));
                builder.CreateStore(fsw, Field(StateLayout::Fsw));
                builder.CreateStore(builder.CreateAnd(builder.CreateZExt(builder.CreateLShr(fsw, 11), builder.getInt32Ty()), builder.getInt32(7)), Field(StateLayout::X87Top));
                return true;
            }
            case 5: builder.CreateStore(Load(builder.getInt16Ty(), memory()), Field(StateLayout::Fcw)); return true;
            case 6: {
                auto* area = memory();
                auto* fcw = builder.CreateLoad(builder.getInt16Ty(), Field(StateLayout::Fcw));
                Store(builder.CreateOr(builder.CreateZExt(fcw, builder.getInt32Ty()), builder.getInt32(0xFFFF0000)), area);
                Store(builder.CreateOr(builder.CreateZExt(X87StatusWord(), builder.getInt32Ty()), builder.getInt32(0xFFFF0000)), builder.CreateAdd(area, builder.getInt64(4)));
                Store(builder.getInt32(0xFFFFFFFF), builder.CreateAdd(area, builder.getInt64(8)));
                for (unsigned offset = 12; offset < 28; offset += 4) Store(builder.getInt32(0), builder.CreateAdd(area, builder.getInt64(offset)));
                builder.CreateStore(builder.CreateOr(fcw, builder.getInt16(0x3F)), Field(StateLayout::Fcw));
                return true;
            }
            case 7: Store(builder.CreateLoad(builder.getInt16Ty(), Field(StateLayout::Fcw)), memory()); return true;
            default: throw Unsupported{instruction.mnemonic};
            }
        case 0xDB:
            switch (reg) {
            case 0: X87Push(loadInteger(memory(), 32)); return true;
            case 1: Store(X87ToInteger(St(0), 32, true), memory()); X87Pop(); return true;
            case 2: Store(X87ToInteger(St(0), 32, false), memory()); return true;
            case 3: Store(X87ToInteger(St(0), 32, false), memory()); X87Pop(); return true;
            case 5: X87Push(X87LoadReal(memory(), 10)); return true;
            case 7: X87StoreReal(memory(), 10, St(0)); X87Pop(); return true;
            default: throw Unsupported{instruction.mnemonic};
            }
        case 0xDD:
            switch (reg) {
            case 0: X87Push(X87LoadReal(memory(), 8)); return true;
            case 1: Store(X87ToInteger(St(0), 64, true), memory()); X87Pop(); return true;
            case 2: X87StoreReal(memory(), 8, St(0)); return true;
            case 3: X87StoreReal(memory(), 8, St(0)); X87Pop(); return true;
            case 7: Store(X87StatusWord(), memory()); return true;
            default: throw Unsupported{instruction.mnemonic};
            }
        case 0xDF:
            switch (reg) {
            case 0: X87Push(loadInteger(memory(), 16)); return true;
            case 1: Store(X87ToInteger(St(0), 16, true), memory()); X87Pop(); return true;
            case 2: Store(X87ToInteger(St(0), 16, false), memory()); return true;
            case 3: Store(X87ToInteger(St(0), 16, false), memory()); X87Pop(); return true;
            case 5: X87Push(loadInteger(memory(), 64)); return true;
            case 7: Store(X87ToInteger(St(0), 64, false), memory()); X87Pop(); return true;
            default: throw Unsupported{instruction.mnemonic};
            }
        default: throw Unsupported{instruction.mnemonic};
        }
    }

    switch (escape) {
    case 0xD8:
        if (reg == 2 || reg == 3) {
            compareCodes(St(0), St(rm));
            if (reg == 3) X87Pop();
            return true;
        }
        SetSt(0, arithmetic(reg, St(0), St(rm)));
        return true;
    case 0xDC: case 0xDE: {
        if (escape == 0xDE && modrm == 0xD9) {
            compareCodes(St(0), St(1));
            X87Pop();
            X87Pop();
            return true;
        }
        if (reg == 2 || reg == 3) {
            compareCodes(St(0), St(rm));
            if (reg == 3 || escape == 0xDE) X87Pop();
            return true;
        }
        const unsigned operation = reg >= 4 ? reg ^ 1u : reg;
        SetSt(rm, arithmetic(operation, St(rm), St(0)));
        if (escape == 0xDE) X87Pop();
        return true;
    }
    case 0xD9:
        if (reg == 0) {
            X87Push(St(rm));
            return true;
        }
        if (reg == 1) {
            auto* a = St(0);
            auto* b = St(rm);
            SetSt(0, b);
            SetSt(rm, a);
            return true;
        }
        switch (modrm) {
        case 0xD0: return true;
        case 0xE0: SetSt(0, builder.CreateFNeg(St(0))); return true;
        case 0xE1: SetSt(0, builder.CreateUnaryIntrinsic(llvm::Intrinsic::fabs, St(0))); return true;
        case 0xE4: compareCodes(St(0), fp(0.0)); return true;
        case 0xE5: {
            auto* value = St(0);
            auto* bits = builder.CreateBitCast(value, builder.getInt64Ty());
            auto* sign = builder.CreateICmpSLT(bits, builder.getInt64(0));
            auto* magnitude = builder.CreateUnaryIntrinsic(llvm::Intrinsic::fabs, value);
            auto* nan = builder.CreateFCmpUNO(value, value);
            auto* infinite = builder.CreateFCmpOEQ(magnitude, fp(HUGE_VAL));
            auto* zero = builder.CreateFCmpOEQ(value, fp(0.0));
            auto* denormal = builder.CreateAnd(builder.CreateFCmpOLT(magnitude, fp(std::numeric_limits<double>::min())), builder.CreateNot(zero));
            auto* c0 = builder.CreateOr(nan, infinite);
            auto* c2 = builder.CreateNot(builder.CreateOr(nan, zero));
            auto* c3 = builder.CreateOr(zero, denormal);
            X87Conditions(c0, sign, c2, c3);
            return true;
        }
        case 0xE8: X87Push(fp(1.0)); return true;
        case 0xE9: X87Push(fp(std::log2(10.0))); return true;
        case 0xEA: X87Push(fp(std::numbers::log2e)); return true;
        case 0xEB: X87Push(fp(std::numbers::pi)); return true;
        case 0xEC: X87Push(fp(std::log10(2.0))); return true;
        case 0xED: X87Push(fp(std::numbers::ln2)); return true;
        case 0xEE: X87Push(fp(0.0)); return true;
        case 0xF0: SetSt(0, builder.CreateFSub(X87Libm("exp2", {St(0)}), fp(1.0))); return true;
        case 0xF1: {
            auto* result = builder.CreateFMul(St(1), X87Libm("log2", {St(0)}));
            SetSt(1, result);
            X87Pop();
            return true;
        }
        case 0xF2: SetSt(0, X87Libm("tan", {St(0)})); X87Push(fp(1.0)); X87Conditions(builder.getFalse(), builder.getFalse(), builder.getFalse(), builder.getFalse()); return true;
        case 0xF3: {
            auto* result = X87Libm("atan2", {St(1), St(0)});
            SetSt(1, result);
            X87Pop();
            return true;
        }
        case 0xF4: {
            auto* value = St(0);
            auto* split = builder.CreateIntrinsic(llvm::Intrinsic::frexp, {f64, builder.getInt32Ty()}, {value});
            auto* fraction = builder.CreateFMul(builder.CreateExtractValue(split, 0), fp(2.0));
            auto* exponent = builder.CreateSIToFP(builder.CreateSub(builder.CreateExtractValue(split, 1), builder.getInt32(1)), f64);
            auto* nan = builder.CreateFCmpUNO(value, value);
            auto* infinite = builder.CreateFCmpOEQ(builder.CreateUnaryIntrinsic(llvm::Intrinsic::fabs, value), fp(HUGE_VAL));
            auto* zero = builder.CreateFCmpOEQ(value, fp(0.0));
            fraction = builder.CreateSelect(builder.CreateOr(nan, infinite), value, fraction);
            exponent = builder.CreateSelect(zero, fp(-HUGE_VAL), exponent);
            exponent = builder.CreateSelect(infinite, fp(HUGE_VAL), exponent);
            exponent = builder.CreateSelect(nan, value, exponent);
            SetSt(0, exponent);
            X87Push(fraction);
            return true;
        }
        case 0xF5: case 0xF8: {
            auto callee = module->getOrInsertFunction("aps5_x87_prem", llvm::FunctionType::get(f64, {f64, f64, builder.getInt32Ty(), builder.getPtrTy()}, false));
            auto* quotient = EntryAlloca(builder.getInt32Ty());
            auto* result = builder.CreateCall(callee, {St(0), St(1), builder.getInt32(modrm == 0xF5 ? 1 : 0), quotient});
            SetSt(0, result);
            auto* q = builder.CreateLoad(builder.getInt32Ty(), quotient);
            auto bit = [&](unsigned position) { return builder.CreateTrunc(builder.CreateLShr(q, position), builder.getInt1Ty()); };
            X87Conditions(bit(2), bit(0), builder.getFalse(), bit(1));
            return true;
        }
        case 0xF6: builder.CreateStore(builder.CreateAnd(builder.CreateSub(X87Top(), builder.getInt32(1)), builder.getInt32(7)), Field(StateLayout::X87Top)); return true;
        case 0xF7: X87Pop(); return true;
        case 0xF9: {
            auto* result = builder.CreateFMul(St(1), X87Libm("log2", {builder.CreateFAdd(St(0), fp(1.0))}));
            SetSt(1, result);
            X87Pop();
            return true;
        }
        case 0xFA: SetSt(0, builder.CreateUnaryIntrinsic(llvm::Intrinsic::sqrt, St(0))); return true;
        case 0xFB: {
            auto* value = St(0);
            auto* sine = X87Libm("sin", {value});
            auto* cosine = X87Libm("cos", {value});
            SetSt(0, sine);
            X87Push(cosine);
            X87Conditions(builder.getFalse(), builder.getFalse(), builder.getFalse(), builder.getFalse());
            return true;
        }
        case 0xFC: SetSt(0, X87Round(St(0))); return true;
        case 0xFD: {
            auto* scale = builder.CreateFPToSI(builder.CreateUnaryIntrinsic(llvm::Intrinsic::trunc, builder.CreateMinNum(builder.CreateMaxNum(St(1), fp(-65536.0)), fp(65536.0))), builder.getInt32Ty());
            SetSt(0, builder.CreateIntrinsic(llvm::Intrinsic::ldexp, {f64, builder.getInt32Ty()}, {St(0), scale}));
            return true;
        }
        case 0xFE: SetSt(0, X87Libm("sin", {St(0)})); X87Conditions(builder.getFalse(), builder.getFalse(), builder.getFalse(), builder.getFalse()); return true;
        case 0xFF: SetSt(0, X87Libm("cos", {St(0)})); X87Conditions(builder.getFalse(), builder.getFalse(), builder.getFalse(), builder.getFalse()); return true;
        default: throw Unsupported{instruction.mnemonic};
        }
    case 0xDA:
        if (modrm == 0xE9) {
            compareCodes(St(0), St(1));
            X87Pop();
            X87Pop();
            return true;
        }
        switch (reg) {
        case 0: conditionalMove(GetFlag(Cf)); return true;
        case 1: conditionalMove(GetFlag(Zf)); return true;
        case 2: conditionalMove(builder.CreateOr(GetFlag(Cf), GetFlag(Zf))); return true;
        case 3: conditionalMove(GetFlag(Pf)); return true;
        default: throw Unsupported{instruction.mnemonic};
        }
    case 0xDB:
        if (modrm == 0xE2) {
            builder.CreateStore(builder.CreateAnd(builder.CreateLoad(builder.getInt16Ty(), Field(StateLayout::Fsw)), builder.getInt16(0x7F00)), Field(StateLayout::Fsw));
            return true;
        }
        if (modrm == 0xE3) {
            builder.CreateStore(builder.getInt16(0x37F), Field(StateLayout::Fcw));
            builder.CreateStore(builder.getInt16(0), Field(StateLayout::Fsw));
            builder.CreateStore(builder.getInt32(0), Field(StateLayout::X87Top));
            return true;
        }
        switch (reg) {
        case 0: conditionalMove(builder.CreateNot(GetFlag(Cf))); return true;
        case 1: conditionalMove(builder.CreateNot(GetFlag(Zf))); return true;
        case 2: conditionalMove(builder.CreateNot(builder.CreateOr(GetFlag(Cf), GetFlag(Zf)))); return true;
        case 3: conditionalMove(builder.CreateNot(GetFlag(Pf))); return true;
        case 5: case 6: compareFlags(St(0), St(rm)); return true;
        default: throw Unsupported{instruction.mnemonic};
        }
    case 0xDD:
        switch (reg) {
        case 0: return true;
        case 1: {
            auto* a = St(0);
            auto* b = St(rm);
            SetSt(0, b);
            SetSt(rm, a);
            return true;
        }
        case 2: SetSt(rm, St(0)); return true;
        case 3: SetSt(rm, St(0)); X87Pop(); return true;
        case 4: compareCodes(St(0), St(rm)); return true;
        case 5: compareCodes(St(0), St(rm)); X87Pop(); return true;
        default: throw Unsupported{instruction.mnemonic};
        }
    case 0xDF:
        if (modrm == 0xE0) {
            WritePart(Rax, 16, X87StatusWord());
            return true;
        }
        if (reg == 5 || reg == 6) {
            compareFlags(St(0), St(rm));
            X87Pop();
            return true;
        }
        switch (reg) {
        case 0: X87Pop(); return true;
        case 1: {
            auto* a = St(0);
            auto* b = St(rm);
            SetSt(0, b);
            SetSt(rm, a);
            return true;
        }
        case 2: case 3: SetSt(rm, St(0)); X87Pop(); return true;
        default: throw Unsupported{instruction.mnemonic};
        }
    default: throw Unsupported{instruction.mnemonic};
    }
}

}
