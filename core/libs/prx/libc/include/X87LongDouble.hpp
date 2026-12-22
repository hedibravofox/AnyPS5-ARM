#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_X87LONGDOUBLE_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_X87LONGDOUBLE_HPP

#include <bit>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>

#if defined(__aarch64__)

#include "prx/libc/include/GuestCpu.hpp"

#define APS5_X87_VOLATILE

#define SOFTFLOAT_FAST_INT64
#define LITTLEENDIAN 1
#define THREAD_LOCAL __thread
extern "C" {
#include "softfloat.h"
}
#undef THREAD_LOCAL
#undef LITTLEENDIAN
#undef SOFTFLOAT_FAST_INT64

class alignas(16) X87LongDouble {
private:
    explicit X87LongDouble(const extFloat80_t bits) : mantissa(bits.signif), signExponent(bits.signExp) {}

    static float64_t Float64(const double value) {
        float64_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        return bits;
    }
    static float32_t Float32(const float value) {
        float32_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        return bits;
    }

    static constexpr X87LongDouble FromUnsigned(const std::uint64_t value) {
        if (value == 0) return X87LongDouble();
        int shift = 0;
        while (((value << shift) & 0x8000000000000000ull) == 0) ++shift;
        return X87LongDouble(value << shift, static_cast<std::uint16_t>(0x3fff + 63 - shift), nullptr);
    }
    static constexpr X87LongDouble FromSigned(const std::int64_t value) {
        if (value >= 0) return FromUnsigned(static_cast<std::uint64_t>(value));
        const auto magnitude = FromUnsigned(0 - static_cast<std::uint64_t>(value));
        return X87LongDouble(magnitude.mantissa, static_cast<std::uint16_t>(magnitude.signExponent | 0x8000u), nullptr);
    }

    template<typename Operation>
    static extFloat80_t Convert(const Operation operation) {
        Prepare();
        const auto bits = operation();
        Publish();
        return bits;
    }
    template<typename Operation>
    static auto Rounded(const Operation operation) {
        Prepare();
        const auto value = operation();
        Publish();
        return value;
    }
    template<typename Operation>
    static auto Raised(const Operation operation) {
        Prepare();
        const auto value = operation();
        Publish();
        return value;
    }
    template<typename Operation>
    static X87LongDouble Arithmetic(const X87LongDouble left, const X87LongDouble right, const Operation operation) {
        if (left.IsUnsupported() || right.IsUnsupported()) return Indefinite();
        Prepare();
        const auto bits = operation(left.Bits(), right.Bits());
        Publish(left.IsDenormal() || right.IsDenormal());
        return X87LongDouble(bits);
    }
    template<typename Operation>
    static bool Compared(const X87LongDouble left, const X87LongDouble right, const Operation operation) {
        if (left.IsUnsupported() || right.IsUnsupported()) {
            RaiseInvalid();
            return false;
        }
        Prepare();
        const bool result = operation(left.Bits(), right.Bits());
        Publish(left.IsDenormal() || right.IsDenormal());
        return result;
    }

    struct ConstantParts {
        bool negative;
        int exponent;
        std::uint64_t significand;
    };

    static constexpr bool ConstantSpecial(const X87LongDouble value) { return (value.signExponent & 0x7fffu) == 0x7fffu; }

    static constexpr ConstantParts ConstantUnpack(const X87LongDouble value) {
        if (ConstantSpecial(value)) throw "an x87 constant expression has an infinite or NaN operand";
        int exponent = (value.signExponent & 0x7fff) == 0 ? 1 : (value.signExponent & 0x7fff);
        std::uint64_t significand = value.mantissa;
        while ((significand >> 63) == 0) {
            significand <<= 1;
            --exponent;
        }
        return {(value.signExponent & 0x8000u) != 0, exponent - 0x3fff, significand};
    }

    static constexpr X87LongDouble ConstantPack(const bool negative, int exponent, unsigned __int128 significand, bool sticky) {
        if (significand == 0) {
            if (sticky) throw "an x87 constant expression lost all its bits";
            return X87LongDouble(0, negative ? 0x8000u : 0, nullptr);
        }
        while ((significand >> 127) == 0) {
            significand <<= 1;
            --exponent;
        }
        auto high = static_cast<std::uint64_t>(significand >> 64);
        const auto low = static_cast<std::uint64_t>(significand);
        const bool half = (low >> 63) != 0;
        const bool rest = sticky || (low << 1) != 0;
        if (half && (rest || (high & 1u) != 0)) {
            ++high;
            if (high == 0) {
                high = 0x8000000000000000ull;
                ++exponent;
            }
        }
        const int biased = exponent + 0x3fff;
        if (biased <= 0 || biased >= 0x7fff) throw "an x87 constant expression leaves the normal range";
        return X87LongDouble(high, static_cast<std::uint16_t>(biased | (negative ? 0x8000 : 0)), nullptr);
    }

    static constexpr bool ConstantZero(const X87LongDouble value) { return value.mantissa == 0 && (value.signExponent & 0x7fffu) == 0; }

    static constexpr X87LongDouble ConstantAdd(const X87LongDouble left, const X87LongDouble right) {
        if (ConstantZero(left)) return ConstantZero(right) ? X87LongDouble(0, left.signExponent & right.signExponent & 0x8000u, nullptr) : right;
        if (ConstantZero(right)) return left;
        ConstantParts a = ConstantUnpack(left);
        ConstantParts b = ConstantUnpack(right);
        if (a.exponent < b.exponent || (a.exponent == b.exponent && a.significand < b.significand)) {
            const ConstantParts swap = a;
            a = b;
            b = swap;
        }
        const unsigned __int128 larger = static_cast<unsigned __int128>(a.significand) << 62;
        unsigned __int128 smaller = static_cast<unsigned __int128>(b.significand) << 62;
        const int distance = a.exponent - b.exponent;
        bool sticky = false;
        if (distance >= 126) {
            sticky = smaller != 0;
            smaller = 0;
        } else if (distance > 0) {
            sticky = (smaller & ((static_cast<unsigned __int128>(1) << distance) - 1)) != 0;
            smaller >>= distance;
        }
        if (a.negative == b.negative) return ConstantPack(a.negative, a.exponent + 2, larger + smaller, sticky);
        unsigned __int128 difference = larger - smaller;
        if (sticky) {
            difference -= 1;
        }
        return ConstantPack(a.negative, a.exponent + 2, difference, sticky);
    }

    static constexpr X87LongDouble ConstantMultiply(const X87LongDouble left, const X87LongDouble right) {
        if (ConstantZero(left) || ConstantZero(right)) {
            return X87LongDouble(0, static_cast<std::uint16_t>((left.signExponent ^ right.signExponent) & 0x8000u), nullptr);
        }
        const ConstantParts a = ConstantUnpack(left);
        const ConstantParts b = ConstantUnpack(right);
        return ConstantPack(a.negative != b.negative, a.exponent + b.exponent + 1, static_cast<unsigned __int128>(a.significand) * b.significand, false);
    }

    static constexpr X87LongDouble ConstantDivide(const X87LongDouble left, const X87LongDouble right) {
        if (ConstantZero(right)) throw "an x87 constant expression divides by zero";
        if (ConstantZero(left)) return X87LongDouble(0, static_cast<std::uint16_t>((left.signExponent ^ right.signExponent) & 0x8000u), nullptr);
        const ConstantParts a = ConstantUnpack(left);
        const ConstantParts b = ConstantUnpack(right);
        unsigned __int128 remainder = a.significand;
        unsigned __int128 quotient = 0;
        for (int bit = 0; bit < 127; ++bit) {
            quotient <<= 1;
            if (remainder >= b.significand) {
                remainder -= b.significand;
                quotient |= 1;
            }
            remainder <<= 1;
        }
        return ConstantPack(a.negative != b.negative, a.exponent - b.exponent + 1, quotient, remainder != 0);
    }

    static constexpr X87LongDouble ConstantFromBinary(const std::uint64_t bits, const int fractionBits, const int exponentBits) {
        const bool negative = (bits >> (fractionBits + exponentBits)) != 0;
        const int exponentMask = (1 << exponentBits) - 1;
        const int field = static_cast<int>((bits >> fractionBits) & static_cast<std::uint64_t>(exponentMask));
        const std::uint64_t fraction = bits & ((std::uint64_t{1} << fractionBits) - 1);
        const std::uint16_t sign = negative ? 0x8000u : 0;
        if (field == exponentMask) {
            return X87LongDouble(0x8000000000000000ull | (fraction << (63 - fractionBits)), static_cast<std::uint16_t>(0x7fffu | sign), nullptr);
        }
        const int bias = exponentMask >> 1;
        if (field == 0) {
            if (fraction == 0) return X87LongDouble(0, sign, nullptr);
            return ConstantPack(negative, 1 - bias - fractionBits + 127, fraction, false);
        }
        const std::uint64_t significand = (fraction | (std::uint64_t{1} << fractionBits)) << (63 - fractionBits);
        return X87LongDouble(significand, static_cast<std::uint16_t>((field - bias + 0x3fff) | sign), nullptr);
    }

    static constexpr std::uint64_t ConstantToBinary(const X87LongDouble value, const int fractionBits, const int exponentBits) {
        const std::uint64_t sign = (value.signExponent & 0x8000u) != 0 ? std::uint64_t{1} << (fractionBits + exponentBits) : 0;
        const int exponentMask = (1 << exponentBits) - 1;
        const int bias = exponentMask >> 1;
        if (ConstantSpecial(value)) {
            const std::uint64_t payload = (value.mantissa << 1) >> (64 - fractionBits);
            return sign | (static_cast<std::uint64_t>(exponentMask) << fractionBits) | payload | ((value.mantissa << 1) != 0 ? std::uint64_t{1} << (fractionBits - 1) : 0);
        }
        if (ConstantZero(value)) return sign;
        const ConstantParts parts = ConstantUnpack(value);
        int drop = 63 - fractionBits;
        if (parts.exponent < 1 - bias) drop += 1 - bias - parts.exponent;
        if (drop > 64) return sign;
        unsigned __int128 wide = parts.significand;
        std::uint64_t kept = static_cast<std::uint64_t>(wide >> drop);
        const unsigned __int128 lost = wide & ((static_cast<unsigned __int128>(1) << drop) - 1);
        const unsigned __int128 halfway = static_cast<unsigned __int128>(1) << (drop - 1);
        if (lost > halfway || (lost == halfway && (kept & 1u) != 0)) ++kept;
        int field = parts.exponent + bias;
        if (parts.exponent < 1 - bias) {
            field = (kept >> fractionBits) != 0 ? 1 : 0;
        } else if ((kept >> (fractionBits + 1)) != 0) {
            kept >>= 1;
            ++field;
        }
        if (field >= exponentMask) return sign | (static_cast<std::uint64_t>(exponentMask) << fractionBits);
        return sign | (static_cast<std::uint64_t>(field) << fractionBits) | (kept & ((std::uint64_t{1} << fractionBits) - 1));
    }

public:
    std::uint64_t mantissa = 0;
    std::uint16_t signExponent = 0;

    constexpr X87LongDouble() = default;
    constexpr X87LongDouble(const std::uint64_t significand, const std::uint16_t signAndExponent, std::nullptr_t)
        : mantissa(significand), signExponent(signAndExponent) {}

    constexpr X87LongDouble(const double value) {
        if (std::is_constant_evaluated()) {
            *this = ConstantFromBinary(std::bit_cast<std::uint64_t>(value), 52, 11);
        } else {
            *this = X87LongDouble(Convert([value] { return f64_to_extF80(Float64(value)); }));
        }
    }
    constexpr X87LongDouble(const long double value) : X87LongDouble(static_cast<double>(value)) {}
    constexpr X87LongDouble(const float value) {
        if (std::is_constant_evaluated()) {
            *this = ConstantFromBinary(std::bit_cast<std::uint32_t>(value), 23, 8);
        } else {
            *this = X87LongDouble(Convert([value] { return f32_to_extF80(Float32(value)); }));
        }
    }
    template<typename Integer, std::enable_if_t<std::is_integral_v<Integer> && std::is_signed_v<Integer>, int> = 0>
    constexpr X87LongDouble(const Integer value) : X87LongDouble(FromSigned(static_cast<std::int64_t>(value))) {}
    template<typename Integer, std::enable_if_t<std::is_integral_v<Integer> && !std::is_signed_v<Integer>, int> = 0>
    constexpr X87LongDouble(const Integer value) : X87LongDouble(FromUnsigned(static_cast<std::uint64_t>(value))) {}

    constexpr explicit operator double() const {
        if (std::is_constant_evaluated()) return std::bit_cast<double>(ConstantToBinary(*this, 52, 11));
        if (IsUnsupported()) {
            RaiseInvalid();
            return std::bit_cast<double>(0xfff8000000000000ull);
        }
        double result;
        const float64_t bits = Rounded([this] { return extF80_to_f64(Bits()); });
        std::memcpy(&result, &bits, sizeof(result));
        return result;
    }
    constexpr explicit operator float() const {
        if (std::is_constant_evaluated()) return std::bit_cast<float>(static_cast<std::uint32_t>(ConstantToBinary(*this, 23, 8)));
        if (IsUnsupported()) {
            RaiseInvalid();
            return std::bit_cast<float>(0xffc00000u);
        }
        float result;
        const float32_t bits = Rounded([this] { return extF80_to_f32(Bits()); });
        std::memcpy(&result, &bits, sizeof(result));
        return result;
    }
    template<typename Integer, std::enable_if_t<std::is_integral_v<Integer> && std::is_signed_v<Integer>, int> = 0>
    explicit operator Integer() const {
        if (IsUnsupported()) {
            RaiseInvalid();
            return std::numeric_limits<Integer>::min();
        }
        const auto value = Raised([this] { return extF80_to_i64_r_minMag(Bits(), true); });
        if (value < std::numeric_limits<Integer>::min() || value > std::numeric_limits<Integer>::max()) {
            RaiseInvalid();
            return std::numeric_limits<Integer>::min();
        }
        return static_cast<Integer>(value);
    }
    template<typename Integer, std::enable_if_t<std::is_integral_v<Integer> && !std::is_signed_v<Integer>, int> = 0>
    explicit operator Integer() const {
        if constexpr (sizeof(Integer) < sizeof(std::int64_t)) {
            return static_cast<Integer>(static_cast<std::int64_t>(*this));
        } else {
            return static_cast<Integer>(Raised([this] { return extF80_to_ui64_r_minMag(Bits(), true); }));
        }
    }
    explicit operator bool() const { return (signExponent & 0x7fffu) != 0 || mantissa != 0; }

    friend constexpr X87LongDouble operator+(const X87LongDouble left, const X87LongDouble right) {
        if (std::is_constant_evaluated()) return ConstantAdd(left, right);
        return Arithmetic(left, right, [](const extFloat80_t a, const extFloat80_t b) { return extF80_add(a, b); });
    }
    friend constexpr X87LongDouble operator-(const X87LongDouble left, const X87LongDouble right) {
        if (std::is_constant_evaluated()) return ConstantAdd(left, -right);
        return Arithmetic(left, right, [](const extFloat80_t a, const extFloat80_t b) { return extF80_sub(a, b); });
    }
    friend constexpr X87LongDouble operator*(const X87LongDouble left, const X87LongDouble right) {
        if (std::is_constant_evaluated()) return ConstantMultiply(left, right);
        return Arithmetic(left, right, [](const extFloat80_t a, const extFloat80_t b) { return extF80_mul(a, b); });
    }
    friend constexpr X87LongDouble operator/(const X87LongDouble left, const X87LongDouble right) {
        if (std::is_constant_evaluated()) return ConstantDivide(left, right);
        return Arithmetic(left, right, [](const extFloat80_t a, const extFloat80_t b) { return extF80_div(a, b); });
    }
    constexpr X87LongDouble& operator+=(const X87LongDouble other) { return *this = *this + other; }
    constexpr X87LongDouble& operator-=(const X87LongDouble other) { return *this = *this - other; }
    constexpr X87LongDouble& operator*=(const X87LongDouble other) { return *this = *this * other; }
    constexpr X87LongDouble& operator/=(const X87LongDouble other) { return *this = *this / other; }
    constexpr X87LongDouble operator-() const { return X87LongDouble(mantissa, static_cast<std::uint16_t>(signExponent ^ 0x8000u), nullptr); }
    constexpr X87LongDouble operator+() const { return *this; }

    friend bool operator==(const X87LongDouble left, const X87LongDouble right) {
        return Compared(left, right, [](const extFloat80_t a, const extFloat80_t b) { return extF80_eq(a, b); });
    }
    friend bool operator!=(const X87LongDouble left, const X87LongDouble right) { return !(left == right); }
    friend bool operator<(const X87LongDouble left, const X87LongDouble right) {
        return Compared(left, right, [](const extFloat80_t a, const extFloat80_t b) { return extF80_lt_quiet(a, b); });
    }
    friend bool operator<=(const X87LongDouble left, const X87LongDouble right) {
        return Compared(left, right, [](const extFloat80_t a, const extFloat80_t b) { return extF80_le_quiet(a, b); });
    }
    friend bool operator>(const X87LongDouble left, const X87LongDouble right) { return right < left; }
    friend bool operator>=(const X87LongDouble left, const X87LongDouble right) { return right <= left; }

    static X87LongDouble FromBits(const extFloat80_t bits) { return X87LongDouble(bits.signif, bits.signExp, nullptr); }
    extFloat80_t Bits() const {
        extFloat80_t bits;
        bits.signif = mantissa;
        bits.signExp = signExponent;
        return bits;
    }

    static void Prepare() {
        const auto control = GuestCpu::X87Control();
        static constexpr std::uint_fast8_t Modes[4] = {softfloat_round_near_even, softfloat_round_min, softfloat_round_max, softfloat_round_minMag};
        static constexpr std::uint_fast8_t Precisions[4] = {32, 80, 64, 80};
        softfloat_roundingMode = Modes[(control >> 10) & 3u];
        extF80_roundingPrecision = Precisions[(control >> 8) & 3u];
        softfloat_exceptionFlags = 0;
    }

    static void Publish(const bool denormalOperand = false) {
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

    static void RaiseInvalid() { GuestCpu::SetX87Status(static_cast<std::uint16_t>(GuestCpu::X87Status() | 0x01u)); }

    bool IsDenormal() const { return (signExponent & 0x7fffu) == 0 && mantissa != 0; }

    bool IsUnsupported() const { return (signExponent & 0x7fffu) != 0 && (mantissa >> 63) == 0; }

    static X87LongDouble Indefinite() {
        RaiseInvalid();
        return X87LongDouble(0xc000000000000000ull, 0xffff, nullptr);
    }

};

static_assert(sizeof(X87LongDouble) == 16 && alignof(X87LongDouble) == 16);
static_assert(std::is_trivially_copyable_v<X87LongDouble>);

struct X87Complex {
    X87LongDouble real;
    X87LongDouble imaginary;

    friend bool operator==(const X87Complex left, const X87Complex right) { return left.real == right.real && left.imaginary == right.imaginary; }
    friend bool operator!=(const X87Complex left, const X87Complex right) { return !(left == right); }
};

inline X87LongDouble X87Real(const X87Complex value) { return value.real; }

inline X87LongDouble X87Imag(const X87Complex value) { return value.imaginary; }

inline X87Complex X87MakeComplex(const X87LongDouble real, const X87LongDouble imaginary) { return {real, imaginary}; }

namespace X87LiteralDetail {

struct Wide {
    std::uint32_t limbs[640] = {};
    int used = 0;

    constexpr void Trim() {
        while (used > 0 && limbs[used - 1] == 0) --used;
    }
    constexpr void MultiplyAdd(const std::uint32_t factor, const std::uint32_t addend) {
        std::uint64_t carry = addend;
        for (int index = 0; index < used; ++index) {
            const std::uint64_t product = static_cast<std::uint64_t>(limbs[index]) * factor + carry;
            limbs[index] = static_cast<std::uint32_t>(product);
            carry = product >> 32;
        }
        if (carry != 0) {
            if (used == 640) throw "an x87 literal is too large";
            limbs[used++] = static_cast<std::uint32_t>(carry);
        }
    }
    constexpr int Bits() const {
        if (used == 0) return 0;
        int top = 31;
        while (((limbs[used - 1] >> top) & 1u) == 0) --top;
        return (used - 1) * 32 + top + 1;
    }
    constexpr bool Bit(const int index) const {
        if (index < 0 || index / 32 >= used) return false;
        return ((limbs[index / 32] >> (index % 32)) & 1u) != 0;
    }
    constexpr bool AnyBelow(const int index) const {
        for (int bit = 0; bit < index; ++bit) {
            if (bit % 32 == 0 && bit + 32 <= index) {
                if (bit / 32 < used && limbs[bit / 32] != 0) return true;
                bit += 31;
                continue;
            }
            if (Bit(bit)) return true;
        }
        return false;
    }
    constexpr void ShiftLeft(const int count) {
        const int words = count / 32;
        const int bits = count % 32;
        if (used + words + 1 > 640) throw "an x87 literal is too small";
        for (int index = used + words; index >= 0; --index) {
            const int source = index - words;
            std::uint64_t value = 0;
            if (source >= 0 && source < used) value = static_cast<std::uint64_t>(limbs[source]) << bits;
            if (bits != 0 && source - 1 >= 0 && source - 1 < used) value |= limbs[source - 1] >> (32 - bits);
            limbs[index] = static_cast<std::uint32_t>(value);
        }
        used += words + 1;
        Trim();
    }
    constexpr std::uint32_t ShiftedLimb(const int index, const int shift) const {
        const int words = shift / 32;
        const int bits = shift % 32;
        const int source = index - words;
        std::uint64_t value = 0;
        if (source >= 0 && source < used) value = static_cast<std::uint64_t>(limbs[source]) << bits;
        if (bits != 0 && source - 1 >= 0 && source - 1 < used) value |= limbs[source - 1] >> (32 - bits);
        return static_cast<std::uint32_t>(value);
    }
    constexpr bool NotLess(const Wide& other, const int shift) const {
        const int otherBits = other.Bits() + shift;
        const int bits = Bits();
        if (bits != otherBits) return bits > otherBits;
        for (int index = used - 1; index >= 0; --index) {
            const std::uint32_t theirs = other.ShiftedLimb(index, shift);
            if (limbs[index] != theirs) return limbs[index] > theirs;
        }
        return true;
    }
    constexpr void Subtract(const Wide& other, const int shift) {
        std::int64_t borrow = 0;
        for (int index = 0; index < used; ++index) {
            const std::int64_t value = static_cast<std::int64_t>(limbs[index]) - other.ShiftedLimb(index, shift) - borrow;
            borrow = value < 0 ? 1 : 0;
            limbs[index] = static_cast<std::uint32_t>(value + (borrow << 32));
        }
        Trim();
    }
    constexpr void MultiplyByPowerOfTen(int exponent) {
        while (exponent >= 9) {
            MultiplyAdd(1000000000u, 0);
            exponent -= 9;
        }
        std::uint32_t factor = 1;
        while (exponent-- > 0) factor *= 10;
        MultiplyAdd(factor, 0);
    }
};

constexpr X87LongDouble Round(std::uint64_t significand, const bool half, const bool rest, int exponent) {
    if (half && (rest || (significand & 1u) != 0)) {
        ++significand;
        if (significand == 0) {
            significand = 0x8000000000000000ull;
            ++exponent;
        }
    }
    const int biased = exponent + 63 + 0x3fff;
    if (biased >= 0x7fff) throw "an x87 literal is too large";
    if (biased <= 0) throw "an x87 literal below the normal range is not supported";
    return X87LongDouble(significand, static_cast<std::uint16_t>(biased), nullptr);
}

constexpr X87LongDouble FromWide(const Wide& value, const bool sticky, const int exponent) {
    const int bits = value.Bits();
    if (bits == 0) return X87LongDouble();
    const int leading = exponent + bits - 1;
    int kept = 64;
    if (leading < 1 - 0x3fff) kept = 64 - (1 - 0x3fff - leading);
    if (kept < 0) return X87LongDouble();
    std::uint64_t significand = 0;
    for (int bit = 0; bit < kept; ++bit) {
        if (value.Bit(bits - 1 - bit)) significand |= 1ull << (kept - 1 - bit);
    }
    const bool half = value.Bit(bits - 1 - kept);
    const bool rest = sticky || value.AnyBelow(bits - 1 - kept);
    if (kept == 64) return Round(significand, half, rest, exponent + bits - 64);
    if (half && (rest || (significand & 1u) != 0)) ++significand;
    if (significand == 0) return X87LongDouble();
    if ((significand >> 63) != 0) return X87LongDouble(significand, 1, nullptr);
    return X87LongDouble(significand, 0, nullptr);
}

constexpr int HexDigit(const char digit) {
    if (digit >= '0' && digit <= '9') return digit - '0';
    if (digit >= 'a' && digit <= 'f') return digit - 'a' + 10;
    if (digit >= 'A' && digit <= 'F') return digit - 'A' + 10;
    return -1;
}

constexpr int ReadExponent(const char* text, std::size_t index) {
    bool negative = false;
    if (text[index] == '-' || text[index] == '+') negative = text[index++] == '-';
    if (text[index] == '\0') throw "an x87 literal exponent has no digits";
    int value = 0;
    for (; text[index] != '\0'; ++index) {
        if (text[index] < '0' || text[index] > '9') throw "an x87 literal exponent holds a character that is not a digit";
        value = value * 10 + (text[index] - '0');
        if (value > 100000) throw "an x87 literal exponent is too large";
    }
    return negative ? -value : value;
}

template<char... Characters>
consteval X87LongDouble ParseHexadecimal() {
    constexpr char text[] = {Characters..., '\0'};
    Wide value;
    int exponent = 0;
    bool point = false;
    std::size_t index = 2;
    for (; text[index] != '\0' && text[index] != 'p' && text[index] != 'P'; ++index) {
        if (text[index] == '.') {
            point = true;
            continue;
        }
        if (text[index] == '\'') continue;
        const int digit = HexDigit(text[index]);
        if (digit < 0) throw "an x87 literal holds a character that is not a hexadecimal digit";
        value.MultiplyAdd(16, static_cast<std::uint32_t>(digit));
        if (value.used == 0 && digit != 0) value.used = 1;
        if (point) exponent -= 4;
    }
    if (text[index] != 'p' && text[index] != 'P') throw "a hexadecimal x87 literal has a binary exponent";
    return FromWide(value, false, exponent + ReadExponent(text, index + 1));
}

template<char... Characters>
consteval X87LongDouble ParseDecimal() {
    constexpr char text[] = {Characters..., '\0'};
    Wide value;
    int exponent = 0;
    int digits = 0;
    bool sticky = false;
    bool point = false;
    std::size_t index = 0;
    for (; text[index] != '\0' && text[index] != 'e' && text[index] != 'E'; ++index) {
        if (text[index] == '.') {
            point = true;
            continue;
        }
        if (text[index] == '\'') continue;
        if (text[index] < '0' || text[index] > '9') throw "an x87 literal holds a character that is not a digit";
        const int digit = text[index] - '0';
        if (digits < 40) {
            value.MultiplyAdd(10, static_cast<std::uint32_t>(digit));
            if (value.used == 0 && digit != 0) value.used = 1;
            if (value.used != 0) ++digits;
            if (point) --exponent;
        } else {
            sticky = sticky || digit != 0;
            if (!point) ++exponent;
        }
    }
    if (text[index] == 'e' || text[index] == 'E') exponent += ReadExponent(text, index + 1);
    if (value.used == 0) return X87LongDouble();
    if (exponent >= 0) {
        value.MultiplyByPowerOfTen(exponent);
        return FromWide(value, sticky, 0);
    }
    if (exponent < -5000) throw "an x87 literal is too small";
    Wide divisor;
    divisor.limbs[0] = 1;
    divisor.used = 1;
    divisor.MultiplyByPowerOfTen(-exponent);
    const int shift = 68 + divisor.Bits() - value.Bits();
    if (shift > 0) value.ShiftLeft(shift);
    Wide quotient;
    for (int bit = value.Bits() - divisor.Bits(); bit >= 0; --bit) {
        quotient.MultiplyAdd(2, 0);
        if (value.NotLess(divisor, bit)) {
            value.Subtract(divisor, bit);
            if (quotient.used == 0) quotient.used = 1;
            quotient.limbs[0] |= 1u;
        }
    }
    return FromWide(quotient, sticky || value.used != 0, shift > 0 ? -shift : 0);
}

template<char... Characters>
consteval X87LongDouble Parse() {
    constexpr char text[] = {Characters..., '\0'};
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) return ParseHexadecimal<Characters...>();
    return ParseDecimal<Characters...>();
}

}

template<char... Characters>
consteval X87LongDouble operator""_x87() {
    return X87LiteralDetail::Parse<Characters...>();
}

template<>
class std::numeric_limits<X87LongDouble> {
public:
    static constexpr bool is_specialized = true;
    static constexpr bool is_signed = true;
    static constexpr bool is_integer = false;
    static constexpr bool is_exact = false;
    static constexpr bool has_infinity = true;
    static constexpr bool has_quiet_NaN = true;
    static constexpr bool has_signaling_NaN = true;
    static constexpr bool is_iec559 = true;
    static constexpr bool is_bounded = true;
    static constexpr bool is_modulo = false;
    static constexpr int digits = 64;
    static constexpr int digits10 = 18;
    static constexpr int max_digits10 = 21;
    static constexpr int radix = 2;
    static constexpr int min_exponent = -16381;
    static constexpr int min_exponent10 = -4931;
    static constexpr int max_exponent = 16384;
    static constexpr int max_exponent10 = 4932;
    static constexpr bool traps = false;
    static constexpr bool tinyness_before = false;
    static constexpr std::float_round_style round_style = std::round_to_nearest;
    static constexpr X87LongDouble min() noexcept { return X87LongDouble(0x8000000000000000ull, 0x0001u, nullptr); }
    static constexpr X87LongDouble lowest() noexcept { return -max(); }
    static constexpr X87LongDouble max() noexcept { return X87LongDouble(0xffffffffffffffffull, 0x7ffeu, nullptr); }
    static constexpr X87LongDouble epsilon() noexcept { return X87LongDouble(0x8000000000000000ull, 0x3fc0u, nullptr); }
    static constexpr X87LongDouble round_error() noexcept { return X87LongDouble(0x8000000000000000ull, 0x3ffeu, nullptr); }
    static constexpr X87LongDouble infinity() noexcept { return X87LongDouble(0x8000000000000000ull, 0x7fffu, nullptr); }
    static constexpr X87LongDouble quiet_NaN() noexcept { return X87LongDouble(0xc000000000000000ull, 0x7fffu, nullptr); }
    static constexpr X87LongDouble signaling_NaN() noexcept { return X87LongDouble(0xa000000000000000ull, 0x7fffu, nullptr); }
    static constexpr X87LongDouble denorm_min() noexcept { return X87LongDouble(1u, 0x0000u, nullptr); }
};

#else

using X87LongDouble = long double;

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

#endif
