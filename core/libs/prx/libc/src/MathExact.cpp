/*-
 * Copyright (c) 2005-2011 David Schultz <das@FreeBSD.ORG>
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
/*-
 * Copyright (c) 2013 Bruce D. Evans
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
/* https://github.com/freebsd/freebsd-src/blob/8c639945a44588f6cfdddfb057bb5aad88735da0/lib/msun/src/s_clogl.c */
#include "prx/libc/include/Api.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cfenv>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#if defined(__x86_64__)
#include <emmintrin.h>
#endif
#include <limits>
#include <stdexcept>
#include <type_traits>

#include "prx/libc/include/General.hpp"
#include "prx/libc/include/ExtendedPrecisionParts.hpp"
#include "prx/libc/include/GuestCpu.hpp"
#include "prx/libc/include/X87Math.hpp"

namespace {

class ErrnoGuard {
public:
    ErrnoGuard() : saved(errno) {}
    ~ErrnoGuard() { errno = saved; }
    ErrnoGuard(const ErrnoGuard&) = delete;
    ErrnoGuard& operator=(const ErrnoGuard&) = delete;

private:
    int saved;
};

#if defined(__aarch64__)
template<typename TInteger, typename TFloat>
TInteger ConvertAsSse(TFloat value, bool truncate) {
    constexpr TFloat Limit = static_cast<TFloat>(std::uint64_t{1} << (sizeof(TInteger) * 8 - 1));
    const auto status = GuestCpu::Fpsr();
    volatile TFloat input = value;
    const TFloat original = input;
    const TFloat whole = truncate ? X87Math::trunc(original) : X87Math::rint(original);
    if (!(whole >= -Limit && whole < Limit)) {
        GuestCpu::SetFpsr(status | GuestCpu::FpsrInvalid);
        return std::numeric_limits<TInteger>::min();
    }
    if (truncate && whole != original) GuestCpu::SetFpsr(GuestCpu::Fpsr() | GuestCpu::FpsrInexact);
    return static_cast<TInteger>(whole);
}
#endif

struct ExtendedBits {
    std::uint64_t mantissa;
    std::uint16_t signExponent;
};

ExtendedBits Bits(const X87LongDouble& value) {
    ExtendedBits bits;
    unsigned char bytes[sizeof(X87LongDouble)];
    std::memcpy(bytes, &value, sizeof(bytes));
    std::memcpy(&bits.mantissa, bytes, sizeof(bits.mantissa));
    std::memcpy(&bits.signExponent, bytes + 8, sizeof(bits.signExponent));
    return bits;
}

X87LongDouble JoinExtended(std::uint64_t mantissa, std::uint16_t signExponent) {
    unsigned char bytes[sizeof(X87LongDouble)]{};
    std::memcpy(bytes, &mantissa, sizeof(mantissa));
    std::memcpy(bytes + sizeof(mantissa), &signExponent, sizeof(signExponent));
    X87LongDouble value;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

constexpr short Denormal = -2, Finite = -1, Zero = 0, Infinite = 1, NotANumber = 2;

short TestExtended(const ExtendedBits& bits) {
    const int exponent = bits.signExponent & 0x7fff;
    const std::uint64_t fraction = bits.mantissa & 0x7fffffffffffffffull;
    if (exponent == 0x7fff) return fraction != 0 ? NotANumber : Infinite;
    if ((bits.mantissa >> 63) != 0) return Finite;
    return exponent != 0 || bits.mantissa != 0 ? Denormal : Zero;
}

void RaiseLibcError(int exceptions) {
    if ((exceptions & (FE_OVERFLOW | FE_UNDERFLOW)) != 0) exceptions |= FE_INEXACT;
    X87Math::feraiseexcept(exceptions);
    const bool range = (exceptions & FE_INVALID) == 0 &&
        (exceptions & (FE_DIVBYZERO | FE_OVERFLOW | FE_UNDERFLOW)) != 0;
    errno = range ? ERANGE : EDOM;
}

bool OverflowToInfinity(bool negative) {
    const int mode = X87Math::fegetround();
    return mode == FE_UPWARD ? !negative : mode == FE_DOWNWARD ? negative : mode == FE_TOWARDZERO ? false : true;
}

short OverflowScaled(X87LongDouble& value, X87LongDouble multiplier) {
    const bool toInfinity = OverflowToInfinity(X87Math::signbit(multiplier));
    value = X87Math::copysign(toInfinity ? std::numeric_limits<X87LongDouble>::infinity() : std::numeric_limits<X87LongDouble>::max(), multiplier);
    RaiseLibcError(FE_OVERFLOW);
    return toInfinity ? Infinite : Finite;
}

short ScaleExtended(X87LongDouble& value, long long exponent) {
    const ExtendedBits parts = Bits(value);
    const std::uint16_t sign = parts.signExponent & 0x8000;
    if ((parts.signExponent & 0x7fff) == 0x7fff) {
        return (parts.mantissa << 1) == 0 ? Infinite : NotANumber;
    }
    if (parts.mantissa == 0) {
        value = JoinExtended(0, sign);
        return Zero;
    }
    long long biased = std::max<long long>(parts.signExponent & 0x7fff, 1);
    const int shift = std::countl_zero(parts.mantissa);
    const std::uint64_t mantissa = parts.mantissa << shift;
    biased += exponent - shift;
    if (biased >= 0x7fff) {
        value = JoinExtended(1ull << 63, static_cast<std::uint16_t>(sign | 0x7fff));
        return Infinite;
    }
    if (biased > 0) {
        value = JoinExtended(mantissa, static_cast<std::uint16_t>(sign | biased));
        return Finite;
    }
    const long long rightShift = 1 - biased;
    if (rightShift >= 65) {
        value = 0.0_x87;
        return Zero;
    }
    std::uint64_t kept = rightShift == 64 ? 0 : mantissa >> rightShift;
    const std::uint64_t lost = rightShift == 64 ? mantissa : mantissa << (64 - rightShift);
    bool roundUp = false;
    switch (X87Math::fegetround()) {
    case FE_UPWARD:
        roundUp = lost != 0 && sign == 0;
        break;
    case FE_DOWNWARD:
        roundUp = lost != 0 && sign != 0;
        break;
    case FE_TOWARDZERO:
        break;
    default:
        roundUp = lost > 1ull << 63 || (lost == 1ull << 63 && (kept & 1) != 0);
        break;
    }
    if (roundUp) ++kept;
    value = JoinExtended(kept, static_cast<std::uint16_t>(sign | (kept >> 63)));
    return TestExtended(Bits(value));
}

short FinishExpScale(X87LongDouble& value, long long exponent) {
    const short result = ScaleExtended(value, exponent);
    if (result == Infinite) RaiseLibcError(FE_OVERFLOW);
    if (result == Zero || result == Denormal) RaiseLibcError(FE_UNDERFLOW);
    return result;
}

short UnderflowScaled(X87LongDouble& value, X87LongDouble multiplier) {
    value = X87Math::copysign(0.0_x87, multiplier);
    return Zero;
}

short ExpScaled(X87LongDouble& x, long long scale, X87LongDouble multiplier) {
    X87Math::fexcept_t entryFlags;
    X87Math::fegetexceptflag(&entryFlags, FE_ALL_EXCEPT);
    const int entryErrno = errno;
    auto finalize = [&](X87LongDouble value, short kind) -> short {
        x = value;
        return kind;
    };
    constexpr X87LongDouble inverseLn2 = 0xb.8aa3b295c17f0bcp-3_x87;
    constexpr X87LongDouble ln2Low = -0xe.8e7bcd5e4f1d9ccp-35_x87;
    constexpr X87LongDouble tiny = 0x1p-66_x87;
    constexpr double ln2High = -0x1.62e42fecp-1;
    constexpr X87LongDouble p0 = 0xc.99bcb9bdeb30f49p-23_x87;
    constexpr X87LongDouble p1 = 0xa.578826a9b3aafa0p-13_x87;
    constexpr X87LongDouble p2 = 0xe.8b94728735d9363p-7_x87;
    constexpr X87LongDouble q0 = 0x8.45a5963c196b530p-17_x87;
    constexpr X87LongDouble q1 = 0xf.83a71f722cba3c4p-10_x87;
    constexpr X87LongDouble inputLimit = 29490.0_x87;
    if (X87Math::isinf(x)) {
        if (x > 0.0_x87) {
            if (multiplier == 0.0_x87) {
                x = std::numeric_limits<X87LongDouble>::quiet_NaN();
                RaiseLibcError(FE_INVALID);
                return NotANumber;
            }
            if (X87Math::isinf(multiplier)) x = multiplier;
            else x = X87Math::copysign(std::numeric_limits<X87LongDouble>::infinity(), multiplier);
            return Infinite;
        }
        if (X87Math::isinf(multiplier)) {
            x = std::numeric_limits<X87LongDouble>::quiet_NaN();
            RaiseLibcError(FE_INVALID);
            return NotANumber;
        }
        return finalize(X87Math::copysign(0.0_x87, multiplier), Zero);
    }
    if (X87Math::isinf(multiplier)) {
        x = multiplier;
        return Infinite;
    }
    if (x == 0.0_x87) {
        if (scale == 0) return finalize(multiplier, Finite);
        X87LongDouble result = multiplier;
        X87Math::fexcept_t productFlags;
        X87Math::fegetexceptflag(&productFlags, FE_ALL_EXCEPT);
        const short resultKind = ScaleExtended(result, scale);
        x = result;
        if (resultKind == Infinite) {
            RaiseLibcError(FE_OVERFLOW);
            return Infinite;
        }
        if (resultKind == Zero) {
            RaiseLibcError(FE_UNDERFLOW);
            return Zero;
        }
        if (resultKind == Denormal) {
            X87Math::fesetexceptflag(&productFlags, FE_ALL_EXCEPT);
            errno = entryErrno;
            return Finite;
        }
        return resultKind;
    }
    if (scale == 0 && x == 1.0_x87 && multiplier == 1.0_x87) {
        x = 0xa.df85458a2bb4a9bp-2_x87;
        return Finite;
    }
    if (x < -inputLimit) return finalize(X87Math::copysign(0.0_x87, multiplier), Zero);
    if (x > inputLimit) {
        x = X87Math::copysign(std::numeric_limits<X87LongDouble>::infinity(), multiplier);
        RaiseLibcError(FE_OVERFLOW);
        return Infinite;
    }
    const X87LongDouble g = x * inverseLn2;
    if (X87Math::isnan(g)) {
        x = g;
        return NotANumber;
    }
    const long long n = static_cast<long long>(g + (g < 0.0_x87 ? -0.5_x87 : 0.5_x87));
    const X87LongDouble nn = static_cast<X87LongDouble>(n);
    x += nn * static_cast<X87LongDouble>(ln2High);
    x += nn * ln2Low;
    if (x > -tiny && x < tiny) {
        x = 1.0_x87;
    } else {
        const X87LongDouble w = x * x;
        const X87LongDouble even = ((p0 * w + p1) * w + p2) * w;
        const X87LongDouble odd = x * ((q0 * w + q1) * w + 0.5_x87);
        x = ((even + odd) + 1.0_x87) / ((even - odd) + 1.0_x87);
    }
    x *= multiplier;
    if (X87Math::isinf(x)) {
        x = X87Math::copysign(std::numeric_limits<X87LongDouble>::infinity(), multiplier);
        RaiseLibcError(FE_OVERFLOW);
        return Infinite;
    }
    const short result = ScaleExtended(x, n + scale);
    if (result == Infinite) {
        RaiseLibcError(FE_OVERFLOW);
        return Infinite;
    }
    if (result == Zero) {
        RaiseLibcError(FE_UNDERFLOW);
        return Zero;
    }
    if (result == Denormal) {
        const int raised = X87Math::fetestexcept(FE_ALL_EXCEPT);
        X87Math::fesetexceptflag(&entryFlags, FE_ALL_EXCEPT);
        errno = entryErrno;
        if ((raised & FE_INEXACT) != 0) X87Math::feraiseexcept(FE_INEXACT);
        return Finite;
    }
    return result;
}

template<typename TFloat>
short TestFloat(TFloat value) {
    using TBits = std::conditional_t<sizeof(TFloat) == sizeof(std::uint32_t), std::uint32_t, std::uint64_t>;
    static_assert(sizeof(TFloat) == sizeof(TBits) && std::numeric_limits<TFloat>::is_iec559);
    constexpr TBits infinity = std::bit_cast<TBits>(std::numeric_limits<TFloat>::infinity());
    constexpr TBits smallestNormal = std::bit_cast<TBits>(std::numeric_limits<TFloat>::min());
    const TBits magnitude = std::bit_cast<TBits>(value) & (~TBits{0} >> 1);
    if (magnitude > infinity) return NotANumber;
    if (magnitude == infinity) return Infinite;
    if (magnitude == 0) return Zero;
    if (magnitude < smallestNormal) return Denormal;
    return Finite;
}

template <typename T>
T Remainder(T x, T y) {
    const bool domain = !X87Math::isnan(x) && !X87Math::isnan(y) && (X87Math::isinf(x) || y == T(0));
    T result;
    {
        ErrnoGuard guard;
        result = X87Math::remainder(x, y);
    }
    if (domain) errno = EDOM;
    return result;
}

int Exponent(std::int64_t exponent) {
    return static_cast<int>(std::clamp<std::int64_t>(exponent, INT_MIN, INT_MAX));
}

void StoreExtended(X87LongDouble* value, const ExtendedBits& bits) {
    unsigned char bytes[sizeof(X87LongDouble)] = {};
    std::memcpy(bytes, value, sizeof(bytes));
    std::memcpy(bytes, &bits.mantissa, sizeof(bits.mantissa));
    std::memcpy(bytes + 8, &bits.signExponent, sizeof(bits.signExponent));
    std::memcpy(value, bytes, sizeof(bytes));
}

bool ExtendedNan(const ExtendedBits& bits) {
    return (bits.signExponent & 0x7fff) == 0x7fff && (bits.mantissa & 0x7fffffffffffffffull) != 0;
}

constexpr std::size_t ExtendedBytes = 10;

X87LongDouble LoadGuestExtended(const X87LongDouble* value, const char* message) {
    X87LongDouble host = 0.0_x87;
    if (!GuestCopyIn_nid_no_patch(&host, value, ExtendedBytes)) throw std::invalid_argument(message);
    return host;
}

void StoreGuestExtended(X87LongDouble* value, const X87LongDouble& host, const char* message) {
    if (!GuestCopyOut_nid_no_patch(value, &host, ExtendedBytes)) throw std::invalid_argument(message);
}

template<typename T, typename Step>
T EvaluateGuestPolynomial(const T* table, int degree, const char* message, Step step) {
    std::array<T, 32> chunk;
    const std::size_t count = static_cast<std::size_t>(std::max(degree, 0)) + 1;
    T result{};
    for (std::size_t start = 0; start < count; start += chunk.size()) {
        const std::size_t size = std::min(chunk.size(), count - start);
        if (!GuestCopyIn_nid_no_patch(chunk.data(), table + start, size * sizeof(T))) throw std::invalid_argument(message);
        for (std::size_t index = 0; index < size; ++index) result = start + index == 0 ? chunk[0] : step(result, chunk[index]);
    }
    return result;
}

template<typename TBits, int FractionBits, int ExponentBits>
short DropFraction(void* value, short scale) {
    constexpr TBits Sign = TBits{1} << (FractionBits + ExponentBits);
    constexpr TBits FractionMask = (TBits{1} << FractionBits) - 1;
    constexpr int Maximum = (1 << ExponentBits) - 1;
    constexpr int Bias = (1 << (ExponentBits - 1)) - 2;
    TBits bits;
    std::memcpy(&bits, value, sizeof(bits));
    const int field = static_cast<int>((bits >> FractionBits) & Maximum);
    if (field == Maximum) return (bits & FractionMask) != 0 ? NotANumber : Infinite;
    if ((bits & ~Sign) == 0) return Zero;
    const short drop = static_cast<short>(Bias + FractionBits + 1 - field - scale);
    if (drop <= 0) return Zero;
    if (drop > FractionBits) {
        bits &= Sign;
        std::memcpy(value, &bits, sizeof(bits));
        return Finite;
    }
    const TBits mask = (TBits{1} << drop) - 1;
    const TBits lost = bits & mask;
    bits &= ~mask;
    std::memcpy(value, &bits, sizeof(bits));
    return lost != 0 ? Finite : Zero;
}

template<typename TFloat>
short ResultCode(TFloat value) {
    if (X87Math::isinf(value)) return Infinite;
    return value == 0 ? Zero : Finite;
}

template<typename TFloat>
short ScaleBinary(TFloat* value, std::int64_t exponent) {
    if (X87Math::isnan(*value)) return NotANumber;
    if (X87Math::isinf(*value)) return Infinite;
    if (*value == 0) return Zero;
    ErrnoGuard guard;
    *value = X87Math::ldexp(*value, static_cast<int>(std::clamp<std::int64_t>(exponent, -100000, 100000)));
    return ResultCode(*value);
}

template<typename TFloat>
short UnscaleBinary(short* exponent, TFloat* value) {
    *exponent = 0;
    if (X87Math::isnan(*value)) return NotANumber;
    if (X87Math::isinf(*value)) return Infinite;
    if (*value == 0) return Zero;
    int unscaled = 0;
    *value = X87Math::frexp(*value, &unscaled);
    *exponent = static_cast<short>(unscaled);
    return Finite;
}

template<typename TBits, int FractionBits>
short NormalizeFraction(void* value) {
    constexpr TBits FractionMask = (TBits{1} << FractionBits) - 1;
    constexpr TBits Sign = TBits{1} << (sizeof(TBits) * CHAR_BIT - 1);
    TBits bits;
    std::memcpy(&bits, value, sizeof(bits));
    TBits fraction = bits & FractionMask;
    short exponent = 1;
    if (fraction != 0) {
        const int shift = FractionBits + 1 - static_cast<int>(std::bit_width(fraction));
        exponent = static_cast<short>(1 - shift);
        fraction = (fraction << shift) & FractionMask;
    }
    bits = (bits & Sign) | fraction;
    std::memcpy(value, &bits, sizeof(bits));
    return exponent;
}

template<typename TBits, int FractionBits, int ExponentBits>
short ScaleFieldBits(void* value, std::int64_t exponent) {
    constexpr TBits Sign = TBits{1} << (FractionBits + ExponentBits);
    constexpr TBits Hidden = TBits{1} << FractionBits;
    constexpr TBits FractionMask = Hidden - 1;
    constexpr std::int64_t Maximum = (std::int64_t{1} << ExponentBits) - 1;
    TBits bits;
    std::memcpy(&bits, value, sizeof(bits));
    const TBits sign = bits & Sign;
    TBits fraction = bits & FractionMask;
    std::int64_t field = static_cast<std::int64_t>((bits >> FractionBits) & Maximum);
    if (field == Maximum) return fraction != 0 ? NotANumber : Infinite;
    if (field == 0) {
        if (fraction == 0) return Zero;
        const int shift = FractionBits + 1 - static_cast<int>(std::bit_width(fraction));
        fraction = (fraction << shift) & FractionMask;
        field = 1 - shift;
    }
    if (exponent > 0 && Maximum - field <= exponent) {
        bits = sign | (static_cast<TBits>(Maximum) << FractionBits);
        std::memcpy(value, &bits, sizeof(bits));
        return Infinite;
    }
    if (-field < exponent) {
        bits = sign | (static_cast<TBits>(exponent + field) << FractionBits) | fraction;
        std::memcpy(value, &bits, sizeof(bits));
        return Finite;
    }
    const auto shifted = static_cast<std::int64_t>(static_cast<std::uint64_t>(exponent) + static_cast<std::uint64_t>(field - 1));
    if (shifted < -(FractionBits + 1) || shifted >= 0) {
        std::memcpy(value, &sign, sizeof(sign));
        return Zero;
    }
    const int drop = static_cast<int>(-shifted);
    const TBits significand = Hidden | fraction;
    TBits result = significand >> drop;
    const TBits lost = significand & ((TBits{1} << drop) - 1);
    const TBits half = TBits{1} << (drop - 1);
    if (lost > half || (lost == half && (result & 1) != 0)) ++result;
    bits = sign | result;
    std::memcpy(value, &bits, sizeof(bits));
    return result != 0 ? Finite : Zero;
}

template<typename TBits, int FractionBits, int ExponentBits>
short UnscaleFieldBits(short* exponent, void* value) {
    constexpr TBits Sign = TBits{1} << (FractionBits + ExponentBits);
    constexpr TBits FractionMask = (TBits{1} << FractionBits) - 1;
    constexpr int Maximum = (1 << ExponentBits) - 1;
    constexpr int Half = (1 << (ExponentBits - 1)) - 2;
    TBits bits;
    std::memcpy(&bits, value, sizeof(bits));
    TBits fraction = bits & FractionMask;
    int field = static_cast<int>((bits >> FractionBits) & Maximum);
    if (field == Maximum) {
        *exponent = 0;
        return fraction != 0 ? NotANumber : Infinite;
    }
    if (field == 0) {
        if (fraction == 0) {
            *exponent = 0;
            return Zero;
        }
        const int shift = FractionBits + 1 - static_cast<int>(std::bit_width(fraction));
        fraction = (fraction << shift) & FractionMask;
        field = 1 - shift;
    }
    bits = (bits & Sign) | (static_cast<TBits>(Half) << FractionBits) | fraction;
    std::memcpy(value, &bits, sizeof(bits));
    *exponent = static_cast<short>(field - Half);
    return Finite;
}

template<typename TFloat>
TFloat ExpUnderflow(TFloat y) { return X87Math::copysign(std::numeric_limits<TFloat>::min(), y) * std::numeric_limits<TFloat>::min(); }

template<typename TFloat>
TFloat ExpOverflow(TFloat y) { return X87Math::copysign(std::numeric_limits<TFloat>::max(), y) * std::numeric_limits<TFloat>::max(); }

template<typename TFloat>
struct ExpConstants;

template<>
struct ExpConstants<double> {
    using Bits = std::uint64_t;
    static constexpr double limit = 1842;
    static constexpr double inverseLog = 1.4426950408889634;
    static constexpr double highLog = -0.693145751953125;
    static constexpr double lowLog = -1.4286068203094173e-06;
    static constexpr double tiny = 0x1p-54;
    static constexpr double half = 0.5;
};

template<>
struct ExpConstants<float> {
    using Bits = std::uint32_t;
    static constexpr float limit = 229.0f;
    static constexpr float inverseLog = 1.4426950216293335f;
    static constexpr float highLog = -0.693145751953125f;
    static constexpr float lowLog = -1.428606765330187e-06f;
    static constexpr float tiny = 0x1p-25f;
    static constexpr float half = 0.5f;
};

template<typename TFloat>
TFloat ExpProduct(TFloat y, TFloat ratio) {
    using Bits = typename ExpConstants<TFloat>::Bits;
    constexpr Bits magnitude = std::numeric_limits<Bits>::max() >> 1;
    constexpr Bits infinity = std::bit_cast<Bits>(std::numeric_limits<TFloat>::infinity());
    constexpr Bits quiet = Bits{1} << (std::numeric_limits<TFloat>::digits - 2);
    if constexpr (sizeof(TFloat) == sizeof(float)) {
        const Bits ratioBits = std::bit_cast<Bits>(ratio);
        if ((ratioBits & magnitude) > infinity) return std::bit_cast<TFloat>(static_cast<Bits>(ratioBits | quiet));
    }
    const TFloat product = y * ratio;
    const Bits bits = std::bit_cast<Bits>(y);
    if ((bits & magnitude) > infinity) return std::bit_cast<TFloat>(static_cast<Bits>(bits | quiet));
    return product;
}

template<typename TFloat, typename TScale>
short VersionedExp(TFloat* value, TFloat y, short scale, TScale scaleBits) {
    constexpr bool single = sizeof(TFloat) == sizeof(float);
    if (y == 0) {
        *value = y;
        return 0;
    }
    TFloat x = *value;
    using Constants = ExpConstants<TFloat>;
    if (-Constants::limit > x) {
        *value = ExpUnderflow(y);
        return 0;
    }
    if (x > Constants::limit) {
        *value = ExpOverflow(y);
        return 1;
    }
    const TFloat scaled = x * Constants::inverseLog;
    const TFloat rounded = scaled + (scaled < 0 ? -Constants::half : Constants::half);
    int whole;
#if defined(__x86_64__)
    if constexpr (single) whole = _mm_cvtt_ss2si(_mm_set_ss(rounded));
    else whole = _mm_cvttsd_si32(_mm_set_sd(rounded));
#else
    whole = ConvertAsSse<int>(rounded, true);
#endif
    const TFloat count = static_cast<TFloat>(static_cast<short>(whole));
    x = X87Math::fma(count, Constants::highLog, x);
    x = X87Math::fma(count, Constants::lowLog, x);
    TFloat result = y;
    if (!(x > -Constants::tiny && Constants::tiny > x)) {
        const TFloat square = x * x;
        TFloat even;
        TFloat odd;
        if constexpr (single) {
            even = X87Math::fma(square, 12.015174865722656f, 120.18228912353516f);
            odd = x * (square + 60.09114456176758f);
        } else {
            even = X87Math::fma(square, X87Math::fma(square, 30.01511290683317, 3362.7215441655303), 30265.401893609498);
            odd = x * X87Math::fma(square, square + 420.3023598491063, 15132.700946804747);
        }
        TFloat ratio = (even + odd) / (even - odd);
        ratio += ratio;
        result = ExpProduct(y, ratio);
        whole = static_cast<int>(static_cast<unsigned>(whole) - 1u);
    }
    *value = result;
    const short code = scaleBits(value, static_cast<std::int64_t>(static_cast<short>(whole)) + scale);
    if (code == 1) {
        *value = ExpOverflow(y);
        return 1;
    }
    if (code == 0) {
        *value = ExpUnderflow(y);
        return 0;
    }
    return code;
}

template<typename TFloat>
int Compare(TFloat x, TFloat y) {
    if (x < y) return 1;
    if (x > y) return 4;
    return 2;
}

template<typename TFloat>
TFloat FusedPolynomial(TFloat x, const TFloat* table, int degree) {
    TFloat result = table[0];
    for (int index = 1; index <= degree; ++index) result = X87Math::fma(result, x, table[index]);
    return result;
}

bool NanBits(double value) { return (std::bit_cast<std::uint64_t>(value) & 0x7fffffffffffffffull) > 0x7ff0000000000000ull; }

double QuietNan(double value) { return std::bit_cast<double>(std::bit_cast<std::uint64_t>(value) | 0x0008000000000000ull); }

double OperandOrderFma(double accumulator, double x, double addend) {
    const double fused = X87Math::fma(accumulator, x, addend);
    if (!NanBits(fused)) return fused;
    if (NanBits(x)) return QuietNan(x);
    if (NanBits(accumulator)) return QuietNan(accumulator);
    if (NanBits(addend)) return QuietNan(addend);
    return std::bit_cast<double>(0xfff8000000000000ull);
}

template<typename TFloat, typename TCoefficient, typename TLogarithm>
TFloat LanczosLogGamma(TFloat x, TLogarithm logarithm, TCoefficient series, TCoefficient root) {
    static constexpr TCoefficient Coefficients[] = {
        static_cast<TCoefficient>(76.18009172947146),
        static_cast<TCoefficient>(-86.50532032941678),
        static_cast<TCoefficient>(24.01409824083091),
        static_cast<TCoefficient>(-1.23173972450155),
        static_cast<TCoefficient>(0.001208650973866179),
        static_cast<TCoefficient>(-5.395239384953e-06),
    };
    const TFloat shifted = x + static_cast<TFloat>(5.5);
    const TFloat logShifted = logarithm(shifted);
    TFloat term = x + 1;
    TFloat sum = Coefficients[0] / term + series;
    for (int index = 1; index < 6; ++index) {
        term += 1;
        sum += Coefficients[index] / term;
    }
    const TFloat half = x + static_cast<TFloat>(0.5);
    TFloat rest;
    if constexpr (sizeof(TFloat) > sizeof(double)) rest = shifted - half * logShifted;
    else rest = GuestCpu::GeneratedNan(X87Math::fma(-half, logShifted, shifted), half, logShifted, shifted);
    const TFloat logarithmOfSeries = logarithm(sum * root / x);
    return GuestCpu::GeneratedNan(logarithmOfSeries - rest, logarithmOfSeries, rest);
}

/* Adapted from FreeBSD release/9.0.0 lib/msun/src/s_fmal.c: https://github.com/freebsd/freebsd-src/blob/release/9.0.0/lib/msun/src/s_fmal.c */
struct ExtendedPair {
    X87LongDouble hi;
    X87LongDouble lo;
};

ExtendedPair AddExact(X87LongDouble a, X87LongDouble b) {
    ExtendedPair result;
    result.hi = a + b;
    const X87LongDouble shift = result.hi - a;
    result.lo = (a - (result.hi - shift)) + (b - shift);
    return result;
}

ExtendedPair MultiplyExact(X87LongDouble a, X87LongDouble b) {
    constexpr X87LongDouble Split = 0x1.00000001p32_x87;
    X87LongDouble p = a * Split;
    X87LongDouble ha = a - p;
    ha += p;
    const X87LongDouble la = a - ha;
    p = b * Split;
    X87LongDouble hb = b - p;
    hb += p;
    const X87LongDouble lb = b - hb;
    p = ha * hb;
    const X87LongDouble q = ha * lb + la * hb;
    ExtendedPair result;
    result.hi = p + q;
    result.lo = p - result.hi + q + la * lb;
    return result;
}

X87LongDouble LogNearUnitMagnitude(X87LongDouble a, X87LongDouble b) {
    constexpr X87LongDouble Epsilon = std::numeric_limits<X87LongDouble>::epsilon();
    if (a == 1.0_x87) {
        if (b <= Epsilon) return (b * 0.5_x87) * b;
        return 0.5_x87 * X87Math::log1p(b * b);
    }
    if (b < Epsilon * Epsilon) return X87Math::log(a);
    const int rounding = X87Math::fegetround();
    if (rounding != FE_TONEAREST) X87Math::fesetround(FE_TONEAREST);
    APS5_X87_VOLATILE X87LongDouble major = a, minor = b;
    const ExtendedPair xSquare = MultiplyExact(major, major);
    const ExtendedPair ySquare = MultiplyExact(minor, minor);
    const ExtendedPair norm = AddExact(xSquare.hi, ySquare.hi);
    const ExtendedPair centered = AddExact(norm.hi, -1.0_x87);
    const ExtendedPair offset = AddExact(centered.hi, centered.lo + norm.lo);
    const ExtendedPair residual = AddExact(xSquare.lo, ySquare.lo);
    const ExtendedPair high = AddExact(offset.hi, residual.hi);
    const ExtendedPair low = AddExact(offset.lo, residual.lo);
    const ExtendedPair total = AddExact(high.hi, high.lo + low.hi);
    APS5_X87_VOLATILE X87LongDouble head = total.hi, tail = low.lo + total.lo;
    if (rounding != FE_TONEAREST) X87Math::fesetround(rounding);
    return 0.5_x87 * X87Math::log1p(head + tail);
}

X87LongDouble ComplexLogMagnitude(X87LongDouble x, X87LongDouble y) {
    if (!X87Math::isfinite(x) || !X87Math::isfinite(y)) return X87Math::log(X87Math::hypot(x, y));
    const X87LongDouble ax = X87Math::fabs(x), ay = X87Math::fabs(y);
    const X87LongDouble a = std::max(ax, ay), b = std::min(ax, ay);
    if (a >= 0.5_x87 && a <= 2.0_x87) return LogNearUnitMagnitude(a, b);
    const X87LongDouble logA = X87Math::log(a);
    if (b == 0.0_x87 || X87Math::ilogb(a) - X87Math::ilogb(b) > std::numeric_limits<X87LongDouble>::digits) return logA;
    const X87LongDouble ratio = b / a;
    return logA + 0.5_x87 * X87Math::log1p(ratio * ratio);
}

X87LongDouble FmaProductDominates(X87LongDouble x, X87LongDouble y, X87LongDouble z, int rounding) {
    X87Math::feraiseexcept(FE_INEXACT);
    constexpr X87LongDouble Infinity = std::numeric_limits<X87LongDouble>::infinity();
    const auto stepped = [&](X87LongDouble toward) {
        X87Math::fenv_t environment;
        X87Math::feholdexcept(&environment);
        APS5_X87_VOLATILE X87LongDouble product = x * y;
        X87LongDouble result = product;
        if (!X87Math::fetestexcept(FE_INEXACT)) result = nextafterl_nid_postfix(result, toward);
        X87Math::feupdateenv(&environment);
        return result;
    };
    switch (rounding) {
    case FE_TONEAREST:
        return x * y;
    case FE_TOWARDZERO:
        return ((x > 0.0_x87) != (y < 0.0_x87)) != (z < 0.0_x87) ? x * y : stepped(0.0_x87);
    case FE_DOWNWARD:
        return z > 0.0_x87 ? x * y : stepped(-Infinity);
    default:
        return z < 0.0_x87 ? x * y : stepped(Infinity);
    }
}

X87LongDouble FmaFarApart(X87LongDouble x, X87LongDouble y, X87LongDouble z, int rounding) {
    X87Math::feraiseexcept(FE_INEXACT);
    if (!X87Math::isnormal(z)) X87Math::feraiseexcept(FE_UNDERFLOW);
    constexpr X87LongDouble Infinity = std::numeric_limits<X87LongDouble>::infinity();
    const bool productPositive = (x > 0.0_x87) == (y > 0.0_x87);
    switch (rounding) {
    case FE_TONEAREST:
        return z;
    case FE_TOWARDZERO:
        return productPositive == (z > 0.0_x87) ? z : nextafterl_nid_postfix(z, 0.0_x87);
    case FE_DOWNWARD:
        return productPositive ? z : nextafterl_nid_postfix(z, -Infinity);
    default:
        return productPositive ? nextafterl_nid_postfix(z, Infinity) : z;
    }
}

X87LongDouble FmaScaled(X87LongDouble xs, X87LongDouble ys, X87LongDouble zs, int spread, int rounding) {
    X87Math::fesetround(FE_TONEAREST);
    APS5_X87_VOLATILE X87LongDouble vxs = xs;
    const ExtendedPair xy = MultiplyExact(vxs, ys);
    const ExtendedPair sum = AddExact(xy.hi, zs);
    APS5_X87_VOLATILE X87LongDouble rest = sum.lo + xy.lo;
    const ExtendedBits bits = Bits(sum.hi);
    const unsigned exponent = sum.hi == 0.0_x87 ? 0x80000000u : static_cast<unsigned>((bits.signExponent & 0x7fff) - 16383);
    if (static_cast<int>(static_cast<unsigned>(spread) + exponent) > -16383) {
        APS5_X87_VOLATILE X87LongDouble high = sum.hi;
        X87Math::fesetround(rounding);
        return scalbnl_nid_postfix(high + rest, spread);
    }
    const X87LongDouble floor = scalbnl_nid_postfix(X87Math::copysign(0x1p-16382_x87, sum.hi), -spread);
    const ExtendedPair lifted = AddExact(sum.hi, floor);
    APS5_X87_VOLATILE X87LongDouble high = lifted.hi;
    APS5_X87_VOLATILE X87LongDouble low = lifted.lo + rest;
    APS5_X87_VOLATILE X87LongDouble anchor = floor;
    X87Math::fesetround(rounding);
    return scalbnl_nid_postfix((high + low) - anchor, spread);
}

}

extern "C" {

X87Complex APS5_VABI clogl_nid_postfix(X87Complex z) {
    const X87LongDouble x = X87Real(z);
    const X87LongDouble y = X87Imag(z);
    return X87MakeComplex(ComplexLogMagnitude(x, y), X87Math::atan2(y, x));
}

X87LongDouble APS5_VABI copysignl_nid_postfix(X87LongDouble x, X87LongDouble y) { return X87Math::copysign(x, y); }
X87LongDouble APS5_VABI fdiml_nid_postfix(X87LongDouble x, X87LongDouble y) {
    if (ExtendedNan(Bits(x))) return x;
    if (ExtendedNan(Bits(y))) return y;
    const APS5_X87_VOLATILE X87LongDouble difference = x - y;
    return x > y ? difference : 0.0_x87;
}

X87LongDouble APS5_VABI fmodl_nid_postfix(X87LongDouble x, X87LongDouble y) {
    if (!X87Math::isfinite(x) || y == 0.0_x87 || X87Math::isnan(y)) {
        errno = EDOM;
        return (x * y) / (x * y);
    }
    ErrnoGuard guard;
    return X87Math::fmod(x, y);
}

X87LongDouble APS5_VABI remainderl_nid_postfix(X87LongDouble x, X87LongDouble y) {
    return Remainder(x, y);
}

X87LongDouble APS5_VABI remquol_nid_postfix(X87LongDouble x, X87LongDouble y, int* quotient) {
    const bool domain = !X87Math::isnan(x) && !X87Math::isnan(y) && (X87Math::isinf(x) || y == 0.0_x87);
    int bits = 0;
    X87LongDouble result;
    {
        ErrnoGuard guard;
        result = X87Math::remquo(x, y, &bits);
    }
    if (!X87Math::isnan(result)) {
        const int low = bits < 0 ? -(-bits & 7) : (bits & 7);
        if (!GuestCopyOut_nid_no_patch(quotient, &low, sizeof(low))) throw std::invalid_argument("remquol: unwritable quotient");
    }
    if (domain) errno = EDOM;
    return result;
}

X87LongDouble APS5_VABI logbl_nid_postfix(X87LongDouble x) {
    ErrnoGuard guard;
    return X87Math::logb(x);
}

int APS5_VABI ilogbl_nid_postfix(X87LongDouble x) {
    const ExtendedBits bits = Bits(x);
    const int field = bits.signExponent & 0x7fff;
    if (field == 0x7fff) return INT_MAX;
    if (field != 0) return field - 16383;
    return bits.mantissa != 0 ? static_cast<int>(std::bit_width(bits.mantissa)) - 16446 : INT_MIN;
}

X87LongDouble APS5_VABI rintl_nid_postfix(X87LongDouble x) { return X87Math::rint(x); }
X87LongDouble APS5_VABI roundl_nid_postfix(X87LongDouble x) {
    if ((Bits(x).signExponent & 0x7fff) == 0x7fff) return x;
    const bool negative = !(x >= 0.0_x87);
    const X87LongDouble whole = floorl_nid_postfix(negative ? -x : x);
    const X87LongDouble difference = negative ? x + whole : whole - x;
    const APS5_X87_VOLATILE X87LongDouble above = 1.0_x87 + whole;
    const X87LongDouble rounded = -0.5_x87 < difference ? whole : above;
    return negative ? -rounded : rounded;
}

std::int64_t APS5_VABI lroundl_nid_postfix(X87LongDouble x) { return llroundl_nid_postfix(x); }

std::int64_t APS5_VABI lrintl_nid_postfix(X87LongDouble x) {
    ErrnoGuard guard;
    return X87Math::llrint(x);
}

long long APS5_VABI llrintl_nid_postfix(X87LongDouble x) {
    ErrnoGuard guard;
    return X87Math::llrint(x);
}

X87LongDouble APS5_VABI sqrtl_nid_postfix(X87LongDouble x) {
    const auto bits = Bits(x);
    const int field = bits.signExponent & 0x7fff;
    const bool negative = (bits.signExponent & 0x8000u) != 0 && (field != 0x7fff ? field != 0 || bits.mantissa != 0 : bits.mantissa == 0x8000000000000000ull);
    if (negative) {
        X87Math::fenv_t environment;
        X87Math::fegetenv(&environment);
        const X87LongDouble result = X87Math::sqrt(x);
        X87Math::fesetenv(&environment);
        X87Math::feraiseexcept(FE_INVALID);
        errno = EDOM;
        return result;
    }
    return X87Math::sqrt(x);
}

/* Adapted from FreeBSD release/11.4.0 lib/msun/src/s_modfl.c: https://github.com/freebsd/freebsd-src/blob/release/11.4.0/lib/msun/src/s_modfl.c */
X87LongDouble APS5_VABI modfl_nid_postfix(X87LongDouble x, X87LongDouble* integral) {
    const ExtendedBits bits = Bits(x);
    const int exponent = (bits.signExponent & 0x7fff) - 16383;
    const X87LongDouble zero = JoinExtended(0, static_cast<std::uint16_t>(bits.signExponent & 0x8000));
    X87LongDouble whole = x;
    X87LongDouble fraction = zero;
    if (exponent < 0) {
        whole = zero;
        fraction = x;
    } else if (exponent >= 63) {
        if (x != x) fraction = x;
    } else if (const std::uint64_t mask = (std::uint64_t{1} << (63 - exponent)) - 1; (bits.mantissa & mask) != 0) {
        whole = JoinExtended(bits.mantissa & ~mask, bits.signExponent);
        fraction = x - whole;
    }
    if (!GuestCopyOut_nid_no_patch(integral, &whole, sizeof(whole))) throw std::invalid_argument("modfl: unwritable integral");
    return fraction;
}
X87LongDouble APS5_VABI nanl_nid_postfix(const char*) { return std::numeric_limits<X87LongDouble>::quiet_NaN(); }

X87LongDouble APS5_VABI scalblnl_nid_postfix(X87LongDouble x, std::int64_t exponent) {
    ErrnoGuard guard;
    return X87Math::scalbn(x, static_cast<int>(exponent));
}

X87LongDouble APS5_VABI fmal_nid_postfix(X87LongDouble x, X87LongDouble y, X87LongDouble z) {
    if (x == 0.0_x87 || y == 0.0_x87) return x * y + z;
    if (z == 0.0_x87) return x * y;
    if (!X87Math::isfinite(x) || !X87Math::isfinite(y)) return x * y + z;
    if (!X87Math::isfinite(z)) return z;
    int xExponent = 0, yExponent = 0, zExponent = 0;
    const X87LongDouble xs = X87Math::frexp(x, &xExponent);
    const X87LongDouble ys = X87Math::frexp(y, &yExponent);
    const X87LongDouble zs = X87Math::frexp(z, &zExponent);
    const int rounding = X87Math::fegetround();
    const int spread = xExponent + yExponent - zExponent;
    if (spread > std::numeric_limits<X87LongDouble>::digits * 2) return FmaProductDominates(x, y, z, rounding);
    if (spread < -std::numeric_limits<X87LongDouble>::digits) return FmaFarApart(x, y, z, rounding);
    return FmaScaled(xs, ys, scalbnl_nid_postfix(zs, -spread), xExponent + yExponent, rounding);
}

double APS5_VABI rint_nid_postfix(double x) { return X87Math::isnan(x) ? x + x : X87Math::rint(x); }
float APS5_VABI rintf_nid_postfix(float x) { return X87Math::isnan(x) ? x + x : X87Math::rint(x); }
float APS5_VABI nearbyintf_nid_postfix(float x) { return X87Math::isnan(x) ? x + x : X87Math::rintf(x); }
double APS5_VABI nearbyint_nid_postfix(double x) { return X87Math::isnan(x) ? x + x : X87Math::rint(x); }

#if defined(__x86_64__)
std::int64_t APS5_VABI lrint_nid_postfix(double x) { return _mm_cvtsd_si64(_mm_set_sd(x)); }

std::int64_t APS5_VABI lrintf_nid_postfix(float x) { return _mm_cvtss_si64(_mm_set_ss(x)); }

long long APS5_VABI llrint_nid_postfix(double x) { return _mm_cvtsd_si64(_mm_set_sd(x)); }

long long APS5_VABI llrintf_nid_postfix(float x) { return _mm_cvtss_si64(_mm_set_ss(x)); }
#else
std::int64_t APS5_VABI lrint_nid_postfix(double x) { return ConvertAsSse<std::int64_t>(x, false); }

std::int64_t APS5_VABI lrintf_nid_postfix(float x) { return ConvertAsSse<std::int64_t>(x, false); }

long long APS5_VABI llrint_nid_postfix(double x) { return ConvertAsSse<long long>(x, false); }

long long APS5_VABI llrintf_nid_postfix(float x) { return ConvertAsSse<long long>(x, false); }
#endif

double APS5_VABI drem_nid_postfix(double x, double y) {
    return Remainder(x, y);
}

float APS5_VABI dremf_nid_postfix(float x, float y) {
    return Remainder(x, y);
}

double APS5_VABI scalbln_nid_postfix(double x, std::int64_t exponent) {
    ErrnoGuard guard;
    return X87Math::scalbn(x, Exponent(exponent));
}

float APS5_VABI scalblnf_nid_postfix(float x, std::int64_t exponent) {
    ErrnoGuard guard;
    return X87Math::scalbn(x, Exponent(exponent));
}

double APS5_VABI scalb_nid_postfix(double x, double exponent) {
    ErrnoGuard guard;
    if (X87Math::isnan(x) || X87Math::isnan(exponent)) return x * exponent;
    if (X87Math::isinf(exponent)) return exponent > 0 ? x * exponent : x / -exponent;
    if (X87Math::rint(exponent) != exponent) return GuestCpu::GeneratedNan((exponent - exponent) / (exponent - exponent), exponent);
    if (exponent > 65000.0) return X87Math::scalbn(x, 65000);
    if (exponent < -65000.0) return X87Math::scalbn(x, -65000);
    return X87Math::scalbn(x, static_cast<int>(exponent));
}

float APS5_VABI scalbf_nid_postfix(float x, float exponent) {
    ErrnoGuard guard;
    if (X87Math::isnan(x) || X87Math::isnan(exponent)) return x * exponent;
    if (X87Math::isinf(exponent)) return exponent > 0 ? x * exponent : x / -exponent;
    if (X87Math::rint(exponent) != exponent) return GuestCpu::GeneratedNan((exponent - exponent) / (exponent - exponent), exponent);
    if (exponent > 65000.0f) return X87Math::scalbn(x, 65000);
    if (exponent < -65000.0f) return X87Math::scalbn(x, -65000);
    return X87Math::scalbn(x, static_cast<int>(exponent));
}

int APS5_VABI finite_nid_postfix(double x) { return X87Math::isfinite(x) ? 1 : 0; }
int APS5_VABI finitef_nid_postfix(float x) { return X87Math::isfinite(x) ? 1 : 0; }

int APS5_VABI __fpclassifyl_nid_postfix(X87LongDouble x) {
    const ExtendedBits bits = Bits(x);
    const int exponent = bits.signExponent & 0x7fff;
    if (exponent == 0) return bits.mantissa != 0 ? Denormal : Zero;
    return exponent != 0x7fff ? Finite : TestExtended(bits);
}
int APS5_VABI __isinfl_nid_postfix(X87LongDouble x) { return TestExtended(Bits(x)) == Infinite ? 1 : 0; }
int APS5_VABI __isnanl_nid_postfix(X87LongDouble x) { return TestExtended(Bits(x)) == NotANumber ? 1 : 0; }

int APS5_VABI __isnormall_nid_postfix(X87LongDouble x) {
    const int exponent = Bits(x).signExponent & 0x7fff;
    return exponent != 0 && exponent != 0x7fff ? 1 : 0;
}

short APS5_VABI _LDtest_nid_postfix(const X87LongDouble* value) {
    return TestExtended(Bits(LoadGuestExtended(value, "_LDtest: unreadable value")));
}

}

namespace {

short ExtendedExp(X87LongDouble* value, X87LongDouble y, std::int64_t offset) {
    offset = std::clamp<std::int64_t>(offset, -200000, 200000);
    const X87LongDouble x = *value;
    const short xKind = TestExtended(Bits(x));
    const short yKind = (X87Math::isnan(y) ? NotANumber : X87Math::isinf(y) ? Infinite : (y == 0.0_x87 ? Zero : TestExtended(Bits(y))));
    if (xKind == NotANumber) return NotANumber;
    if (yKind == NotANumber) {
        *value = y;
        return NotANumber;
    }
    if (xKind == Infinite) {
        if (x > 0.0_x87) {
            if (yKind == Zero) {
                *value = std::numeric_limits<X87LongDouble>::quiet_NaN();
                RaiseLibcError(FE_INVALID);
                return NotANumber;
            }
            if (yKind == Infinite) *value = y;
            else *value = X87Math::copysign(std::numeric_limits<X87LongDouble>::infinity(), y);
            return Infinite;
        }
        if (yKind == Infinite) {
            *value = std::numeric_limits<X87LongDouble>::quiet_NaN();
            RaiseLibcError(FE_INVALID);
            return NotANumber;
        }
        *value = X87Math::copysign(0.0_x87, y);
        return Zero;
    }
    if (yKind == Zero) {
        *value = y;
        return Zero;
    }
    if (yKind == Infinite) {
        *value = y;
        return Infinite;
    }
    if (xKind == Zero) {
        if (offset == 0) {
            *value = y;
            return Finite;
        }
        X87LongDouble result = y;
        X87Math::fexcept_t entryFlags;
        X87Math::fegetexceptflag(&entryFlags, FE_ALL_EXCEPT);
        const int entryErrno = errno;
        const short resultKind = ScaleExtended(result, offset);
        *value = result;
        if (resultKind == Infinite) {
            RaiseLibcError(FE_OVERFLOW);
            return Infinite;
        }
        if (resultKind == Zero) {
            RaiseLibcError(FE_UNDERFLOW);
            return Zero;
        }
        if (resultKind == Denormal) {
            const int raised = X87Math::fetestexcept(FE_ALL_EXCEPT);
            X87Math::fesetexceptflag(&entryFlags, FE_ALL_EXCEPT);
            errno = entryErrno;
            if ((raised & FE_INEXACT) != 0) X87Math::feraiseexcept(FE_INEXACT);
            return Finite;
        }
        return resultKind;
    }
    if (offset == 0 && x == 1.0_x87 && y == 1.0_x87) {
        *value = 0xa.df85458a2bb4a9bp-2_x87;
        return Finite;
    }
    X87LongDouble result = x;
    const short resultKind = ExpScaled(result, offset, y);
    *value = result;
    return resultKind;
}

}

extern "C" {

short APS5_VABI _LExp_nid_postfix(X87LongDouble* value, X87LongDouble y, std::int64_t offset) {
    if (value == nullptr) throw std::invalid_argument("_LExp: null value");
    X87LongDouble host = LoadGuestExtended(value, "_LExp: unreadable value");
    const bool stores = TestExtended(Bits(host)) != NotANumber;
    const short kind = ExtendedExp(&host, y, offset);
    if (stores) StoreGuestExtended(value, host, "_LExp: unwritable value");
    return kind;
}

X87LongDouble APS5_VABI expl_nid_postfix(X87LongDouble x) {
    const short kind = TestExtended(Bits(x));
    if (kind == Zero) return 1.0_x87;
    if (kind == Infinite) return X87Math::signbit(x) ? 0.0_x87 : x;
    if (kind != NotANumber) ExtendedExp(&x, 1.0_x87, 0);
    return x;
}

X87LongDouble APS5_VABI expm1l_nid_postfix(X87LongDouble x) {
    static constexpr X87LongDouble Numerator[] = {0xd604ba2248d1f283p-87_x87, 0x8c644368eb68debap-81_x87, 0xa5fd526b77ad1728p-76_x87, 0x839385147e87dc88p-73_x87,
                                                0xf148c91f229b672ep-69_x87, 0x87add5d3a52caaf7p-68_x87, 0xec187027092759ecp-64_x87};
    static constexpr X87LongDouble Denominator[] = {0xd3d1dbe234e341eap-84_x87, -0x9c869fafd283aadfp-78_x87, 0xd990d690d0ca448bp-74_x87, -0xb39c668b5bbb81c0p-70_x87,
                                                  0xb7cc5cece575eafdp-67_x87, -0xdb22b56c9481c48ep-65_x87, 0xec187027092759ecp-64_x87};
    constexpr X87LongDouble Tiny = 0x1p-66_x87;
    constexpr X87LongDouble Ln2 = 0xb17217f7d1cf79acp-64_x87;
    constexpr X87LongDouble Ln1Point5 = 0xcf991f65fcc25f96p-65_x87;
    constexpr X87LongDouble Ln3 = 0x8c9f53d5681854bbp-63_x87;
    constexpr X87LongDouble Ln5 = 0xce020fbf6c699b58p-63_x87;
    const auto ratio = [](X87LongDouble reduced) {
        X87LongDouble top = Numerator[0];
        X87LongDouble bottom = Denominator[0];
        for (int index = 1; index < 7; ++index) {
            top = top * reduced + Numerator[index];
            bottom = bottom * reduced + Denominator[index];
        }
        return top * reduced / bottom;
    };
    const short kind = TestExtended(Bits(x));
    if (kind == Infinite) return X87Math::signbit(x) ? -1.0_x87 : x;
    if (kind != Finite) return x;
    if (!(x < -Tiny) && !(Tiny < x)) return x;
    if (-Ln2 > x || !(Ln5 > x)) return expl_nid_postfix(x) + -1.0_x87;
    if (Ln1Point5 > x) return ratio(x);
    if (Ln3 > x) {
        const X87LongDouble half = ratio(x + -Ln2);
        return half + half + 1.0_x87;
    }
    return ratio(x + -(Ln2 + Ln2)) * 4.0_x87 + 3.0_x87;
}
int APS5_VABI _Dclass_nid_postfix(double x) { return TestFloat(x); }
int APS5_VABI _FDclass_nid_postfix(float x) { return TestFloat(x); }
int APS5_VABI _LDclass_nid_postfix(X87LongDouble x) { return TestExtended(Bits(x)); }
short APS5_VABI _LDsign_nid_postfix(X87LongDouble x) { return static_cast<short>(Bits(x).signExponent & 0x8000); }

short APS5_VABI _Dint_nid_postfix(double* value, short scale) { return DropFraction<std::uint64_t, 52, 11>(value, scale); }
short APS5_VABI _FDint_nid_postfix(float* value, short scale) { return DropFraction<std::uint32_t, 23, 8>(value, scale); }

}

namespace {

using LibcDetail::ExtendedStep;
using LibcDetail::ScaleExtendedBits;
using LibcDetail::TruncateExtended;
using LibcDetail::UnscaleExtended;

using PowerLogarithm = std::array<X87LongDouble, 3>;

const std::array<PowerLogarithm, 257>& PowerLogarithms() {
    static const std::array<PowerLogarithm, 257> table = [] {
        std::array<PowerLogarithm, 257> built{};
        for (int index = 0; index <= 256; ++index) {
            unsigned __int128 scaled = 0;
            if (index == 0) {
                scaled = static_cast<unsigned __int128>(1) << 95;
            } else if (index != 256) {
                unsigned __int128 value = static_cast<unsigned __int128>(256 + index) << 118;
                unsigned __int128 digits = 0;
                for (int digit = 0; digit < 95; ++digit) {
                    const auto high = static_cast<std::uint64_t>(value >> 64);
                    const auto low = static_cast<std::uint64_t>(value);
                    value = ((static_cast<unsigned __int128>(high) * high) << 2) + ((static_cast<unsigned __int128>(high) * low) >> 61) +
                            ((static_cast<unsigned __int128>(low) * low) >> 126);
                    digits <<= 1;
                    if ((value >> 127) != 0) {
                        digits |= 1;
                        value >>= 1;
                    }
                }
                scaled = (static_cast<unsigned __int128>(1) << 95) - digits - 1;
            }
            for (int part = 0; part < 3; ++part) {
                const std::uint64_t piece = static_cast<std::uint32_t>(scaled >> (64 - 32 * part));
                const int shift = std::countl_zero(piece);
                built[index][part] = piece == 0 ? JoinExtended(0, 0x8000) : JoinExtended(piece << shift, static_cast<std::uint16_t>(0x8000 | (0x3fff + 32 - shift - 32 * part)));
            }
        }
        return built;
    }();
    return table;
}

void StorePowerScale(short* scale, short value) {
    if (scale == nullptr) return;
    if (!GuestCopyOut_nid_no_patch(scale, &value, sizeof(value))) throw std::invalid_argument("_LPow: unwritable exponent");
}

X87LongDouble PowerExtended(X87LongDouble x, X87LongDouble y, short* scale) {
    static constexpr X87LongDouble Log2EParts[] = {0xb8aa3b29p-31_x87, 0xb82fe176p-64_x87, 0xbe87fed0p-95_x87, 0xd23a7d10p-128_x87};
    constexpr X87LongDouble SquareRootOfHalf = 0xb504f333f9de6484p-64_x87;
    constexpr X87LongDouble Log2E = 0xb8aa3b295c17f0bcp-63_x87;
    constexpr X87LongDouble Ln2 = 0xb17217f7d1cf79acp-64_x87;
    const X87LongDouble infinity = std::numeric_limits<X87LongDouble>::infinity();
    const auto negative = [](X87LongDouble value) { return (Bits(value).signExponent & 0x8000) != 0; };
    if (y == 1.0_x87) return x;
    X87LongDouble fraction = x;
    X87LongDouble whole = y;
    short exponent = 0;
    const short xKind = UnscaleExtended(exponent, fraction).code;
    const short yKind = TruncateExtended(whole, 0).code;
    const auto odd = [&whole] { return TruncateExtended(whole, -1).code < 0; };
    StorePowerScale(scale, 0);
    if (yKind == Zero && y == 0.0_x87) return 1.0_x87;
    if (xKind < 0 && exponent == 1 && (fraction == 0.5_x87 || (yKind == Infinite && fraction == -0.5_x87))) return 1.0_x87;
    if (!(xKind < 0 && yKind <= 0)) {
        if (xKind == NotANumber) return fraction;
        if (yKind == NotANumber) return y;
        if (xKind == Infinite) {
            if (!negative(fraction)) return negative(y) ? 0.0_x87 : infinity;
            if (negative(y)) return yKind == Zero && odd() ? -0.0_x87 : 0.0_x87;
            return yKind == Zero && odd() ? -infinity : infinity;
        }
        if (yKind == Infinite) return negative(y) == (exponent <= 0) ? infinity : 0.0_x87;
        if (negative(y)) {
            _Feraise_nid_postfix(0x04);
            return yKind == Zero && odd() && negative(fraction) ? -infinity : infinity;
        }
        return yKind == Zero && odd() && negative(fraction) ? -0.0_x87 : 0.0_x87;
    }
    if (negative(fraction) && yKind < 0) {
        _Feraise_nid_postfix(0x01);
        return std::numeric_limits<X87LongDouble>::quiet_NaN();
    }
    bool negate = false;
    if (!(fraction > 0.0_x87)) {
        fraction = -fraction;
        negate = TruncateExtended(whole, -1).code != 0;
    }
    const std::array<PowerLogarithm, 257>& logarithms = PowerLogarithms();
    X87LongDouble base = fraction;
    X87LongDouble centre = 1.0_x87;
    int index = 0;
    if (exponent == 1 && SquareRootOfHalf > fraction) {
        base = fraction + fraction;
    } else {
        index = static_cast<int>(fraction * 512.0_x87 + 0.5_x87) - 256;
        centre = 0.5_x87 + static_cast<X87LongDouble>(index) * 0x1p-9_x87;
    }
    const X87LongDouble offset = base - centre;
    const X87LongDouble ratio = offset / (base + centre);
    const X87LongDouble square = ratio * ratio;
    X87LongDouble series = LibcDetail::LogPolynomial[0];
    for (std::size_t term = 1; term < std::size(LibcDetail::LogPolynomial); ++term) series = series * square + LibcDetail::LogPolynomial[term];
    const X87LongDouble gap = 1.0_x87 - centre;
    const X87LongDouble correction = (series * square - offset) + (gap + gap);
    const X87LongDouble scaledCorrection = correction * ratio;
    const X87LongDouble logarithm = scaledCorrection + offset;
    const X87LongDouble leading = logarithms[index][0] + static_cast<X87LongDouble>(exponent);
    const X87LongDouble product = (Log2E * logarithm + leading) * y;
    X87LongDouble result;
    std::int64_t shift = 0;
    if (-32768.0_x87 > product) {
        _Feraise_nid_postfix(0x10);
        return negate ? -0.0_x87 : 0.0_x87;
    }
    if (product >= -16.0_x87 && 16.0_x87 >= product && y > -40.0_x87 && 40.0_x87 > y) {
        shift = static_cast<std::int64_t>(product + (0.0_x87 > product ? -0.5_x87 : 0.5_x87));
        const X87LongDouble scaled = logarithm * y;
        const X87LongDouble tail = (logarithms[index][1] + logarithms[index][2]) * y * Ln2 + scaled;
        result = (y * leading - static_cast<X87LongDouble>(shift)) * Ln2 + tail;
    } else if (product > 32768.0_x87) {
        _Feraise_nid_postfix(0x08);
        return negate ? -infinity : infinity;
    } else {
        std::array<X87LongDouble, 4> sum{}, factor{}, total{}, term{};
        std::array<X87LongDouble, 2> low{};
        LibcDetail::SetWide(sum.data(), 4, offset);
        LibcDetail::SetWide(low.data(), 2, scaledCorrection);
        LibcDetail::AddWide(sum.data(), 4, low.data(), 2);
        if (sum[0] == 0.0_x87) {
            LibcDetail::SetWide(total.data(), 4, 0.0_x87);
        } else {
            std::copy_n(Log2EParts, 4, total.begin());
            LibcDetail::MultiplyHalf(total.data(), 4, sum[0]);
            for (int part = 1; part < 4 && sum[part] != 0.0_x87; ++part) {
                std::copy_n(Log2EParts, 4, term.begin());
                LibcDetail::MultiplyHalf(term.data(), 4, sum[part]);
                LibcDetail::AddWide(total.data(), 4, term.data(), 4);
            }
        }
        LibcDetail::AddWide(total.data(), 4, logarithms[index].data(), 3);
        LibcDetail::AddHalf(total.data(), 4, static_cast<X87LongDouble>(exponent));
        LibcDetail::SetWide(factor.data(), 2, y);
        std::array<X87LongDouble, 4> scaled = total;
        LibcDetail::MultiplyHalf(scaled.data(), 4, factor[0]);
        if (factor[1] != 0.0_x87) {
            term = total;
            LibcDetail::MultiplyHalf(term.data(), 4, factor[1]);
            LibcDetail::AddWide(scaled.data(), 4, term.data(), 4);
        }
        X87LongDouble integral = scaled[0];
        if (scaled[0] != 0.0_x87 && scaled[1] != 0.0_x87) integral = (scaled[1] + scaled[2]) + scaled[0];
        TruncateExtended(integral, 0);
        LibcDetail::AddHalf(scaled.data(), 4, -integral);
        result = LibcDetail::GetWide<X87LongDouble>(scaled.data(), 4) * Ln2;
        shift = static_cast<std::int64_t>(integral);
    }
    if (scale != nullptr) {
        StorePowerScale(scale, static_cast<short>(static_cast<std::uint16_t>(shift)));
        shift = 0;
    }
    const short state = ExtendedExp(&result, 1.0_x87, shift);
    if (state == Zero || (state == Infinite && 0.0_x87 > result)) {
        result = 0.0_x87;
        _Feraise_nid_postfix(0x10);
    } else if (state == Infinite) {
        result = infinity;
        _Feraise_nid_postfix(0x08);
    }
    return negate ? -result : result;
}

}

extern "C" {

short APS5_VABI _LDint_nid_postfix(X87LongDouble* value, short scale) {
    X87LongDouble host = LoadGuestExtended(value, "_LDint: unreadable value");
    const ExtendedStep step = TruncateExtended(host, scale);
    if (step.stored) StoreGuestExtended(value, host, "_LDint: unwritable value");
    return step.code;
}

X87LongDouble APS5_VABI powl_nid_postfix(X87LongDouble base, X87LongDouble exp) { return PowerExtended(base, exp, nullptr); }

X87LongDouble PowerScaled_nid_no_patch(X87LongDouble base, X87LongDouble exp, short* scale) { return PowerExtended(base, exp, scale); }

short APS5_VABI _Dscale_nid_postfix(double* value, std::int64_t exponent) { return ScaleBinary(value, exponent); }
short APS5_VABI _FDscale_nid_postfix(float* value, std::int64_t exponent) { return ScaleBinary(value, exponent); }

short APS5_VABI _LDscale_nid_postfix(X87LongDouble* value, std::int64_t exponent) {
    X87LongDouble host = LoadGuestExtended(value, "_LDscale: unreadable value");
    const ExtendedStep step = ScaleExtendedBits(host, exponent);
    if (step.stored) StoreGuestExtended(value, host, "_LDscale: unwritable value");
    return step.code;
}

short APS5_VABI _Dunscale_nid_postfix(short* exponent, double* value) { return UnscaleBinary(exponent, value); }
short APS5_VABI _FDunscale_nid_postfix(short* exponent, float* value) { return UnscaleBinary(exponent, value); }

short APS5_VABI _LDunscale_nid_postfix(short* exponent, X87LongDouble* value) {
    X87LongDouble host = LoadGuestExtended(value, "_LDunscale: unreadable value");
    short scaled = 0;
    const ExtendedStep step = UnscaleExtended(scaled, host);
    if (!GuestCopyOut_nid_no_patch(exponent, &scaled, sizeof(scaled))) throw std::invalid_argument("_LDunscale: unwritable exponent");
    if (step.stored) StoreGuestExtended(value, host, "_LDunscale: unwritable value");
    return step.code;
}

short APS5_VABI _ZNSt8__sce_v27_DscaleEPdl_nid_postfix(double* value, std::int64_t exponent) { return ScaleFieldBits<std::uint64_t, 52, 11>(value, exponent); }
short APS5_VABI _ZNSt8__sce_v28_FDscaleEPfl_nid_postfix(float* value, std::int64_t exponent) { return ScaleFieldBits<std::uint32_t, 23, 8>(value, exponent); }
short APS5_VABI _ZNSt8__sce_v28_LDscaleEPel_nid_postfix(double* value, std::int64_t exponent) { return ScaleFieldBits<std::uint64_t, 52, 11>(value, exponent); }
short APS5_VABI _ZNSt8__sce_v29_DunscaleEPsPd_nid_postfix(short* exponent, double* value) { return UnscaleFieldBits<std::uint64_t, 52, 11>(exponent, value); }
short APS5_VABI _ZNSt8__sce_v210_FDunscaleEPsPf_nid_postfix(short* exponent, float* value) { return UnscaleFieldBits<std::uint32_t, 23, 8>(exponent, value); }
short APS5_VABI _ZNSt8__sce_v210_LDunscaleEPsPe_nid_postfix(short* exponent, double* value) { return UnscaleFieldBits<std::uint64_t, 52, 11>(exponent, value); }
short APS5_VABI _ZNSt8__sce_v24_ExpEPdds_nid_postfix(double* value, double y, short scale) {
    return VersionedExp(value, y, scale, _ZNSt8__sce_v27_DscaleEPdl_nid_postfix);
}
short APS5_VABI _ZNSt8__sce_v25_FExpEPffs_nid_postfix(float* value, float y, short scale) {
    return VersionedExp(value, y, scale, _ZNSt8__sce_v28_FDscaleEPfl_nid_postfix);
}

short APS5_VABI _Dnorm_nid_postfix(std::uint16_t* words) { return NormalizeFraction<std::uint64_t, 52>(words); }
short APS5_VABI _FDnorm_nid_postfix(std::uint16_t* words) { return NormalizeFraction<std::uint32_t, 23>(words); }

short APS5_VABI _LDnorm_nid_postfix(std::uint16_t* words) {
    std::uint64_t mantissa;
    if (!GuestCopyIn_nid_no_patch(&mantissa, words, sizeof(mantissa))) throw std::invalid_argument("_LDnorm: unreadable significand");
    if (mantissa == 0) throw std::invalid_argument("_LDnorm: a zero significand never returns on the console");
    const int shift = std::countl_zero(mantissa);
    mantissa <<= shift;
    if (!GuestCopyOut_nid_no_patch(words, &mantissa, sizeof(mantissa))) throw std::invalid_argument("_LDnorm: unwritable significand");
    return static_cast<short>(-shift);
}

short APS5_VABI _ZNSt8__sce_v26_DtestEPd_nid_postfix(double* value) { return _Dtest_nid_postfix(value); }
short APS5_VABI _ZNSt8__sce_v27_FDtestEPf_nid_postfix(float* value) { return _FDtest_nid_postfix(value); }
short APS5_VABI _ZNSt8__sce_v27_LDtestEPe_nid_postfix(double* value) { return _Dtest_nid_postfix(value); }
std::uint16_t* APS5_VABI _ZNSt8__sce_v25_PmswEPd_nid_postfix(double* value) { return reinterpret_cast<std::uint16_t*>(value) + 3; }
std::uint16_t* APS5_VABI _ZNSt8__sce_v26_FPmswEPf_nid_postfix(float* value) { return reinterpret_cast<std::uint16_t*>(value) + 1; }
std::uint16_t* APS5_VABI _ZNSt8__sce_v26_LPmswEPe_nid_postfix(double* value) { return reinterpret_cast<std::uint16_t*>(value) + 3; }
short APS5_VABI _ZNSt8__sce_v25_DintEPds_nid_postfix(double* value, short scale) { return _Dint_nid_postfix(value, scale); }
short APS5_VABI _ZNSt8__sce_v26_FDintEPfs_nid_postfix(float* value, short scale) { return _FDint_nid_postfix(value, scale); }
short APS5_VABI _ZNSt8__sce_v26_LDintEPes_nid_postfix(double* value, short scale) { return _Dint_nid_postfix(value, scale); }
short APS5_VABI _ZNSt8__sce_v26_DnormEPNS_5_DvalE_nid_postfix(std::uint16_t* words) { return _Dnorm_nid_postfix(words); }
short APS5_VABI _ZNSt8__sce_v27_FDnormEPNS_5_FvalE_nid_postfix(std::uint16_t* words) { return _FDnorm_nid_postfix(words); }

int APS5_VABI _Fpcomp_nid_postfix(double x, double y) { return X87Math::isnan(x) || X87Math::isnan(y) ? 0 : Compare(x, y); }
int APS5_VABI _FFpcomp_nid_postfix(float x, float y) { return X87Math::isnan(x) || X87Math::isnan(y) ? 0 : Compare(x, y); }
int APS5_VABI _LFpcomp_nid_postfix(X87LongDouble x, X87LongDouble y) { return ExtendedNan(Bits(x)) || ExtendedNan(Bits(y)) ? 0 : Compare(x, y); }

double APS5_VABI _Poly_nid_postfix(double x, const double* table, int degree) { return FusedPolynomial(x, table, degree); }
float APS5_VABI _FPoly_nid_postfix(float x, const float* table, int degree) { return FusedPolynomial(x, table, degree); }

X87LongDouble APS5_VABI _LPoly_nid_postfix(X87LongDouble x, const X87LongDouble* table, int degree) {
    return EvaluateGuestPolynomial(table, degree, "_LPoly: unreadable coefficient table", [x](X87LongDouble result, X87LongDouble coefficient) {
        result *= x;
        result += coefficient;
        return result;
    });
}

double APS5_VABI _ZNSt8__sce_v25_PolyEdPKdi_nid_postfix(double x, const double* table, int degree) {
    return EvaluateGuestPolynomial(table, degree, "_Poly: unreadable coefficient table", [x](double result, double coefficient) {
        return OperandOrderFma(result, x, coefficient);
    });
}
float APS5_VABI _ZNSt8__sce_v28_XLgammaEf_nid_postfix(float x) { return LanczosLogGamma<float, float>(x, logf_nid_postfix, 1.0f, 2.5066282746310007f); }
double APS5_VABI _ZNSt8__sce_v28_XLgammaEd_nid_postfix(double x) { return LanczosLogGamma<double, double>(x, log_nid_postfix, 1.000000000190015, 2.5066282746310007); }

X87LongDouble APS5_VABI _ZNSt8__sce_v28_XLgammaEe_nid_postfix(X87LongDouble x) {
    return LanczosLogGamma<X87LongDouble, double>(x, logl_nid_postfix, 1.000000000190015, 2.5066282746310007);
}

}
