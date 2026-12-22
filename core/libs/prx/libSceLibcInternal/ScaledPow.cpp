#include "prx/libSceLibcInternal/include/MathInternals.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/X87Math.hpp"

extern "C" {

double APS5_VABI _Pow_nid_postfix(double x, double y, short*) {
    return pow_nid_postfix(x, y);
}

float APS5_VABI _FPow_nid_postfix(float x, float y, short*) {
    return powf_nid_postfix(x, y);
}

X87LongDouble APS5_VABI _LPow_nid_postfix(X87LongDouble x, X87LongDouble y, short* exponent) {
    return PowerScaled_nid_no_patch(x, y, exponent);
}

}
