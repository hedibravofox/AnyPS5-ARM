#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_X87MATH_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_X87MATH_HPP

#include "prx/libc/include/X87LongDouble.hpp"
#include <cfenv>
#include <cmath>
#include <cstdlib>

namespace X87Math {

using std::abs;
using std::acos;
using std::acosh;
using std::asin;
using std::asinh;
using std::atan;
using std::atan2;
using std::atanh;
using std::ceil;
using std::copysign;
using std::cos;
using std::cosh;
using std::erf;
using std::erfc;
using std::exp;
using std::fabs;
using std::floor;
using std::fmax;
using std::fmin;
using std::fma;
using std::fmod;
using std::fpclassify;
using std::frexp;
using std::hypot;
using std::ilogb;
using std::isfinite;
using std::isgreater;
using std::isinf;
using std::isless;
using std::isnan;
using std::isnormal;
using std::ldexp;
using std::lgamma;
using std::llrint;
using std::log;
using std::log1p;
using std::logb;
using std::modf;
using std::nearbyint;
using std::nextafter;
using std::pow;
using std::remainder;
using std::remquo;
using std::rint;
using std::rintf;
using std::round;
using std::scalbn;
using std::signbit;
using std::sin;
using std::sinh;
using std::sqrt;
using std::tan;
using std::tanh;
using std::tgamma;
using std::trunc;

#if defined(__x86_64__)

using std::fenv_t;
using std::strtold;
using std::fexcept_t;
using std::feclearexcept;
using std::fegetenv;
using std::fegetexceptflag;
using std::fegetround;
using std::feholdexcept;
using std::feraiseexcept;
using std::fesetenv;
using std::fesetexceptflag;
using std::fesetround;
using std::fetestexcept;
using std::feupdateenv;

#elif defined(__aarch64__)

struct fenv_t {
    std::fenv_t host;
    std::uint16_t control;
    std::uint16_t status;
};

using fexcept_t = int;

X87LongDouble strtold(const char* text, char** end);

int feclearexcept(int exceptions);
int fegetenv(fenv_t* environment);
int fegetexceptflag(fexcept_t* flags, int exceptions);
int fegetround();
int feholdexcept(fenv_t* environment);
int feraiseexcept(int exceptions);
int fesetenv(const fenv_t* environment);
int fesetenv(const std::fenv_t* environment);
int fesetexceptflag(const fexcept_t* flags, int exceptions);
int fesetround(int mode);
int fetestexcept(int exceptions);
int feupdateenv(const fenv_t* environment);

X87LongDouble abs(X87LongDouble x);
X87LongDouble fabs(X87LongDouble x);
X87LongDouble copysign(X87LongDouble magnitude, X87LongDouble sign);
bool signbit(X87LongDouble x);
bool isnan(X87LongDouble x);
bool isinf(X87LongDouble x);
bool isfinite(X87LongDouble x);
bool isnormal(X87LongDouble x);
int fpclassify(X87LongDouble x);
bool isless(X87LongDouble x, X87LongDouble y);
bool isgreater(X87LongDouble x, X87LongDouble y);

X87LongDouble sqrt(X87LongDouble x);
X87LongDouble scalbn(X87LongDouble x, int exponent);
X87LongDouble ldexp(X87LongDouble x, int exponent);
X87LongDouble frexp(X87LongDouble x, int* exponent);
int ilogb(X87LongDouble x);
X87LongDouble logb(X87LongDouble x);
X87LongDouble floor(X87LongDouble x);
X87LongDouble ceil(X87LongDouble x);
X87LongDouble trunc(X87LongDouble x);
X87LongDouble round(X87LongDouble x);
X87LongDouble rint(X87LongDouble x);
X87LongDouble nearbyint(X87LongDouble x);
long long llrint(X87LongDouble x);
X87LongDouble modf(X87LongDouble x, X87LongDouble* integral);
X87LongDouble nextafter(X87LongDouble x, X87LongDouble toward);
X87LongDouble fmod(X87LongDouble x, X87LongDouble y);
X87LongDouble remainder(X87LongDouble x, X87LongDouble y);
X87LongDouble remquo(X87LongDouble x, X87LongDouble y, int* quotient);
X87LongDouble fma(X87LongDouble x, X87LongDouble y, X87LongDouble z);
X87LongDouble fmax(X87LongDouble x, X87LongDouble y);
X87LongDouble fmin(X87LongDouble x, X87LongDouble y);

X87LongDouble exp(X87LongDouble x);
X87LongDouble log(X87LongDouble x);
X87LongDouble log1p(X87LongDouble x);
X87LongDouble pow(X87LongDouble x, X87LongDouble y);
X87LongDouble hypot(X87LongDouble x, X87LongDouble y);
X87LongDouble sin(X87LongDouble x);
X87LongDouble cos(X87LongDouble x);
X87LongDouble tan(X87LongDouble x);
X87LongDouble asin(X87LongDouble x);
X87LongDouble acos(X87LongDouble x);
X87LongDouble atan(X87LongDouble x);
X87LongDouble atan2(X87LongDouble y, X87LongDouble x);
X87LongDouble sinh(X87LongDouble x);
X87LongDouble cosh(X87LongDouble x);
X87LongDouble tanh(X87LongDouble x);
X87LongDouble asinh(X87LongDouble x);
X87LongDouble acosh(X87LongDouble x);
X87LongDouble atanh(X87LongDouble x);
X87LongDouble erf(X87LongDouble x);
X87LongDouble erfc(X87LongDouble x);
X87LongDouble lgamma(X87LongDouble x);
X87LongDouble tgamma(X87LongDouble x);

#endif

}

#endif
