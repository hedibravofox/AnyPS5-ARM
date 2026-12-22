// SPDX-FileCopyrightText: Copyright (c) 2011 David Schultz
// SPDX-License-Identifier: BSD-2-Clause
// Adapted from FreeBSD lib/msun/src/s_ctanh.c (release/11.4.0): https://github.com/freebsd/freebsd-src/blob/8c639945a44588f6cfdddfb057bb5aad88735da0/lib/msun/src/s_ctanh.c
/*-
 * Copyright (c) 2011 David Schultz
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice unmodified, this list of conditions, and the following
 *    disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
 * NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
 * THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "prx/libc/include/Api.hpp"
#include <cmath>
#include "prx/libc/include/X87Math.hpp"

namespace {

constexpr X87LongDouble LargeMagnitude = 26.0_x87;

X87Complex Make(X87LongDouble real, X87LongDouble imaginary) { return X87MakeComplex(real, imaginary); }

}

extern "C" {

X87Complex APS5_VABI ctanhl_nid_postfix(X87Complex z) {
    const X87LongDouble x = X87Real(z);
    const X87LongDouble y = X87Imag(z);
    if (X87Math::isnan(x)) return Make((x + 0) * (y + 0), y == 0 ? y : (x + 0) * (y + 0));
    if (X87Math::isinf(x)) return Make(X87Math::copysign(1.0_x87, x), X87Math::copysign(0.0_x87, X87Math::isinf(y) ? y : sinl_nid_postfix(y) * cosl_nid_postfix(y)));
    if (!X87Math::isfinite(y)) return Make(y - y, y - y);
    if (X87Math::fabs(x) >= LargeMagnitude) {
        const X87LongDouble exponential = expl_nid_postfix(-X87Math::fabs(x));
        return Make(X87Math::copysign(1.0_x87, x), 4 * sinl_nid_postfix(y) * cosl_nid_postfix(y) * exponential * exponential);
    }
    const X87LongDouble t = tanl_nid_postfix(y);
    const X87LongDouble beta = 1 + t * t;
    const X87LongDouble s = sinhl_nid_postfix(x);
    const X87LongDouble rho = sqrtl_nid_postfix(1 + s * s);
    const X87LongDouble denominator = 1 + beta * s * s;
    return Make(beta * rho * s / denominator, t / denominator);
}

X87Complex APS5_VABI ctanl_nid_postfix(X87Complex z) {
    const X87Complex result = ctanhl_nid_postfix(Make(X87Imag(z), X87Real(z)));
    return Make(X87Imag(result), X87Real(result));
}

}
