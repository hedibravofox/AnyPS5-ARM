#include "prx/libc/include/Api.hpp"
#include <bit>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>

#include "prx/libc/include/General.hpp"
#if defined(__aarch64__)
#include "prx/libc/include/GuestCpu.hpp"
#include "prx/libc/include/X87Math.hpp"
#endif

namespace {

constexpr std::uint32_t DefaultMxcsr = 0x1f80;

template<typename TFloat>
struct FloatFormat;

template<>
struct FloatFormat<float> {
    using Rep = std::uint32_t;
    static constexpr int SignificandBits = 23;
    static constexpr int Bias = 127;
    static constexpr int MaxBiased = 0xff;
};

template<>
struct FloatFormat<double> {
    using Rep = std::uint64_t;
    static constexpr int SignificandBits = 52;
    static constexpr int Bias = 1023;
    static constexpr int MaxBiased = 0x7ff;
};

template<typename TFloat>
struct Decomposed {
    bool negative;
    int exponent;
    typename FloatFormat<TFloat>::Rep significand;
};

template<typename TFloat>
Decomposed<TFloat> Decompose(TFloat value) {
    using Format = FloatFormat<TFloat>;
    using Rep = typename Format::Rep;
    const Rep bits = std::bit_cast<Rep>(value);
    const Rep implicitBit = static_cast<Rep>(1) << Format::SignificandBits;
    const int biased = static_cast<int>((bits >> Format::SignificandBits) & Format::MaxBiased);
    return {(bits >> (sizeof(Rep) * 8 - 1)) != 0, biased - Format::Bias, (bits & (implicitBit - 1)) | implicitBit};
}

struct ExtendedBits {
    std::uint64_t mantissa;
    bool negative;
    int exponent;
};

ExtendedBits DecomposeExtended(X87LongDouble value) {
    unsigned char bytes[sizeof(X87LongDouble)];
    std::memcpy(bytes, &value, sizeof(bytes));
    std::uint64_t mantissa;
    std::uint16_t signExponent;
    std::memcpy(&mantissa, bytes, sizeof(mantissa));
    std::memcpy(&signExponent, bytes + 8, sizeof(signExponent));
    return {mantissa, (signExponent & 0x8000u) != 0, static_cast<int>(signExponent & 0x7fffu) - 16383};
}

X87LongDouble ComposeExtended(bool negative, int biased, std::uint64_t mantissa) {
    unsigned char bytes[sizeof(X87LongDouble)] = {};
    const std::uint16_t signExponent = static_cast<std::uint16_t>((negative ? 0x8000u : 0u) | static_cast<unsigned>(biased));
    std::memcpy(bytes, &mantissa, sizeof(mantissa));
    std::memcpy(bytes + 8, &signExponent, sizeof(signExponent));
    X87LongDouble value;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

template<typename TShift>
constexpr int ShiftMask = static_cast<int>(sizeof(TShift) * 8 - 1);

template<typename TShift, typename TFloat>
TShift ShiftSignificand(const Decomposed<TFloat>& parts) {
    constexpr int significandBits = FloatFormat<TFloat>::SignificandBits;
    const TShift significand = parts.significand;
    if (parts.exponent < significandBits) return significand >> (significandBits - parts.exponent);
    return significand << ((parts.exponent - significandBits) & ShiftMask<TShift>);
}

template<typename TResult, typename TShift, typename TFloat>
TResult FixSigned(TFloat value) {
    const Decomposed<TFloat> parts = Decompose(value);
    if (parts.exponent < 0) return 0;
    const TShift magnitude = ShiftSignificand<TShift>(parts);
    return static_cast<TResult>(parts.negative ? static_cast<TShift>(0) - magnitude : magnitude);
}

template<typename TResult, typename TFloat>
TResult FixUnsigned(TFloat value) {
    const Decomposed<TFloat> parts = Decompose(value);
    if (parts.negative || parts.exponent < 0) return 0;
    return ShiftSignificand<TResult>(parts);
}

template<typename TResult>
TResult FixExtendedSigned(X87LongDouble value) {
    const ExtendedBits parts = DecomposeExtended(value);
    if (parts.exponent < 0) return 0;
    TResult magnitude;
    if constexpr (sizeof(TResult) == 16) {
        const Uint128 mantissa = parts.mantissa;
        magnitude = static_cast<TResult>(parts.exponent < 64 ? mantissa >> (63 - parts.exponent)
                                                             : mantissa << ((parts.exponent - 63) & 127));
    } else {
        magnitude = static_cast<TResult>(parts.mantissa >> ((63 - parts.exponent) & 63));
    }
    using TUnsigned = std::conditional_t<sizeof(TResult) == 16, Uint128, std::uint64_t>;
    const TUnsigned bits = static_cast<TUnsigned>(magnitude);
    return static_cast<TResult>(parts.negative ? static_cast<TUnsigned>(0) - bits : bits);
}

template<typename TResult>
TResult FixExtendedUnsigned(X87LongDouble value) {
    const ExtendedBits parts = DecomposeExtended(value);
    if (parts.negative || parts.exponent < 0) return 0;
    if constexpr (sizeof(TResult) == 16) {
        const Uint128 mantissa = parts.mantissa;
        return parts.exponent < 64 ? mantissa >> (63 - parts.exponent) : mantissa << ((parts.exponent - 63) & 127);
    } else if constexpr (sizeof(TResult) == 8) {
        return parts.mantissa >> ((63 - parts.exponent) & 63);
    } else {
        return static_cast<std::uint32_t>(parts.mantissa >> 32) >> ((31 - parts.exponent) & 31);
    }
}

int HighestBit(Uint128 value) {
    const std::uint64_t high = static_cast<std::uint64_t>(value >> 64);
    return high != 0 ? 127 - std::countl_zero(high) : 63 - std::countl_zero(static_cast<std::uint64_t>(value));
}

template<typename TFloat>
TFloat RoundToFloat(bool negative, Uint128 magnitude) {
    using Format = FloatFormat<TFloat>;
    using Rep = typename Format::Rep;
    const Rep sign = negative ? static_cast<Rep>(1) << (sizeof(Rep) * 8 - 1) : 0;
    if (magnitude == 0) return std::bit_cast<TFloat>(sign);
    int exponent = HighestBit(magnitude);
    Uint128 significand;
    if (exponent <= Format::SignificandBits) {
        significand = magnitude << (Format::SignificandBits - exponent);
    } else {
        const int shift = exponent - Format::SignificandBits;
        significand = magnitude >> shift;
        const Uint128 rest = magnitude & ((static_cast<Uint128>(1) << shift) - 1);
        const Uint128 half = static_cast<Uint128>(1) << (shift - 1);
        if (rest > half || (rest == half && (significand & 1) != 0)) ++significand;
        if (significand >> (Format::SignificandBits + 1) != 0) {
            significand >>= 1;
            ++exponent;
        }
    }
    const int biased = exponent + Format::Bias;
    if (biased >= Format::MaxBiased) return std::bit_cast<TFloat>(static_cast<Rep>(sign | (static_cast<Rep>(Format::MaxBiased) << Format::SignificandBits)));
    const Rep fraction = static_cast<Rep>(significand) & ((static_cast<Rep>(1) << Format::SignificandBits) - 1);
    return std::bit_cast<TFloat>(static_cast<Rep>(sign | (static_cast<Rep>(biased) << Format::SignificandBits) | fraction));
}

X87LongDouble RoundToExtended(bool negative, Uint128 magnitude) {
    if (magnitude == 0) return ComposeExtended(negative, 0, 0);
    int exponent = HighestBit(magnitude);
    Uint128 significand;
    if (exponent <= 63) {
        significand = magnitude << (63 - exponent);
    } else {
        const int shift = exponent - 63;
        significand = magnitude >> shift;
        const Uint128 rest = magnitude & ((static_cast<Uint128>(1) << shift) - 1);
        const Uint128 half = static_cast<Uint128>(1) << (shift - 1);
        if (rest > half || (rest == half && (significand & 1) != 0)) ++significand;
        if (significand >> 64 != 0) {
            significand >>= 1;
            ++exponent;
        }
    }
    return ComposeExtended(negative, exponent + 16383, static_cast<std::uint64_t>(significand));
}

Uint128 Magnitude(Int128 value) {
    return value < 0 ? static_cast<Uint128>(0) - static_cast<Uint128>(value) : static_cast<Uint128>(value);
}

template<typename TFloat>
bool IsNan(TFloat value) {
    using Format = FloatFormat<TFloat>;
    using Rep = typename Format::Rep;
    const Rep magnitude = std::bit_cast<Rep>(value) & (~static_cast<Rep>(0) >> 1);
    return magnitude > (static_cast<Rep>(Format::MaxBiased) << Format::SignificandBits);
}

template<typename TFloat>
TFloat QuietNan() {
    using Format = FloatFormat<TFloat>;
    using Rep = typename Format::Rep;
    return std::bit_cast<TFloat>(static_cast<Rep>((static_cast<Rep>(Format::MaxBiased) << Format::SignificandBits)
        | (static_cast<Rep>(1) << (Format::SignificandBits - 1))));
}

template<typename TFloat>
TFloat Negate(TFloat value) {
    using Rep = typename FloatFormat<TFloat>::Rep;
    return std::bit_cast<TFloat>(static_cast<Rep>(std::bit_cast<Rep>(value) ^ (static_cast<Rep>(1) << (sizeof(Rep) * 8 - 1))));
}

template<typename TFloat>
TFloat Quieted(TFloat value) {
    using Format = FloatFormat<TFloat>;
    using Rep = typename Format::Rep;
    return std::bit_cast<TFloat>(static_cast<Rep>(std::bit_cast<Rep>(value) | (static_cast<Rep>(1) << (Format::SignificandBits - 1))));
}

template<typename TFloat>
TFloat GeneratedNan(TFloat result, TFloat a, TFloat b) {
    if (IsNan(a)) return Quieted(a);
    if (IsNan(b)) return Quieted(b);
    return IsNan(result) ? QuietNan<TFloat>() : result;
}

#if defined(__x86_64__)
double AddDouble(double a, double b) {
    std::uint32_t saved = 0;
    asm volatile("stmxcsr %[saved]\n\tldmxcsr %[standard]\n\taddsd %[b], %[a]\n\tldmxcsr %[saved]"
                 : [a] "+x"(a), [saved] "+m"(saved) : [b] "x"(b), [standard] "m"(DefaultMxcsr));
    return a;
}

double MultiplyDouble(double a, double b) {
    std::uint32_t saved = 0;
    asm volatile("stmxcsr %[saved]\n\tldmxcsr %[standard]\n\tmulsd %[b], %[a]\n\tldmxcsr %[saved]"
                 : [a] "+x"(a), [saved] "+m"(saved) : [b] "x"(b), [standard] "m"(DefaultMxcsr));
    return a;
}

double DivideDouble(double a, double b) {
    std::uint32_t saved = 0;
    asm volatile("stmxcsr %[saved]\n\tldmxcsr %[standard]\n\tdivsd %[b], %[a]\n\tldmxcsr %[saved]"
                 : [a] "+x"(a), [saved] "+m"(saved) : [b] "x"(b), [standard] "m"(DefaultMxcsr));
    return a;
}

float AddFloat(float a, float b) {
    std::uint32_t saved = 0;
    asm volatile("stmxcsr %[saved]\n\tldmxcsr %[standard]\n\taddss %[b], %[a]\n\tldmxcsr %[saved]"
                 : [a] "+x"(a), [saved] "+m"(saved) : [b] "x"(b), [standard] "m"(DefaultMxcsr));
    return a;
}

float MultiplyFloat(float a, float b) {
    std::uint32_t saved = 0;
    asm volatile("stmxcsr %[saved]\n\tldmxcsr %[standard]\n\tmulss %[b], %[a]\n\tldmxcsr %[saved]"
                 : [a] "+x"(a), [saved] "+m"(saved) : [b] "x"(b), [standard] "m"(DefaultMxcsr));
    return a;
}

float DivideFloat(float a, float b) {
    std::uint32_t saved = 0;
    asm volatile("stmxcsr %[saved]\n\tldmxcsr %[standard]\n\tdivss %[b], %[a]\n\tldmxcsr %[saved]"
                 : [a] "+x"(a), [saved] "+m"(saved) : [b] "x"(b), [standard] "m"(DefaultMxcsr));
    return a;
}

constexpr std::uint32_t TowardZeroMxcsr = DefaultMxcsr | 0x6000;

double DivideDoubleTowardZero(double a, double b) {
    std::uint32_t saved = 0;
    asm volatile("stmxcsr %[saved]\n\tldmxcsr %[standard]\n\tdivsd %[b], %[a]\n\tldmxcsr %[saved]"
                 : [a] "+x"(a), [saved] "+m"(saved) : [b] "x"(b), [standard] "m"(TowardZeroMxcsr));
    return a;
}

float DivideFloatTowardZero(float a, float b) {
    std::uint32_t saved = 0;
    asm volatile("stmxcsr %[saved]\n\tldmxcsr %[standard]\n\tdivss %[b], %[a]\n\tldmxcsr %[saved]"
                 : [a] "+x"(a), [saved] "+m"(saved) : [b] "x"(b), [standard] "m"(TowardZeroMxcsr));
    return a;
}

#else
struct StandardFloatingPoint {
    explicit StandardFloatingPoint(const std::uint64_t rounding) : control(GuestCpu::Fpcr()), status(GuestCpu::Fpsr()) {
        GuestCpu::SetFpcr((control & ~((3ull << GuestCpu::FpcrRoundingShift) | GuestCpu::FpcrFlushToZero)) | (rounding << GuestCpu::FpcrRoundingShift));
    }
    ~StandardFloatingPoint() {
        GuestCpu::SetFpcr(control);
        GuestCpu::SetFpsr(status);
    }
    StandardFloatingPoint(const StandardFloatingPoint&) = delete;
    StandardFloatingPoint& operator=(const StandardFloatingPoint&) = delete;
    std::uint64_t control;
    std::uint64_t status;
};

constexpr std::uint64_t ToNearest = 0;
constexpr std::uint64_t TowardZero = 3;

double AddDouble(double a, double b) {
    const StandardFloatingPoint standard(ToNearest);
    asm volatile("fadd %d[a], %d[a], %d[b]" : [a] "+w"(a) : [b] "w"(b));
    return a;
}

double MultiplyDouble(double a, double b) {
    const StandardFloatingPoint standard(ToNearest);
    asm volatile("fmul %d[a], %d[a], %d[b]" : [a] "+w"(a) : [b] "w"(b));
    return a;
}

double DivideDouble(double a, double b) {
    const StandardFloatingPoint standard(ToNearest);
    asm volatile("fdiv %d[a], %d[a], %d[b]" : [a] "+w"(a) : [b] "w"(b));
    return a;
}

float AddFloat(float a, float b) {
    const StandardFloatingPoint standard(ToNearest);
    asm volatile("fadd %s[a], %s[a], %s[b]" : [a] "+w"(a) : [b] "w"(b));
    return a;
}

float MultiplyFloat(float a, float b) {
    const StandardFloatingPoint standard(ToNearest);
    asm volatile("fmul %s[a], %s[a], %s[b]" : [a] "+w"(a) : [b] "w"(b));
    return a;
}

float DivideFloat(float a, float b) {
    const StandardFloatingPoint standard(ToNearest);
    asm volatile("fdiv %s[a], %s[a], %s[b]" : [a] "+w"(a) : [b] "w"(b));
    return a;
}

double DivideDoubleTowardZero(double a, double b) {
    const StandardFloatingPoint standard(TowardZero);
    asm volatile("fdiv %d[a], %d[a], %d[b]" : [a] "+w"(a) : [b] "w"(b));
    return a;
}

float DivideFloatTowardZero(float a, float b) {
    const StandardFloatingPoint standard(TowardZero);
    asm volatile("fdiv %s[a], %s[a], %s[b]" : [a] "+w"(a) : [b] "w"(b));
    return a;
}

#endif

template<typename TFloat>
TFloat FlushSubnormalQuotient(TFloat quotient, TFloat truncated) {
    using Format = FloatFormat<TFloat>;
    using Rep = typename Format::Rep;
    const Rep signBit = static_cast<Rep>(1) << (sizeof(Rep) * 8 - 1);
    const Rep magnitude = std::bit_cast<Rep>(truncated) & ~signBit;
    if (magnitude >= (static_cast<Rep>(1) << Format::SignificandBits)) return quotient;
    return std::bit_cast<TFloat>(static_cast<Rep>(std::bit_cast<Rep>(truncated) & signBit));
}

#if defined(__x86_64__)
float TruncateDouble(double value) {
    std::uint32_t saved = 0;
    float result;
    asm volatile("stmxcsr %[saved]\n\tldmxcsr %[standard]\n\tcvtsd2ss %[value], %[result]\n\tldmxcsr %[saved]"
                 : [result] "=x"(result), [saved] "+m"(saved) : [value] "x"(value), [standard] "m"(DefaultMxcsr));
    return result;
}

#else
float TruncateDouble(double value) {
    const StandardFloatingPoint standard(ToNearest);
    float result;
    asm volatile("fcvt %s[result], %d[value]" : [result] "=w"(result) : [value] "w"(value));
    return result;
}

#endif

double ExtendFloat(float value) {
    const std::uint32_t bits = std::bit_cast<std::uint32_t>(value);
    const std::uint64_t sign = static_cast<std::uint64_t>(bits >> 31) << 63;
    const std::uint32_t magnitude = bits & 0x7fffffffu;
    if (magnitude >= 0x7f800000u) return std::bit_cast<double>(sign | 0x7ff0000000000000ull | (static_cast<std::uint64_t>(magnitude & 0x400000u) << 29) | (magnitude & 0x3fffffu));
    if (magnitude >= 0x00800000u) return std::bit_cast<double>(sign | ((static_cast<std::uint64_t>(magnitude) << 29) + (static_cast<std::uint64_t>(1023 - 127) << 52)));
    if (magnitude == 0) return std::bit_cast<double>(sign);
    const int shift = std::countl_zero(magnitude) - 8;
    const std::uint64_t fraction = static_cast<std::uint64_t>(magnitude << shift) & 0x7fffffu;
    const std::uint64_t biased = static_cast<std::uint64_t>(1023 - 126 - shift);
    return std::bit_cast<double>(sign | (biased << 52) | (fraction << 29));
}

template<typename TFloat>
int LessEqual(TFloat a, TFloat b, int unordered) {
    using Rep = typename FloatFormat<TFloat>::Rep;
    using Signed = std::make_signed_t<Rep>;
    if (IsNan(a) || IsNan(b)) return unordered;
    const Rep aBits = std::bit_cast<Rep>(a), bBits = std::bit_cast<Rep>(b);
    const Rep magnitudeMask = ~static_cast<Rep>(0) >> 1;
    if (((aBits | bBits) & magnitudeMask) == 0) return 0;
    const Signed aInt = static_cast<Signed>(aBits), bInt = static_cast<Signed>(bBits);
    if ((aInt & bInt) >= 0) {
        if (aInt < bInt) return -1;
        return aInt == bInt ? 0 : 1;
    }
    if (aInt > bInt) return -1;
    return aInt == bInt ? 0 : 1;
}

template<typename TFloat>
bool IsInfinite(TFloat value) { return X87Math::isinf(value); }

template<typename TFloat>
TFloat Box(TFloat value) { return X87Math::copysign(X87Math::isinf(value) ? TFloat(1) : TFloat(0), value); }

template<typename TFloat>
TFloat ZeroIfNan(TFloat value) { return X87Math::isnan(value) ? X87Math::copysign(TFloat(0), value) : value; }

template<typename TFloat, bool Fused>
TFloat MultiplyAdd(TFloat a, TFloat b, TFloat product) {
    if constexpr (Fused) return X87Math::fma(a, b, product);
    else return a * b + product;
}

template<typename TFloat, bool Fused>
TFloat MultiplySubtract(TFloat a, TFloat b, TFloat product) {
    return MultiplyAdd<TFloat, Fused>(a, b, X87Math::isnan(product) ? product : -product);
}

template<typename TFloat, bool Fused>
void MultiplyComplex(TFloat a, TFloat b, TFloat c, TFloat d, TFloat& real, TFloat& imaginary) {
    const TFloat ac = a * c, bd = b * d, ad = a * d, bc = b * c;
    real = ac - bd;
    imaginary = bc + ad;
    if (!X87Math::isnan(real) || !X87Math::isnan(imaginary)) return;
    bool recalculate = false;
    if (IsInfinite(a) || IsInfinite(b)) {
        a = Box(a);
        b = Box(b);
        c = ZeroIfNan(c);
        d = ZeroIfNan(d);
        recalculate = true;
    }
    if (IsInfinite(c) || IsInfinite(d)) {
        c = Box(c);
        d = Box(d);
        a = ZeroIfNan(a);
        b = ZeroIfNan(b);
        recalculate = true;
    }
    if (!recalculate && (IsInfinite(ac) || IsInfinite(bd) || IsInfinite(ad) || IsInfinite(bc))) {
        a = ZeroIfNan(a);
        b = ZeroIfNan(b);
        c = ZeroIfNan(c);
        d = ZeroIfNan(d);
        recalculate = true;
    }
    if (recalculate) {
        real = MultiplySubtract<TFloat, Fused>(a, c, b * d) * static_cast<TFloat>(INFINITY);
        imaginary = MultiplyAdd<TFloat, Fused>(a, d, b * c) * static_cast<TFloat>(INFINITY);
    }
}

template<typename TFloat>
TFloat Scale(TFloat value, int exponent) {
    return static_cast<TFloat>(X87Math::scalbn(static_cast<X87LongDouble>(value), exponent));
}

template<typename TFloat>
TFloat LargerMagnitude(TFloat c, TFloat d) {
    const TFloat magnitudeC = X87Math::fabs(c), magnitudeD = X87Math::fabs(d);
    if (X87Math::isnan(magnitudeC)) return magnitudeD;
    if (X87Math::isnan(magnitudeD)) return magnitudeC;
    return magnitudeC < magnitudeD ? magnitudeD : magnitudeC;
}

template<typename TFloat, bool Fused>
void DivideComplex(TFloat a, TFloat b, TFloat c, TFloat d, TFloat& real, TFloat& imaginary) {
    int scale = 0;
    const TFloat logScale = X87Math::logb(LargerMagnitude(c, d));
    if (X87Math::isfinite(logScale)) {
        scale = static_cast<int>(logScale);
        c = Scale(c, -scale);
        d = Scale(d, -scale);
    }
    const TFloat denominator = MultiplyAdd<TFloat, Fused>(c, c, d * d);
    real = Scale(MultiplyAdd<TFloat, Fused>(c, a, d * b) / denominator, -scale);
    imaginary = Scale(MultiplySubtract<TFloat, Fused>(c, b, d * a) / denominator, -scale);
    if (!X87Math::isnan(real) || !X87Math::isnan(imaginary)) return;
    if (denominator == TFloat(0) && (!X87Math::isnan(a) || !X87Math::isnan(b))) {
        real = X87Math::copysign(static_cast<TFloat>(INFINITY), c) * a;
        imaginary = X87Math::copysign(static_cast<TFloat>(INFINITY), c) * b;
    } else if ((IsInfinite(a) || IsInfinite(b)) && X87Math::isfinite(c) && X87Math::isfinite(d)) {
        a = Box(a);
        b = Box(b);
        real = MultiplyAdd<TFloat, Fused>(a, c, b * d) * static_cast<TFloat>(INFINITY);
        imaginary = MultiplySubtract<TFloat, Fused>(b, c, d * a) * static_cast<TFloat>(INFINITY);
    } else if (IsInfinite(logScale) && logScale > TFloat(0) && X87Math::isfinite(a) && X87Math::isfinite(b)) {
        c = Box(c);
        d = Box(d);
        real = MultiplyAdd<TFloat, Fused>(a, c, d * b) * TFloat(0);
        imaginary = MultiplySubtract<TFloat, Fused>(b, c, d * a) * TFloat(0);
    }
}

using ComplexFloat = __complex__ float;
using ComplexDouble = __complex__ double;
using ComplexExtended = X87Complex;

ComplexFloat MakeComplex(float real, float imaginary) {
    ComplexFloat result;
    __real__ result = real;
    __imag__ result = imaginary;
    return result;
}

ComplexDouble MakeComplex(double real, double imaginary) {
    ComplexDouble result;
    __real__ result = real;
    __imag__ result = imaginary;
    return result;
}

ComplexExtended MakeComplex(X87LongDouble real, X87LongDouble imaginary) { return X87MakeComplex(real, imaginary); }

#if defined(__x86_64__)
namespace ExtendedComplex {

using std::acos;
using std::acosh;
using std::asin;
using std::asinh;
using std::cos;
using std::cosh;
using std::exp;
using std::pow;
using std::sin;
using std::sinh;
using std::sqrt;

using Value = std::complex<long double>;

}
#else
namespace ExtendedComplex {

struct Value {
    X87LongDouble re;
    X87LongDouble im;

    X87LongDouble real() const { return re; }
    X87LongDouble imag() const { return im; }
};

Value operator+(const Value left, const Value right) { return {left.re + right.re, left.im + right.im}; }

Value operator+(const Value left, const X87LongDouble right) { return {left.re + right, left.im}; }

Value operator-(const Value left, const X87LongDouble right) { return {left.re - right, left.im}; }

Value operator*(const Value left, const Value right) {
    const X87Complex product = __mulxc3_nid_postfix(left.re, left.im, right.re, right.im);
    return {X87Real(product), X87Imag(product)};
}

X87LongDouble NotANumber() { return std::numeric_limits<X87LongDouble>::quiet_NaN(); }

X87LongDouble Infinity() { return std::numeric_limits<X87LongDouble>::infinity(); }

X87LongDouble Pi() { return X87LongDouble(std::atan2(+0.0, -0.0)); }

X87LongDouble abs(const Value x) { return X87Math::hypot(x.re, x.im); }

X87LongDouble arg(const Value x) { return X87Math::atan2(x.im, x.re); }

Value polar(const X87LongDouble rho, const X87LongDouble theta) {
    if (X87Math::isnan(rho) || X87Math::signbit(rho)) return {NotANumber(), NotANumber()};
    if (X87Math::isnan(theta)) {
        if (X87Math::isinf(rho)) return {rho, theta};
        return {theta, theta};
    }
    if (X87Math::isinf(theta)) {
        if (X87Math::isinf(rho)) return {rho, NotANumber()};
        return {NotANumber(), NotANumber()};
    }
    X87LongDouble x = rho * X87Math::cos(theta);
    if (X87Math::isnan(x)) x = 0;
    X87LongDouble y = rho * X87Math::sin(theta);
    if (X87Math::isnan(y)) y = 0;
    return {x, y};
}

Value log(const Value x) { return {X87Math::log(abs(x)), arg(x)}; }

Value sqrt(const Value x) {
    if (X87Math::isinf(x.im)) return {Infinity(), x.im};
    if (X87Math::isinf(x.re)) {
        if (x.re > 0) return {x.re, X87Math::isnan(x.im) ? x.im : X87Math::copysign(X87LongDouble(0), x.im)};
        return {X87Math::isnan(x.im) ? x.im : X87LongDouble(0), X87Math::copysign(x.re, x.im)};
    }
    return polar(X87Math::sqrt(abs(x)), arg(x) / 2);
}

Value exp(const Value x) {
    X87LongDouble i = x.im;
    if (i == 0) return {X87Math::exp(x.re), X87Math::copysign(X87LongDouble(0), x.im)};
    if (X87Math::isinf(x.re)) {
        if (x.re < 0) {
            if (!X87Math::isfinite(i)) i = 1;
        } else if (i == 0 || !X87Math::isfinite(i)) {
            if (X87Math::isinf(i)) i = NotANumber();
            return {x.re, i};
        }
    }
    const X87LongDouble e = X87Math::exp(x.re);
    return {e * X87Math::cos(i), e * X87Math::sin(i)};
}

Value pow(const Value x, const Value y) { return exp(y * log(x)); }

Value Square(const Value x) { return {(x.re - x.im) * (x.re + x.im), 2 * x.re * x.im}; }

Value asinh(const Value x) {
    const X87LongDouble pi = Pi();
    if (X87Math::isinf(x.re)) {
        if (X87Math::isnan(x.im)) return x;
        if (X87Math::isinf(x.im)) return {x.re, X87Math::copysign(pi * 0.25_x87, x.im)};
        return {x.re, X87Math::copysign(X87LongDouble(0), x.im)};
    }
    if (X87Math::isnan(x.re)) {
        if (X87Math::isinf(x.im)) return {x.im, x.re};
        if (x.im == 0) return x;
        return {x.re, x.re};
    }
    if (X87Math::isinf(x.im)) return {X87Math::copysign(x.im, x.re), X87Math::copysign(pi / 2, x.im)};
    const Value z = log(x + sqrt(Square(x) + X87LongDouble(1)));
    return {X87Math::copysign(z.re, x.re), X87Math::copysign(z.im, x.im)};
}

Value acosh(const Value x) {
    const X87LongDouble pi = Pi();
    if (X87Math::isinf(x.re)) {
        if (X87Math::isnan(x.im)) return {X87Math::fabs(x.re), x.im};
        if (X87Math::isinf(x.im)) {
            if (x.re > 0) return {x.re, X87Math::copysign(pi * 0.25_x87, x.im)};
            return {-x.re, X87Math::copysign(pi * 0.75_x87, x.im)};
        }
        if (x.re < 0) return {-x.re, X87Math::copysign(pi, x.im)};
        return {x.re, X87Math::copysign(X87LongDouble(0), x.im)};
    }
    if (X87Math::isnan(x.re)) {
        if (X87Math::isinf(x.im)) return {X87Math::fabs(x.im), x.re};
        return {x.re, x.re};
    }
    if (X87Math::isinf(x.im)) return {X87Math::fabs(x.im), X87Math::copysign(pi / 2, x.im)};
    const Value z = log(x + sqrt(Square(x) - X87LongDouble(1)));
    return {X87Math::copysign(z.re, X87LongDouble(0)), X87Math::copysign(z.im, x.im)};
}

Value sinh(const Value x) {
    if (X87Math::isinf(x.re) && !X87Math::isfinite(x.im)) return {x.re, NotANumber()};
    if (x.re == 0 && !X87Math::isfinite(x.im)) return {x.re, NotANumber()};
    if (x.im == 0 && !X87Math::isfinite(x.re)) return x;
    return {X87Math::sinh(x.re) * X87Math::cos(x.im), X87Math::cosh(x.re) * X87Math::sin(x.im)};
}

Value cosh(const Value x) {
    if (X87Math::isinf(x.re) && !X87Math::isfinite(x.im)) return {X87Math::fabs(x.re), NotANumber()};
    if (x.re == 0 && !X87Math::isfinite(x.im)) return {NotANumber(), x.re};
    if (x.re == 0 && x.im == 0) return {X87LongDouble(1), x.im};
    if (x.im == 0 && !X87Math::isfinite(x.re)) return {X87Math::fabs(x.re), x.im};
    return {X87Math::cosh(x.re) * X87Math::cos(x.im), X87Math::sinh(x.re) * X87Math::sin(x.im)};
}

Value asin(const Value x) {
    const Value z = asinh(Value{-x.im, x.re});
    return {z.im, -z.re};
}

Value acos(const Value x) {
    const X87LongDouble pi = Pi();
    if (X87Math::isinf(x.re)) {
        if (X87Math::isnan(x.im)) return {x.im, x.re};
        if (X87Math::isinf(x.im)) {
            if (x.re < 0) return {0.75_x87 * pi, -x.im};
            return {0.25_x87 * pi, -x.im};
        }
        if (x.re < 0) return {pi, X87Math::signbit(x.im) ? -x.re : x.re};
        return {X87LongDouble(0), X87Math::signbit(x.im) ? x.re : -x.re};
    }
    if (X87Math::isnan(x.re)) {
        if (X87Math::isinf(x.im)) return {x.re, -x.im};
        return {x.re, x.re};
    }
    if (X87Math::isinf(x.im)) return {pi / 2, -x.im};
    if (x.re == 0 && (x.im == 0 || X87Math::isnan(x.im))) return {pi / 2, -x.im};
    const Value z = log(x + sqrt(Square(x) - X87LongDouble(1)));
    if (X87Math::signbit(x.im)) return {X87Math::fabs(z.im), X87Math::fabs(z.re)};
    return {X87Math::fabs(z.im), -X87Math::fabs(z.re)};
}

Value sin(const Value x) {
    const Value z = sinh(Value{-x.im, x.re});
    return {z.im, -z.re};
}

Value cos(const Value x) { return cosh(Value{-x.im, x.re}); }

}
#endif

template<typename Operation, typename... Operands>
ComplexExtended HostComplex(const Operation operation, const Operands... operands) {
    const auto result = operation(ExtendedComplex::Value(X87Real(operands), X87Imag(operands))...);
    return MakeComplex(result.real(), result.imag());
}

}

extern "C" {

double APS5_VABI __adddf3_nid_postfix(double a, double b) { return GeneratedNan(AddDouble(a, b), a, b); }
float APS5_VABI __addsf3_nid_postfix(float a, float b) { return GeneratedNan(AddFloat(a, b), a, b); }

double APS5_VABI __subdf3_nid_postfix(double a, double b) {
    const double negated = Negate(b);
    return GeneratedNan(AddDouble(a, negated), a, negated);
}

float APS5_VABI __subsf3_nid_postfix(float a, float b) {
    const float negated = Negate(b);
    return GeneratedNan(AddFloat(a, negated), a, negated);
}

double APS5_VABI __muldf3_nid_postfix(double a, double b) { return GeneratedNan(MultiplyDouble(a, b), a, b); }
float APS5_VABI __mulsf3_nid_postfix(float a, float b) { return GeneratedNan(MultiplyFloat(a, b), a, b); }
double APS5_VABI __divdf3_nid_postfix(double a, double b) {
    if (IsNan(a) || IsNan(b)) return GeneratedNan(DivideDouble(a, b), a, b);
    return GeneratedNan(FlushSubnormalQuotient(DivideDouble(a, b), DivideDoubleTowardZero(a, b)), a, b);
}
float APS5_VABI __divsf3_nid_postfix(float a, float b) {
    if (IsNan(a) || IsNan(b)) return GeneratedNan(DivideFloat(a, b), a, b);
    return GeneratedNan(FlushSubnormalQuotient(DivideFloat(a, b), DivideFloatTowardZero(a, b)), a, b);
}
double APS5_VABI __negdf2_nid_postfix(double a) { return Negate(a); }
float APS5_VABI __negsf2_nid_postfix(float a) { return Negate(a); }

int APS5_VABI __eqdf2_nid_postfix(double a, double b) { return LessEqual(a, b, 1); }
int APS5_VABI __nedf2_nid_postfix(double a, double b) { return LessEqual(a, b, 1); }
int APS5_VABI __ltdf2_nid_postfix(double a, double b) { return LessEqual(a, b, 1); }
int APS5_VABI __ledf2_nid_postfix(double a, double b) { return LessEqual(a, b, 1); }
int APS5_VABI __gtdf2_nid_postfix(double a, double b) { return LessEqual(a, b, -1); }
int APS5_VABI __gedf2_nid_postfix(double a, double b) { return LessEqual(a, b, -1); }
int APS5_VABI __unorddf2_nid_postfix(double a, double b) { return IsNan(a) || IsNan(b) ? 1 : 0; }
int APS5_VABI __eqsf2_nid_postfix(float a, float b) { return LessEqual(a, b, 1); }
int APS5_VABI __nesf2_nid_postfix(float a, float b) { return LessEqual(a, b, 1); }
int APS5_VABI __ltsf2_nid_postfix(float a, float b) { return LessEqual(a, b, 1); }
int APS5_VABI __lesf2_nid_postfix(float a, float b) { return LessEqual(a, b, 1); }
int APS5_VABI __gtsf2_nid_postfix(float a, float b) { return LessEqual(a, b, -1); }
int APS5_VABI __gesf2_nid_postfix(float a, float b) { return LessEqual(a, b, -1); }
int APS5_VABI __unordsf2_nid_postfix(float a, float b) { return IsNan(a) || IsNan(b) ? 1 : 0; }

double APS5_VABI __extendsfdf2_nid_postfix(float a) { return ExtendFloat(a); }
float APS5_VABI __truncdfsf2_nid_postfix(double a) {
    if (!IsNan(a)) return TruncateDouble(a);
    const std::uint64_t bits = std::bit_cast<std::uint64_t>(a);
    return std::bit_cast<float>(static_cast<std::uint32_t>(((bits >> 32) & 0x80000000u) | 0x7fc00000u | (bits & 0x3fffffu)));
}

std::int32_t APS5_VABI __fixsfsi_nid_postfix(float a) { return FixSigned<std::int32_t, std::uint32_t>(a); }
std::int64_t APS5_VABI __fixsfdi_nid_postfix(float a) { return FixSigned<std::int64_t, std::uint64_t>(a); }
Int128 APS5_VABI __fixsfti_nid_postfix(float a) { return FixSigned<Int128, Uint128>(a); }
std::int32_t APS5_VABI __fixdfsi_nid_postfix(double a) { return FixSigned<std::int32_t, std::uint64_t>(a); }
std::int64_t APS5_VABI __fixdfdi_nid_postfix(double a) { return FixSigned<std::int64_t, std::uint64_t>(a); }
Int128 APS5_VABI __fixdfti_nid_postfix(double a) { return FixSigned<Int128, Uint128>(a); }
std::uint32_t APS5_VABI __fixunssfsi_nid_postfix(float a) { return FixUnsigned<std::uint32_t>(a); }
std::uint64_t APS5_VABI __fixunssfdi_nid_postfix(float a) { return FixUnsigned<std::uint64_t>(a); }
Uint128 APS5_VABI __fixunssfti_nid_postfix(float a) { return FixUnsigned<Uint128>(a); }

std::uint32_t APS5_VABI __fixunsdfsi_nid_postfix(double a) {
    const Decomposed<double> parts = Decompose(a);
    if (parts.negative || parts.exponent < 0) return 0;
    return static_cast<std::uint32_t>(parts.significand >> 21) >> ((31 - parts.exponent) & 31);
}

std::uint64_t APS5_VABI __fixunsdfdi_nid_postfix(double a) { return FixUnsigned<std::uint64_t>(a); }
Uint128 APS5_VABI __fixunsdfti_nid_postfix(double a) { return FixUnsigned<Uint128>(a); }
std::int64_t APS5_VABI __fixxfdi_nid_postfix(X87LongDouble a) { return FixExtendedSigned<std::int64_t>(a); }
Int128 APS5_VABI __fixxfti_nid_postfix(X87LongDouble a) { return FixExtendedSigned<Int128>(a); }
std::uint32_t APS5_VABI __fixunsxfsi_nid_postfix(X87LongDouble a) { return FixExtendedUnsigned<std::uint32_t>(a); }
std::uint64_t APS5_VABI __fixunsxfdi_nid_postfix(X87LongDouble a) { return FixExtendedUnsigned<std::uint64_t>(a); }
Uint128 APS5_VABI __fixunsxfti_nid_postfix(X87LongDouble a) { return FixExtendedUnsigned<Uint128>(a); }

double APS5_VABI __floatsidf_nid_postfix(std::int32_t a) { return static_cast<double>(a); }
double APS5_VABI __floatunsidf_nid_postfix(std::uint32_t a) { return static_cast<double>(a); }
float APS5_VABI __floatsisf_nid_postfix(std::int32_t a) { return RoundToFloat<float>(a < 0, Magnitude(a)); }
float APS5_VABI __floatunsisf_nid_postfix(std::uint32_t a) { return RoundToFloat<float>(false, a); }
double APS5_VABI __floatdidf_nid_postfix(std::int64_t a) { return RoundToFloat<double>(a < 0, Magnitude(a)); }
float APS5_VABI __floatdisf_nid_postfix(std::int64_t a) { return RoundToFloat<float>(a < 0, Magnitude(a)); }
X87LongDouble APS5_VABI __floatdixf_nid_postfix(std::int64_t a) { return static_cast<X87LongDouble>(a); }
double APS5_VABI __floatundidf_nid_postfix(std::uint64_t a) { return RoundToFloat<double>(false, a); }
float APS5_VABI __floatundisf_nid_postfix(std::uint64_t a) { return RoundToFloat<float>(false, a); }
X87LongDouble APS5_VABI __floatundixf_nid_postfix(std::uint64_t a) { return static_cast<X87LongDouble>(a); }
double APS5_VABI __floattidf_nid_postfix(Int128 a) { return RoundToFloat<double>(a < 0, Magnitude(a)); }
float APS5_VABI __floattisf_nid_postfix(Int128 a) { return RoundToFloat<float>(a < 0, Magnitude(a)); }
X87LongDouble APS5_VABI __floattixf_nid_postfix(Int128 a) { return RoundToExtended(a < 0, Magnitude(a)); }
double APS5_VABI __floatuntidf_nid_postfix(Uint128 a) { return RoundToFloat<double>(false, a); }
float APS5_VABI __floatuntisf_nid_postfix(Uint128 a) { return RoundToFloat<float>(false, a); }
X87LongDouble APS5_VABI __floatuntixf_nid_postfix(Uint128 a) { return RoundToExtended(false, a); }

__complex__ float APS5_VABI __mulsc3_nid_postfix(float a, float b, float c, float d) {
    float real, imaginary;
    MultiplyComplex<float, true>(a, b, c, d, real, imaginary);
    return MakeComplex(real, imaginary);
}

__complex__ double APS5_VABI __muldc3_nid_postfix(double a, double b, double c, double d) {
    double real, imaginary;
    MultiplyComplex<double, true>(a, b, c, d, real, imaginary);
    return MakeComplex(real, imaginary);
}

X87Complex APS5_VABI __mulxc3_nid_postfix(X87LongDouble a, X87LongDouble b, X87LongDouble c, X87LongDouble d) {
    X87LongDouble real, imaginary;
    MultiplyComplex<X87LongDouble, false>(a, b, c, d, real, imaginary);
    return MakeComplex(real, imaginary);
}

__complex__ float APS5_VABI __divsc3_nid_postfix(float a, float b, float c, float d) {
    float real, imaginary;
    DivideComplex<float, true>(a, b, c, d, real, imaginary);
    return MakeComplex(real, imaginary);
}

__complex__ double APS5_VABI __divdc3_nid_postfix(double a, double b, double c, double d) {
    double real, imaginary;
    DivideComplex<double, true>(a, b, c, d, real, imaginary);
    return MakeComplex(real, imaginary);
}

X87Complex APS5_VABI __divxc3_nid_postfix(X87LongDouble a, X87LongDouble b, X87LongDouble c, X87LongDouble d) {
    X87LongDouble real, imaginary;
    DivideComplex<X87LongDouble, false>(a, b, c, d, real, imaginary);
    return MakeComplex(real, imaginary);
}

X87LongDouble APS5_VABI __powixf2_nid_postfix(X87LongDouble base, int exponent) {
    const bool reciprocal = exponent < 0;
    X87LongDouble result = (exponent & 1) != 0 ? base : 1.0_x87;
    for (exponent /= 2; exponent != 0; exponent /= 2) {
        base *= base;
        if (exponent & 1) result *= base;
    }
    return reciprocal ? 1 / result : result;
}

double APS5_VABI creal_nid_postfix(__complex__ double z) { return __real__ z; }
float APS5_VABI crealf_nid_postfix(__complex__ float z) { return __real__ z; }
X87LongDouble APS5_VABI creall_nid_postfix(X87Complex z) { return X87Real(z); }

double APS5_VABI cimag_nid_postfix(__complex__ double z) { return __imag__ z; }
float APS5_VABI cimagf_nid_postfix(__complex__ float z) { return __imag__ z; }
X87LongDouble APS5_VABI cimagl_nid_postfix(X87Complex z) { return X87Imag(z); }

__complex__ double APS5_VABI conj_nid_postfix(__complex__ double z) { return MakeComplex(__real__ z, -__imag__ z); }
__complex__ float APS5_VABI conjf_nid_postfix(__complex__ float z) { return MakeComplex(__real__ z, -__imag__ z); }
X87Complex APS5_VABI conjl_nid_postfix(X87Complex z) { return MakeComplex(X87Real(z), -X87Imag(z)); }

__complex__ double APS5_VABI cproj_nid_postfix(__complex__ double z) {
    if (X87Math::isinf(__real__ z) || X87Math::isinf(__imag__ z)) {
        return MakeComplex(std::numeric_limits<double>::infinity(), X87Math::copysign(0.0, __imag__ z));
    }
    return z;
}

__complex__ float APS5_VABI cprojf_nid_postfix(__complex__ float z) {
    if (X87Math::isinf(__real__ z) || X87Math::isinf(__imag__ z)) {
        return MakeComplex(std::numeric_limits<float>::infinity(), X87Math::copysign(0.0f, __imag__ z));
    }
    return z;
}

X87Complex APS5_VABI cprojl_nid_postfix(X87Complex z) {
    if (X87Math::isinf(X87Real(z)) || X87Math::isinf(X87Imag(z))) {
        return MakeComplex(std::numeric_limits<X87LongDouble>::infinity(), X87Math::copysign(0.0_x87, X87Imag(z)));
    }
    return z;
}

double APS5_VABI carg_nid_postfix(__complex__ double z) { return atan2_nid_postfix(__imag__ z, __real__ z); }
float APS5_VABI cargf_nid_postfix(__complex__ float z) { return atan2f_nid_postfix(__imag__ z, __real__ z); }
X87LongDouble APS5_VABI cargl_nid_postfix(X87Complex z) { return atan2l_nid_postfix(X87Imag(z), X87Real(z)); }

double APS5_VABI cabs_nid_postfix(__complex__ double z) { return hypot_nid_postfix(__real__ z, __imag__ z); }
float APS5_VABI cabsf_nid_postfix(__complex__ float z) { return hypotf_nid_postfix(__real__ z, __imag__ z); }
X87LongDouble APS5_VABI cabsl_nid_postfix(X87Complex z) { return hypotl_nid_postfix(X87Real(z), X87Imag(z)); }

__complex__ double APS5_VABI cacos_nid_postfix(__complex__ double z) {
    const auto result = std::acos(std::complex<double>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ double APS5_VABI cacosh_nid_postfix(__complex__ double z) {
    const auto result = std::acosh(std::complex<double>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ double APS5_VABI casin_nid_postfix(__complex__ double z) {
    const auto result = std::asin(std::complex<double>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ double APS5_VABI casinh_nid_postfix(__complex__ double z) {
    const auto result = std::asinh(std::complex<double>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ double APS5_VABI catan_nid_postfix(__complex__ double z) {
    const auto result = std::atan(std::complex<double>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ double APS5_VABI catanh_nid_postfix(__complex__ double z) {
    const auto result = std::atanh(std::complex<double>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ double APS5_VABI ccos_nid_postfix(__complex__ double z) {
    const auto result = std::cos(std::complex<double>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ double APS5_VABI ccosh_nid_postfix(__complex__ double z) {
    const auto result = std::cosh(std::complex<double>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ double APS5_VABI cexp_nid_postfix(__complex__ double z) {
    const auto result = std::exp(std::complex<double>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ double APS5_VABI csin_nid_postfix(__complex__ double z) {
    const auto result = std::sin(std::complex<double>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ double APS5_VABI csinh_nid_postfix(__complex__ double z) {
    const auto result = std::sinh(std::complex<double>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ double APS5_VABI csqrt_nid_postfix(__complex__ double z) {
    const auto result = std::sqrt(std::complex<double>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ double APS5_VABI ctan_nid_postfix(__complex__ double z) {
    const auto result = std::tan(std::complex<double>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ double APS5_VABI ctanh_nid_postfix(__complex__ double z) {
    const auto result = std::tanh(std::complex<double>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ double APS5_VABI cpow_nid_postfix(__complex__ double x, __complex__ double y) {
    const auto result = std::pow(std::complex<double>(__real__ x, __imag__ x), std::complex<double>(__real__ y, __imag__ y));
    return MakeComplex(result.real(), result.imag());
}

__complex__ float APS5_VABI cacosf_nid_postfix(__complex__ float z) {
    const auto result = std::acos(std::complex<float>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ float APS5_VABI cacoshf_nid_postfix(__complex__ float z) {
    const auto result = std::acosh(std::complex<float>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ float APS5_VABI casinf_nid_postfix(__complex__ float z) {
    const auto result = std::asin(std::complex<float>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ float APS5_VABI casinhf_nid_postfix(__complex__ float z) {
    const auto result = std::asinh(std::complex<float>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ float APS5_VABI catanf_nid_postfix(__complex__ float z) {
    const auto rotated = catanhf_nid_postfix(MakeComplex(__imag__ z, __real__ z));
    return MakeComplex(__imag__ rotated, __real__ rotated);
}

__complex__ float APS5_VABI catanhf_nid_postfix(__complex__ float z) {
    const float real = __real__ z;
    const float imaginary = __imag__ z;
    if (X87Math::isinf(real) || X87Math::isinf(imaginary)) {
        const float angle = X87Math::isnan(imaginary) ? imaginary : static_cast<float>(atan2_nid_postfix(X87Math::copysign(1.0, imaginary), 0.0));
        return MakeComplex(X87Math::copysign(0.0f, real), angle);
    }
    if (X87Math::isnan(real) || X87Math::isnan(imaginary)) {
        const float nan = real + imaginary;
        return MakeComplex(real == 0.0f ? real : nan, nan);
    }
    const double x = X87Math::abs(static_cast<double>(real));
    const double y = imaginary;
    if (x == 1.0 && imaginary == 0.0f) return MakeComplex(real / X87Math::abs(imaginary), imaginary);
    const double delta = 1.0 - x;
    const double magnitude = 0.25 * log1p_nid_postfix(4.0 * x / (delta * delta + y * y));
    const double angle = 0.5 * atan2_nid_postfix(2.0 * y, delta * (1.0 + x) - y * y);
    return MakeComplex(static_cast<float>(X87Math::copysign(magnitude, real)), static_cast<float>(angle));
}

__complex__ float APS5_VABI ccosf_nid_postfix(__complex__ float z) {
    const auto result = std::cos(std::complex<float>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ float APS5_VABI ccoshf_nid_postfix(__complex__ float z) {
    const auto result = std::cosh(std::complex<float>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ float APS5_VABI cexpf_nid_postfix(__complex__ float z) {
    const auto result = std::exp(std::complex<float>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ float APS5_VABI clogf_nid_postfix(__complex__ float z) {
    const double x = __real__ z;
    const double y = __imag__ z;
    double larger = X87Math::abs(x);
    double smaller = X87Math::abs(y);
    if (larger < smaller) std::swap(larger, smaller);
    double logMagnitude;
    if (larger >= 0.5 && larger <= 1.5) {
        const double radiusSquaredMinusOne = (larger - 1.0) * (larger + 1.0) + smaller * smaller;
        if (X87Math::abs(radiusSquaredMinusOne) < 0x1p-25) {
            logMagnitude = radiusSquaredMinusOne == 0.0 ? 0.0
                : 0.5 * radiusSquaredMinusOne - 0.25 * radiusSquaredMinusOne * radiusSquaredMinusOne;
        } else {
            logMagnitude = 0.5 * X87Math::log1p(radiusSquaredMinusOne);
        }
    } else {
        logMagnitude = X87Math::log(X87Math::hypot(x, y));
    }
    return MakeComplex(static_cast<float>(logMagnitude), static_cast<float>(X87Math::atan2(y, x)));
}

__complex__ float APS5_VABI csinf_nid_postfix(__complex__ float z) {
    const auto result = std::sin(std::complex<float>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ float APS5_VABI csinhf_nid_postfix(__complex__ float z) {
    const auto result = std::sinh(std::complex<float>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ float APS5_VABI csqrtf_nid_postfix(__complex__ float z) {
    const double real = __real__ z;
    const double imaginary = __imag__ z;
    if (X87Math::isfinite(real) && X87Math::isfinite(imaginary)) {
        if (real == 0.0 && imaginary == 0.0) return MakeComplex(0.0f, __imag__ z);
        const double larger = X87Math::sqrt((X87Math::hypot(real, imaginary) + X87Math::abs(real)) * 0.5);
        if (real < 0.0) {
            return MakeComplex(static_cast<float>(X87Math::abs(imaginary) / (2.0 * larger)),
                               static_cast<float>(X87Math::copysign(larger, imaginary)));
        }
        return MakeComplex(static_cast<float>(larger), static_cast<float>(imaginary / (2.0 * larger)));
    }
    const auto result = std::sqrt(std::complex<float>(__real__ z, __imag__ z));
    return MakeComplex(result.real(), result.imag());
}

__complex__ float APS5_VABI ctanf_nid_postfix(__complex__ float z) {
    const auto rotated = ctanhf_nid_postfix(MakeComplex(__imag__ z, __real__ z));
    return MakeComplex(__imag__ rotated, __real__ rotated);
}

static std::pair<double, double> ComplexTangentSinCos(float value) {
    double angle = value;
    int quadrant = 0;
    if (X87Math::abs(angle) > 0x1.921fb54442d18p-1 && X87Math::abs(angle) < 0x1p21) {
        constexpr double invHalfPi = 0x1.45f306dc9c883p-1;
        constexpr double halfPiHigh = 0x1.921fb54442d18p+0;
        constexpr double halfPiLow = 0x1.1a62633145c07p-54;
        const double turns = X87Math::round(angle * invHalfPi);
        angle = X87Math::fma(-turns, halfPiHigh, angle);
        angle = X87Math::fma(-turns, halfPiLow, angle);
        quadrant = static_cast<int>(turns) & 3;
    }
    double sine, cosine;
    sincos_nid_postfix(angle, &sine, &cosine);
    switch (quadrant) {
        case 1: return {cosine, -sine};
        case 2: return {-sine, -cosine};
        case 3: return {-cosine, sine};
        default: return {sine, cosine};
    }
}

__complex__ float APS5_VABI ctanhf_nid_postfix(__complex__ float z) {
    const float real = __real__ z;
    const float imaginary = __imag__ z;
    if (imaginary == 0.0f) return MakeComplex(static_cast<float>(tanh_nid_postfix(real)), imaginary);
    if (!X87Math::isfinite(imaginary) || X87Math::isnan(real)) {
        if (X87Math::isinf(real)) return MakeComplex(X87Math::copysign(1.0f, real), 0.0f);
        const float nan = real + (imaginary - imaginary);
        return MakeComplex(real == 0.0f ? real : nan, nan);
    }
    const auto [sine, cosine] = ComplexTangentSinCos(imaginary);
    if (real == 0.0f) return MakeComplex(real, static_cast<float>(sine / cosine));
    const double sinCos = sine * cosine;
    if (X87Math::isinf(real)) return MakeComplex(X87Math::copysign(1.0f, real), static_cast<float>(X87Math::copysign(0.0, sinCos)));
    const double exponent = -2.0 * X87Math::abs(static_cast<double>(real));
    const double decay = exp_nid_postfix(exponent);
    const double gap = exponent > -1.0 ? -expm1_nid_postfix(exponent) : 1.0 - decay;
    const double denominator = gap * gap + 4.0 * decay * cosine * cosine;
    const double magnitude = gap * (1.0 + decay) / denominator;
    const double phase = 4.0 * decay * sinCos / denominator;
    return MakeComplex(static_cast<float>(X87Math::copysign(magnitude, real)), static_cast<float>(phase));
}

__complex__ float APS5_VABI cpowf_nid_postfix(__complex__ float x, __complex__ float y) {
    const auto result = std::pow(std::complex<float>(__real__ x, __imag__ x), std::complex<float>(__real__ y, __imag__ y));
    return MakeComplex(result.real(), result.imag());
}

X87Complex APS5_VABI cacosl_nid_postfix(X87Complex z) {
    return HostComplex([](const auto value) { return ExtendedComplex::acos(value); }, z);
}

X87Complex APS5_VABI cacoshl_nid_postfix(X87Complex z) {
    return HostComplex([](const auto value) { return ExtendedComplex::acosh(value); }, z);
}

X87Complex APS5_VABI casinl_nid_postfix(X87Complex z) {
    return HostComplex([](const auto value) { return ExtendedComplex::asin(value); }, z);
}

X87Complex APS5_VABI casinhl_nid_postfix(X87Complex z) {
    return HostComplex([](const auto value) { return ExtendedComplex::asinh(value); }, z);
}

X87Complex APS5_VABI ccosl_nid_postfix(X87Complex z) {
    return HostComplex([](const auto value) { return ExtendedComplex::cos(value); }, z);
}

X87Complex APS5_VABI ccoshl_nid_postfix(X87Complex z) {
    return HostComplex([](const auto value) { return ExtendedComplex::cosh(value); }, z);
}

X87Complex APS5_VABI cexpl_nid_postfix(X87Complex z) {
    return HostComplex([](const auto value) { return ExtendedComplex::exp(value); }, z);
}

X87Complex APS5_VABI csinl_nid_postfix(X87Complex z) {
    return HostComplex([](const auto value) { return ExtendedComplex::sin(value); }, z);
}

X87Complex APS5_VABI csinhl_nid_postfix(X87Complex z) {
    return HostComplex([](const auto value) { return ExtendedComplex::sinh(value); }, z);
}

X87Complex APS5_VABI csqrtl_nid_postfix(X87Complex z) {
    return HostComplex([](const auto value) { return ExtendedComplex::sqrt(value); }, z);
}

X87Complex APS5_VABI cpowl_nid_postfix(X87Complex x, X87Complex y) {
    return HostComplex([](const auto base, const auto exponent) { return ExtendedComplex::pow(base, exponent); }, x, y);
}

}
