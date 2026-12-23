#include "LifterImpl.hpp"

#include <llvm/IR/IntrinsicsAArch64.h>

namespace Translator {

bool Lifter::Impl::EmitExtra(const Instruction& instruction) {
    const auto id = instruction.id;
    auto bitOf = [&](llvm::Value* value, unsigned position) { return builder.CreateTrunc(builder.CreateLShr(value, position), builder.getInt1Ty()); };
    auto flagBit = [&](Flag flag, unsigned position, unsigned bits) { return builder.CreateShl(Resize(GetFlag(flag), bits), position); };
    switch (id) {
    case X86_INS_CRC32: {
        const auto sourceBits = instruction.Bits(1);
        auto* crc = Resize(Read(instruction, 0), 32);
        auto* source = Read(instruction, 1);
        llvm::Value* result = nullptr;
        switch (sourceBits) {
        case 8: result = builder.CreateIntrinsic(llvm::Intrinsic::aarch64_crc32cb, {}, {crc, Resize(source, 32)}); break;
        case 16: result = builder.CreateIntrinsic(llvm::Intrinsic::aarch64_crc32ch, {}, {crc, Resize(source, 32)}); break;
        case 32: result = builder.CreateIntrinsic(llvm::Intrinsic::aarch64_crc32cw, {}, {crc, source}); break;
        case 64: result = builder.CreateIntrinsic(llvm::Intrinsic::aarch64_crc32cx, {}, {crc, source}); break;
        default: return false;
        }
        Write(instruction, 0, Resize(result, instruction.Bits(0)));
        return true;
    }
    case X86_INS_VGATHERDPS: case X86_INS_VGATHERQPS: case X86_INS_VGATHERDPD: case X86_INS_VGATHERQPD:
    case X86_INS_VPGATHERDD: case X86_INS_VPGATHERQD: case X86_INS_VPGATHERDQ: case X86_INS_VPGATHERQQ: {
        if (instruction.x86.op_count != 3 || !instruction.Memory(1)) return false;
        const bool narrowData = id == X86_INS_VGATHERDPS || id == X86_INS_VGATHERQPS || id == X86_INS_VPGATHERDD || id == X86_INS_VPGATHERQD;
        const bool narrowIndex = id == X86_INS_VGATHERDPS || id == X86_INS_VGATHERDPD || id == X86_INS_VPGATHERDD || id == X86_INS_VPGATHERDQ;
        const unsigned dataBits = narrowData ? 32 : 64;
        const unsigned indexBits = narrowIndex ? 32 : 64;
        const auto& memory = instruction.Op(1).mem;
        const auto destination = RegisterOf(instruction.Op(0).reg);
        const auto indexRegister = RegisterOf(memory.index);
        const auto maskRegister = RegisterOf(instruction.Op(2).reg);
        if (destination.kind != Register::Vector || indexRegister.kind != Register::Vector || maskRegister.kind != Register::Vector) return false;
        const unsigned count = std::min(destination.bits / dataBits, indexRegister.bits / indexBits);
        auto baseMemory = memory;
        baseMemory.index = X86_REG_INVALID;
        auto* base = Address(instruction, baseMemory);
        auto* indices = Lanes(ReadRegister(memory.index), indexBits);
        auto* masks = Lanes(ReadRegister(instruction.Op(2).reg), dataBits);
        auto* previous = Lanes(ReadRegister(instruction.Op(0).reg), dataBits);
        auto* element = Int(dataBits);
        auto* vectorType = llvm::FixedVectorType::get(element, count);
        llvm::Value* pointers = llvm::PoisonValue::get(llvm::FixedVectorType::get(builder.getPtrTy(), count));
        llvm::Value* enabled = llvm::PoisonValue::get(llvm::FixedVectorType::get(builder.getInt1Ty(), count));
        llvm::Value* passThrough = llvm::PoisonValue::get(vectorType);
        for (unsigned lane = 0; lane < count; ++lane) {
            auto* offset = builder.CreateMul(builder.CreateSExt(builder.CreateExtractElement(indices, lane), builder.getInt64Ty()), builder.getInt64(memory.scale));
            pointers = builder.CreateInsertElement(pointers, Pointer(builder.CreateAdd(base, offset)), lane);
            enabled = builder.CreateInsertElement(enabled, builder.CreateICmpSLT(builder.CreateExtractElement(masks, lane), llvm::ConstantInt::get(element, 0)), lane);
            passThrough = builder.CreateInsertElement(passThrough, builder.CreateExtractElement(previous, lane), lane);
        }
        auto* gathered = builder.CreateMaskedGather(vectorType, pointers, llvm::Align(1), enabled, passThrough);
        if (ordering == Ordering::Rcpc) builder.CreateFence(llvm::AtomicOrdering::Acquire);
        WriteRegister(instruction.Op(0).reg, Resize(Flat(gathered), destination.bits), true);
        WriteRegister(instruction.Op(2).reg, Const(maskRegister.bits, 0), true);
        return true;
    }
    case X86_INS_MASKMOVDQU: case X86_INS_VMASKMOVDQU: {
        auto* bytes = llvm::FixedVectorType::get(builder.getInt8Ty(), 16);
        auto* data = builder.CreateBitCast(Read(instruction, 0, 128), bytes);
        auto* selector = builder.CreateBitCast(Read(instruction, 1, 128), bytes);
        auto* enabled = builder.CreateICmpSLT(selector, llvm::ConstantInt::get(bytes, 0));
        if (ordering == Ordering::Rcpc) builder.CreateFence(llvm::AtomicOrdering::Release);
        builder.CreateMaskedStore(data, Pointer(Gpr64(Rdi)), llvm::Align(1), enabled);
        return true;
    }
    case X86_INS_MOVNTSS: case X86_INS_MOVNTSD: {
        const unsigned bits = id == X86_INS_MOVNTSS ? 32 : 64;
        Write(instruction, 0, Resize(Read(instruction, 1, 128), bits));
        return true;
    }
    case X86_INS_ADCX: case X86_INS_ADOX: {
        const Flag carryFlag = id == X86_INS_ADCX ? Cf : Of;
        const auto bits = instruction.Bits(0);
        auto* a = Read(instruction, 0);
        auto* b = Read(instruction, 1, bits);
        auto* sum = builder.CreateAdd(builder.CreateAdd(Resize(a, bits * 2), Resize(b, bits * 2)), Resize(GetFlag(carryFlag), bits * 2));
        Write(instruction, 0, Resize(sum, bits));
        SetFlag(carryFlag, bitOf(sum, bits));
        return true;
    }
    case X86_INS_SHLD: case X86_INS_SHRD: {
        const auto bits = instruction.Bits(0);
        auto* a = Read(instruction, 0);
        auto* b = Read(instruction, 1, bits);
        auto* count = builder.CreateAnd(Resize(Read(instruction, 2), bits), Const(bits, bits == 64 ? 63 : 31));
        auto* nonzero = builder.CreateICmpNE(count, Const(bits, 0));
        llvm::Value* result = nullptr;
        llvm::Value* carry = nullptr;
        if (bits == 16) {
            auto* i64 = builder.getInt64Ty();
            auto* wideA = Resize(a, 64);
            auto* chain = builder.CreateOr(builder.CreateOr(builder.CreateShl(wideA, 32), builder.CreateShl(Resize(b, 64), 16)), wideA);
            auto* wideCount = Resize(count, 64);
            if (id == X86_INS_SHLD) {
                auto* shifted = builder.CreateShl(chain, wideCount);
                result = Resize(builder.CreateLShr(shifted, llvm::ConstantInt::get(i64, 32)), 16);
                carry = builder.CreateTrunc(builder.CreateLShr(shifted, llvm::ConstantInt::get(i64, 48)), builder.getInt1Ty());
            } else {
                result = Resize(builder.CreateLShr(chain, wideCount), 16);
                carry = builder.CreateTrunc(builder.CreateLShr(chain, builder.CreateSub(wideCount, llvm::ConstantInt::get(i64, 1))), builder.getInt1Ty());
            }
        } else if (id == X86_INS_SHLD) {
            result = builder.CreateIntrinsic(llvm::Intrinsic::fshl, {Int(bits)}, {a, b, count});
            carry = builder.CreateTrunc(builder.CreateLShr(a, builder.CreateSub(Const(bits, bits), count)), builder.getInt1Ty());
        } else {
            result = builder.CreateIntrinsic(llvm::Intrinsic::fshr, {Int(bits)}, {b, a, count});
            carry = builder.CreateTrunc(builder.CreateLShr(a, builder.CreateSub(count, Const(bits, 1))), builder.getInt1Ty());
        }
        Write(instruction, 0, result);
        SetFlag(Cf, builder.CreateSelect(nonzero, carry, GetFlag(Cf)));
        SetFlag(Of, builder.CreateSelect(nonzero, builder.CreateXor(SignBit(a), SignBit(result)), GetFlag(Of)));
        SetFlag(Zf, builder.CreateSelect(nonzero, builder.CreateICmpEQ(result, Const(bits, 0)), GetFlag(Zf)));
        SetFlag(Sf, builder.CreateSelect(nonzero, SignBit(result), GetFlag(Sf)));
        auto* parity = builder.CreateUnaryIntrinsic(llvm::Intrinsic::ctpop, Resize(result, 8));
        SetFlag(Pf, builder.CreateSelect(nonzero, builder.CreateICmpEQ(builder.CreateAnd(parity, builder.getInt8(1)), builder.getInt8(0)), GetFlag(Pf)));
        return true;
    }
    case X86_INS_RCL: case X86_INS_RCR: {
        const auto bits = instruction.Bits(0);
        const auto wide = bits + 1;
        auto* a = Read(instruction, 0);
        llvm::Value* count = instruction.x86.op_count == 1 ? Const(bits, 1) : Resize(Read(instruction, 1), bits);
        count = builder.CreateAnd(count, Const(bits, bits == 64 ? 63 : 31));
        auto* rotation = builder.CreateURem(Resize(count, wide), llvm::ConstantInt::get(Int(wide), wide));
        auto* value = builder.CreateOr(Resize(a, wide), builder.CreateShl(Resize(GetFlag(Cf), wide), bits));
        const auto intrinsic = id == X86_INS_RCL ? llvm::Intrinsic::fshl : llvm::Intrinsic::fshr;
        auto* rotated = builder.CreateIntrinsic(intrinsic, {Int(wide)}, {value, value, rotation});
        auto* result = Resize(rotated, bits);
        auto* carry = bitOf(rotated, bits);
        auto* nonzero = builder.CreateICmpNE(count, Const(bits, 0));
        auto* overflow = id == X86_INS_RCL ? builder.CreateXor(SignBit(result), carry) : builder.CreateXor(SignBit(a), GetFlag(Cf));
        Write(instruction, 0, result);
        SetFlag(Of, builder.CreateSelect(nonzero, overflow, GetFlag(Of)));
        SetFlag(Cf, builder.CreateSelect(nonzero, carry, GetFlag(Cf)));
        return true;
    }
    case X86_INS_LAHF: {
        llvm::Value* ah = builder.getInt8(2);
        ah = builder.CreateOr(ah, flagBit(Cf, 0, 8));
        ah = builder.CreateOr(ah, flagBit(Pf, 2, 8));
        ah = builder.CreateOr(ah, flagBit(Af, 4, 8));
        ah = builder.CreateOr(ah, flagBit(Zf, 6, 8));
        ah = builder.CreateOr(ah, flagBit(Sf, 7, 8));
        WritePart(Rax, 8, ah, 8);
        return true;
    }
    case X86_INS_SAHF: {
        auto* ah = ReadPart(Rax, 8, 8);
        SetFlag(Cf, bitOf(ah, 0));
        SetFlag(Pf, bitOf(ah, 2));
        SetFlag(Af, bitOf(ah, 4));
        SetFlag(Zf, bitOf(ah, 6));
        SetFlag(Sf, bitOf(ah, 7));
        return true;
    }
    case X86_INS_PUSHFQ: {
        llvm::Value* flags = builder.getInt64(0x202);
        for (const auto& [flag, position] : {std::pair{Cf, 0u}, {Pf, 2u}, {Af, 4u}, {Zf, 6u}, {Sf, 7u}, {Df, 10u}, {Of, 11u}}) flags = builder.CreateOr(flags, flagBit(flag, position, 64));
        Push(flags);
        return true;
    }
    case X86_INS_POPFQ: {
        auto* flags = Pop();
        for (const auto& [flag, position] : {std::pair{Cf, 0u}, {Pf, 2u}, {Af, 4u}, {Zf, 6u}, {Sf, 7u}, {Df, 10u}, {Of, 11u}}) SetFlag(flag, bitOf(flags, position));
        return true;
    }
    case X86_INS_CMPXCHG16B: {
        auto* pointer = Pointer(Address(instruction, instruction.Op(0).mem));
        auto* expected = builder.CreateOr(Resize(Gpr64(Rax), 128), builder.CreateShl(Resize(Gpr64(Rdx), 128), 64));
        auto* desired = builder.CreateOr(Resize(Gpr64(Rbx), 128), builder.CreateShl(Resize(Gpr64(Rcx), 128), 64));
        auto* exchange = builder.CreateAtomicCmpXchg(pointer, expected, desired, llvm::Align(16), llvm::AtomicOrdering::SequentiallyConsistent, llvm::AtomicOrdering::SequentiallyConsistent);
        auto* old = builder.CreateExtractValue(exchange, 0);
        auto* success = builder.CreateExtractValue(exchange, 1);
        SetFlag(Zf, success);
        SetGpr64(Rax, Resize(old, 64));
        SetGpr64(Rdx, Resize(builder.CreateLShr(old, 64), 64));
        return true;
    }
    case X86_INS_LODSB: case X86_INS_LODSW: case X86_INS_LODSD: case X86_INS_LODSQ:
    case X86_INS_SCASB: case X86_INS_SCASW: case X86_INS_SCASD: case X86_INS_SCASQ:
    case X86_INS_CMPSB: case X86_INS_CMPSW: case X86_INS_CMPSD: case X86_INS_CMPSQ: {
        if (id == X86_INS_CMPSD && !(instruction.x86.op_count == 2 && instruction.Memory(0) && instruction.Memory(1))) return false;
        unsigned bytes = 1;
        if (id == X86_INS_LODSW || id == X86_INS_SCASW || id == X86_INS_CMPSW) bytes = 2;
        if (id == X86_INS_LODSD || id == X86_INS_SCASD || id == X86_INS_CMPSD) bytes = 4;
        if (id == X86_INS_LODSQ || id == X86_INS_SCASQ || id == X86_INS_CMPSQ) bytes = 8;
        const bool lods = id >= X86_INS_LODSB && id <= X86_INS_LODSW;
        const bool scas = id == X86_INS_SCASB || id == X86_INS_SCASW || id == X86_INS_SCASD || id == X86_INS_SCASQ;
        const bool repe = instruction.Prefixed(X86_PREFIX_REP);
        const bool repne = instruction.Prefixed(X86_PREFIX_REPNE);
        const bool repeated = repe || repne;
        auto* delta = builder.CreateSelect(GetFlag(Df), builder.getInt64(-static_cast<std::int64_t>(bytes)), builder.getInt64(bytes));
        llvm::BasicBlock* header = nullptr;
        llvm::BasicBlock* done = nullptr;
        if (repeated) {
            header = NewBlock("string");
            auto* body = NewBlock("string.body");
            done = NewBlock("string.done");
            builder.CreateBr(header);
            builder.SetInsertPoint(header);
            BranchIf(builder.CreateICmpEQ(Gpr64(Rcx), builder.getInt64(0)), done, body);
            builder.SetInsertPoint(body);
        }
        if (lods) {
            auto* rsi = Gpr64(Rsi);
            auto* value = Load(Int(bytes * 8), rsi);
            if (bytes == 4) SetGpr64(Rax, Resize(value, 64));
            else WritePart(Rax, bytes * 8, value);
            SetGpr64(Rsi, builder.CreateAdd(rsi, delta));
        } else if (scas) {
            auto* rdi = Gpr64(Rdi);
            Sub(ReadPart(Rax, bytes * 8), Load(Int(bytes * 8), rdi), builder.getFalse());
            SetGpr64(Rdi, builder.CreateAdd(rdi, delta));
        } else {
            auto* rsi = Gpr64(Rsi);
            auto* rdi = Gpr64(Rdi);
            Sub(Load(Int(bytes * 8), rsi), Load(Int(bytes * 8), rdi), builder.getFalse());
            SetGpr64(Rsi, builder.CreateAdd(rsi, delta));
            SetGpr64(Rdi, builder.CreateAdd(rdi, delta));
        }
        if (repeated) {
            SetGpr64(Rcx, builder.CreateSub(Gpr64(Rcx), builder.getInt64(1)));
            if (lods) {
                builder.CreateBr(header);
            } else {
                auto* stop = repe ? builder.CreateNot(GetFlag(Zf)) : GetFlag(Zf);
                BranchIf(stop, done, header);
            }
            builder.SetInsertPoint(done);
        }
        return true;
    }
    default:
        return EmitCrypto(instruction);
    }
}

bool Lifter::Impl::EmitCrypto(const Instruction& instruction) {
    const auto& mnemonic = instruction.mnemonic;
    const bool vex = mnemonic.front() == 'v';
    const std::string op = vex ? mnemonic.substr(1) : mnemonic;
    auto* bytes = llvm::FixedVectorType::get(builder.getInt8Ty(), 16);
    auto lanes128 = [&](llvm::Value* value) {
        std::vector<llvm::Value*> parts;
        const auto bits = value->getType()->getIntegerBitWidth();
        for (unsigned at = 0; at < bits; at += 128) parts.push_back(Resize(builder.CreateLShr(value, at), 128));
        return parts;
    };
    auto join = [&](const std::vector<llvm::Value*>& parts) {
        llvm::Value* result = Resize(parts[0], static_cast<unsigned>(parts.size() * 128));
        for (std::size_t i = 1; i < parts.size(); ++i) result = builder.CreateOr(result, builder.CreateShl(Resize(parts[i], static_cast<unsigned>(parts.size() * 128)), i * 128));
        return result;
    };
    auto asBytes = [&](llvm::Value* value) { return builder.CreateBitCast(value, bytes); };
    auto asInt = [&](llvm::Value* value) { return builder.CreateBitCast(value, Int(128)); };
    auto call = [&](llvm::Intrinsic::ID id, std::vector<llvm::Value*> arguments) { return builder.CreateIntrinsic(id, {}, arguments); };
    auto* zero = llvm::Constant::getNullValue(bytes);
    const unsigned firstSource = vex ? 1 : 0, secondSource = vex ? 2 : 1;
    if (op == "sha1msg1" || op == "sha1msg2" || op == "sha1nexte" || op == "sha1rnds4") {
        auto* first = Read(instruction, 0, 128);
        auto* second = Read(instruction, 1, 128);
        auto word = [&](llvm::Value* value, unsigned index) { return Resize(builder.CreateLShr(value, index * 32), 32); };
        auto rol = [&](llvm::Value* value, unsigned count) { return builder.CreateIntrinsic(llvm::Intrinsic::fshl, {Int(32)}, {value, value, builder.getInt32(count)}); };
        std::array<llvm::Value*, 4> out{};
        if (op == "sha1msg1") {
            for (unsigned i = 0; i < 2; ++i) out[i] = builder.CreateXor(word(first, i), word(second, i + 2));
            for (unsigned i = 2; i < 4; ++i) out[i] = builder.CreateXor(word(first, i), word(first, i - 2));
        } else if (op == "sha1msg2") {
            out[3] = rol(builder.CreateXor(word(first, 3), word(second, 2)), 1);
            out[2] = rol(builder.CreateXor(word(first, 2), word(second, 1)), 1);
            out[1] = rol(builder.CreateXor(word(first, 1), word(second, 0)), 1);
            out[0] = rol(builder.CreateXor(word(first, 0), out[3]), 1);
        } else if (op == "sha1nexte") {
            for (unsigned i = 0; i < 3; ++i) out[i] = word(second, i);
            out[3] = builder.CreateAdd(word(second, 3), rol(word(first, 3), 30));
        } else {
            const auto function = static_cast<unsigned>(instruction.Op(2).imm & 3);
            static constexpr std::uint32_t Constants[4] = {0x5a827999, 0x6ed9eba1, 0x8f1bbcdc, 0xca62c1d6};
            auto f = [&](llvm::Value* b, llvm::Value* c, llvm::Value* d) -> llvm::Value* {
                if (function == 0) return builder.CreateXor(builder.CreateAnd(b, c), builder.CreateAnd(builder.CreateNot(b), d));
                if (function == 2) return builder.CreateXor(builder.CreateXor(builder.CreateAnd(b, c), builder.CreateAnd(b, d)), builder.CreateAnd(c, d));
                return builder.CreateXor(builder.CreateXor(b, c), d);
            };
            llvm::Value* a = word(first, 3);
            llvm::Value* b = word(first, 2);
            llvm::Value* c = word(first, 1);
            llvm::Value* d = word(first, 0);
            llvm::Value* e = builder.getInt32(0);
            for (unsigned i = 0; i < 4; ++i) {
                auto* sum = builder.CreateAdd(builder.CreateAdd(f(b, c, d), rol(a, 5)), builder.CreateAdd(word(second, 3 - i), builder.getInt32(Constants[function])));
                auto* nextA = builder.CreateAdd(sum, e);
                e = d; d = c; c = rol(b, 30); b = a; a = nextA;
            }
            out = {d, c, b, a};
        }
        llvm::Value* result = Const(128, 0);
        for (unsigned i = 0; i < 4; ++i) result = builder.CreateOr(result, builder.CreateShl(Resize(out[i], 128), i * 32));
        Write(instruction, 0, result, false);
        return true;
    }
    if (op == "sha256msg1" || op == "sha256msg2" || op == "sha256rnds2") {
        auto* first = Read(instruction, 0, 128);
        auto* second = Read(instruction, 1, 128);
        auto word = [&](llvm::Value* value, unsigned index) { return Resize(builder.CreateLShr(value, index * 32), 32); };
        auto ror = [&](llvm::Value* value, unsigned count) { return builder.CreateIntrinsic(llvm::Intrinsic::fshr, {Int(32)}, {value, value, builder.getInt32(count)}); };
        auto mix = [&](llvm::Value* value, unsigned a, unsigned b, unsigned c, bool shift) {
            return builder.CreateXor(builder.CreateXor(ror(value, a), ror(value, b)), shift ? builder.CreateLShr(value, c) : ror(value, c));
        };
        std::array<llvm::Value*, 4> out{};
        if (op == "sha256msg1") {
            std::array<llvm::Value*, 5> w{word(first, 0), word(first, 1), word(first, 2), word(first, 3), word(second, 0)};
            for (unsigned i = 0; i < 4; ++i) out[i] = builder.CreateAdd(w[i], mix(w[i + 1], 7, 18, 3, true));
        } else if (op == "sha256msg2") {
            for (unsigned i = 0; i < 4; ++i) out[i] = builder.CreateAdd(word(first, i), mix(i < 2 ? word(second, i + 2) : out[i - 2], 17, 19, 10, true));
        } else {
            auto* keys = builder.CreateLoad(Int(128), Field(StateLayout::Ymm));
            llvm::Value* a = word(second, 3);
            llvm::Value* b = word(second, 2);
            llvm::Value* c = word(first, 3);
            llvm::Value* d = word(first, 2);
            llvm::Value* e = word(second, 1);
            llvm::Value* f = word(second, 0);
            llvm::Value* g = word(first, 1);
            llvm::Value* h = word(first, 0);
            for (unsigned i = 0; i < 2; ++i) {
                auto* choose = builder.CreateXor(builder.CreateAnd(e, f), builder.CreateAnd(builder.CreateNot(e), g));
                auto* majority = builder.CreateXor(builder.CreateXor(builder.CreateAnd(a, b), builder.CreateAnd(a, c)), builder.CreateAnd(b, c));
                auto* t = builder.CreateAdd(builder.CreateAdd(builder.CreateAdd(choose, mix(e, 6, 11, 25, false)), word(keys, i)), h);
                auto* nextA = builder.CreateAdd(builder.CreateAdd(t, majority), mix(a, 2, 13, 22, false));
                auto* nextE = builder.CreateAdd(t, d);
                h = g; g = f; f = e; e = nextE;
                d = c; c = b; b = a; a = nextA;
            }
            out = {f, e, b, a};
        }
        llvm::Value* result = Const(128, 0);
        for (unsigned i = 0; i < 4; ++i) result = builder.CreateOr(result, builder.CreateShl(Resize(out[i], 128), i * 32));
        Write(instruction, 0, result, false);
        return true;
    }
    if (op == "aesenc" || op == "aesenclast" || op == "aesdec" || op == "aesdeclast") {
        const bool encrypt = op[3] == 'e';
        const bool last = op.size() > 6 && op.substr(op.size() - 4) == "last";
        auto states = lanes128(Read(instruction, firstSource));
        auto keys = lanes128(Read(instruction, secondSource, instruction.Bits(firstSource)));
        std::vector<llvm::Value*> results;
        for (std::size_t i = 0; i < states.size(); ++i) {
            llvm::Value* round = call(encrypt ? llvm::Intrinsic::aarch64_crypto_aese : llvm::Intrinsic::aarch64_crypto_aesd, {asBytes(states[i]), zero});
            if (!last) round = call(encrypt ? llvm::Intrinsic::aarch64_crypto_aesmc : llvm::Intrinsic::aarch64_crypto_aesimc, {round});
            results.push_back(builder.CreateXor(asInt(round), keys[i]));
        }
        Write(instruction, 0, join(results), vex);
        return true;
    }
    if (op == "aesimc") {
        Write(instruction, 0, asInt(call(llvm::Intrinsic::aarch64_crypto_aesimc, {asBytes(Read(instruction, 1, 128))})), vex);
        return true;
    }
    if (op == "aeskeygenassist") {
        auto* source = Read(instruction, 1, 128);
        const auto rcon = static_cast<std::uint32_t>(instruction.Op(2).imm & 0xff);
        auto word = [&](unsigned index) { return Resize(builder.CreateLShr(source, index * 32), 32); };
        auto subWord = [&](llvm::Value* value) {
            auto* splat = builder.CreateVectorSplat(4, value);
            auto* substituted = call(llvm::Intrinsic::aarch64_crypto_aese, {builder.CreateBitCast(splat, bytes), zero});
            return builder.CreateExtractElement(builder.CreateBitCast(substituted, llvm::FixedVectorType::get(Int(32), 4)), std::uint64_t{0});
        };
        auto rotate = [&](llvm::Value* value) { return builder.CreateIntrinsic(llvm::Intrinsic::fshr, {Int(32)}, {value, value, builder.getInt32(8)}); };
        auto* x1 = subWord(word(1));
        auto* x3 = subWord(word(3));
        std::vector<llvm::Value*> words{x1, builder.CreateXor(rotate(x1), builder.getInt32(rcon)), x3, builder.CreateXor(rotate(x3), builder.getInt32(rcon))};
        llvm::Value* result = Const(128, 0);
        for (unsigned i = 0; i < 4; ++i) result = builder.CreateOr(result, builder.CreateShl(Resize(words[i], 128), i * 32));
        Write(instruction, 0, result, vex);
        return true;
    }
    if (op == "ldmxcsr") {
        SetMxcsr(Read(instruction, 0, 32));
        return true;
    }
    if (op == "stmxcsr") {
        Write(instruction, 0, builder.CreateLoad(Int(32), Field(StateLayout::Mxcsr)));
        return true;
    }
    if (op == "cvtph2ps") {
        const auto bits = instruction.Bits(0);
        const unsigned count = bits / 32;
        auto* halves = builder.CreateBitCast(Resize(Read(instruction, 1, count * 16), count * 16), llvm::FixedVectorType::get(builder.getHalfTy(), count));
        Write(instruction, 0, Flat(builder.CreateFPExt(halves, llvm::FixedVectorType::get(builder.getFloatTy(), count))), true);
        return true;
    }
    if (op == "cvtps2ph") {
        const auto immediate = static_cast<std::uint64_t>(instruction.Op(2).imm);
        const auto rounding = (immediate & 4) != 0 ? 0 : immediate & 3;
        const auto bits = instruction.Bits(1);
        const unsigned count = bits / 32;
        auto* floats = Lanes(Read(instruction, 1), builder.getFloatTy());
        auto* halfType = llvm::FixedVectorType::get(builder.getHalfTy(), count);
        auto* wordType = llvm::FixedVectorType::get(Int(16), count);
        auto* nearest = builder.CreateFPTrunc(floats, halfType);
        llvm::Value* words = builder.CreateBitCast(nearest, wordType);
        if (rounding != 0) {
            auto* back = builder.CreateFPExt(nearest, floats->getType());
            auto* nan = builder.CreateFCmpUNO(floats, floats);
            auto* negative = builder.CreateICmpNE(builder.CreateAnd(words, llvm::ConstantInt::get(wordType, 0x8000)), llvm::Constant::getNullValue(wordType));
            auto* one = llvm::ConstantInt::get(wordType, 1);
            auto* smaller = builder.CreateSub(words, one);
            auto* larger = builder.CreateAdd(words, one);
            llvm::Value* adjusted = words;
            if (rounding == 3) {
                auto* beyond = builder.CreateFCmpOGT(builder.CreateUnaryIntrinsic(llvm::Intrinsic::fabs, back), builder.CreateUnaryIntrinsic(llvm::Intrinsic::fabs, floats));
                adjusted = builder.CreateSelect(beyond, smaller, words);
            } else if (rounding == 1) {
                auto* above = builder.CreateFCmpOGT(back, floats);
                adjusted = builder.CreateSelect(above, builder.CreateSelect(negative, larger, smaller), words);
            } else {
                auto* below = builder.CreateFCmpOLT(back, floats);
                adjusted = builder.CreateSelect(below, builder.CreateSelect(negative, smaller, larger), words);
            }
            words = builder.CreateSelect(nan, words, adjusted);
        }
        auto* halves = Flat(words);
        if (instruction.Op(0).type == X86_OP_REG) Write(instruction, 0, Resize(halves, 128), true);
        else Write(instruction, 0, halves);
        return true;
    }
    if (op == "psadbw") {
        auto* a = Lanes(Read(instruction, firstSource), 8);
        auto* b = Lanes(Read(instruction, secondSource, instruction.Bits(firstSource)), 8);
        const unsigned count = llvm::cast<llvm::FixedVectorType>(a->getType())->getNumElements();
        auto* wide = llvm::FixedVectorType::get(Int(16), count);
        auto* difference = builder.CreateSub(builder.CreateZExt(builder.CreateBinaryIntrinsic(llvm::Intrinsic::umax, a, b), wide), builder.CreateZExt(builder.CreateBinaryIntrinsic(llvm::Intrinsic::umin, a, b), wide));
        llvm::Value* result = Const(count * 8, 0);
        for (unsigned group = 0; group < count / 8; ++group) {
            llvm::Value* sum = builder.getInt16(0);
            for (unsigned i = 0; i < 8; ++i) sum = builder.CreateAdd(sum, builder.CreateExtractElement(difference, std::uint64_t{group * 8 + i}));
            result = builder.CreateOr(result, builder.CreateShl(Resize(sum, count * 8), group * 64));
        }
        Write(instruction, 0, result, vex);
        return true;
    }
    if (op == "addsubps" || op == "addsubpd" || op == "haddps" || op == "haddpd" || op == "hsubps" || op == "hsubpd") {
        auto* element = op.back() == 's' ? builder.getFloatTy() : builder.getDoubleTy();
        auto* a = Lanes(Read(instruction, firstSource), element);
        auto* b = Lanes(Read(instruction, secondSource, instruction.Bits(firstSource)), element);
        const unsigned count = llvm::cast<llvm::FixedVectorType>(a->getType())->getNumElements();
        llvm::Value* result = nullptr;
        if (op.substr(0, 6) == "addsub") {
            auto* sums = builder.CreateFAdd(a, b);
            auto* differences = builder.CreateFSub(a, b);
            std::vector<int> mask;
            for (unsigned i = 0; i < count; ++i) mask.push_back(static_cast<int>(i % 2 == 0 ? count + i : i));
            result = builder.CreateShuffleVector(sums, differences, mask);
        } else {
            const unsigned perLane = 128 / static_cast<unsigned>(element->getPrimitiveSizeInBits());
            std::vector<int> evens, odds;
            for (unsigned lane = 0; lane < count / perLane; ++lane) {
                for (unsigned half = 0; half < 2; ++half) {
                    for (unsigned i = 0; i < perLane / 2; ++i) {
                        const int base = static_cast<int>((half == 0 ? 0 : count) + lane * perLane + i * 2);
                        evens.push_back(base);
                        odds.push_back(base + 1);
                    }
                }
            }
            auto* left = builder.CreateShuffleVector(a, b, evens);
            auto* right = builder.CreateShuffleVector(a, b, odds);
            result = op[1] == 'a' ? builder.CreateFAdd(left, right) : builder.CreateFSub(left, right);
        }
        Write(instruction, 0, Flat(result), vex);
        return true;
    }
    if (op == "pmaddubsw") {
        auto* a = Lanes(Read(instruction, firstSource), 8);
        auto* b = Lanes(Read(instruction, secondSource, instruction.Bits(firstSource)), 8);
        const unsigned count = llvm::cast<llvm::FixedVectorType>(a->getType())->getNumElements();
        auto* wide = llvm::FixedVectorType::get(Int(16), count);
        auto* product = builder.CreateMul(builder.CreateZExt(a, wide), builder.CreateSExt(b, wide));
        std::vector<int> evens, odds;
        for (unsigned i = 0; i < count / 2; ++i) {
            evens.push_back(static_cast<int>(i * 2));
            odds.push_back(static_cast<int>(i * 2 + 1));
        }
        auto* result = builder.CreateBinaryIntrinsic(llvm::Intrinsic::sadd_sat, builder.CreateShuffleVector(product, evens), builder.CreateShuffleVector(product, odds));
        Write(instruction, 0, Flat(result), vex);
        return true;
    }
    if (op == "phminposuw") {
        auto* words = Lanes(Read(instruction, 1, 128), 16);
        llvm::Value* best = builder.CreateExtractElement(words, std::uint64_t{0});
        llvm::Value* index = builder.getInt16(0);
        for (unsigned i = 1; i < 8; ++i) {
            auto* candidate = builder.CreateExtractElement(words, std::uint64_t{i});
            auto* smaller = builder.CreateICmpULT(candidate, best);
            best = builder.CreateSelect(smaller, candidate, best);
            index = builder.CreateSelect(smaller, builder.getInt16(static_cast<std::uint16_t>(i)), index);
        }
        Write(instruction, 0, builder.CreateOr(Resize(best, 128), builder.CreateShl(Resize(index, 128), 16)), vex);
        return true;
    }
    if (op == "extrq" || op == "insertq") {
        const bool extract = op == "extrq";
        auto* destination = Read(instruction, 0, 128);
        auto* low = Resize(destination, 64);
        llvm::Value* length = nullptr;
        llvm::Value* index = nullptr;
        llvm::Value* source = nullptr;
        if (extract) {
            if (instruction.x86.op_count == 3) {
                length = builder.getInt64(static_cast<std::uint64_t>(instruction.Op(1).imm) & 63);
                index = builder.getInt64(static_cast<std::uint64_t>(instruction.Op(2).imm) & 63);
            } else {
                auto* control = Resize(Read(instruction, 1, 128), 64);
                length = builder.CreateAnd(control, builder.getInt64(63));
                index = builder.CreateAnd(builder.CreateLShr(control, 8), builder.getInt64(63));
            }
        } else {
            auto* second = Read(instruction, 1, 128);
            source = Resize(second, 64);
            if (instruction.x86.op_count == 4) {
                length = builder.getInt64(static_cast<std::uint64_t>(instruction.Op(2).imm) & 63);
                index = builder.getInt64(static_cast<std::uint64_t>(instruction.Op(3).imm) & 63);
            } else {
                auto* control = Resize(builder.CreateLShr(second, 64), 64);
                length = builder.CreateAnd(control, builder.getInt64(63));
                index = builder.CreateAnd(builder.CreateLShr(control, 8), builder.getInt64(63));
            }
        }
        auto* width = builder.CreateSelect(builder.CreateICmpEQ(length, builder.getInt64(0)), builder.getInt64(64), length);
        auto* mask = builder.CreateSelect(builder.CreateICmpEQ(width, builder.getInt64(64)), builder.getInt64(~0ull),
                                          builder.CreateSub(builder.CreateShl(builder.getInt64(1), width), builder.getInt64(1)));
        llvm::Value* result = nullptr;
        if (extract) {
            result = builder.CreateAnd(builder.CreateLShr(low, index), mask);
        } else {
            auto* placed = builder.CreateShl(builder.CreateAnd(source, mask), index);
            result = builder.CreateOr(builder.CreateAnd(low, builder.CreateNot(builder.CreateShl(mask, index))), placed);
        }
        Write(instruction, 0, Resize(result, 128));
        return true;
    }
    if (op == "pclmulqdq") {
        const auto selector = static_cast<std::uint64_t>(instruction.Op(vex ? 3 : 2).imm);
        auto first = lanes128(Read(instruction, firstSource));
        auto second = lanes128(Read(instruction, secondSource, instruction.Bits(firstSource)));
        std::vector<llvm::Value*> results;
        for (std::size_t i = 0; i < first.size(); ++i) {
            auto* a = Resize(builder.CreateLShr(first[i], (selector & 1) ? 64 : 0), 64);
            auto* b = Resize(builder.CreateLShr(second[i], (selector & 0x10) ? 64 : 0), 64);
            results.push_back(asInt(call(llvm::Intrinsic::aarch64_neon_pmull64, {a, b})));
        }
        Write(instruction, 0, join(results), vex);
        return true;
    }
    return false;
}

}
