#include "prx/libSceLibcInternal/include/MathInternals.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"

#include <cmath>
#include <stdexcept>
#include <string>
#include "prx/libc/include/X87Math.hpp"

namespace {

void StoreExponent(const char* function, int* exponent, int value) {
    if (!GuestCopyOut_nid_no_patch(exponent, &value, sizeof(value)))
        throw std::invalid_argument(std::string(function) + ": unwritable exponent");
}

template <typename T, typename THypot>
T ScaledHypot(const char* function, T x, T y, int* exponent, THypot hypot) {
    StoreExponent(function, exponent, 0);
    if (X87Math::isnan(x) || X87Math::isnan(y)) return x + y;
    if (X87Math::isinf(x) || X87Math::isinf(y)) return X87Math::fabs(x) + X87Math::fabs(y);
    const T larger = X87Math::fmax(X87Math::fabs(x), X87Math::fabs(y));
    if (larger == T(0)) return T(0);
    int largerExponent = 0;
    X87Math::frexp(larger, &largerExponent);
    int scale = largerExponent / 4 * 2;
    if (scale == 0) scale = 2;
    StoreExponent(function, exponent, scale);
    return hypot(X87Math::ldexp(x, -scale), X87Math::ldexp(y, -scale));
}

}

extern "C" {

float APS5_VABI _FHypot_nid_postfix(float x, float y, int* exponent) {
    return ScaledHypot(__func__, x, y, exponent, hypotf_nid_postfix);
}

double APS5_VABI _Hypot_nid_postfix(double x, double y, int* exponent) {
    return ScaledHypot(__func__, x, y, exponent, hypot_nid_postfix);
}

X87LongDouble APS5_VABI _LHypot_nid_postfix(X87LongDouble x, X87LongDouble y, int* exponent) {
    return ScaledHypot(__func__, x, y, exponent, hypotl_nid_postfix);
}

}
