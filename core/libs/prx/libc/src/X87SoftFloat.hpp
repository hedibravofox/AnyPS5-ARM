#ifndef CORE_LIBS_PRX_LIBC_SRC_X87SOFTFLOAT_HPP
#define CORE_LIBS_PRX_LIBC_SRC_X87SOFTFLOAT_HPP

#include "prx/libc/include/X87LongDouble.hpp"

#include <cstdint>

#define SOFTFLOAT_FAST_INT64
#define LITTLEENDIAN 1
#define THREAD_LOCAL __thread
extern "C" {
#include "softfloat.h"
}
#undef THREAD_LOCAL
#undef LITTLEENDIAN
#undef SOFTFLOAT_FAST_INT64

namespace X87SoftFloat {

inline X87LongDouble FromBits(const extFloat80_t bits) { return X87LongDouble(bits.signif, bits.signExp, nullptr); }

inline extFloat80_t Bits(const X87LongDouble value) {
    extFloat80_t bits;
    bits.signif = value.mantissa;
    bits.signExp = value.signExponent;
    return bits;
}

inline void Prepare() {
    const auto control = GuestCpu::X87Control();
    static constexpr std::uint_fast8_t Modes[4] = {softfloat_round_near_even, softfloat_round_min, softfloat_round_max, softfloat_round_minMag};
    static constexpr std::uint_fast8_t Precisions[4] = {32, 80, 64, 80};
    softfloat_roundingMode = Modes[(control >> 10) & 3u];
    extF80_roundingPrecision = Precisions[(control >> 8) & 3u];
    softfloat_exceptionFlags = 0;
}

inline void Publish(const bool denormalOperand = false) {
    std::uint16_t status = 0;
    const auto flags = softfloat_exceptionFlags;
    if (flags & softfloat_flag_invalid) status |= 0x01u;
    if (denormalOperand) status |= 0x02u;
    if (flags & softfloat_flag_infinite) status |= 0x04u;
    if (flags & softfloat_flag_overflow) status |= 0x08u;
    if (flags & softfloat_flag_underflow) status |= 0x10u;
    if (flags & softfloat_flag_inexact) status |= 0x20u;
    if (status != 0) GuestCpu::SetX87Status(static_cast<std::uint16_t>(GuestCpu::X87Status() | status));
}

}

#endif
