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
    std::fprintf(stderr, "libc internal rint: %s\n", message);
    std::abort();
}

template <typename T>
bool Same(T left, T right) {
    if (X87Math::isnan(left) && X87Math::isnan(right)) return true;
    return left == right && X87Math::signbit(left) == X87Math::signbit(right);
}

void TestDouble() {
    const double infinity = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();

    Require(Same(_Rint_nid_postfix(0.0), 0.0), "_Rint 0.0");
    Require(Same(_Rint_nid_postfix(-0.0), -0.0), "_Rint -0.0");
    Require(Same(_Rint_nid_postfix(1.0), 1.0), "_Rint 1.0");
    Require(Same(_Rint_nid_postfix(-1.0), -1.0), "_Rint -1.0");
    Require(Same(_Rint_nid_postfix(0.3), 0.0), "_Rint 0.3");
    Require(Same(_Rint_nid_postfix(0.7), 1.0), "_Rint 0.7");
    Require(Same(_Rint_nid_postfix(1.4), 1.0), "_Rint 1.4");
    Require(Same(_Rint_nid_postfix(1.5), 2.0), "_Rint 1.5");
    Require(Same(_Rint_nid_postfix(2.5), 2.0), "_Rint 2.5");
    Require(Same(_Rint_nid_postfix(2.6), 3.0), "_Rint 2.6");
    Require(Same(_Rint_nid_postfix(-0.3), -0.0), "_Rint -0.3");
    Require(Same(_Rint_nid_postfix(-0.7), -1.0), "_Rint -0.7");
    Require(Same(_Rint_nid_postfix(-1.4), -1.0), "_Rint -1.4");
    Require(Same(_Rint_nid_postfix(-1.5), -2.0), "_Rint -1.5");
    Require(Same(_Rint_nid_postfix(-2.5), -2.0), "_Rint -2.5");
    Require(Same(_Rint_nid_postfix(1e15), 1e15), "_Rint 1e15");
    Require(Same(_Rint_nid_postfix(infinity), infinity), "_Rint +inf");
    Require(Same(_Rint_nid_postfix(-infinity), -infinity), "_Rint -inf");
    Require(X87Math::isnan(_Rint_nid_postfix(nan)), "_Rint nan");

    const double values[] = {0.1, 0.49, 0.5, 0.51, 1.49, 1.5, 1.51, 2.5, 3.5, -0.49, -0.5, -0.51, -1.5, -2.5};
    for (double v : values) {
        Require(Same(_Rint_nid_postfix(v), rint_nid_postfix(v)), "_Rint matches rint");
    }
}

void TestFloat() {
    const float infinity = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();

    Require(Same(_FRint_nid_postfix(0.0f), 0.0f), "_FRint 0.0");
    Require(Same(_FRint_nid_postfix(-0.0f), -0.0f), "_FRint -0.0");
    Require(Same(_FRint_nid_postfix(1.0f), 1.0f), "_FRint 1.0");
    Require(Same(_FRint_nid_postfix(-1.0f), -1.0f), "_FRint -1.0");
    Require(Same(_FRint_nid_postfix(0.3f), 0.0f), "_FRint 0.3");
    Require(Same(_FRint_nid_postfix(0.7f), 1.0f), "_FRint 0.7");
    Require(Same(_FRint_nid_postfix(1.4f), 1.0f), "_FRint 1.4");
    Require(Same(_FRint_nid_postfix(1.5f), 2.0f), "_FRint 1.5");
    Require(Same(_FRint_nid_postfix(2.5f), 2.0f), "_FRint 2.5");
    Require(Same(_FRint_nid_postfix(2.6f), 3.0f), "_FRint 2.6");
    Require(Same(_FRint_nid_postfix(-0.3f), -0.0f), "_FRint -0.3");
    Require(Same(_FRint_nid_postfix(-0.7f), -1.0f), "_FRint -0.7");
    Require(Same(_FRint_nid_postfix(-1.4f), -1.0f), "_FRint -1.4");
    Require(Same(_FRint_nid_postfix(-1.5f), -2.0f), "_FRint -1.5");
    Require(Same(_FRint_nid_postfix(-2.5f), -2.0f), "_FRint -2.5");
    Require(Same(_FRint_nid_postfix(1e7f), 1e7f), "_FRint 1e7");
    Require(Same(_FRint_nid_postfix(infinity), infinity), "_FRint +inf");
    Require(Same(_FRint_nid_postfix(-infinity), -infinity), "_FRint -inf");
    Require(X87Math::isnan(_FRint_nid_postfix(nan)), "_FRint nan");

    const float values[] = {0.1f, 0.49f, 0.5f, 0.51f, 1.49f, 1.5f, 1.51f, 2.5f, 3.5f, -0.49f, -0.5f, -0.51f, -1.5f, -2.5f};
    for (float v : values) {
        Require(Same(_FRint_nid_postfix(v), rintf_nid_postfix(v)), "_FRint matches rintf");
    }
}

void TestLongDouble() {
    const X87LongDouble infinity = std::numeric_limits<X87LongDouble>::infinity();
    const X87LongDouble nan = std::numeric_limits<X87LongDouble>::quiet_NaN();

    Require(Same(_LRint_nid_postfix(0.0_x87), 0.0_x87), "_LRint 0.0");
    Require(Same(_LRint_nid_postfix(-0.0_x87), -0.0_x87), "_LRint -0.0");
    Require(Same(_LRint_nid_postfix(1.0_x87), 1.0_x87), "_LRint 1.0");
    Require(Same(_LRint_nid_postfix(-1.0_x87), -1.0_x87), "_LRint -1.0");
    Require(Same(_LRint_nid_postfix(0.3_x87), 0.0_x87), "_LRint 0.3");
    Require(Same(_LRint_nid_postfix(0.7_x87), 1.0_x87), "_LRint 0.7");
    Require(Same(_LRint_nid_postfix(1.4_x87), 1.0_x87), "_LRint 1.4");
    Require(Same(_LRint_nid_postfix(1.5_x87), 2.0_x87), "_LRint 1.5");
    Require(Same(_LRint_nid_postfix(2.5_x87), 2.0_x87), "_LRint 2.5");
    Require(Same(_LRint_nid_postfix(2.6_x87), 3.0_x87), "_LRint 2.6");
    Require(Same(_LRint_nid_postfix(-0.3_x87), -0.0_x87), "_LRint -0.3");
    Require(Same(_LRint_nid_postfix(-0.7_x87), -1.0_x87), "_LRint -0.7");
    Require(Same(_LRint_nid_postfix(-1.4_x87), -1.0_x87), "_LRint -1.4");
    Require(Same(_LRint_nid_postfix(-1.5_x87), -2.0_x87), "_LRint -1.5");
    Require(Same(_LRint_nid_postfix(-2.5_x87), -2.0_x87), "_LRint -2.5");
    Require(Same(_LRint_nid_postfix(1e18_x87), 1e18_x87), "_LRint 1e18");
    Require(Same(_LRint_nid_postfix(infinity), infinity), "_LRint +inf");
    Require(Same(_LRint_nid_postfix(-infinity), -infinity), "_LRint -inf");
    Require(X87Math::isnan(_LRint_nid_postfix(nan)), "_LRint nan");

    const X87LongDouble values[] = {0.1_x87, 0.49_x87, 0.5_x87, 0.51_x87, 1.49_x87, 1.5_x87, 1.51_x87, 2.5_x87, 3.5_x87, -0.49_x87, -0.5_x87, -0.51_x87, -1.5_x87, -2.5_x87};
    for (X87LongDouble v : values) {
        Require(Same(_LRint_nid_postfix(v), rintl_nid_postfix(v)), "_LRint matches rintl");
    }
}

}

int main() {
    TestDouble();
    TestFloat();
    TestLongDouble();
    return 0;
}
