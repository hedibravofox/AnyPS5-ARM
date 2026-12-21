#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_GUESTCPU_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_GUESTCPU_HPP

#include <array>
#include <cstdint>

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

#include <cmath>

namespace GuestCpu {

inline std::uint64_t ReadTsc() {
    std::uint64_t value;
    asm volatile("mrs %0, cntvct_el0" : "=r"(value));
    return value;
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

inline std::uint32_t& MxcsrFlushBits() {
    thread_local std::uint32_t bits = 0;
    return bits;
}

inline std::uint32_t FlushBits(const std::uint64_t fpcr) {
    if ((fpcr & FpcrFlushToZero) == 0) return 0;
    const auto bits = MxcsrFlushBits();
    return bits != 0 ? bits : MxcsrFlushAndDenormalsAreZero;
}

inline bool DenormalsAreZero() { return (FlushBits(Fpcr()) & 0x0040u) != 0; }

inline std::uint32_t Mxcsr() {
    const auto fpcr = Fpcr();
    const auto fpsr = Fpsr();
    std::uint32_t value = MxcsrExceptionMasks | (RoundingBetweenMxcsrAndFpcr[(fpcr >> FpcrRoundingShift) & 3] << 13);
    value |= FlushBits(fpcr);
    if (fpsr & FpsrInvalid) value |= 0x01u;
    if (fpsr & FpsrDenormal) value |= 0x02u;
    if (fpsr & FpsrDivideByZero) value |= 0x04u;
    if (fpsr & FpsrOverflow) value |= 0x08u;
    if (fpsr & FpsrUnderflow) value |= 0x10u;
    if (fpsr & FpsrInexact) value |= 0x20u;
    return value;
}

inline void SetMxcsr(const std::uint32_t value) {
    auto fpcr = Fpcr() & ~((3ull << FpcrRoundingShift) | FpcrFlushToZero);
    fpcr |= static_cast<std::uint64_t>(RoundingBetweenMxcsrAndFpcr[(value >> 13) & 3]) << FpcrRoundingShift;
    if (value & MxcsrFlushAndDenormalsAreZero) fpcr |= FpcrFlushToZero;
    MxcsrFlushBits() = value & MxcsrFlushAndDenormalsAreZero;
    SetFpcr(fpcr);
    auto fpsr = Fpsr() & ~FpsrExceptions;
    if (value & 0x01u) fpsr |= FpsrInvalid;
    if (value & 0x02u) fpsr |= FpsrDenormal;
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

inline std::uint16_t X87Control() { return X87().control; }
inline void SetX87Control(const std::uint16_t value) { X87().control = value; }
inline std::uint16_t X87Status() { return X87().status; }
inline void SetX87Status(const std::uint16_t value) { X87().status = value; }
inline void X87ClearExceptions() { X87().status = static_cast<std::uint16_t>(X87().status & 0x7f00u); }
inline void X87Wait() {}

template<typename T>
inline T X87Scale(const T value, const int exponent) {
    return static_cast<T>(std::ldexp(static_cast<double>(value), exponent));
}

inline std::uint32_t MxcsrMask() { return 0xffffu; }

inline std::array<std::uint32_t, 7> X87Environment() {
    std::array<std::uint32_t, 7> environment{};
    environment[0] = 0xffff0000u | X87().control;
    environment[1] = 0xffff0000u | X87().status;
    environment[2] = 0xffffffffu;
    return environment;
}

inline void SetX87Environment(const std::array<std::uint32_t, 7>& environment) {
    X87().control = static_cast<std::uint16_t>(environment[0]);
    X87().status = static_cast<std::uint16_t>(environment[1]);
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
