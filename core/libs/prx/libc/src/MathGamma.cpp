#include "prx/libc/include/Api.hpp"
#include <cmath>
#include <limits>
#include "prx/libc/include/X87Math.hpp"

namespace {

X87LongDouble LargeLogGamma(X87LongDouble x) {
    const APS5_X87_VOLATILE X87LongDouble inverse = 1.0_x87 / x;
    const APS5_X87_VOLATILE X87LongDouble logarithm = _LLog_nid_postfix(x, 0) - 1.0_x87;
    const APS5_X87_VOLATILE X87LongDouble argument = x - 0.5_x87;
    const APS5_X87_VOLATILE X87LongDouble square = inverse * inverse;
    X87LongDouble product = argument;
    short exponent = 0;
    _LDunscale_nid_postfix(&exponent, &product);
    product = product * logarithm;
    if (_LDscale_nid_postfix(&product, exponent) >= 0) {
        _Feraise_nid_postfix(0x08);
        return product;
    }
    X87LongDouble correction = 0xdca8f158c7f91ab8p-74_x87 * square;
    correction = correction - 0x9c09c09c09c09c0ap-74_x87;
    correction = correction * square + 0xd00d00d00d00d00dp-74_x87;
    correction = correction * square - 0xb60b60b60b60b60bp-72_x87;
    correction = correction * square + 0xaaaaaaaaaaaaaaabp-67_x87;
    correction = correction * inverse + 0xd67f1c864beb4a69p-65_x87;
    return correction + product;
}

}

extern "C" {

X87LongDouble APS5_VABI lgammal_nid_postfix(X87LongDouble x) {
    X87LongDouble integral = x;
    const short kind = _LDint_nid_postfix(&integral, 0);
    if (kind == 0 && x <= 0.0_x87) {
        _Feraise_nid_postfix(0x04);
        return std::numeric_limits<X87LongDouble>::infinity();
    }
    if (kind <= 0) {
        if (x >= 130.0_x87) return LargeLogGamma(x);
        if (x < -130.0_x87) {
            constexpr X87LongDouble GammaPi = 0xc90fdaa22168c235p-62_x87;
            const X87LongDouble sine = _LSin_nid_postfix((x - integral) * GammaPi, 0);
            const X87LongDouble reflected = _LLog_nid_postfix(GammaPi / (x * sine), 0);
            return reflected - LargeLogGamma(-x);
        }
    }
    return X87Math::lgamma(x);
}
}
