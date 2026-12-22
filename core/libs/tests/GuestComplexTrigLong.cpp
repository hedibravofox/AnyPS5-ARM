#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <cfenv>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <limits>
#include "prx/libc/include/X87Math.hpp"

namespace {

void Require(bool condition) {
    if (!condition) std::abort();
}

X87Complex Make(X87LongDouble real, X87LongDouble imaginary) {
    return X87MakeComplex(real, imaginary);
}

bool Close(X87LongDouble value, X87LongDouble expected) {
    return X87Math::fabs(value - expected) <= 64 * std::numeric_limits<X87LongDouble>::epsilon() * X87Math::fabs(expected);
}

bool Near(X87Complex value, X87LongDouble real, X87LongDouble imaginary) {
    constexpr X87LongDouble tolerance = 1e-12_x87;
    return X87Math::fabs(X87Real(value) - real) < tolerance && X87Math::fabs(X87Imag(value) - imaginary) < tolerance;
}

}

int main() {
    const X87LongDouble pi = X87Math::acos(-1.0_x87);
    const X87Complex zero = Make(0.0_x87, 0.0_x87);
    const X87Complex one = Make(1.0_x87, 0.0_x87);
    const X87Complex i = Make(0.0_x87, 1.0_x87);

    Require(Near(cacosl_nid_postfix(zero), pi / 2, 0.0_x87));
    Require(Near(casinl_nid_postfix(zero), 0.0_x87, 0.0_x87));
    Require(Near(catanl_nid_postfix(zero), 0.0_x87, 0.0_x87));
    Require(Near(ccosl_nid_postfix(zero), 1.0_x87, 0.0_x87));
    Require(Near(csinl_nid_postfix(zero), 0.0_x87, 0.0_x87));
    Require(Near(ctanl_nid_postfix(zero), 0.0_x87, 0.0_x87));
    Require(Near(ccoshl_nid_postfix(zero), 1.0_x87, 0.0_x87));
    Require(Near(csinhl_nid_postfix(zero), 0.0_x87, 0.0_x87));
    Require(Near(ctanhl_nid_postfix(zero), 0.0_x87, 0.0_x87));
    Require(Near(cacoshl_nid_postfix(one), 0.0_x87, 0.0_x87));
    Require(Near(cexpl_nid_postfix(zero), 1.0_x87, 0.0_x87));
    Require(Near(clogl_nid_postfix(one), 0.0_x87, 0.0_x87));
    Require(Near(csqrtl_nid_postfix(Make(-4.0_x87, 0.0_x87)), 0.0_x87, 2.0_x87));
    Require(Near(cexpl_nid_postfix(Make(0.0_x87, pi)), -1.0_x87, 0.0_x87));
    Require(Near(csinl_nid_postfix(i), 0.0_x87, X87Math::sinh(1.0_x87)));
    Require(Near(clogl_nid_postfix(Make(-1.0_x87, 0.0_x87)), 0.0_x87, pi));
    const auto nearAxis = clogl_nid_postfix(Make(1.0_x87, -0x1p-80_x87));
    Require(X87Real(nearAxis) == 0x1p-161_x87 && X87Imag(nearAxis) == -0x1p-80_x87);
    const auto nearImaginaryAxis = clogl_nid_postfix(Make(-0x1p-65_x87, -1.0_x87));
    Require(X87Real(nearImaginaryAxis) == 0x1p-131_x87 && X87Imag(nearImaginaryAxis) < 0.0_x87);
    using Limits = std::numeric_limits<X87LongDouble>;
    const X87LongDouble step = X87Math::ldexp(1.0_x87, -(Limits::digits / 2));
    const X87LongDouble square = step * step;
    const auto insideCircle = clogl_nid_postfix(Make(1.0_x87 - square, step));
    Require(X87Math::fabs(X87Real(insideCircle) + square / 2) <= square * Limits::epsilon());
    const auto outsideCircle = clogl_nid_postfix(Make(1.0_x87 - 2 * square, 2 * step));
    Require(X87Real(outsideCircle) == 2 * square * square);
    const int originalRounding = X87Math::fegetround();
    const int modes[] = {FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
    for (int mode : modes) {
        Require(X87Math::fesetround(mode) == 0);
        const auto directed = clogl_nid_postfix(Make(1.0_x87 - 2 * square, 2 * step));
        Require(X87Math::fegetround() == mode);
        Require(X87Math::fabs(X87Real(directed) - 2 * square * square) <= 4 * square * square * Limits::epsilon());
    }
    Require(X87Math::fesetround(originalRounding) == 0);
    const auto belowCut = clogl_nid_postfix(Make(-1.0_x87, -0.0_x87));
    Require(X87Real(belowCut) == 0.0_x87 && !X87Math::signbit(X87Real(belowCut)) && X87Imag(belowCut) == -pi);
    constexpr int exponent = (Limits::min_exponent - Limits::digits) / 2 + 1;
    const auto subnormal = clogl_nid_postfix(Make(1.0_x87, X87Math::ldexp(1.0_x87, exponent)));
    Require(X87Real(subnormal) == X87Math::ldexp(1.0_x87, 2 * exponent - 1));
    const X87LongDouble scales[] = {Limits::max(), Limits::denorm_min()};
    for (X87LongDouble scale : scales) {
        const auto diagonal = clogl_nid_postfix(Make(scale, scale));
        const X87LongDouble expected = X87Math::log(scale) + X87Math::log(2.0_x87) / 2;
        Require(X87Math::isfinite(X87Real(diagonal)));
        Require(X87Math::fabs(X87Real(diagonal) - expected) <= 2 * X87Math::fabs(expected) * Limits::epsilon());
        Require(X87Imag(diagonal) == pi / 4);
    }
    Require(Near(cpowl_nid_postfix(Make(2.0_x87, 0.0_x87), Make(2.0_x87, 0.0_x87)), 4.0_x87, 0.0_x87));
    Require(Near(cpowl_nid_postfix(i, Make(2.0_x87, 0.0_x87)), -1.0_x87, 0.0_x87));
    Require(Near(csqrtl_nid_postfix(Make(-4.0_x87, -0.0_x87)), 0.0_x87, -2.0_x87));
    const X87Complex point = Make(0.5_x87, 0.25_x87);
    Require(Near(cacosl_nid_postfix(point), 1.069187473519396_x87, -0.28139605624529274_x87));
    Require(Near(casinl_nid_postfix(point), 0.5016088532755008_x87, 0.28139605624529274_x87));
    Require(Near(catanl_nid_postfix(point), 0.4842544903299662_x87, 0.20058661813123432_x87));
    Require(Near(ccosl_nid_postfix(point), 0.9051501505596068_x87, -0.12110879604381165_x87));
    Require(Near(csinl_nid_postfix(point), 0.494485780933195_x87, 0.22168816414957482_x87));
    Require(Near(ctanl_nid_postfix(point), 0.504500702698564_x87, 0.31242069250258875_x87));
    Require(Near(ccoshl_nid_postfix(point), 1.0925708047319176_x87, 0.12892104172809826_x87));
    Require(Near(csinhl_nid_postfix(point), 0.504895714387995_x87, 0.2789791283502615_x87));
    Require(Near(ctanhl_nid_postfix(point), 0.4854872810241353_x87, 0.19805544995134958_x87));
    Require(Near(cacoshl_nid_postfix(point), 0.28139605624529274_x87, 1.069187473519396_x87));
    Require(Near(cexpl_nid_postfix(point), 1.5974665191199127_x87, 0.4079001700783598_x87));
    Require(Near(clogl_nid_postfix(point), -0.5815754049028404_x87, 0.4636476090008061_x87));
    Require(Near(csqrtl_nid_postfix(point), 0.7276733451126774_x87, 0.17178037486125622_x87));
    Require(Near(cpowl_nid_postfix(point, Make(2.0_x87, 0.0_x87)), 0.1875_x87, 0.25_x87));
    Require(Near(casinhl_nid_postfix(point), 0.49267568342077056_x87, 0.2243284526346675_x87));
    Require(Near(catanhl_nid_postfix(point), 0.5003700000525311_x87, 0.3143981432077165_x87));
    const X87Complex negative = Make(-0.5_x87, -0.75_x87);
    Require(Near(casinhl_nid_postfix(negative), -0.6063349998873513_x87, -0.6822039655834323_x87));
    Require(Near(catanhl_nid_postfix(negative), -0.3104282830771958_x87, -0.7232206661240675_x87));

    Require(Near(ctanhl_nid_postfix(Make(1.0_x87, 1.0_x87)), 1.0839233273386946_x87, 0.2717525853195118_x87));
    Require(Near(ctanhl_nid_postfix(Make(-3.0_x87, -2.0_x87)), -1.00323862735361_x87, 0.003764025641504249_x87));
    for (const X87LongDouble x : {20.0_x87, 25.5_x87, 26.0_x87, 26.5_x87, 40.0_x87, 2000.0_x87}) {
        for (const X87LongDouble y : {1.0_x87, -2.5_x87}) {
            const X87LongDouble denominator = X87Math::cosh(2 * x) + X87Math::cos(2 * y);
            const X87LongDouble real = X87Math::tanh(2 * x) / (1 + X87Math::cos(2 * y) / X87Math::cosh(2 * x));
            const X87Complex value = ctanhl_nid_postfix(Make(x, y));
            Require(Close(X87Real(value), real));
            Require(Close(X87Imag(value), X87Math::sin(2 * y) / denominator));
            const X87Complex mirrored = ctanl_nid_postfix(Make(y, x));
            Require(Close(X87Real(mirrored), X87Math::sin(2 * y) / denominator));
            Require(Close(X87Imag(mirrored), real));
        }
    }
    for (const X87LongDouble x : {6000.0_x87, 11357.0_x87, 1e5_x87, std::numeric_limits<X87LongDouble>::max()}) {
        const X87Complex positive = ctanhl_nid_postfix(Make(x, 1.0_x87));
        Require(X87Real(positive) == 1.0_x87 && X87Imag(positive) == 0.0_x87 && !X87Math::signbit(X87Imag(positive)));
        const X87Complex negativeReal = ctanhl_nid_postfix(Make(-x, -1.0_x87));
        Require(X87Real(negativeReal) == -1.0_x87 && X87Imag(negativeReal) == 0.0_x87 && X87Math::signbit(X87Imag(negativeReal)));
        const X87Complex tangent = ctanl_nid_postfix(Make(1.0_x87, x));
        Require(X87Real(tangent) == 0.0_x87 && X87Imag(tangent) == 1.0_x87);
    }
    const X87LongDouble hugeImaginary = 1e30;
    Require(Near(ctanhl_nid_postfix(Make(1.0_x87, hugeImaginary)), 0.7616220083332145_x87, -0.003918950207184144_x87));
    Require(Near(ctanl_nid_postfix(Make(hugeImaginary, 1.0_x87)), -0.003918950207184144_x87, 0.7616220083332145_x87));
    const X87Complex hugeBoth = ctanhl_nid_postfix(Make(30.0_x87, hugeImaginary));
    Require(X87Math::fabs(X87Real(hugeBoth) - 1) < 1e-12_x87 && X87Math::fabs(X87Imag(hugeBoth) / -3.2683020199668726e-28_x87 - 1) < 1e-12_x87);
    const X87LongDouble infinity = HUGE_VALL;
    const X87LongDouble nan = std::nanl("");
    const X87Complex atInfinity = ctanhl_nid_postfix(Make(-infinity, 2.0_x87));
    Require(X87Real(atInfinity) == -1.0_x87 && X87Imag(atInfinity) == 0.0_x87 && X87Math::signbit(X87Imag(atInfinity)));
    const X87Complex bothInfinite = ctanhl_nid_postfix(Make(infinity, infinity));
    Require(X87Real(bothInfinite) == 1.0_x87 && X87Imag(bothInfinite) == 0.0_x87);
    const X87Complex nanReal = ctanhl_nid_postfix(Make(nan, -0.0_x87));
    Require(X87Math::isnan(X87Real(nanReal)) && X87Imag(nanReal) == 0.0_x87 && X87Math::signbit(X87Imag(nanReal)));
    const X87Complex infiniteImaginary = ctanhl_nid_postfix(Make(1.0_x87, infinity));
    Require(X87Math::isnan(X87Real(infiniteImaginary)) && X87Math::isnan(X87Imag(infiniteImaginary)));

    Require(Near(catanhl_nid_postfix(Make(3.0_x87, 4.0_x87)), 0.1175009073114339_x87, 1.4099210495965755_x87));
    Require(Near(catanhl_nid_postfix(Make(-0.25_x87, 2.0_x87)), -0.04954423214593717_x87, 1.1121113339878292_x87));
    Require(Near(catanl_nid_postfix(Make(5.0_x87, -0.5_x87)), 1.375233603310382_x87, -0.01905684134697106_x87));
    struct Large {
        X87LongDouble x;
        X87LongDouble y;
        X87LongDouble real;
    };
    const X87LongDouble belowSquareLimit = X87Math::ldexp(1 - std::numeric_limits<X87LongDouble>::epsilon() / 2, std::numeric_limits<X87LongDouble>::max_exponent / 2 - std::numeric_limits<X87LongDouble>::digits / 2);
    const X87LongDouble nearSquareLimit = X87Math::ldexp(1 - std::numeric_limits<X87LongDouble>::epsilon() / 2, std::numeric_limits<X87LongDouble>::max_exponent / 2);
    for (const Large& large : {Large{1e20_x87, 1.0_x87, 1e-20_x87}, Large{-1e30_x87, -2.0_x87, -1e-30_x87},
                               Large{belowSquareLimit, nearSquareLimit, belowSquareLimit / nearSquareLimit / nearSquareLimit},
                               Large{X87Math::ldexp(1.0_x87, std::numeric_limits<X87LongDouble>::max_exponent * 3 / 4), 1.0_x87, X87Math::ldexp(1.0_x87, -std::numeric_limits<X87LongDouble>::max_exponent * 3 / 4)},
                               Large{1.0_x87, X87Math::ldexp(1.0_x87, std::numeric_limits<X87LongDouble>::max_exponent / 2 - 100), X87Math::ldexp(1.0_x87, 200 - std::numeric_limits<X87LongDouble>::max_exponent)},
                               Large{X87Math::ldexp(1.0_x87, std::numeric_limits<X87LongDouble>::max_exponent - 100), X87Math::ldexp(1.0_x87, std::numeric_limits<X87LongDouble>::max_exponent - 100), X87Math::ldexp(1.0_x87, 99 - std::numeric_limits<X87LongDouble>::max_exponent)}}) {
        const X87Complex hyperbolic = catanhl_nid_postfix(Make(large.x, large.y));
        Require(Close(X87Real(hyperbolic), large.real) && Close(X87Imag(hyperbolic), X87Math::copysign(pi / 2, large.y)));
        const X87Complex circular = catanl_nid_postfix(Make(large.y, large.x));
        Require(Close(X87Imag(circular), large.real) && Close(X87Real(circular), X87Math::copysign(pi / 2, large.y)));
    }
    const X87LongDouble small = X87Math::fmin(1e-12_x87, X87Math::sqrt(std::numeric_limits<X87LongDouble>::epsilon()) / 4);
    const X87Complex tiny = Make(small, -small);
    const X87Complex tinyResult = catanhl_nid_postfix(tiny);
    Require(X87Real(tinyResult) == X87Real(tiny) && X87Imag(tinyResult) == X87Imag(tiny));
    const X87Complex nearOne = catanhl_nid_postfix(Make(1.0_x87, 1e-30_x87));
    Require(Close(X87Real(nearOne), (X87Math::log(2.0_x87) - X87Math::log(1e-30_x87)) / 2) && Close(X87Imag(nearOne), pi / 4 + X87Math::atan(1e-30_x87 / 2) / 2));
    const X87Complex infiniteReal = catanhl_nid_postfix(Make(infinity, 1.0_x87));
    Require(X87Real(infiniteReal) == 0.0_x87 && Close(X87Imag(infiniteReal), pi / 2));
    const X87Complex infiniteImaginaryArc = catanhl_nid_postfix(Make(2.0_x87, -infinity));
    Require(X87Real(infiniteImaginaryArc) == 0.0_x87 && Close(X87Imag(infiniteImaginaryArc), -pi / 2));
    const X87Complex infiniteNan = catanhl_nid_postfix(Make(infinity, nan));
    Require(X87Real(infiniteNan) == 0.0_x87 && X87Math::isnan(X87Imag(infiniteNan)));
    return 0;
}
