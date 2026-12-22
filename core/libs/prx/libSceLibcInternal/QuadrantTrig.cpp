#include "prx/libSceLibcInternal/include/InventoryExports2.hpp"
#include "prx/libSceLibcInternal/include/MathInternals.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <type_traits>
#include "prx/libc/include/X87Math.hpp"

namespace {

constexpr int NegateFlag = 0x8;
constexpr int QuadrantFlags = 0x6;
constexpr double HalfPiHigh = 1.57079632679489655800e+00;
constexpr double HalfPiLow = 6.12323399573676603587e-17;
constexpr X87LongDouble HalfPiLong = 1.57079632679489661923132169163975144_x87;

bool KnownAtanArguments(X87LongDouble x, int flags) {
    return (flags & ~(NegateFlag | QuadrantFlags)) == 0 && x >= 0.0_x87 && x <= 1.0_x87;
}

double AtanDouble(double x, int flags) {
    const double angle = atan_nid_postfix(x);
    const int quadrant = (flags & QuadrantFlags) >> 1;
    const double sign = quadrant == 1 || quadrant == 3 ? -1.0 : 1.0;
    const double high = quadrant == 0 ? 0.0 : quadrant == 3 ? 2.0 * HalfPiHigh : HalfPiHigh;
    const double low = quadrant == 0 ? 0.0 : quadrant == 3 ? 2.0 * HalfPiLow : HalfPiLow;
    const double result = quadrant == 0 ? angle : high + (sign * angle + low);
    return (flags & NegateFlag) != 0 ? -result : result;
}

constexpr int GuestInvalid = 0x01;
constexpr int GuestOverflow = 0x08;

template <typename T>
T Pi() {
    if constexpr (std::is_same_v<T, X87LongDouble>) return 3.14159265358979323846264338327950288_x87;
    else return static_cast<T>(3.14159265358979323846);
}

short Unscale(short* exponent, float* value) {
    return _FDunscale_nid_postfix(exponent, value);
}

short Unscale(short* exponent, double* value) {
    return _Dunscale_nid_postfix(exponent, value);
}

short Unscale(short* exponent, X87LongDouble* value) {
    return _LDunscale_nid_postfix(exponent, value);
}

short Scale(float* value, std::int64_t exponent) {
    return _FDscale_nid_postfix(value, exponent);
}

short Scale(double* value, std::int64_t exponent) {
    return _Dscale_nid_postfix(value, exponent);
}

short Scale(X87LongDouble* value, std::int64_t exponent) {
    return _LDscale_nid_postfix(value, exponent);
}

template <typename T>
unsigned int ReduceHalfTurns(T& x) {
    const T even = X87Math::trunc(x / 2) * 2;
    if (even != 0) x -= even;
    unsigned int quadrants = static_cast<unsigned int>(static_cast<int>(x + x));
    const T halves = X87Math::trunc(x + x) / 2;
    if (halves != 0) x -= halves;
    if (x > static_cast<T>(0.25)) {
        x -= static_cast<T>(0.5);
        ++quadrants;
    } else if (x < static_cast<T>(-0.25)) {
        x += static_cast<T>(0.5);
        --quadrants;
    }
    T radians = x * Pi<T>();
    if (radians == 0 && x != 0) {
        short exponent = 0;
        T fraction = x;
        Unscale(&exponent, &fraction);
        radians = fraction * Pi<T>();
        Scale(&radians, exponent);
    }
    x = radians;
    return quadrants;
}

template <typename T, typename TTangent>
T Tangent(T x, int quadrants, TTangent tangent) {
    if (X87Math::isnan(x) || x == 0) return x;
    if (X87Math::isinf(x)) {
        _Feraise_nid_postfix(GuestInvalid);
        return x - x;
    }
    if ((quadrants & 1) == 0) return tangent(x);
    const bool invert = (ReduceHalfTurns(x) & 1u) != 0;
    const bool negate = x < 0;
    if (negate) x = -x;
    T result = tangent(x);
    if (invert) {
        result = -1 / result;
        if (X87Math::isinf(result)) _Feraise_nid_postfix(GuestOverflow);
    }
    return negate ? -result : result;
}

template <typename T, typename TSine, typename TCosine>
T SineCosine(T x, T* cosine, TSine sine, TCosine cosineOf, const char* caller) {
    T sineValue = x;
    T cosineValue = x;
    if (x == 0) {
        cosineValue = 1;
    } else if (X87Math::isinf(x)) {
        sineValue = x - x;
        cosineValue = sineValue;
        _Feraise_nid_postfix(GuestInvalid);
    } else if (!X87Math::isnan(x)) {
        sineValue = sine(x);
        cosineValue = cosineOf(x);
    }
    constexpr std::size_t bytes = std::is_same_v<T, X87LongDouble> ? 10 : sizeof(T);
    if (cosine == nullptr || !GuestCopyOut_nid_no_patch(cosine, &cosineValue, bytes)) throw std::invalid_argument(std::string(caller) + ": an unwritable cosine pointer");
    return sineValue;
}


}

extern "C" {

double APS5_VABI _Atan_nid_postfix(double x, int flags) {
    if (!KnownAtanArguments(x, flags)) NotImplemented_nid_no_patch("_Atan: an argument outside [0, 1] or flags other than 0x2, 0x4 and 0x8");
    return AtanDouble(x, flags);
}

float APS5_VABI _FAtan_nid_postfix(float x, int flags) {
    if (!KnownAtanArguments(x, flags)) NotImplemented_nid_no_patch("_FAtan: an argument outside [0, 1] or flags other than 0x2, 0x4 and 0x8");
    return static_cast<float>(AtanDouble(x, flags));
}

X87LongDouble APS5_VABI _LAtan_nid_postfix(X87LongDouble x, int flags) {
    if (!KnownAtanArguments(x, flags)) NotImplemented_nid_no_patch("_LAtan: an argument outside [0, 1] or flags other than 0x2, 0x4 and 0x8");
    const X87LongDouble angle = atanl_nid_postfix(x);
    const int quadrant = (flags & QuadrantFlags) >> 1;
    X87LongDouble result = angle;
    if (quadrant == 1) result = HalfPiLong - angle;
    if (quadrant == 2) result = HalfPiLong + angle;
    if (quadrant == 3) result = 2.0_x87 * HalfPiLong - angle;
    return (flags & NegateFlag) != 0 ? -result : result;
}

double APS5_VABI _Tan_nid_postfix(double x, int quadrants) {
    return Tangent(x, quadrants, tan_nid_postfix);
}

float APS5_VABI _FTan_nid_postfix(float x, int quadrants) {
    return Tangent(x, quadrants, tanf_nid_postfix);
}

X87LongDouble APS5_VABI _LTan_nid_postfix(X87LongDouble x, int quadrants) {
    return Tangent(x, quadrants, tanl_nid_postfix);
}

double APS5_VABI _Sincos_nid_postfix(double x, double* cosine) {
    return SineCosine(x, cosine, sin_nid_postfix, cos_nid_postfix, "_Sincos");
}

float APS5_VABI _FSincos_nid_postfix(float x, float* cosine) {
    return SineCosine(x, cosine, sinf_nid_postfix, cosf_nid_postfix, "_FSincos");
}

X87LongDouble APS5_VABI _LSincos_nid_postfix(X87LongDouble x, X87LongDouble* cosine) {
    return SineCosine(x, cosine, sinl_nid_postfix, cosl_nid_postfix, "_LSincos");
}

}
