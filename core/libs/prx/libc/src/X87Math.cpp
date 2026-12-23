#if defined(__aarch64__)

#include "prx/libc/include/X87Math.hpp"
#include "prx/libc/src/X87SoftFloat.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/Api.hpp"
#include <bit>
#include <cctype>
#include <cerrno>
#include <climits>

extern "C" extFloat80_t softfloat_normRoundPackToExtF80(bool sign, int_fast32_t exponent, uint_fast64_t significand, uint_fast64_t extra, uint_fast8_t precision);

namespace X87Math {

namespace {

constexpr std::uint16_t ExponentMask = 0x7fff;
constexpr std::uint16_t SignMask = 0x8000;
constexpr int Bias = 0x3fff;

struct Parts {
    bool negative;
    int exponent;
    std::uint64_t significand;
};

int Field(const X87LongDouble x) { return x.signExponent & ExponentMask; }

bool Negative(const X87LongDouble x) { return (x.signExponent & SignMask) != 0; }

bool Special(const X87LongDouble x) { return Field(x) == ExponentMask; }

bool Zero(const X87LongDouble x) { return x.mantissa == 0 && Field(x) == 0; }

Parts Normalized(const X87LongDouble x) {
    int exponent = Field(x) == 0 ? 1 : Field(x);
    std::uint64_t significand = x.mantissa;
    const int shift = std::countl_zero(significand);
    significand <<= shift;
    exponent -= shift;
    return {Negative(x), exponent, significand};
}

std::uint_fast8_t CurrentMode() {
    static constexpr std::uint_fast8_t Modes[4] = {softfloat_round_near_even, softfloat_round_min, softfloat_round_max, softfloat_round_minMag};
    return Modes[(GuestCpu::X87Control() >> 10) & 3u];
}

X87LongDouble Pack(const bool negative, const int exponent, const std::uint64_t significand, const std::uint64_t extra, const bool fullPrecision = false) {
    X87SoftFloat::Prepare();
    if (fullPrecision) extF80_roundingPrecision = 80;
    const auto bits = softfloat_normRoundPackToExtF80(negative, exponent, significand, extra, extF80_roundingPrecision);
    X87SoftFloat::Publish();
    return X87SoftFloat::FromBits(bits);
}

X87LongDouble Quieted(const X87LongDouble x, const X87LongDouble y) { return x + y; }

X87LongDouble Invalid() { return X87LongDouble::Indefinite(); }

template<typename Operation>
X87LongDouble ThroughDouble(const X87LongDouble x, const Operation operation) {
    if (isnan(x) || x.IsUnsupported()) return Quieted(x, x);
    const auto status = GuestCpu::X87Status();
    const double input = static_cast<double>(x);
    const auto fpsr = GuestCpu::Fpsr();
    GuestCpu::SetFpsr(fpsr & ~GuestCpu::FpsrExceptions);
    const double result = operation(input);
    const auto raised = GuestCpu::Fpsr();
    GuestCpu::SetFpsr(fpsr);
    std::uint16_t flags = x.IsDenormal() ? 0x02u : 0u;
    if (raised & GuestCpu::FpsrInvalid) flags |= 0x01u;
    if (raised & GuestCpu::FpsrDivideByZero) flags |= 0x04u;
    if (raised & GuestCpu::FpsrOverflow) flags |= 0x08u;
    if (raised & GuestCpu::FpsrUnderflow) flags |= 0x10u;
    if (raised & GuestCpu::FpsrInexact) flags |= 0x20u;
    GuestCpu::SetX87Status(static_cast<std::uint16_t>(status | flags));
    return X87LongDouble(result);
}

void RaiseDenormal(const X87LongDouble x, const X87LongDouble y) {
    if (x.IsDenormal() || y.IsDenormal()) GuestCpu::SetX87Status(static_cast<std::uint16_t>(GuestCpu::X87Status() | 0x02u));
}

template<typename Operation>
X87LongDouble Rounded(const X87LongDouble x, const Operation operation) {
    if (x.IsUnsupported()) return X87LongDouble::Indefinite();
    X87SoftFloat::Prepare();
    const auto bits = operation(X87SoftFloat::Bits(x));
    X87SoftFloat::Publish(x.IsDenormal());
    return X87SoftFloat::FromBits(bits);
}

constexpr int HostToX87(const int exceptions) {
    int flags = 0;
    if (exceptions & FE_INVALID) flags |= 0x01;
    if (exceptions & FE_DIVBYZERO) flags |= 0x04;
    if (exceptions & FE_OVERFLOW) flags |= 0x08;
    if (exceptions & FE_UNDERFLOW) flags |= 0x10;
    if (exceptions & FE_INEXACT) flags |= 0x20;
    return flags;
}

constexpr int X87ToHost(const int flags) {
    int exceptions = 0;
    if (flags & 0x01) exceptions |= FE_INVALID;
    if (flags & 0x04) exceptions |= FE_DIVBYZERO;
    if (flags & 0x08) exceptions |= FE_OVERFLOW;
    if (flags & 0x10) exceptions |= FE_UNDERFLOW;
    if (flags & 0x20) exceptions |= FE_INEXACT;
    return exceptions;
}

void SetX87Flags(const int exceptions, const int values) {
    const auto mask = static_cast<std::uint16_t>(HostToX87(exceptions));
    const auto bits = static_cast<std::uint16_t>(HostToX87(values & exceptions));
    GuestCpu::SetX87Status(static_cast<std::uint16_t>((GuestCpu::X87Status() & ~mask) | bits));
}

struct Division {
    bool negative;
    int exponent;
    unsigned __int128 remainder;
    std::uint64_t quotient;
    bool zero;
};

Division Divide(const X87LongDouble x, const X87LongDouble y, const bool nearest) {
    const Parts dividend = Normalized(x);
    const Parts divisor = Normalized(y);
    const int distance = dividend.exponent - divisor.exponent;
    unsigned __int128 remainder = dividend.significand;
    std::uint64_t quotient = 0;
    int exponent = dividend.exponent;
    if (distance >= 0) {
        exponent = divisor.exponent;
        for (int step = 0; step <= distance; ++step) {
            quotient <<= 1;
            if (remainder >= divisor.significand) {
                remainder -= divisor.significand;
                quotient |= 1;
            }
            if (step < distance) remainder <<= 1;
        }
    }
    bool negative = dividend.negative;
    if (nearest) {
        if (distance >= 0) {
            const unsigned __int128 twice = remainder << 1;
            if (twice > divisor.significand || (twice == divisor.significand && (quotient & 1u) != 0)) {
                remainder = divisor.significand - remainder;
                negative = !negative;
                ++quotient;
            }
        } else if (distance == -1 && dividend.significand > divisor.significand) {
            remainder = (static_cast<unsigned __int128>(divisor.significand) << 1) - dividend.significand;
            exponent = dividend.exponent;
            negative = !negative;
            quotient = 1;
        }
    }
    return {negative, exponent, remainder, quotient, remainder == 0};
}

X87LongDouble Remainder(const X87LongDouble x, const X87LongDouble y, const bool nearest, int* quotient) {
    if (quotient != nullptr) *quotient = 0;
    if (x.IsUnsupported() || y.IsUnsupported()) return Invalid();
    if (isnan(x) || isnan(y)) return Quieted(x, y);
    if (isinf(x) || Zero(y)) return Invalid();
    RaiseDenormal(x, y);
    if (isinf(y) || Zero(x)) return x;
    const Division division = Divide(x, y, nearest);
    if (quotient != nullptr) {
        const int magnitude = static_cast<int>(division.quotient & 0x7fffffffu);
        *quotient = Negative(x) != Negative(y) ? -magnitude : magnitude;
    }
    if (division.zero) return X87LongDouble(0, Negative(x) ? SignMask : 0, nullptr);
    const auto bits = softfloat_normRoundPackToExtF80(division.negative, division.exponent, static_cast<std::uint64_t>(division.remainder), 0, 80);
    return X87SoftFloat::FromBits(bits);
}

struct Wide {
    std::uint64_t words[3];
};

Wide ShiftRightJam(Wide value, int count) {
    if (count <= 0) return value;
    bool sticky = false;
    while (count >= 64) {
        sticky = sticky || value.words[2] != 0;
        value.words[2] = value.words[1];
        value.words[1] = value.words[0];
        value.words[0] = 0;
        count -= 64;
        if (value.words[0] == 0 && value.words[1] == 0 && value.words[2] == 0) break;
    }
    if (count > 0 && count < 64) {
        sticky = sticky || (value.words[2] << (64 - count)) != 0;
        value.words[2] = (value.words[2] >> count) | (value.words[1] << (64 - count));
        value.words[1] = (value.words[1] >> count) | (value.words[0] << (64 - count));
        value.words[0] >>= count;
    }
    if (sticky) value.words[2] |= 1;
    return value;
}

bool Less(const Wide& left, const Wide& right) {
    for (int index = 0; index < 3; ++index) {
        if (left.words[index] != right.words[index]) return left.words[index] < right.words[index];
    }
    return false;
}

Wide Add(const Wide& left, const Wide& right) {
    Wide sum{};
    unsigned carry = 0;
    for (int index = 2; index >= 0; --index) {
        const unsigned __int128 value = static_cast<unsigned __int128>(left.words[index]) + right.words[index] + carry;
        sum.words[index] = static_cast<std::uint64_t>(value);
        carry = static_cast<unsigned>(value >> 64);
    }
    return sum;
}

Wide Subtract(const Wide& left, const Wide& right) {
    Wide difference{};
    unsigned borrow = 0;
    for (int index = 2; index >= 0; --index) {
        const std::uint64_t value = left.words[index] - right.words[index] - borrow;
        borrow = (left.words[index] < right.words[index] || (left.words[index] == right.words[index] && borrow != 0)) ? 1 : 0;
        difference.words[index] = value;
    }
    return difference;
}

}

namespace {

bool Letters(const char* text, const char* word) {
    for (; *word != '\0'; ++text, ++word) {
        if (std::tolower(static_cast<unsigned char>(*text)) != *word) return false;
    }
    return true;
}

X87LongDouble FromWide(const X87LiteralDetail::Wide& value, const bool sticky, const int exponent, const bool negative) {
    const int bits = value.Bits();
    if (bits == 0) return X87LongDouble(0, negative ? SignMask : 0, nullptr);
    std::uint64_t significand = 0;
    std::uint64_t extra = 0;
    for (int bit = 0; bit < 64; ++bit) {
        if (value.Bit(bits - 1 - bit)) significand |= 1ull << (63 - bit);
        if (value.Bit(bits - 65 - bit)) extra |= 1ull << (63 - bit);
    }
    if (sticky || value.AnyBelow(bits - 128)) extra |= 1;
    const long long biased = static_cast<long long>(exponent) + bits - 1 + Bias;
    const int clamped = biased > 70000 ? 70000 : (biased < -70000 ? -70000 : static_cast<int>(biased));
    X87SoftFloat::Prepare();
    softfloat_roundingMode = CurrentMode();
    extF80_roundingPrecision = 80;
    const auto packed = softfloat_normRoundPackToExtF80(negative, clamped, significand, extra, 80);
    const auto flags = softfloat_exceptionFlags;
    if ((flags & (softfloat_flag_overflow | softfloat_flag_underflow)) != 0) errno = ERANGE;
    return X87SoftFloat::FromBits(packed);
}

X87LongDouble ParseHexadecimal(const char* text, const char** end, const bool negative) {
    X87LiteralDetail::Wide value;
    long long exponent = 0;
    bool point = false;
    bool any = false;
    bool sticky = false;
    int digits = 0;
    const char* cursor = text;
    for (;; ++cursor) {
        if (*cursor == '.' && !point) {
            point = true;
            continue;
        }
        const int digit = X87LiteralDetail::HexDigit(*cursor);
        if (digit < 0) break;
        any = true;
        if (digits < 40) {
            value.MultiplyAdd(16, static_cast<std::uint32_t>(digit));
            if (value.used != 0) ++digits;
            if (point) exponent -= 4;
        } else {
            sticky = sticky || digit != 0;
            if (!point) exponent += 4;
        }
    }
    if (!any) return X87LongDouble();
    if (*cursor == 'p' || *cursor == 'P') {
        const char* scan = cursor + 1;
        bool negativeExponent = false;
        if (*scan == '+' || *scan == '-') negativeExponent = *scan++ == '-';
        if (std::isdigit(static_cast<unsigned char>(*scan))) {
            long long binary = 0;
            for (; std::isdigit(static_cast<unsigned char>(*scan)); ++scan) {
                if (binary < 1000000) binary = binary * 10 + (*scan - '0');
            }
            exponent += negativeExponent ? -binary : binary;
            cursor = scan;
        }
    }
    *end = cursor;
    if (exponent > 100000) exponent = 100000;
    if (exponent < -100000) exponent = -100000;
    return FromWide(value, sticky, static_cast<int>(exponent), negative);
}

X87LongDouble ParseDecimal(const char* text, const char** end, const bool negative) {
    X87LiteralDetail::Wide value;
    long long exponent = 0;
    bool point = false;
    bool any = false;
    bool sticky = false;
    int digits = 0;
    const char* cursor = text;
    for (;; ++cursor) {
        if (*cursor == '.' && !point) {
            point = true;
            continue;
        }
        if (!std::isdigit(static_cast<unsigned char>(*cursor))) break;
        any = true;
        const int digit = *cursor - '0';
        if (digits < 40) {
            value.MultiplyAdd(10, static_cast<std::uint32_t>(digit));
            if (value.used != 0) ++digits;
            if (point) --exponent;
        } else {
            sticky = sticky || digit != 0;
            if (!point) ++exponent;
        }
    }
    if (!any) return X87LongDouble();
    if (*cursor == 'e' || *cursor == 'E') {
        const char* scan = cursor + 1;
        bool negativeExponent = false;
        if (*scan == '+' || *scan == '-') negativeExponent = *scan++ == '-';
        if (std::isdigit(static_cast<unsigned char>(*scan))) {
            long long decimal = 0;
            for (; std::isdigit(static_cast<unsigned char>(*scan)); ++scan) {
                if (decimal < 1000000) decimal = decimal * 10 + (*scan - '0');
            }
            exponent += negativeExponent ? -decimal : decimal;
            cursor = scan;
        }
    }
    *end = cursor;
    if (value.used == 0) return X87LongDouble(0, negative ? SignMask : 0, nullptr);
    if (exponent + digits > 4940) return FromWide(value, false, 70000, negative);
    if (exponent + digits < -4960) return FromWide(value, false, -70000, negative);
    if (exponent >= 0) {
        value.MultiplyByPowerOfTen(static_cast<int>(exponent));
        return FromWide(value, sticky, 0, negative);
    }
    X87LiteralDetail::Wide divisor;
    divisor.limbs[0] = 1;
    divisor.used = 1;
    divisor.MultiplyByPowerOfTen(static_cast<int>(-exponent));
    const int shift = 132 + divisor.Bits() - value.Bits();
    if (shift > 0) value.ShiftLeft(shift);
    X87LiteralDetail::Wide quotient;
    for (int bit = value.Bits() - divisor.Bits(); bit >= 0; --bit) {
        quotient.MultiplyAdd(2, 0);
        if (value.NotLess(divisor, bit)) {
            value.Subtract(divisor, bit);
            if (quotient.used == 0) quotient.used = 1;
            quotient.limbs[0] |= 1u;
        }
    }
    return FromWide(quotient, sticky || value.used != 0, shift > 0 ? -shift : 0, negative);
}

}

X87LongDouble strtold(const char* text, char** end) {
    const char* cursor = text;
    while (std::isspace(static_cast<unsigned char>(*cursor))) ++cursor;
    bool negative = false;
    if (*cursor == '+' || *cursor == '-') negative = *cursor++ == '-';
    const char* stop = text;
    X87LongDouble value;
    if (Letters(cursor, "inf")) {
        stop = cursor + (Letters(cursor, "infinity") ? 8 : 3);
        value = std::numeric_limits<X87LongDouble>::infinity();
        if (negative) value = -value;
    } else if (Letters(cursor, "nan")) {
        stop = cursor + 3;
        if (*stop == '(') {
            const char* scan = stop + 1;
            while (std::isalnum(static_cast<unsigned char>(*scan)) || *scan == '_') ++scan;
            if (*scan == ')') stop = scan + 1;
        }
        value = std::numeric_limits<X87LongDouble>::quiet_NaN();
        if (negative) value = -value;
    } else if (cursor[0] == '0' && (cursor[1] == 'x' || cursor[1] == 'X') &&
               (X87LiteralDetail::HexDigit(cursor[2]) >= 0 || (cursor[2] == '.' && X87LiteralDetail::HexDigit(cursor[3]) >= 0))) {
        value = ParseHexadecimal(cursor + 2, &stop, negative);
    } else if (std::isdigit(static_cast<unsigned char>(cursor[0])) || (cursor[0] == '.' && std::isdigit(static_cast<unsigned char>(cursor[1])))) {
        value = ParseDecimal(cursor, &stop, negative);
    }
    if (end != nullptr) *end = const_cast<char*>(stop);
    return value;
}

int feclearexcept(const int exceptions) {
    SetX87Flags(exceptions, 0);
    return std::feclearexcept(exceptions);
}

int fegetenv(fenv_t* environment) {
    environment->control = GuestCpu::X87Control();
    environment->status = GuestCpu::X87Status();
    return std::fegetenv(&environment->host);
}

int fegetexceptflag(fexcept_t* flags, const int exceptions) {
    *flags = fetestexcept(exceptions);
    return 0;
}

int fegetround() { return std::fegetround(); }

int feholdexcept(fenv_t* environment) {
    fegetenv(environment);
    GuestCpu::SetX87Status(static_cast<std::uint16_t>(environment->status & ~0x3fu));
    return std::feclearexcept(FE_ALL_EXCEPT);
}

int feraiseexcept(const int exceptions) { return std::feraiseexcept(exceptions); }

int fesetenv(const fenv_t* environment) {
    GuestCpu::SetX87Control(environment->control);
    GuestCpu::SetX87Status(environment->status);
    return std::fesetenv(&environment->host);
}

int fesetenv(const std::fenv_t* environment) {
    GuestCpu::SetX87Control(0x037f);
    GuestCpu::SetX87Status(0);
    return std::fesetenv(environment);
}

int fesetexceptflag(const fexcept_t* flags, const int exceptions) {
    SetX87Flags(exceptions, *flags);
    std::feclearexcept(exceptions);
    return std::feraiseexcept(*flags & exceptions);
}

int fesetround(const int mode) {
    int field;
    switch (mode) {
    case FE_TONEAREST: field = 0; break;
    case FE_DOWNWARD: field = 1; break;
    case FE_UPWARD: field = 2; break;
    case FE_TOWARDZERO: field = 3; break;
    default: return -1;
    }
    GuestCpu::SetX87Control(static_cast<std::uint16_t>((GuestCpu::X87Control() & ~0x0c00u) | (field << 10)));
    return std::fesetround(mode);
}

int fetestexcept(const int exceptions) { return (std::fetestexcept(exceptions) | X87ToHost(GuestCpu::X87Status())) & exceptions; }

int feupdateenv(const fenv_t* environment) {
    const int host = std::fetestexcept(FE_ALL_EXCEPT);
    const auto x87 = static_cast<std::uint16_t>(GuestCpu::X87Status() & 0x3fu);
    fesetenv(environment);
    GuestCpu::SetX87Status(static_cast<std::uint16_t>(GuestCpu::X87Status() | x87));
    return std::feraiseexcept(host);
}

X87LongDouble abs(const X87LongDouble x) { return fabs(x); }

X87LongDouble fabs(const X87LongDouble x) { return X87LongDouble(x.mantissa, static_cast<std::uint16_t>(x.signExponent & ExponentMask), nullptr); }

X87LongDouble copysign(const X87LongDouble magnitude, const X87LongDouble sign) {
    return X87LongDouble(magnitude.mantissa, static_cast<std::uint16_t>((magnitude.signExponent & ExponentMask) | (sign.signExponent & SignMask)), nullptr);
}

bool signbit(const X87LongDouble x) { return Negative(x); }

bool isnan(const X87LongDouble x) { return Special(x) && (x.mantissa << 1) != 0; }

bool isinf(const X87LongDouble x) { return Special(x) && (x.mantissa << 1) == 0; }

bool isfinite(const X87LongDouble x) { return !Special(x); }

bool isnormal(const X87LongDouble x) { return fpclassify(x) == FP_NORMAL; }

int fpclassify(const X87LongDouble x) {
    if (Special(x)) return isnan(x) ? FP_NAN : FP_INFINITE;
    if (Field(x) == 0) return x.mantissa == 0 ? FP_ZERO : FP_SUBNORMAL;
    return FP_NORMAL;
}

bool isless(const X87LongDouble x, const X87LongDouble y) { return !isnan(x) && !isnan(y) && x < y; }

bool isgreater(const X87LongDouble x, const X87LongDouble y) { return !isnan(x) && !isnan(y) && x > y; }

X87LongDouble sqrt(const X87LongDouble x) {
    return Rounded(x, [](const extFloat80_t bits) { return extF80_sqrt(bits); });
}

X87LongDouble scalbn(const X87LongDouble x, const int exponent) {
    if (Special(x)) return isnan(x) ? Quieted(x, x) : x;
    if (x.mantissa == 0) return x;
    const Parts parts = Normalized(x);
    const int clamped = exponent > 70000 ? 70000 : (exponent < -70000 ? -70000 : exponent);
    RaiseDenormal(x, x);
    return Pack(parts.negative, parts.exponent + clamped, parts.significand, 0, true);
}

X87LongDouble ldexp(const X87LongDouble x, const int exponent) { return scalbn(x, exponent); }

X87LongDouble frexp(const X87LongDouble x, int* exponent) {
    *exponent = 0;
    if (Special(x)) return isnan(x) ? Quieted(x, x) : x;
    if (x.mantissa == 0) return x;
    const Parts parts = Normalized(x);
    *exponent = parts.exponent - (Bias - 1);
    return X87LongDouble(parts.significand, static_cast<std::uint16_t>((Bias - 1) | (parts.negative ? SignMask : 0)), nullptr);
}

int ilogb(const X87LongDouble x) {
    if (isnan(x)) return FP_ILOGBNAN;
    if (isinf(x)) return INT_MAX;
    if (x.mantissa == 0) return FP_ILOGB0;
    return Normalized(x).exponent - Bias;
}

X87LongDouble logb(const X87LongDouble x) {
    if (isnan(x)) return Quieted(x, x);
    if (isinf(x)) return fabs(x);
    if (x.mantissa == 0) return -X87LongDouble(1) / X87LongDouble(0);
    return X87LongDouble(Normalized(x).exponent - Bias);
}

X87LongDouble floor(const X87LongDouble x) {
    return Rounded(x, [](const extFloat80_t bits) { return extF80_roundToInt(bits, softfloat_round_min, false); });
}

X87LongDouble ceil(const X87LongDouble x) {
    return Rounded(x, [](const extFloat80_t bits) { return extF80_roundToInt(bits, softfloat_round_max, false); });
}

X87LongDouble trunc(const X87LongDouble x) {
    return Rounded(x, [](const extFloat80_t bits) { return extF80_roundToInt(bits, softfloat_round_minMag, false); });
}

X87LongDouble round(const X87LongDouble x) {
    return Rounded(x, [](const extFloat80_t bits) { return extF80_roundToInt(bits, softfloat_round_near_maxMag, false); });
}

X87LongDouble rint(const X87LongDouble x) {
    const auto mode = CurrentMode();
    return Rounded(x, [mode](const extFloat80_t bits) { return extF80_roundToInt(bits, mode, true); });
}

X87LongDouble nearbyint(const X87LongDouble x) {
    const auto mode = CurrentMode();
    return Rounded(x, [mode](const extFloat80_t bits) { return extF80_roundToInt(bits, mode, false); });
}

long long llrint(const X87LongDouble x) {
    const auto mode = CurrentMode();
    X87SoftFloat::Prepare();
    const auto value = extF80_to_i64(X87SoftFloat::Bits(x), mode, true);
    X87SoftFloat::Publish(x.IsDenormal());
    return value;
}

X87LongDouble modf(const X87LongDouble x, X87LongDouble* integral) {
    if (isnan(x)) {
        *integral = Quieted(x, x);
        return *integral;
    }
    *integral = trunc(x);
    if (isinf(x)) return copysign(X87LongDouble(), x);
    return copysign(x - *integral, x);
}

X87LongDouble nextafter(const X87LongDouble x, const X87LongDouble toward) {
    if (isnan(x) || isnan(toward)) return Quieted(x, toward);
    if (x == toward) return toward;
    if (x.mantissa == 0 && Field(x) == 0) return X87LongDouble(1, static_cast<std::uint16_t>(toward.signExponent & SignMask), nullptr);
    const bool away = (x < toward) != Negative(x);
    std::uint64_t mantissa = x.mantissa;
    int field = Field(x);
    if (away) {
        if (++mantissa == 0) {
            mantissa = 0x8000000000000000ull;
            ++field;
        } else if (field == 0 && mantissa == 0x8000000000000000ull) {
            field = 1;
        }
    } else {
        if (field != 0 && mantissa == 0x8000000000000000ull) {
            --field;
            mantissa = field == 0 ? 0x7fffffffffffffffull : 0xffffffffffffffffull;
        } else {
            --mantissa;
        }
    }
    const X87LongDouble result(mantissa, static_cast<std::uint16_t>(field | (x.signExponent & SignMask)), nullptr);
    if (field == ExponentMask) return X87LongDouble(x) * X87LongDouble(2) * std::numeric_limits<X87LongDouble>::max();
    if (field == 0) {
        X87SoftFloat::Prepare();
        softfloat_exceptionFlags = softfloat_flag_underflow | softfloat_flag_inexact;
        X87SoftFloat::Publish();
    }
    return result;
}

X87LongDouble fmod(const X87LongDouble x, const X87LongDouble y) { return Remainder(x, y, false, nullptr); }

X87LongDouble remainder(const X87LongDouble x, const X87LongDouble y) { return Remainder(x, y, true, nullptr); }

X87LongDouble remquo(const X87LongDouble x, const X87LongDouble y, int* quotient) { return Remainder(x, y, true, quotient); }

X87LongDouble fma(const X87LongDouble x, const X87LongDouble y, const X87LongDouble z) {
    if (Special(x) || Special(y) || Special(z) || x.mantissa == 0 || y.mantissa == 0 || z.mantissa == 0) {
        if (isnan(x) || isnan(y) || isnan(z)) return Quieted(Quieted(x, y), z);
        if ((isinf(x) && y.mantissa == 0 && !Special(y)) || (isinf(y) && x.mantissa == 0 && !Special(x))) return Invalid();
        if (z.mantissa == 0 && !Special(z) && !Special(x) && !Special(y) && x.mantissa != 0 && y.mantissa != 0) {
            const Parts left = Normalized(x);
            const Parts right = Normalized(y);
            const unsigned __int128 product = static_cast<unsigned __int128>(left.significand) * right.significand;
            return Pack(left.negative != right.negative, left.exponent + right.exponent - Bias + 1, static_cast<std::uint64_t>(product >> 64),
                        static_cast<std::uint64_t>(product));
        }
        return x * y + z;
    }
    const Parts left = Normalized(x);
    const Parts right = Normalized(y);
    const Parts addend = Normalized(z);
    const bool productNegative = left.negative != right.negative;
    const unsigned __int128 product = static_cast<unsigned __int128>(left.significand) * right.significand;
    Wide productWide{{static_cast<std::uint64_t>(product >> 64), static_cast<std::uint64_t>(product), 0}};
    int productExponent = left.exponent + right.exponent - Bias + 1;
    Wide addendWide{{addend.significand, 0, 0}};
    int addendExponent = addend.exponent;
    if ((productWide.words[0] >> 63) == 0) {
        productWide.words[0] = (productWide.words[0] << 1) | (productWide.words[1] >> 63);
        productWide.words[1] <<= 1;
        --productExponent;
    }
    productWide = ShiftRightJam(productWide, 1);
    addendWide = ShiftRightJam(addendWide, 1);
    ++productExponent;
    ++addendExponent;
    int exponent;
    if (productExponent >= addendExponent) {
        addendWide = ShiftRightJam(addendWide, productExponent - addendExponent);
        exponent = productExponent;
    } else {
        productWide = ShiftRightJam(productWide, addendExponent - productExponent);
        exponent = addendExponent;
    }
    Wide sum;
    bool negative;
    if (productNegative == addend.negative) {
        sum = Add(productWide, addendWide);
        negative = productNegative;
    } else if (Less(productWide, addendWide)) {
        sum = Subtract(addendWide, productWide);
        negative = addend.negative;
    } else {
        sum = Subtract(productWide, addendWide);
        negative = productNegative;
    }
    if (sum.words[0] == 0 && sum.words[1] == 0 && sum.words[2] == 0) {
        return X87LongDouble(0, CurrentMode() == softfloat_round_min ? SignMask : 0, nullptr);
    }
    while (sum.words[0] == 0) {
        sum.words[0] = sum.words[1];
        sum.words[1] = sum.words[2];
        sum.words[2] = 0;
        exponent -= 64;
    }
    const int shift = std::countl_zero(sum.words[0]);
    if (shift != 0) {
        sum.words[0] = (sum.words[0] << shift) | (sum.words[1] >> (64 - shift));
        sum.words[1] = (sum.words[1] << shift) | (sum.words[2] >> (64 - shift));
        sum.words[2] <<= shift;
        exponent -= shift;
    }
    return Pack(negative, exponent, sum.words[0], sum.words[1] | (sum.words[2] != 0 ? 1u : 0u));
}

X87LongDouble fmax(const X87LongDouble x, const X87LongDouble y) {
    if (isnan(x)) return isnan(y) ? Quieted(x, y) : y;
    if (isnan(y)) return x;
    if (x.mantissa == 0 && y.mantissa == 0 && !Special(x) && !Special(y)) return Negative(x) ? y : x;
    return x < y ? y : x;
}

X87LongDouble fmin(const X87LongDouble x, const X87LongDouble y) {
    if (isnan(x)) return isnan(y) ? Quieted(x, y) : y;
    if (isnan(y)) return x;
    if (x.mantissa == 0 && y.mantissa == 0 && !Special(x) && !Special(y)) return Negative(x) ? x : y;
    return y < x ? y : x;
}

X87LongDouble exp(const X87LongDouble x) { return expl_nid_postfix(x); }

X87LongDouble log(const X87LongDouble x) { return logl_nid_postfix(x); }

X87LongDouble log1p(const X87LongDouble x) { return log1pl_nid_postfix(x); }

X87LongDouble pow(const X87LongDouble x, const X87LongDouble y) { return powl_nid_postfix(x, y); }

X87LongDouble hypot(const X87LongDouble x, const X87LongDouble y) { return hypotl_nid_postfix(x, y); }

X87LongDouble sin(const X87LongDouble x) { return sinl_nid_postfix(x); }

X87LongDouble cos(const X87LongDouble x) { return cosl_nid_postfix(x); }

X87LongDouble tan(const X87LongDouble x) { return tanl_nid_postfix(x); }

X87LongDouble asin(const X87LongDouble x) { return asinl_nid_postfix(x); }

X87LongDouble acos(const X87LongDouble x) { return acosl_nid_postfix(x); }

X87LongDouble atan(const X87LongDouble x) { return atanl_nid_postfix(x); }

X87LongDouble atan2(const X87LongDouble x, const X87LongDouble y) { return atan2l_nid_postfix(x, y); }

X87LongDouble sinh(const X87LongDouble x) { return sinhl_nid_postfix(x); }

X87LongDouble cosh(const X87LongDouble x) { return coshl_nid_postfix(x); }

X87LongDouble tanh(const X87LongDouble x) { return tanhl_nid_postfix(x); }

X87LongDouble asinh(const X87LongDouble x) { return asinhl_nid_postfix(x); }

X87LongDouble acosh(const X87LongDouble x) { return acoshl_nid_postfix(x); }

X87LongDouble atanh(const X87LongDouble x) { return atanhl_nid_postfix(x); }

X87LongDouble erf(const X87LongDouble x) { return erfl_nid_postfix(x); }

X87LongDouble erfc(const X87LongDouble x) { return erfcl_nid_postfix(x); }

X87LongDouble lgamma(const X87LongDouble x) { return ThroughDouble(x, [](const double value) { return std::lgamma(value); }); }

X87LongDouble tgamma(const X87LongDouble x) { return ThroughDouble(x, [](const double value) { return std::tgamma(value); }); }

}

#endif
