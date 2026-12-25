#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_X87LONGDOUBLE_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_X87LONGDOUBLE_HPP

#include <cmath>
#include <cstdint>
#include <limits>
#include <type_traits>

#include "prx/libc/include/GuestCpu.hpp"

using X87LongDouble = long double;

namespace GuestCpu {

template<typename... Operands>
inline long double GeneratedNan(const long double result, const Operands...) { return result; }

}

constexpr long double operator""_x87(const long double value) { return value; }

#define APS5_X87_VOLATILE volatile

using X87Complex = __complex__ long double;

inline X87LongDouble X87Real(const X87Complex value) { return __real__ value; }

inline X87LongDouble X87Imag(const X87Complex value) { return __imag__ value; }

inline X87Complex X87MakeComplex(const X87LongDouble real, const X87LongDouble imaginary) {
    X87Complex result;
    __real__ result = real;
    __imag__ result = imaginary;
    return result;
}

#endif
