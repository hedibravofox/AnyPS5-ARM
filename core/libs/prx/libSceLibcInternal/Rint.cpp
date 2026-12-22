#include "prx/libc/include/Api.hpp"
#include "prx/libSceLibcInternal/include/MathInternals.hpp"
#include "prx/libc/include/X87Math.hpp"

extern "C" {

double APS5_VABI _Rint_nid_postfix(double x) {
    double result = 0.0;
    result = rint_nid_postfix(x);
    return result;
}

float APS5_VABI _FRint_nid_postfix(float x) {
    float result = 0.0f;
    result = rintf_nid_postfix(x);
    return result;
}

X87LongDouble APS5_VABI _LRint_nid_postfix(X87LongDouble x) {
    X87LongDouble result = 0.0_x87;
    result = rintl_nid_postfix(x);
    return result;
}

}
