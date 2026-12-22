#include "prx/libSceLibcInternal/include/MathInternals.hpp"
#include "prx/libc/include/Api.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include "prx/libc/include/X87Math.hpp"

namespace {

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "libc internal tgamma: %s\n", message);
    std::abort();
}

template <typename T>
bool Same(T left, T right) {
    if (X87Math::isnan(left) && X87Math::isnan(right)) return true;
    return left == right && X87Math::signbit(left) == X87Math::signbit(right);
}

template <typename T>
bool Near(T left, T right, T tolerance) {
    return X87Math::abs(left - right) <= tolerance;
}

void TestDouble() {
    const double infinity = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();

    Require(Same(_Tgamma_nid_postfix(1.0), 1.0), "_Tgamma 1.0");
    Require(Same(_Tgamma_nid_postfix(2.0), 1.0), "_Tgamma 2.0");
    Require(Same(_Tgamma_nid_postfix(3.0), 2.0), "_Tgamma 3.0");
    Require(Same(_Tgamma_nid_postfix(4.0), 6.0), "_Tgamma 4.0");
    Require(Same(_Tgamma_nid_postfix(5.0), 24.0), "_Tgamma 5.0");
    Require(Near(_Tgamma_nid_postfix(0.5), 1.772453850905516027, 1e-15), "_Tgamma 0.5");
    Require(Near(_Tgamma_nid_postfix(1.5), 0.886226925452758013, 1e-15), "_Tgamma 1.5");

    Require(X87Math::isinf(_Tgamma_nid_postfix(0.0)), "_Tgamma 0.0");
    Require(X87Math::isnan(_Tgamma_nid_postfix(-1.0)), "_Tgamma -1.0");
    Require(X87Math::isnan(_Tgamma_nid_postfix(-2.0)), "_Tgamma -2.0");
    Require(Same(_Tgamma_nid_postfix(infinity), infinity), "_Tgamma +inf");
    Require(X87Math::isnan(_Tgamma_nid_postfix(-infinity)), "_Tgamma -inf");
    Require(X87Math::isnan(_Tgamma_nid_postfix(nan)), "_Tgamma nan");

    const double values[] = {0.5, 1.0, 1.5, 2.0, 2.5, 3.0, 3.5, 4.0, 5.0, -0.5, -1.5, -2.5};
    for (double v : values) {
        Require(Same(_Tgamma_nid_postfix(v), tgamma_nid_postfix(v)), "_Tgamma matches tgamma");
    }
}

void TestFloat() {
    const float infinity = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();

    Require(Same(_FTgamma_nid_postfix(1.0f), 1.0f), "_FTgamma 1.0");
    Require(Same(_FTgamma_nid_postfix(2.0f), 1.0f), "_FTgamma 2.0");
    Require(Same(_FTgamma_nid_postfix(3.0f), 2.0f), "_FTgamma 3.0");
    Require(Same(_FTgamma_nid_postfix(4.0f), 6.0f), "_FTgamma 4.0");
    Require(Same(_FTgamma_nid_postfix(5.0f), 24.0f), "_FTgamma 5.0");
    Require(Near(_FTgamma_nid_postfix(0.5f), 1.77245385f, 1e-6f), "_FTgamma 0.5");
    Require(Near(_FTgamma_nid_postfix(1.5f), 0.8862269f, 1e-6f), "_FTgamma 1.5");

    Require(X87Math::isinf(_FTgamma_nid_postfix(0.0f)), "_FTgamma 0.0");
    Require(X87Math::isnan(_FTgamma_nid_postfix(-1.0f)), "_FTgamma -1.0");
    Require(X87Math::isnan(_FTgamma_nid_postfix(-2.0f)), "_FTgamma -2.0");
    Require(Same(_FTgamma_nid_postfix(infinity), infinity), "_FTgamma +inf");
    Require(X87Math::isnan(_FTgamma_nid_postfix(-infinity)), "_FTgamma -inf");
    Require(X87Math::isnan(_FTgamma_nid_postfix(nan)), "_FTgamma nan");

    const float values[] = {0.5f, 1.0f, 1.5f, 2.0f, 2.5f, 3.0f, 3.5f, 4.0f, 5.0f, -0.5f, -1.5f, -2.5f};
    for (float v : values) {
        Require(Same(_FTgamma_nid_postfix(v), tgammaf_nid_postfix(v)), "_FTgamma matches tgammaf");
    }
}

void TestLongDouble() {
    const X87LongDouble infinity = std::numeric_limits<X87LongDouble>::infinity();
    const X87LongDouble nan = std::numeric_limits<X87LongDouble>::quiet_NaN();

    Require(Same(_LTgamma_nid_postfix(1.0_x87), 1.0_x87), "_LTgamma 1.0");
    Require(Same(_LTgamma_nid_postfix(2.0_x87), 1.0_x87), "_LTgamma 2.0");
    Require(Same(_LTgamma_nid_postfix(3.0_x87), 2.0_x87), "_LTgamma 3.0");
    Require(Same(_LTgamma_nid_postfix(4.0_x87), 6.0_x87), "_LTgamma 4.0");
    Require(Same(_LTgamma_nid_postfix(5.0_x87), 24.0_x87), "_LTgamma 5.0");
    Require(Near(_LTgamma_nid_postfix(0.5_x87), 1.772453850905516027_x87, 1e-15_x87), "_LTgamma 0.5");
    Require(Near(_LTgamma_nid_postfix(1.5_x87), 0.886226925452758013_x87, 1e-15_x87), "_LTgamma 1.5");

    Require(X87Math::isinf(_LTgamma_nid_postfix(0.0_x87)), "_LTgamma 0.0");
    Require(X87Math::isnan(_LTgamma_nid_postfix(-1.0_x87)), "_LTgamma -1.0");
    Require(X87Math::isnan(_LTgamma_nid_postfix(-2.0_x87)), "_LTgamma -2.0");
    Require(Same(_LTgamma_nid_postfix(infinity), infinity), "_LTgamma +inf");
    Require(X87Math::isnan(_LTgamma_nid_postfix(-infinity)), "_LTgamma -inf");
    Require(X87Math::isnan(_LTgamma_nid_postfix(nan)), "_LTgamma nan");

    const X87LongDouble values[] = {0.5_x87, 1.0_x87, 1.5_x87, 2.0_x87, 2.5_x87, 3.0_x87, 3.5_x87, 4.0_x87, 5.0_x87, -0.5_x87, -1.5_x87, -2.5_x87};
    for (X87LongDouble v : values) {
        Require(Same(_LTgamma_nid_postfix(v), tgammal_nid_postfix(v)), "_LTgamma matches tgammal");
    }
}

}

int main() {
    TestDouble();
    TestFloat();
    TestLongDouble();
    return 0;
}
