#include "prx/libSceLibcInternal/include/Api.hpp"
#include "prx/libSceLibcInternal/include/MathInternals.hpp"
#include "prx/libc/include/General.hpp"

#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>
#include "prx/libc/include/X87Math.hpp"

namespace {

template <typename T>
struct QuadConstants;

template <>
struct QuadConstants<float> {
    static constexpr float Pi = 3.1415926535897932384626433832795029F;
    static constexpr float PiBy4 = 0.78539816339744830961566084581987572F;
    static constexpr float TwoByPi = 0.63661977236758134307553505349005745F;
    static constexpr float HugeRad = static_cast<float>(0.63661977236758134307553505349005744_x87 * 4096.0_x87);
};

template <>
struct QuadConstants<double> {
    static constexpr double Pi = 3.1415926535897932384626433832795029;
    static constexpr double PiBy4 = 0.78539816339744830961566084581987572;
    static constexpr double TwoByPi = 0.63661977236758134307553505349005745;
    static constexpr double HugeRad = static_cast<double>(0.63661977236758134307553505349005744_x87 * 134217728.0_x87);
};

template <>
struct QuadConstants<X87LongDouble> {
    static constexpr X87LongDouble Pi = 3.1415926535897932384626433832795029_x87;
    static constexpr X87LongDouble PiBy4 = 0.78539816339744830961566084581987572_x87;
    static constexpr X87LongDouble TwoByPi = 0.63661977236758134307553505349005745_x87;
    static constexpr X87LongDouble HugeRad = 0.63661977236758134307553505349005744_x87 * 4294967296.0_x87;
};

constexpr double HalfPiParts[] = {0x1.921fb54442d18p+0, 0x1.1a62633145c07p-54, -0x1.f1976b7ed8fbcp-110};

struct Remainder {
    unsigned int octant;
    X87LongDouble high;
    X87LongDouble low;
};

void AddExactly(X87LongDouble& high, X87LongDouble& low, X87LongDouble term) {
    const X87LongDouble sum = high + term;
    const X87LongDouble termPart = sum - high;
    low += (high - (sum - termPart)) + (term - termPart);
    high = sum;
}

Remainder Normalized(unsigned int octant, X87LongDouble high, X87LongDouble low) {
    const X87LongDouble sum = high + low;
    return {octant, sum, low - (sum - high)};
}

template <typename T>
T RoundRemainder(const Remainder& remainder) {
    if constexpr (std::is_same_v<T, X87LongDouble>) {
        return remainder.high;
    } else {
        const T result = static_cast<T>(remainder.high);
        const X87LongDouble residual = (remainder.high - static_cast<X87LongDouble>(result)) + remainder.low;
        if (residual == 0.0_x87) return result;
        const T neighbour = std::nextafter(result, residual > 0.0_x87 ? std::numeric_limits<T>::infinity() : -std::numeric_limits<T>::infinity());
        const X87LongDouble half = (static_cast<X87LongDouble>(neighbour) - static_cast<X87LongDouble>(result)) / 2.0_x87;
        if (X87Math::fabs(residual) < X87Math::fabs(half)) return result;
        if (X87Math::fabs(residual) > X87Math::fabs(half)) return neighbour;
        return static_cast<T>(static_cast<X87LongDouble>(result) + half);
    }
}

template <typename T>
T DropFraction(T x, int scale) {
    if (X87Math::fabs(x) >= X87Math::ldexp(T(1), std::numeric_limits<T>::digits - scale)) return x;
    const T factor = X87Math::ldexp(T(1), scale);
    return X87Math::trunc(x * factor) / factor;
}

template <typename T>
T MultiplyKeepingSubnormals(T x, T y) {
    const T product = x * y;
    if (product != T(0)) return product;
    int xExponent = 0;
    int yExponent = 0;
    const T xFraction = X87Math::frexp(x, &xExponent);
    const T yFraction = X87Math::frexp(y, &yExponent);
    return X87Math::ldexp(xFraction * yFraction, xExponent + yExponent);
}

std::int64_t TruncateToInt64(X87LongDouble value) {
    if (!(value >= -9223372036854775808.0_x87 && value < 9223372036854775808.0_x87)) return std::numeric_limits<std::int64_t>::min();
    return static_cast<std::int64_t>(value);
}

Remainder NearestRemainder(X87LongDouble x) {
    const X87LongDouble magnitude = X87Math::fabs(x);
    const int e0 = X87Math::ilogb(magnitude) - 23;
    X87LongDouble scaled = X87Math::scalbn(magnitude, -e0);
    double chunks[3] = {};
    for (int index = 0; index < 2; ++index) {
        chunks[index] = static_cast<double>(X87Math::trunc(scaled));
        scaled = (scaled - chunks[index]) * 16777216.0_x87;
    }
    chunks[2] = static_cast<double>(scaled);
    int count = 3;
    while (count > 1 && chunks[count - 1] == 0.0) --count;
    double parts[3] = {};
    const unsigned int octant = static_cast<unsigned int>(__kernel_rem_pio2_nid_postfix(chunks, parts, e0, count, 3));
    X87LongDouble high = parts[0];
    X87LongDouble low = 0.0_x87;
    AddExactly(high, low, parts[1]);
    AddExactly(high, low, parts[2]);
    if (x < 0.0_x87) return Normalized((8u - octant) & 7u, -high, -low);
    return Normalized(octant, high, low);
}

template <typename T>
T RemainderFromQuadrant(T x, T quadrant) {
    const Remainder nearest = NearestRemainder(x);
    const unsigned int offset = (nearest.octant - static_cast<unsigned int>(TruncateToInt64(X87Math::fmod(quadrant, T(8))))) & 7u;
    if (offset == 0) return RoundRemainder<T>(nearest);
    if (offset != 1 && offset != 7) throw std::logic_error("_Quad: quadrant " + std::to_string(static_cast<double>(quadrant)) + " is not next to the nearest one");
    const X87LongDouble sign = offset == 1 ? 1.0_x87 : -1.0_x87;
    X87LongDouble high = sign * HalfPiParts[0];
    X87LongDouble low = 0.0_x87;
    AddExactly(high, low, nearest.high);
    AddExactly(high, low, sign * HalfPiParts[1]);
    AddExactly(high, low, nearest.low);
    AddExactly(high, low, sign * HalfPiParts[2]);
    return RoundRemainder<T>(Normalized(0, high, low));
}

template <typename T>
unsigned int ReduceQuadrantUnits(T* px) {
    using C = QuadConstants<T>;
    T x = *px;
    const T whole = DropFraction(x, -1);
    if (whole != T(0)) {
        x = *px - whole;
        *px = x;
    }
    unsigned int quadrant = static_cast<unsigned int>(static_cast<int>(x + x));
    *px = DropFraction(*px, 1);
    if (*px != T(0)) x -= *px;
    if (T(0.25) < x) {
        x -= T(0.5);
        ++quadrant;
    } else if (x < -T(0.25)) {
        x += T(0.5);
        --quadrant;
    }
    *px = MultiplyKeepingSubnormals(x, C::Pi);
    return quadrant;
}

template <typename T>
unsigned int ReduceRadians(T* px) {
    using C = QuadConstants<T>;
    const T x = *px;
    if (-C::PiBy4 < x && x < C::PiBy4) return 0;
    if (-C::HugeRad < x && x < C::HugeRad) {
        T quadrant = x * C::TwoByPi;
        quadrant = T(0) <= quadrant ? quadrant + T(0.5) : quadrant - T(0.5);
        quadrant = DropFraction(quadrant, 0);
        if (quadrant == T(0)) return 0;
        *px = RemainderFromQuadrant(x, quadrant);
        return static_cast<unsigned int>(TruncateToInt64(quadrant)) & 3u;
    }
    const Remainder nearest = NearestRemainder(x);
    *px = RoundRemainder<T>(nearest);
    return nearest.octant & 3u;
}

template <typename T>
unsigned int Quad(T* px, int retcode, const char* function) {
    if (px == nullptr) throw std::invalid_argument(std::string(function) + ": null argument pointer");
    if (!X87Math::isfinite(*px)) NotImplemented_nid_no_patch((std::string(function) + ": a NaN or infinite argument").c_str());
    return (retcode & 1) != 0 ? ReduceQuadrantUnits(px) : ReduceRadians(px);
}

template <typename T>
unsigned int Quadph(T* px, T phase, const char* function) {
    using C = QuadConstants<T>;
    if (px == nullptr) throw std::invalid_argument(std::string(function) + ": null argument pointer");
    if (!X87Math::isfinite(*px) || !X87Math::isfinite(phase)) NotImplemented_nid_no_patch((std::string(function) + ": a NaN or infinite argument or phase").c_str());
    unsigned int quadrant = ReduceRadians(px);
    T whole = DropFraction(phase, 1);
    phase -= whole;
    const T limit = static_cast<T>(std::numeric_limits<std::int64_t>::max() / 2);
    if (whole < -limit || limit < whole) whole = X87Math::fmod(whole, limit + T(1));
    quadrant += static_cast<unsigned int>(TruncateToInt64(whole * T(2))) & 3u;
    const T shifted = *px + phase * C::Pi;
    if (C::PiBy4 <= shifted) {
        phase -= T(0.5);
        ++quadrant;
        *px += phase * C::Pi;
    } else if (shifted <= -C::PiBy4) {
        phase += T(0.5);
        --quadrant;
        *px += phase * C::Pi;
    } else {
        *px = shifted;
    }
    return quadrant;
}

}

extern "C" {

unsigned int APS5_VABI _Quad_nid_postfix(double* px, int retcode) {
    return Quad(px, retcode, "_Quad");
}

unsigned int APS5_VABI _FQuad_nid_postfix(float* px, int retcode) {
    return Quad(px, retcode, "_FQuad");
}

unsigned int APS5_VABI _LQuad_nid_postfix(X87LongDouble* px, int retcode) {
    return Quad(px, retcode, "_LQuad");
}

unsigned int APS5_VABI _Quadph_nid_postfix(double* px, double phase) {
    return Quadph(px, phase, "_Quadph");
}

unsigned int APS5_VABI _FQuadph_nid_postfix(float* px, float phase) {
    return Quadph(px, phase, "_FQuadph");
}

unsigned int APS5_VABI _LQuadph_nid_postfix(X87LongDouble* px, X87LongDouble phase) {
    return Quadph(px, phase, "_LQuadph");
}

}
