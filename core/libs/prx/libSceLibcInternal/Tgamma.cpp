#include "prx/libc/include/Api.hpp"
#include "prx/libSceLibcInternal/include/MathInternals.hpp"
#include "prx/libc/include/X87Math.hpp"

extern "C" {

double APS5_VABI _Tgamma_nid_postfix(double x) {
    double result = 0.0;
    result = tgamma_nid_postfix(x);
    return result;
}

float APS5_VABI _FTgamma_nid_postfix(float x) {
    float result = 0.0f;
    result = tgammaf_nid_postfix(x);
    return result;
}

X87LongDouble APS5_VABI _LTgamma_nid_postfix(X87LongDouble x) {
    X87LongDouble result = 0.0_x87;
    result = tgammal_nid_postfix(x);
    return result;
}

}
