#include "MslBackend/MslFloat64.hpp"

#include <stdexcept>

namespace ShaderRecompiler {

namespace {

constexpr std::string_view Prelude = R"MSL(
constant ulong APS5_F64_SIGN = 0x8000000000000000ul;
constant ulong APS5_F64_MAGNITUDE = 0x7ffffffffffffffful;
constant ulong APS5_F64_FRACTION = 0x000ffffffffffffful;
constant ulong APS5_F64_IMPLICIT = 0x0010000000000000ul;
constant ulong APS5_F64_INFINITY = 0x7ff0000000000000ul;
constant ulong APS5_F64_QUIET = 0x0008000000000000ul;
constant ulong APS5_F64_DEFAULT_NAN = 0xfff8000000000000ul;
constant ulong APS5_F64_ONE = 0x3ff0000000000000ul;

constant uint aps5_two_over_pi[40] = {
    0xa2f9836eu, 0x4e441529u, 0xfc2757d1u, 0xf534ddc0u, 0xdb629599u, 0x3c439041u, 0xfe5163abu, 0xdebbc561u,
    0xb7246e3au, 0x424dd2e0u, 0x06492eeau, 0x09d1921cu, 0xfe1deb1cu, 0xb129a73eu, 0xe88235f5u, 0x2ebb4484u,
    0xe99c7026u, 0xb45f7e41u, 0x3991d639u, 0x835339f4u, 0x9c845f8bu, 0xbdf9283bu, 0x1ff897ffu, 0xde05980fu,
    0xef2f118bu, 0x5a0a6d1fu, 0x6d367ecfu, 0x27cb09b7u, 0x4f463f66u, 0x9e5fea2du, 0x7527bac7u, 0xebe5f17bu,
    0x3d0739f7u, 0x8a5292eau, 0x6bfb5fb1u, 0x1f8d5d08u, 0x56033046u, 0x00000000u, 0x00000000u, 0x00000000u,
};

struct aps5_f64_number
{
    ulong sign;
    ulong significand;
    int exponent;
};

struct aps5_f64_wide
{
    ulong high;
    ulong low;
};

static inline ulong aps5_f64_join(uint2 bits)
{
    return (ulong(bits.y) << 32u) | ulong(bits.x);
}

static inline uint2 aps5_f64_split(ulong bits)
{
    return uint2(uint(bits), uint(bits >> 32u));
}

static inline bool aps5_f64_nan(ulong bits)
{
    return (bits & APS5_F64_MAGNITUDE) > APS5_F64_INFINITY;
}

static inline bool aps5_f64_infinite(ulong bits)
{
    return (bits & APS5_F64_MAGNITUDE) == APS5_F64_INFINITY;
}

static inline bool aps5_f64_zero(ulong bits)
{
    return (bits & APS5_F64_MAGNITUDE) == 0ul;
}

static inline bool aps5_f64_special(ulong bits)
{
    return (bits & APS5_F64_INFINITY) == APS5_F64_INFINITY;
}

static inline uint aps5_f64_leading(ulong value)
{
    const uint high = uint(value >> 32u);
    return high != 0u ? clz(high) : 32u + clz(uint(value));
}

static inline ulong aps5_f64_shift_jam(ulong value, uint count)
{
    if (count == 0u) return value;
    if (count > 63u) return value != 0ul ? 1ul : 0ul;
    return (value >> count) | ((value << (64u - count)) != 0ul ? 1ul : 0ul);
}

static inline aps5_f64_wide aps5_f64_wide_shift_jam(aps5_f64_wide value, uint count)
{
    aps5_f64_wide result = value;
    if (count == 0u) return result;
    if (count > 63u) {
        result.high = 0ul;
        result.low = aps5_f64_shift_jam(value.high, count - 64u) | (value.low != 0ul ? 1ul : 0ul);
        return result;
    }
    result.high = value.high >> count;
    result.low = (value.high << (64u - count)) | aps5_f64_shift_jam(value.low, count);
    return result;
}

static inline aps5_f64_wide aps5_f64_multiply(ulong lhs, ulong rhs)
{
    const ulong lowLow = ulong(uint(lhs)) * ulong(uint(rhs));
    const ulong lowHigh = ulong(uint(lhs)) * (rhs >> 32u);
    const ulong highLow = (lhs >> 32u) * ulong(uint(rhs));
    const ulong highHigh = (lhs >> 32u) * (rhs >> 32u);
    const ulong middle = (lowLow >> 32u) + ulong(uint(lowHigh)) + ulong(uint(highLow));
    aps5_f64_wide result;
    result.high = highHigh + (lowHigh >> 32u) + (highLow >> 32u) + (middle >> 32u);
    result.low = (middle << 32u) | ulong(uint(lowLow));
    return result;
}

static inline aps5_f64_number aps5_f64_decode(ulong bits)
{
    const ulong fraction = bits & APS5_F64_FRACTION;
    const int field = int(uint(bits >> 52u) & 0x7ffu);
    aps5_f64_number result;
    result.sign = bits & APS5_F64_SIGN;
    result.significand = (fraction | APS5_F64_IMPLICIT) << 10u;
    result.exponent = field;
    if (field == 0) {
        const uint zeros = aps5_f64_leading(fraction);
        result.significand = fraction == 0ul ? 0ul : fraction << (zeros - 1u);
        result.exponent = 12 - int(zeros);
    }
    return result;
}

static inline ulong aps5_f64_pack(ulong sign, int exponent, ulong significand)
{
    if (exponent < 1) significand = aps5_f64_shift_jam(significand, uint(min(1 - exponent, 64)));
    const ulong biased = ulong(clamp(exponent, 1, 2047) - 1);
    const ulong kept = significand >> 10u;
    const uint dropped = uint(significand) & 0x3ffu;
    const bool up = dropped > 0x200u || (dropped == 0x200u && (kept & 1ul) != 0ul);
    const ulong magnitude = (biased << 52u) + kept + (up ? 1ul : 0ul);
    return sign | min(magnitude, APS5_F64_INFINITY);
}

static inline ulong aps5_f64_nan_result(ulong result, ulong a, ulong b)
{
    if (aps5_f64_nan(a)) return a | APS5_F64_QUIET;
    if (aps5_f64_nan(b)) return b | APS5_F64_QUIET;
    return aps5_f64_nan(result) ? APS5_F64_DEFAULT_NAN : result;
}

static inline ulong aps5_f64_sum(ulong a, ulong b)
{
    const bool swapped = (a & APS5_F64_MAGNITUDE) < (b & APS5_F64_MAGNITUDE);
    const ulong large = swapped ? b : a;
    const ulong small = swapped ? a : b;
    const bool subtract = ((a ^ b) & APS5_F64_SIGN) != 0ul;
    if (aps5_f64_special(large)) return subtract && aps5_f64_infinite(small) ? APS5_F64_DEFAULT_NAN : large;
    if (aps5_f64_zero(small)) return aps5_f64_zero(large) ? a & b : large;
    const aps5_f64_number x = aps5_f64_decode(large);
    const aps5_f64_number y = aps5_f64_decode(small);
    const ulong aligned = aps5_f64_shift_jam(y.significand, uint(x.exponent - y.exponent));
    if (!subtract) {
        const ulong sum = x.significand + aligned;
        const bool carry = (sum & APS5_F64_SIGN) != 0ul;
        return aps5_f64_pack(x.sign, x.exponent + (carry ? 1 : 0), carry ? aps5_f64_shift_jam(sum, 1u) : sum);
    }
    const ulong difference = x.significand - aligned;
    if (difference == 0ul) return 0ul;
    const uint shift = aps5_f64_leading(difference) - 1u;
    return aps5_f64_pack(x.sign, x.exponent - int(shift), difference << shift);
}

static inline ulong aps5_f64_product(ulong a, ulong b)
{
    const ulong sign = (a ^ b) & APS5_F64_SIGN;
    const bool zero = aps5_f64_zero(a) || aps5_f64_zero(b);
    if (aps5_f64_special(a) || aps5_f64_special(b)) return zero ? APS5_F64_DEFAULT_NAN : sign | APS5_F64_INFINITY;
    if (zero) return sign;
    const aps5_f64_number x = aps5_f64_decode(a);
    const aps5_f64_number y = aps5_f64_decode(b);
    const aps5_f64_wide product = aps5_f64_multiply(x.significand, y.significand);
    const uint shift = aps5_f64_leading(product.high) - 1u;
    const ulong significand = (product.high << shift) | (product.low >> (64u - shift));
    return aps5_f64_pack(sign, x.exponent + y.exponent - 1021 - int(shift), significand | ((product.low << shift) != 0ul ? 1ul : 0ul));
}

static inline ulong aps5_f64_fused(ulong a, ulong b, ulong c, int scale)
{
    const bool zeroA = aps5_f64_zero(a);
    const bool zeroB = aps5_f64_zero(b);
    const bool invalid = (aps5_f64_infinite(a) && zeroB) || (zeroA && aps5_f64_infinite(b));
    if (aps5_f64_nan(a)) return a | APS5_F64_QUIET;
    if (aps5_f64_nan(b)) return b | APS5_F64_QUIET;
    if (invalid) return APS5_F64_DEFAULT_NAN;
    if (aps5_f64_nan(c)) return c | APS5_F64_QUIET;
    const ulong sign = (a ^ b) & APS5_F64_SIGN;
    if (aps5_f64_special(a) || aps5_f64_special(b)) return aps5_f64_infinite(c) && sign != (c & APS5_F64_SIGN) ? APS5_F64_DEFAULT_NAN : sign | APS5_F64_INFINITY;
    if (aps5_f64_infinite(c)) return c;
    const int bounded = clamp(scale, -8192, 8192);
    const bool zeroProduct = zeroA || zeroB;
    const aps5_f64_number z = aps5_f64_decode(c);
    if (zeroProduct) return z.significand == 0ul ? sign & z.sign : aps5_f64_pack(z.sign, z.exponent + bounded, z.significand);
    const aps5_f64_number x = aps5_f64_decode(a);
    const aps5_f64_number y = aps5_f64_decode(b);
    aps5_f64_wide product = aps5_f64_multiply(x.significand, y.significand);
    const uint normalizing = aps5_f64_leading(product.high) - 1u;
    const int exponent = x.exponent + y.exponent - 1021 - int(normalizing);
    product.high = (product.high << normalizing) | (product.low >> (64u - normalizing));
    product.low <<= normalizing;
    if (z.significand == 0ul) return aps5_f64_pack(sign, exponent + bounded, product.high | (product.low != 0ul ? 1ul : 0ul));
    aps5_f64_wide addend;
    addend.high = z.significand;
    addend.low = 0ul;
    const bool leads = exponent > z.exponent || (exponent == z.exponent && product.high >= addend.high);
    aps5_f64_wide large = addend;
    aps5_f64_wide small = product;
    if (leads) {
        large = product;
        small = addend;
    }
    const int top = leads ? exponent : z.exponent;
    small = aps5_f64_wide_shift_jam(small, uint(min(leads ? exponent - z.exponent : z.exponent - exponent, 192)));
    const ulong largeSign = leads ? sign : z.sign;
    if (sign == z.sign) {
        const ulong low = large.low + small.low;
        const ulong high = large.high + small.high + (low < large.low ? 1ul : 0ul);
        const ulong sticky = low != 0ul ? 1ul : 0ul;
        const bool carry = (high & APS5_F64_SIGN) != 0ul;
        return aps5_f64_pack(largeSign, top + bounded + (carry ? 1 : 0), carry ? aps5_f64_shift_jam(high | sticky, 1u) : high | sticky);
    }
    const ulong low = large.low - small.low;
    const ulong high = large.high - small.high - (large.low < small.low ? 1ul : 0ul);
    if ((high | low) == 0ul) return 0ul;
    if (high == 0ul) {
        const uint zeros = aps5_f64_leading(low);
        const ulong narrow = zeros == 0u ? aps5_f64_shift_jam(low, 1u) : low << (zeros - 1u);
        return aps5_f64_pack(largeSign, top + bounded - 63 - int(zeros), narrow);
    }
    const uint shift = aps5_f64_leading(high) - 1u;
    const ulong significand = shift == 0u ? high : (high << shift) | (low >> (64u - shift));
    return aps5_f64_pack(largeSign, top + bounded - int(shift), significand | ((low << shift) != 0ul ? 1ul : 0ul));
}

static inline ulong aps5_f64_truncate(ulong a)
{
    const int field = int(uint(a >> 52u) & 0x7ffu);
    if (aps5_f64_nan(a)) return a | APS5_F64_QUIET;
    if (field < 1023) return a & APS5_F64_SIGN;
    if (field >= 1075) return a;
    return a & ~((1ul << uint(1075 - field)) - 1ul);
}

static inline ulong aps5_f64_floored(ulong a)
{
    const ulong truncated = aps5_f64_truncate(a);
    const bool below = (a & APS5_F64_SIGN) != 0ul && !aps5_f64_nan(a) && truncated != a;
    return below ? aps5_f64_sum(truncated, APS5_F64_SIGN | APS5_F64_ONE) : truncated;
}

static inline ulong aps5_f64_reciprocal(ulong a)
{
    const ulong sign = a & APS5_F64_SIGN;
    if (aps5_f64_nan(a)) return a | APS5_F64_QUIET;
    if (aps5_f64_zero(a)) return sign | APS5_F64_INFINITY;
    if (aps5_f64_infinite(a)) return sign;
    const aps5_f64_number x = aps5_f64_decode(a);
    const ulong divisor = x.significand >> 10u;
    if (divisor == APS5_F64_IMPLICIT) return aps5_f64_pack(sign, 2046 - x.exponent, 1ul << 62u);
    ulong remainder = APS5_F64_IMPLICIT;
    ulong quotient = 0ul;
    for (uint step = 0u; step < 5u; ++step) {
        const ulong wide = remainder << 11u;
        const ulong digit = wide / divisor;
        remainder = wide - digit * divisor;
        quotient = (quotient << 11u) | digit;
    }
    return aps5_f64_pack(sign, 2045 - x.exponent, (quotient << 8u) | (remainder != 0ul ? 1ul : 0ul));
}

static inline ulong aps5_f64_root(ulong a)
{
    if (aps5_f64_nan(a)) return a | APS5_F64_QUIET;
    if (aps5_f64_zero(a)) return a;
    if ((a & APS5_F64_SIGN) != 0ul) return APS5_F64_DEFAULT_NAN;
    if (aps5_f64_infinite(a)) return a;
    const aps5_f64_number x = aps5_f64_decode(a);
    const int unbiased = x.exponent - 1023;
    const bool odd = (unbiased & 1) != 0;
    ulong remainder = x.significand >> (odd ? 8u : 9u);
    ulong root = 0ul;
    ulong doubled = 0ul;
    for (ulong bit = 1ul << 53u; bit != 0ul; bit >>= 1u) {
        const ulong tested = doubled + bit;
        if (tested <= remainder) {
            doubled = tested + bit;
            remainder -= tested;
            root += bit;
        }
        remainder <<= 1u;
    }
    return aps5_f64_pack(0ul, (unbiased - (odd ? 1 : 0)) / 2 + 1023, (root << 9u) | (remainder != 0ul ? 1ul : 0ul));
}

static inline bool aps5_f64_less(ulong a, ulong b)
{
    if (aps5_f64_nan(a) || aps5_f64_nan(b) || (aps5_f64_zero(a) && aps5_f64_zero(b))) return false;
    const bool negativeA = (a & APS5_F64_SIGN) != 0ul;
    const bool negativeB = (b & APS5_F64_SIGN) != 0ul;
    if (negativeA != negativeB) return negativeA;
    return negativeA ? a > b : a < b;
}

static inline ulong aps5_f64_pick(ulong a, ulong b, bool maximum)
{
    const ulong quietA = a | APS5_F64_QUIET;
    const ulong quietB = b | APS5_F64_QUIET;
    if (aps5_f64_nan(a) && quietA != a) return quietA;
    if (aps5_f64_nan(b) && quietB != b) return quietB;
    if (aps5_f64_nan(b)) return a;
    if (aps5_f64_nan(a)) return b;
    if (aps5_f64_zero(a) && aps5_f64_zero(b)) return (a & APS5_F64_SIGN) != 0ul ? (maximum ? b : a) : (maximum ? a : b);
    return (maximum ? aps5_f64_less(b, a) : aps5_f64_less(a, b)) ? a : b;
}

static inline ulong aps5_f64_from_magnitude(ulong sign, uint magnitude)
{
    if (magnitude == 0u) return sign;
    const uint zeros = clz(magnitude);
    return sign | (ulong(1053u - zeros) << 52u) + (ulong(magnitude << zeros) << 21u);
}

static inline uint aps5_f64_to_word(ulong a, uint limit)
{
    const int field = int(uint(a >> 52u) & 0x7ffu);
    if (field < 1023) return 0u;
    const int shift = 1075 - field;
    if (shift < 21) return limit;
    return min(uint(((a & APS5_F64_FRACTION) | APS5_F64_IMPLICIT) >> uint(shift)), limit);
}

static inline uint2 aps5_f64_add(uint2 a, uint2 b)
{
    const ulong x = aps5_f64_join(a);
    const ulong y = aps5_f64_join(b);
    return aps5_f64_split(aps5_f64_nan_result(aps5_f64_sum(x, y), x, y));
}

static inline uint2 aps5_f64_mul(uint2 a, uint2 b)
{
    const ulong x = aps5_f64_join(a);
    const ulong y = aps5_f64_join(b);
    return aps5_f64_split(aps5_f64_nan_result(aps5_f64_product(x, y), x, y));
}

static inline uint2 aps5_f64_fma(uint2 a, uint2 b, uint2 c, uint scale)
{
    return aps5_f64_split(aps5_f64_fused(aps5_f64_join(a), aps5_f64_join(b), aps5_f64_join(c), as_type<int>(scale)));
}

static inline uint2 aps5_f64_min(uint2 a, uint2 b)
{
    return aps5_f64_split(aps5_f64_pick(aps5_f64_join(a), aps5_f64_join(b), false));
}

static inline uint2 aps5_f64_max(uint2 a, uint2 b)
{
    return aps5_f64_split(aps5_f64_pick(aps5_f64_join(a), aps5_f64_join(b), true));
}

static inline uint2 aps5_f64_saturate(uint2 a)
{
    const ulong x = aps5_f64_join(a);
    if (aps5_f64_nan(x) || (x & APS5_F64_SIGN) != 0ul) return uint2(0u, 0u);
    return aps5_f64_split(min(x, APS5_F64_ONE));
}

static inline uint2 aps5_f64_ldexp(uint2 a, uint exponent)
{
    const ulong x = aps5_f64_join(a);
    if (aps5_f64_nan(x)) return aps5_f64_split(x | APS5_F64_QUIET);
    if (aps5_f64_special(x) || aps5_f64_zero(x)) return a;
    const aps5_f64_number number = aps5_f64_decode(x);
    return aps5_f64_split(aps5_f64_pack(number.sign, number.exponent + clamp(as_type<int>(exponent), -8192, 8192), number.significand));
}

static inline uint2 aps5_f64_round_even(uint2 a)
{
    const ulong x = aps5_f64_join(a);
    const int field = int(uint(x >> 52u) & 0x7ffu);
    if (aps5_f64_nan(x)) return aps5_f64_split(x | APS5_F64_QUIET);
    if (field >= 1075) return a;
    if (field < 1023) return aps5_f64_split((x & APS5_F64_SIGN) | ((x & APS5_F64_MAGNITUDE) > 0x3fe0000000000000ul ? APS5_F64_ONE : 0ul));
    const ulong unit = 1ul << uint(1075 - field);
    ulong rounded = x + (unit >> 1u);
    if ((rounded & (unit - 1ul)) == 0ul) rounded &= ~unit;
    return aps5_f64_split(rounded & ~(unit - 1ul));
}

static inline uint2 aps5_f64_floor(uint2 a)
{
    return aps5_f64_split(aps5_f64_floored(aps5_f64_join(a)));
}

static inline uint2 aps5_f64_ceil(uint2 a)
{
    const ulong x = aps5_f64_join(a);
    const ulong truncated = aps5_f64_truncate(x);
    const bool above = (x & APS5_F64_SIGN) == 0ul && !aps5_f64_nan(x) && truncated != x;
    return aps5_f64_split(above ? aps5_f64_sum(truncated, APS5_F64_ONE) : truncated);
}

static inline uint2 aps5_f64_trunc(uint2 a)
{
    return aps5_f64_split(aps5_f64_truncate(aps5_f64_join(a)));
}

static inline uint2 aps5_f64_fract(uint2 a)
{
    const ulong x = aps5_f64_join(a);
    if (aps5_f64_nan(x)) return aps5_f64_split(x | APS5_F64_QUIET);
    const ulong fraction = aps5_f64_sum(x, aps5_f64_floored(x) ^ APS5_F64_SIGN);
    return aps5_f64_split(aps5_f64_nan(fraction) ? fraction : min(fraction, APS5_F64_ONE - 1ul));
}

static inline uint2 aps5_f64_frexp_mantissa(uint2 a)
{
    const ulong x = aps5_f64_join(a);
    if (aps5_f64_nan(x)) return aps5_f64_split(x | APS5_F64_QUIET);
    if (aps5_f64_special(x) || aps5_f64_zero(x)) return a;
    const aps5_f64_number number = aps5_f64_decode(x);
    return aps5_f64_split(number.sign | 0x3fe0000000000000ul | ((number.significand >> 10u) & APS5_F64_FRACTION));
}

static inline uint aps5_f64_frexp_exponent(uint2 a)
{
    const ulong x = aps5_f64_join(a);
    if (aps5_f64_special(x) || aps5_f64_zero(x)) return 0u;
    return as_type<uint>(aps5_f64_decode(x).exponent - 1022);
}

static inline uint2 aps5_f64_rcp(uint2 a)
{
    return aps5_f64_split(aps5_f64_reciprocal(aps5_f64_join(a)));
}

static inline uint2 aps5_f64_rsq(uint2 a)
{
    return aps5_f64_split(aps5_f64_reciprocal(aps5_f64_root(aps5_f64_join(a))));
}

static inline uint2 aps5_f64_sqrt(uint2 a)
{
    return aps5_f64_split(aps5_f64_root(aps5_f64_join(a)));
}

static inline uint2 aps5_f64_trig_preop(uint2 a, uint segment)
{
    const uint exponent = (a.y >> 20u) & 0x7ffu;
    const uint shift = min((segment & 31u) * 53u + (max(exponent, 1077u) - 1077u), 1201u);
    const uint word = shift >> 5u;
    const uint offset = shift & 31u;
    const ulong upper = (ulong(aps5_two_over_pi[word]) << 32u) | ulong(aps5_two_over_pi[word + 1u]);
    const uint lower = aps5_two_over_pi[word + 2u];
    const ulong window = offset == 0u ? upper : (upper << offset) | ulong(lower >> (32u - offset));
    const ulong mantissa = window >> 11u;
    if (mantissa == 0ul) return uint2(0u, 0u);
    const uint zeros = aps5_f64_leading(mantissa);
    const int bias = exponent >= 1968u ? 1098 : 970;
    return aps5_f64_split(aps5_f64_pack(0ul, bias - int(shift) + 63 - int(zeros), mantissa << (zeros - 1u)));
}

static inline float aps5_f64_to_f32(uint2 a)
{
    const ulong x = aps5_f64_join(a);
    const uint sign = a.y & 0x80000000u;
    if (aps5_f64_nan(x)) return as_type<float>(sign | 0x7fc00000u | uint((x & APS5_F64_FRACTION) >> 29u));
    const int exponent = int((a.y >> 20u) & 0x7ffu) - 896;
    if (exponent > 254) return as_type<float>(sign | 0x7f800000u);
    if (exponent < -24) return as_type<float>(sign);
    const ulong significand = (x & APS5_F64_FRACTION) | APS5_F64_IMPLICIT;
    const uint reduced = uint(aps5_f64_shift_jam(significand, uint(exponent < 1 ? 28 - exponent : 27)));
    const uint kept = reduced >> 2u;
    const uint dropped = reduced & 3u;
    const uint up = dropped > 2u || (dropped == 2u && (kept & 1u) != 0u) ? 1u : 0u;
    return as_type<float>(sign | ((uint(max(exponent, 1) - 1) << 23u) + kept + up));
}

static inline uint2 aps5_f64_from_f32(float a)
{
    const uint bits = as_type<uint>(a);
    const ulong sign = ulong(bits & 0x80000000u) << 32u;
    const uint field = (bits >> 23u) & 0xffu;
    const uint fraction = bits & 0x007fffffu;
    if (field == 0xffu) return aps5_f64_split(sign | APS5_F64_INFINITY | (ulong(fraction) << 29u) | (fraction != 0u ? APS5_F64_QUIET : 0ul));
    if (field != 0u) return aps5_f64_split(sign | (ulong(field + 896u) << 52u) | (ulong(fraction) << 29u));
    if (fraction == 0u) return aps5_f64_split(sign);
    const uint zeros = clz(fraction);
    return aps5_f64_split(sign | ((ulong(904u - zeros) << 52u) + (ulong(fraction << zeros) << 21u)));
}

static inline uint2 aps5_f64_from_s32(uint a)
{
    const bool negative = (a & 0x80000000u) != 0u;
    return aps5_f64_split(aps5_f64_from_magnitude(negative ? APS5_F64_SIGN : 0ul, negative ? 0u - a : a));
}

static inline uint2 aps5_f64_from_u32(uint a)
{
    return aps5_f64_split(aps5_f64_from_magnitude(0ul, a));
}

static inline uint aps5_f64_to_s32(uint2 a)
{
    const ulong x = aps5_f64_join(a);
    if (aps5_f64_nan(x)) return 0u;
    const bool negative = (a.y & 0x80000000u) != 0u;
    const uint magnitude = aps5_f64_to_word(x, negative ? 0x80000000u : 0x7fffffffu);
    return negative ? 0u - magnitude : magnitude;
}

static inline uint aps5_f64_to_u32(uint2 a)
{
    const ulong x = aps5_f64_join(a);
    return aps5_f64_nan(x) || (a.y & 0x80000000u) != 0u ? 0u : aps5_f64_to_word(x, 0xffffffffu);
}

static inline float aps5_f64_fma_scale_f32(float a, float b, float c, uint scale)
{
    const uint x = as_type<uint>(a);
    const uint y = as_type<uint>(b);
    const uint z = as_type<uint>(c);
    const uint magnitudeX = x & 0x7fffffffu;
    const uint magnitudeY = y & 0x7fffffffu;
    const uint magnitudeZ = z & 0x7fffffffu;
    const uint sign = (x ^ y) & 0x80000000u;
    const uint signZ = z & 0x80000000u;
    if (magnitudeX > 0x7f800000u) return as_type<float>(x | 0x00400000u);
    if (magnitudeY > 0x7f800000u) return as_type<float>(y | 0x00400000u);
    if ((magnitudeX == 0x7f800000u && magnitudeY == 0u) || (magnitudeX == 0u && magnitudeY == 0x7f800000u)) return as_type<float>(0xffc00000u);
    if (magnitudeZ > 0x7f800000u) return as_type<float>(z | 0x00400000u);
    if (magnitudeX == 0x7f800000u || magnitudeY == 0x7f800000u) return as_type<float>(magnitudeZ == 0x7f800000u && signZ != sign ? 0xffc00000u : sign | 0x7f800000u);
    if (magnitudeZ == 0x7f800000u) return c;
    const uint fieldX = magnitudeX >> 23u;
    const uint fieldY = magnitudeY >> 23u;
    const uint fieldZ = magnitudeZ >> 23u;
    ulong product = ulong((x & 0x007fffffu) | (fieldX != 0u ? 0x00800000u : 0u)) * ulong((y & 0x007fffffu) | (fieldY != 0u ? 0x00800000u : 0u));
    ulong addend = ulong((z & 0x007fffffu) | (fieldZ != 0u ? 0x00800000u : 0u));
    if (product == 0ul && addend == 0ul) return as_type<float>(sign & signZ);
    int exponent = int(max(fieldX, 1u)) + int(max(fieldY, 1u)) - 300;
    int exponentZ = int(max(fieldZ, 1u)) - 150;
    if (product != 0ul) {
        const uint shift = aps5_f64_leading(product) - 1u;
        product <<= shift;
        exponent -= int(shift);
    }
    if (addend != 0ul) {
        const uint shift = aps5_f64_leading(addend) - 1u;
        addend <<= shift;
        exponentZ -= int(shift);
    }
    const bool leads = addend == 0ul || (product != 0ul && (exponent > exponentZ || (exponent == exponentZ && product >= addend)));
    const ulong large = leads ? product : addend;
    const ulong small = leads ? addend : product;
    const int distance = leads ? exponent - exponentZ : exponentZ - exponent;
    const ulong aligned = small == 0ul ? 0ul : aps5_f64_shift_jam(small, uint(min(distance, 64)));
    ulong magnitude = sign == signZ ? large + aligned : large - aligned;
    if (magnitude == 0ul) return as_type<float>(0u);
    int top = (leads ? exponent : exponentZ) + clamp(as_type<int>(scale), -8192, 8192);
    if ((magnitude & APS5_F64_SIGN) != 0ul) {
        magnitude = aps5_f64_shift_jam(magnitude, 1u);
        top += 1;
    } else {
        const uint shift = aps5_f64_leading(magnitude) - 1u;
        magnitude <<= shift;
        top -= int(shift);
    }
    int biased = top + 189;
    uint reduced = uint(aps5_f64_shift_jam(magnitude, 32u));
    if (biased < 1) {
        reduced = uint(aps5_f64_shift_jam(ulong(reduced), uint(min(1 - biased, 64))));
        biased = 1;
    }
    const uint kept = reduced >> 7u;
    const uint dropped = reduced & 0x7fu;
    const uint up = dropped > 0x40u || (dropped == 0x40u && (kept & 1u) != 0u) ? 1u : 0u;
    const uint packed = (uint(min(biased, 255) - 1) << 23u) + kept + up;
    return as_type<float>((leads ? sign : signZ) | min(packed, 0x7f800000u));
}

)MSL";

std::string_view Function(IrOpcode opcode) {
    switch (opcode) {
    case IrOpcode::FPAdd64: return "aps5_f64_add";
    case IrOpcode::FPMul64: return "aps5_f64_mul";
    case IrOpcode::FPFma64:
    case IrOpcode::FPFmaScale64: return "aps5_f64_fma";
    case IrOpcode::FPFmaScale32: return "aps5_f64_fma_scale_f32";
    case IrOpcode::FPMin64: return "aps5_f64_min";
    case IrOpcode::FPMax64: return "aps5_f64_max";
    case IrOpcode::FPSaturate64: return "aps5_f64_saturate";
    case IrOpcode::FPLdexp64: return "aps5_f64_ldexp";
    case IrOpcode::FPRoundEven64: return "aps5_f64_round_even";
    case IrOpcode::FPFloor64: return "aps5_f64_floor";
    case IrOpcode::FPCeil64: return "aps5_f64_ceil";
    case IrOpcode::FPTrunc64: return "aps5_f64_trunc";
    case IrOpcode::FPFract64: return "aps5_f64_fract";
    case IrOpcode::FPFrexpMant64: return "aps5_f64_frexp_mantissa";
    case IrOpcode::FPFrexpExp64: return "aps5_f64_frexp_exponent";
    case IrOpcode::FPRcp64: return "aps5_f64_rcp";
    case IrOpcode::FPRsq64: return "aps5_f64_rsq";
    case IrOpcode::FPSqrt64: return "aps5_f64_sqrt";
    case IrOpcode::FPTrigPreop64: return "aps5_f64_trig_preop";
    case IrOpcode::ConvertF32F64: return "aps5_f64_to_f32";
    case IrOpcode::ConvertF64F32: return "aps5_f64_from_f32";
    case IrOpcode::ConvertF64S32: return "aps5_f64_from_s32";
    case IrOpcode::ConvertF64U32: return "aps5_f64_from_u32";
    case IrOpcode::ConvertS32F64: return "aps5_f64_to_s32";
    case IrOpcode::ConvertU32F64: return "aps5_f64_to_u32";
    default: throw std::runtime_error("MSL emitter: the opcode is not a 64-bit float operation");
    }
}

}

std::string_view MslFloat64Prelude() {
    return Prelude;
}

std::string MslFloat64(IrOpcode opcode, std::span<const std::string> arguments) {
    std::string text(Function(opcode));
    for (std::size_t index = 0; index < arguments.size(); ++index) text += (index == 0u ? "(" : ", ") + arguments[index];
    if (opcode == IrOpcode::FPFma64) text += ", 0u";
    return text + ")";
}

}
