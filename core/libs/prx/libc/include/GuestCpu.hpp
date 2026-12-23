#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_GUESTCPU_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_GUESTCPU_HPP

#include <array>
#include <cstdint>
#include <stdexcept>

#if defined(__x86_64__)

#include <x86intrin.h>
#include <xmmintrin.h>

namespace GuestCpu {

inline std::uint64_t ReadTsc() { return __rdtsc(); }

inline std::array<std::uint32_t, 4> Cpuid(const std::uint32_t leaf, const std::uint32_t subleaf) {
    std::uint32_t eax;
    std::uint32_t ebx;
    std::uint32_t ecx;
    std::uint32_t edx;
    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "0"(leaf), "2"(subleaf));
    return {eax, ebx, ecx, edx};
}

inline std::uint64_t Xgetbv(const std::uint32_t index) {
    std::uint32_t low;
    std::uint32_t high;
    asm volatile("xgetbv" : "=a"(low), "=d"(high) : "c"(index));
    return (static_cast<std::uint64_t>(high) << 32) | low;
}

template<typename T, typename... Operands>
inline T GeneratedNan(const T result, const Operands...) { return result; }

template<typename Operation, typename... Operands>
inline auto SseArithmetic(const Operation operation, const Operands... operands) { return operation(operands...); }

template<typename T>
inline bool SseEqual(const T first, const T second) { return first == second; }

inline std::uint32_t Mxcsr() { return _mm_getcsr(); }
inline void SetMxcsr(const std::uint32_t value) { _mm_setcsr(value); }

inline std::uint16_t X87Control() {
    std::uint16_t control;
    asm volatile("fnstcw %0" : "=m"(control));
    return control;
}

inline void SetX87Control(const std::uint16_t value) {
    asm volatile("fldcw %0" : : "m"(value));
}

inline std::uint16_t X87Status() {
    std::uint16_t status;
    asm volatile("fnstsw %0" : "=am"(status));
    return status;
}

inline void SetX87Status(const std::uint16_t value) {
    std::array<std::uint32_t, 7> environment;
    asm volatile("fnstenv %0" : "=m"(environment));
    environment[1] = (environment[1] & 0xffff0000u) | value;
    asm volatile("fldenv %0" : : "m"(environment));
}

inline void X87ClearExceptions() { asm volatile("fnclex"); }
inline void X87Wait() { asm volatile("fwait"); }

template<typename T>
inline T X87Scale(const T value, const int exponent) {
    long double result;
    asm volatile("fscale" : "=t"(result) : "0"(value), "u"(static_cast<long double>(exponent)));
    return static_cast<T>(result);
}

inline std::uint32_t MxcsrMask() {
    alignas(16) std::array<std::uint32_t, 128> state;
    asm volatile("fxsave %0" : "=m"(state));
    return state[7] != 0 ? state[7] : 0xffbfu;
}

inline std::array<std::uint32_t, 7> X87Environment() {
    std::array<std::uint32_t, 7> environment;
    asm volatile("fnstenv %0\n\tfldcw %0" : "+m"(environment));
    return environment;
}

inline void SetX87Environment(const std::array<std::uint32_t, 7>& environment) {
    asm volatile("fldenv %0" : : "m"(environment) : "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)");
}

inline void RaiseInvalidForSignalingNan(const float value) {
    volatile int unordered = _mm_ucomieq_ss(_mm_set_ss(value), _mm_setzero_ps());
    (void)unordered;
}

}

#elif defined(__aarch64__)

#include <bit>
#include <cmath>
#include <dlfcn.h>
#include <type_traits>

namespace GuestCpu {

inline std::uint64_t ReadTsc() {
    std::uint64_t value;
    asm volatile("mrs %0, cntvct_el0" : "=r"(value));
    return value;
}

struct CpuidLeaf {
    std::uint32_t leaf;
    std::uint32_t subleaf;
    std::uint32_t eax;
    std::uint32_t ebx;
    std::uint32_t ecx;
    std::uint32_t edx;
};

inline constexpr CpuidLeaf CpuidLeaves[] = {
    {0x00000000, 0x0, 0x0000000d, 0x756e6547, 0x6c65746e, 0x49656e69},
    {0x00000001, 0x0, 0x000206c0, 0x00010800, 0x1a98220f, 0x0f8b8b15},
    {0x00000002, 0x0, 0x00ffff01, 0x00ffffff, 0x00ffffff, 0x00ffffff},
    {0x00000003, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x00000004, 0x0, 0x00000121, 0x01c0003f, 0x000000ff, 0x00000001},
    {0x00000004, 0x1, 0x00000122, 0x01c0003f, 0x000000ff, 0x00000001},
    {0x00000004, 0x2, 0x0c00c143, 0x03c0003f, 0x00001fff, 0x00000001},
    {0x00000004, 0x3, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x00000005, 0x0, 0x00000040, 0x00000040, 0x00000000, 0x00000000},
    {0x00000006, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x00000007, 0x0, 0x00000000, 0x00000128, 0x00000000, 0x00000000},
    {0x00000007, 0x1, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x00000007, 0x2, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x00000007, 0x3, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x00000008, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x00000009, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x0000000a, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x0000000b, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x0000000b, 0x1, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x0000000b, 0x2, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x0000000b, 0x3, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x0000000c, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x0000000d, 0x0, 0x00000007, 0x00000340, 0x00000340, 0x00000000},
    {0x0000000d, 0x1, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x0000000d, 0x2, 0x00000100, 0x00000240, 0x00000000, 0x00000000},
    {0x0000000d, 0x3, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x80000000, 0x0, 0x80000008, 0x00000000, 0x00000000, 0x00000000},
    {0x80000001, 0x0, 0x00000000, 0x00000000, 0x00000021, 0x28100800},
    {0x80000002, 0x0, 0x74726956, 0x416c6175, 0x656c7070, 0x32204020},
    {0x80000003, 0x0, 0x4730352e, 0x00007a48, 0x00000000, 0x00000000},
    {0x80000004, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x80000005, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000000},
    {0x80000006, 0x0, 0x00000000, 0x00000000, 0x20008040, 0x00000000},
    {0x80000007, 0x0, 0x00000000, 0x00000000, 0x00000000, 0x00000100},
    {0x80000008, 0x0, 0x00003028, 0x00000000, 0x00000000, 0x00000000},
};

inline std::array<std::uint32_t, 4> Cpuid(std::uint32_t leaf, const std::uint32_t subleaf) {
    bool known = false;
    for (const auto& row : CpuidLeaves) known = known || row.leaf == leaf;
    if (!known) leaf = CpuidLeaves[0].eax;
    CpuidLeaf found{leaf, subleaf, 0, 0, 0, 0};
    for (const auto& row : CpuidLeaves) {
        if (row.leaf == leaf && (row.subleaf == subleaf || row.subleaf == 0)) {
            found = row;
            if (row.subleaf == subleaf) break;
        }
    }
    return {found.eax, found.ebx, found.ecx, found.edx};
}

inline std::uint64_t Xgetbv(const std::uint32_t index) {
    if (index != 0) throw std::invalid_argument("xgetbv: the guest CPU has no extended control register but XCR0");
    const auto state = Cpuid(0xd, 0);
    return state[0] | (static_cast<std::uint64_t>(state[3]) << 32);
}

inline std::uint64_t Fpcr() {
    std::uint64_t value;
    asm volatile("mrs %0, fpcr" : "=r"(value));
    return value;
}

inline void SetFpcr(const std::uint64_t value) { asm volatile("msr fpcr, %0" : : "r"(value)); }

inline std::uint64_t Fpsr() {
    std::uint64_t value;
    asm volatile("mrs %0, fpsr" : "=r"(value));
    return value;
}

inline void SetFpsr(const std::uint64_t value) { asm volatile("msr fpsr, %0" : : "r"(value)); }

inline constexpr std::uint64_t FpcrRoundingShift = 22;
inline constexpr std::uint64_t FpcrFlushToZero = 1ull << 24;
inline constexpr std::uint64_t FpsrInvalid = 1ull << 0;
inline constexpr std::uint64_t FpsrDivideByZero = 1ull << 1;
inline constexpr std::uint64_t FpsrOverflow = 1ull << 2;
inline constexpr std::uint64_t FpsrUnderflow = 1ull << 3;
inline constexpr std::uint64_t FpsrInexact = 1ull << 4;
inline constexpr std::uint64_t FpsrDenormal = 1ull << 7;
inline constexpr std::uint64_t FpsrExceptions = FpsrInvalid | FpsrDivideByZero | FpsrOverflow | FpsrUnderflow | FpsrInexact | FpsrDenormal;
inline constexpr std::uint32_t MxcsrExceptionMasks = 0x1f80u;
inline constexpr std::uint32_t MxcsrFlushAndDenormalsAreZero = 0x8040u;
inline constexpr std::uint32_t RoundingBetweenMxcsrAndFpcr[4] = {0, 2, 1, 3};

template<typename T>
inline bool IsNanBits(const T value) {
    static_assert(std::is_floating_point_v<T> && (sizeof(T) == 4 || sizeof(T) == 8));
    using Bits = std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>;
    auto bits = std::bit_cast<Bits>(value);
    asm("" : "+r"(bits));
    constexpr Bits exponent = static_cast<Bits>(sizeof(T) == 4 ? 0x7f800000ull : 0x7ff0000000000000ull);
    constexpr Bits magnitude = static_cast<Bits>(sizeof(T) == 4 ? 0x7fffffffull : 0x7fffffffffffffffull);
    return (bits & magnitude) > exponent;
}

template<typename T>
inline T QuietNanBits(const T value) {
    using Bits = std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>;
    constexpr Bits quiet = static_cast<Bits>(sizeof(T) == 4 ? 0x00400000ull : 0x0008000000000000ull);
    return std::bit_cast<T>(static_cast<Bits>(std::bit_cast<Bits>(value) | quiet));
}

template<typename T, typename... Operands>
inline T GeneratedNan(const T result, const Operands... operands) {
    if constexpr (!std::is_floating_point_v<T>) {
        return result;
    } else {
        if (!IsNanBits(result)) return result;
        T propagated = result;
        bool found = false;
        const auto take = [&](const auto operand) {
            if constexpr (std::is_same_v<std::remove_cv_t<decltype(operand)>, T>) {
                if (!found && IsNanBits(operand)) {
                    propagated = QuietNanBits(operand);
                    found = true;
                }
            }
        };
        (take(operands), ...);
        if (found) return propagated;
        if ((IsNanBits(operands) || ...)) return result;
        if constexpr (sizeof(T) == 4) return std::bit_cast<T>(0xffc00000u);
        else return std::bit_cast<T>(0xfff8000000000000ull);
    }
}

inline constexpr std::uint32_t MxcsrDenormalOperand = 0x02u;

inline std::uint32_t& MxcsrKeptBits() {
    thread_local std::uint32_t bits = 0;
    return bits;
}

struct GuestFpWords {
    std::uint32_t mxcsr = 0;
    std::uint16_t control = 0;
    std::uint16_t status = 0;
};

struct GuestFpRuntime {
    void (*read)(std::uint32_t*, std::uint16_t*, std::uint16_t*);
    void (*write)(std::uint32_t, std::uint16_t, std::uint16_t);

    GuestFpWords Read() const {
        GuestFpWords words;
        read(&words.mxcsr, &words.control, &words.status);
        return words;
    }

    void Write(const GuestFpWords& words) const { write(words.mxcsr, words.control, words.status); }
};

inline const GuestFpRuntime* FpRuntime() {
    static const GuestFpRuntime runtime{
        reinterpret_cast<void (*)(std::uint32_t*, std::uint16_t*, std::uint16_t*)>(dlsym(RTLD_DEFAULT, "aps5_guest_fp_state")),
        reinterpret_cast<void (*)(std::uint32_t, std::uint16_t, std::uint16_t)>(dlsym(RTLD_DEFAULT, "aps5_guest_set_fp_state"))};
    return runtime.read != nullptr && runtime.write != nullptr ? &runtime : nullptr;
}

inline std::uint32_t FlushBits(const std::uint64_t fpcr) {
    if ((fpcr & FpcrFlushToZero) == 0) return 0;
    const auto* runtime = FpRuntime();
    const auto bits = (runtime != nullptr ? runtime->Read().mxcsr : MxcsrKeptBits()) & MxcsrFlushAndDenormalsAreZero;
    return bits != 0 ? bits : MxcsrFlushAndDenormalsAreZero;
}

inline void RaiseDenormalOperand() {
    const auto* runtime = FpRuntime();
    if (runtime == nullptr) {
        MxcsrKeptBits() |= MxcsrDenormalOperand;
        return;
    }
    auto words = runtime->Read();
    words.mxcsr |= MxcsrDenormalOperand;
    runtime->Write(words);
}

inline bool DenormalsAreZero() { return (FlushBits(Fpcr()) & 0x0040u) != 0; }

template<typename T>
inline bool IsSubnormalBits(const T value) {
    using Bits = std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>;
    auto bits = std::bit_cast<Bits>(value);
    asm("" : "+r"(bits));
    constexpr Bits exponent = static_cast<Bits>(sizeof(T) == 4 ? 0x7f800000ull : 0x7ff0000000000000ull);
    constexpr Bits magnitude = static_cast<Bits>(sizeof(T) == 4 ? 0x7fffffffull : 0x7fffffffffffffffull);
    return (bits & exponent) == 0 && (bits & magnitude) != 0;
}

template<typename T>
inline T SignedZero(const T value) {
    using Bits = std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>;
    constexpr Bits sign = Bits{1} << (sizeof(Bits) * 8 - 1);
    return std::bit_cast<T>(std::bit_cast<Bits>(value) & sign);
}

template<typename T>
inline void Materialize(T& value) {
    asm volatile("" : "+w"(value));
}

template<typename Operation, typename... Operands>
inline auto SseArithmetic(const Operation operation, Operands... operands) {
    const auto fpcr = Fpcr();
    const auto flush = FlushBits(fpcr);
    const bool denormalsAreZero = (flush & 0x0040u) != 0;
    const bool flushToZero = (flush & 0x8000u) != 0;
    const bool nanOperand = (IsNanBits(operands) || ...);
    const bool subnormalOperand = (IsSubnormalBits(operands) || ...);
    if (denormalsAreZero) ((operands = IsSubnormalBits(operands) ? SignedZero(operands) : operands), ...);
    else if (subnormalOperand && !nanOperand) RaiseDenormalOperand();
    if ((fpcr & FpcrFlushToZero) != 0) SetFpcr(fpcr & ~FpcrFlushToZero);
    (Materialize(operands), ...);
    auto result = operation(operands...);
    Materialize(result);
    if ((fpcr & FpcrFlushToZero) != 0) SetFpcr(fpcr);
    if (flushToZero && IsSubnormalBits(result)) {
        result = SignedZero(result);
        SetFpsr(Fpsr() | FpsrUnderflow | FpsrInexact);
    }
    return GeneratedNan(result, operands...);
}

template<typename T>
inline bool SseEqual(T first, T second) {
    if (DenormalsAreZero()) {
        if (IsSubnormalBits(first)) first = SignedZero(first);
        if (IsSubnormalBits(second)) second = SignedZero(second);
    } else if ((IsSubnormalBits(first) || IsSubnormalBits(second)) && !IsNanBits(first) && !IsNanBits(second)) {
        RaiseDenormalOperand();
    }
    const auto fpcr = Fpcr();
    if ((fpcr & FpcrFlushToZero) != 0) SetFpcr(fpcr & ~FpcrFlushToZero);
    Materialize(first);
    Materialize(second);
    bool equal = first == second;
    asm volatile("" : "+r"(equal));
    if ((fpcr & FpcrFlushToZero) != 0) SetFpcr(fpcr);
    return equal;
}

inline std::uint32_t Mxcsr() {
    if (const auto* runtime = FpRuntime()) return runtime->Read().mxcsr;
    const auto fpcr = Fpcr();
    const auto fpsr = Fpsr();
    std::uint32_t value = MxcsrExceptionMasks | (RoundingBetweenMxcsrAndFpcr[(fpcr >> FpcrRoundingShift) & 3] << 13);
    value |= FlushBits(fpcr);
    value |= MxcsrKeptBits() & MxcsrDenormalOperand;
    if (fpsr & FpsrInvalid) value |= 0x01u;
    if (fpsr & FpsrDivideByZero) value |= 0x04u;
    if (fpsr & FpsrOverflow) value |= 0x08u;
    if (fpsr & FpsrUnderflow) value |= 0x10u;
    if (fpsr & FpsrInexact) value |= 0x20u;
    return value;
}

inline void SetMxcsr(const std::uint32_t value) {
    if (const auto* runtime = FpRuntime()) {
        auto words = runtime->Read();
        words.mxcsr = value;
        runtime->Write(words);
        return;
    }
    auto fpcr = Fpcr() & ~((3ull << FpcrRoundingShift) | FpcrFlushToZero);
    fpcr |= static_cast<std::uint64_t>(RoundingBetweenMxcsrAndFpcr[(value >> 13) & 3]) << FpcrRoundingShift;
    if (value & MxcsrFlushAndDenormalsAreZero) fpcr |= FpcrFlushToZero;
    MxcsrKeptBits() = value & (MxcsrFlushAndDenormalsAreZero | MxcsrDenormalOperand);
    SetFpcr(fpcr);
    auto fpsr = Fpsr() & ~FpsrExceptions;
    if (value & 0x01u) fpsr |= FpsrInvalid;
    if (value & 0x04u) fpsr |= FpsrDivideByZero;
    if (value & 0x08u) fpsr |= FpsrOverflow;
    if (value & 0x10u) fpsr |= FpsrUnderflow;
    if (value & 0x20u) fpsr |= FpsrInexact;
    SetFpsr(fpsr);
}

struct X87Words {
    std::uint16_t control = 0x037f;
    std::uint16_t status = 0;
};

inline X87Words& X87() {
    thread_local X87Words words;
    return words;
}

inline X87Words ReadX87() {
    const auto* runtime = FpRuntime();
    if (runtime == nullptr) return X87();
    const auto words = runtime->Read();
    return {words.control, words.status};
}

inline void WriteX87(const X87Words& value) {
    const auto* runtime = FpRuntime();
    if (runtime == nullptr) {
        X87() = value;
        return;
    }
    auto words = runtime->Read();
    words.control = value.control;
    words.status = value.status;
    runtime->Write(words);
}

inline std::uint16_t X87Control() { return ReadX87().control; }
inline void SetX87Control(const std::uint16_t value) { WriteX87({value, ReadX87().status}); }
inline std::uint16_t X87Status() { return ReadX87().status; }
inline void SetX87Status(const std::uint16_t value) { WriteX87({ReadX87().control, value}); }
inline void X87ClearExceptions() {
    const auto words = ReadX87();
    WriteX87({words.control, static_cast<std::uint16_t>(words.status & 0x7f00u)});
}
inline void X87Wait() {}

template<typename T>
inline T X87Scale(const T value, const int exponent) {
    return static_cast<T>(std::ldexp(static_cast<double>(value), exponent));
}

inline std::uint32_t MxcsrMask() { return 0xffffu; }

inline std::array<std::uint32_t, 7> X87Environment() {
    std::array<std::uint32_t, 7> environment{};
    const auto words = ReadX87();
    environment[0] = 0xffff0000u | words.control;
    environment[1] = 0xffff0000u | words.status;
    environment[2] = 0xffffffffu;
    return environment;
}

inline void SetX87Environment(const std::array<std::uint32_t, 7>& environment) {
    WriteX87({static_cast<std::uint16_t>(environment[0]), static_cast<std::uint16_t>(environment[1])});
}

inline void RaiseInvalidForSignalingNan(const float value) {
    volatile float copy = value;
    volatile bool equal = copy == 0.0f;
    (void)equal;
}

}

#else
#error "GuestCpu.hpp supports only x86-64 and arm64 targets"
#endif

#endif
