// SPDX-FileCopyrightText: Copyright (c) 2012 Stephen Montgomery-Smith <stephen@FreeBSD.ORG>
// SPDX-FileCopyrightText: Copyright (c) 2017 Mahdi Mokhtari <mmokhi@FreeBSD.org>
// SPDX-License-Identifier: BSD-2-Clause
// Adapted from FreeBSD lib/msun/src/catrigl.c: https://github.com/freebsd/freebsd-src/blob/0dd5a5603e7a33d976f8e6015620bbc79839c609/lib/msun/src/catrigl.c
/*-
 * Copyright (c) 2012 Stephen Montgomery-Smith <stephen@FreeBSD.ORG>
 * Copyright (c) 2017 Mahdi Mokhtari <mmokhi@FreeBSD.org>
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

#include "prx/libc/include/Api.hpp"
#include <climits>
#include <cmath>
#include <limits>
#include "prx/libc/include/X87Math.hpp"

namespace {

constexpr X87LongDouble HalfPi = 1.57079632679489661923132169163975144_x87;
constexpr X87LongDouble Ln2 = 0.693147180559945309417232121458176568_x87;
constexpr X87LongDouble RecipEpsilon = 0x1p63_x87;
constexpr int Cutoff = std::numeric_limits<X87LongDouble>::digits / 2 + 1;
const X87LongDouble SqrtMin = X87Math::sqrt(std::numeric_limits<X87LongDouble>::min());
const X87LongDouble Sqrt3Epsilon = X87Math::sqrt(3 * std::numeric_limits<X87LongDouble>::epsilon());
const volatile float Tiny = 0x1p-100f;

X87Complex Make(X87LongDouble real, X87LongDouble imaginary) { return X87MakeComplex(real, imaginary); }

int Exponent(X87LongDouble value) {
    if (value == 0) return INT_MIN / 4;
    if (!X87Math::isfinite(value)) return INT_MAX / 4;
    return X87Math::ilogb(value);
}

X87LongDouble SumSquares(X87LongDouble x, X87LongDouble y) {
    if (y < SqrtMin) return x * x;
    return x * x + y * y;
}

X87LongDouble RealPartReciprocal(X87LongDouble x, X87LongDouble y) {
    const int ix = Exponent(x);
    const int iy = Exponent(y);
    if (ix - iy >= Cutoff || X87Math::isinf(x)) return 1 / x;
    if (iy - ix >= Cutoff) return x / y / y;
    if (ix <= std::numeric_limits<X87LongDouble>::max_exponent / 2 - Cutoff && iy <= std::numeric_limits<X87LongDouble>::max_exponent / 2 - Cutoff) return x / (x * x + y * y);
    const X87LongDouble scale = X87Math::ldexp(1.0_x87, 1 - ix);
    x *= scale;
    y *= scale;
    return x / (x * x + y * y) * scale;
}

}

extern "C" {

X87Complex APS5_VABI catanhl_nid_postfix(X87Complex z) {
    const X87LongDouble x = X87Real(z);
    const X87LongDouble y = X87Imag(z);
    const X87LongDouble ax = X87Math::fabs(x);
    const X87LongDouble ay = X87Math::fabs(y);
    if (y == 0 && ax <= 1) return Make(atanhl_nid_postfix(x), y);
    if (x == 0) return Make(x, atanl_nid_postfix(y));
    if (X87Math::isnan(x) || X87Math::isnan(y)) {
        if (X87Math::isinf(x)) return Make(X87Math::copysign(0.0_x87, x), y + y);
        if (X87Math::isinf(y)) return Make(X87Math::copysign(0.0_x87, x), X87Math::copysign(HalfPi, y));
        return Make((x + 0.0_x87) + (y + 0), (x + 0.0_x87) + (y + 0));
    }
    if (ax > RecipEpsilon || ay > RecipEpsilon) return Make(RealPartReciprocal(x, y), X87Math::copysign(HalfPi, y));
    if (ax < Sqrt3Epsilon / 2 && ay < Sqrt3Epsilon / 2) {
        [[maybe_unused]] volatile float inexact = 1 + Tiny;
        return z;
    }
    const X87LongDouble rx = ax == 1 && ay < std::numeric_limits<X87LongDouble>::epsilon() ? (Ln2 - logl_nid_postfix(ay)) / 2 : log1pl_nid_postfix(4 * ax / SumSquares(ax - 1, ay)) / 4;
    X87LongDouble ry;
    if (ax == 1) ry = atan2l_nid_postfix(2.0_x87, -ay) / 2;
    else if (ay < std::numeric_limits<X87LongDouble>::epsilon()) ry = atan2l_nid_postfix(2 * ay, (1 - ax) * (1 + ax)) / 2;
    else ry = atan2l_nid_postfix(2 * ay, (1 - ax) * (1 + ax) - ay * ay) / 2;
    return Make(X87Math::copysign(rx, x), X87Math::copysign(ry, y));
}

X87Complex APS5_VABI catanl_nid_postfix(X87Complex z) {
    const X87Complex result = catanhl_nid_postfix(Make(X87Imag(z), X87Real(z)));
    return Make(X87Imag(result), X87Real(result));
}

}
