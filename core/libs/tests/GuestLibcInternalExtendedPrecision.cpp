#include "prx/libSceLibcInternal/include/MathInternals.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/GuestArena.hpp"

#include <cerrno>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <random>
#include <stdexcept>
#include "prx/libc/include/X87Math.hpp"

namespace {

constexpr int RangeError = 34;
constexpr int DomainError = 33;

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "libc internal extended precision: %s\n", message);
    std::abort();
}

template <typename T>
bool Same(T left, T right) {
    if (X87Math::isnan(left) && X87Math::isnan(right)) return true;
    return left == right && X87Math::signbit(left) == X87Math::signbit(right);
}

template <typename T>
bool WithinUlp(T value, T expected) {
    return value == expected || X87Math::nextafter(value, expected) == expected;
}

template <typename T>
X87LongDouble Total(const T* p, int n) {
    X87LongDouble sum = 0;
    for (int i = n - 1; i >= 0; --i) sum += p[i];
    return sum;
}

template <typename T>
int Words(const T* p, int n) {
    int count = 0;
    while (count < n && p[count] != T(0)) ++count;
    return count;
}

template <typename T>
int SignificantBits(T value) {
    if (value == T(0) || !X87Math::isfinite(value)) return 0;
    int exponent = 0;
    T fraction = X87Math::frexp(X87Math::fabs(value), &exponent);
    int bits = 0;
    while (fraction != T(0)) {
        fraction = fraction * T(2);
        const T whole = X87Math::trunc(fraction);
        fraction -= whole;
        ++bits;
    }
    return bits;
}

void CheckFloatSetw() {
    std::mt19937 random(1);
    std::uniform_int_distribution<std::uint32_t> bits;
    for (int i = 0; i < 20000; ++i) {
        float x = 0;
        const std::uint32_t pattern = bits(random);
        std::memcpy(&x, &pattern, sizeof(x));
        if (!X87Math::isfinite(x)) continue;
        float p[4] = {7, 7, 7, 7};
        Require(_FXp_setw_nid_postfix(p, 4, x) == p, "setw returns its array");
        if (x == 0.0f) {
            Require(Same(p[0], x) && p[1] == 7.0f, "setw stores a zero in one word");
            continue;
        }
        const int used = Words(p, 4);
        Require(used >= 1 && used <= 2 && Total(p, used) == x, "setw splits a float into at most two exact words");
        Require(p[used] == 0.0f && p[used + 1] == 7.0f, "setw ends a split float with one zero");
        Require(SignificantBits(p[0]) <= 12, "the leading word keeps half the significand");
        Require(Same(_FXp_getw_nid_postfix(p, 4), x), "a split float reads back unchanged");
    }
    float p[3] = {5, 5, 5};
    _FXp_setw_nid_postfix(p, 1, 1.0f / 3.0f);
    Require(p[0] == 1.0f / 3.0f && p[1] == 5.0f, "setw into one word stores the value whole");
    _FXp_setw_nid_postfix(p, 3, std::numeric_limits<float>::infinity());
    Require(X87Math::isinf(p[0]) && p[1] == 0.0f && p[2] == 5.0f, "setw stores infinity with one zero after it");
    _FXp_setw_nid_postfix(p, 0, 2.0f);
    Require(X87Math::isinf(p[0]), "setw into no words writes nothing");
    const float subnormal = std::numeric_limits<float>::denorm_min() * 77.0f;
    _FXp_setw_nid_postfix(p, 3, subnormal);
    Require(p[0] + p[1] == subnormal, "setw splits a subnormal exactly");
}

void CheckFloatSetn() {
    const std::int64_t values[] = {0, 1, -1, 9999, 10000, 123456789, -123456789, 2147483647, -2147483648LL};
    for (const std::int64_t value : values) {
        float p[6] = {};
        _FXp_setn_nid_postfix(p, 6, value);
        Require(Total(p, 6) == static_cast<X87LongDouble>(value), "setn holds a 32-bit integer exactly");
    }
    float p[6] = {};
    _FXp_setn_nid_postfix(p, 6, 1234567890123LL);
    Require(Total(p, 6) == static_cast<X87LongDouble>(static_cast<float>(123456789LL)) * 10000.0_x87 + 123.0_x87,
            "setn of a wide integer rounds the quotient by 10000 to float first");
}

void CheckFloatAddh() {
    std::mt19937 random(2);
    std::uniform_int_distribution<int> mantissa(-(1 << 11), 1 << 11);
    std::uniform_int_distribution<int> scale(-30, -10);
    for (int round = 0; round < 2000; ++round) {
        float p[10] = {};
        X87LongDouble exact = 0;
        for (int i = 0; i < 30; ++i) {
            const float x = X87Math::ldexp(static_cast<float>(mantissa(random)), scale(random));
            exact += x;
            Require(_FXp_addh_nid_postfix(p, 10, x) == p, "addh returns its array");
        }
        Require(Total(p, 10) == exact, "addh keeps the exact sum of half-precision floats");
        const int used = Words(p, 10);
        for (int i = 1; i < used; ++i) {
            Require(X87Math::fabs(p[i]) < X87Math::fabs(p[i - 1]), "addh keeps words in decreasing magnitude");
        }
    }
    float p[4] = {};
    _FXp_setw_nid_postfix(p, 4, 1.0f);
    _FXp_addh_nid_postfix(p, 4, -1.0f);
    Require(p[0] == 0.0f, "addh cancels to zero");
    _FXp_addh_nid_postfix(p, 4, 0.0f);
    Require(p[0] == 0.0f, "adding zero changes nothing");
    _FXp_setw_nid_postfix(p, 4, 3.0f);
    _FXp_addh_nid_postfix(p, 4, std::numeric_limits<float>::infinity());
    Require(X87Math::isinf(p[0]) && p[0] > 0, "adding infinity to a finite value stores infinity");
    _FXp_addh_nid_postfix(p, 4, std::numeric_limits<float>::infinity());
    Require(X87Math::isinf(p[0]) && p[0] > 0, "adding a like-signed infinity keeps it");
    X87Math::feclearexcept(FE_ALL_EXCEPT);
    *__error_nid_postfix() = 0;
    _FXp_addh_nid_postfix(p, 4, -std::numeric_limits<float>::infinity());
    Require(X87Math::isnan(p[0]) && p[1] == 0.0f, "infinity minus infinity is not a number");
    Require(X87Math::fetestexcept(FE_INVALID) != 0, "infinity minus infinity raises invalid");
    Require(*__error_nid_postfix() == DomainError, "infinity minus infinity sets a domain error");
    _FXp_addh_nid_postfix(p, 4, 1.0f);
    Require(X87Math::isnan(p[0]), "a value that is not a number absorbs finite additions");
    _FXp_setw_nid_postfix(p, 4, 1.0f);
    _FXp_addh_nid_postfix(p, 4, std::numeric_limits<float>::quiet_NaN());
    Require(X87Math::isnan(p[0]), "adding a value that is not a number stores it");
    float full[2] = {};
    _FXp_setw_nid_postfix(full, 2, 1.0f);
    _FXp_addh_nid_postfix(full, 2, X87Math::ldexp(1.0f, -40));
    _FXp_addh_nid_postfix(full, 2, X87Math::ldexp(1.0f, -60));
    Require(full[0] == 1.0f && full[1] == X87Math::ldexp(1.0f, -40), "a full array keeps its largest words");
}

void CheckFloatMulh() {
    std::mt19937 random(3);
    std::uniform_real_distribution<float> unit(-4.0f, 4.0f);
    std::uniform_int_distribution<int> half(-(1 << 11), 1 << 11);
    for (int round = 0; round < 5000; ++round) {
        const float x = unit(random);
        const int yHalf = half(random);
        const float y = X87Math::ldexp(static_cast<float>(yHalf != 0 ? yHalf : 1), -9);
        float p[6] = {};
        _FXp_setw_nid_postfix(p, 6, x);
        Require(_FXp_mulh_nid_postfix(p, 6, y) == p, "mulh returns its array");
        Require(Total(p, 6) == static_cast<X87LongDouble>(x) * y, "mulh by a half-precision value keeps the exact product");
        const int zHalf = half(random);
        const float z = X87Math::ldexp(static_cast<float>(zHalf != 0 ? zHalf : 1), -5);
        _FXp_mulh_nid_postfix(p, 6, z);
        Require(Total(p, 6) == static_cast<X87LongDouble>(x) * y * z, "a second mulh stays exact");
    }
    float p[4] = {};
    _FXp_setw_nid_postfix(p, 4, 2.5f);
    _FXp_mulh_nid_postfix(p, 4, 0.0f);
    Require(p[0] == 0.0f && _FXp_getw_nid_postfix(p, 4) == 0.0f, "multiplying by zero clears the leading word");
    _FXp_setw_nid_postfix(p, 4, 2.5f);
    _FXp_mulh_nid_postfix(p, 4, std::numeric_limits<float>::infinity());
    Require(X87Math::isinf(p[0]) && p[1] == 0.0f, "multiplying by infinity stores infinity and a zero");
    X87Math::feclearexcept(FE_ALL_EXCEPT);
    *__error_nid_postfix() = 0;
    _FXp_mulh_nid_postfix(p, 4, 0.0f);
    Require(X87Math::isnan(p[0]) && X87Math::fetestexcept(FE_INVALID) != 0, "infinity times zero is invalid");
    Require(*__error_nid_postfix() == DomainError, "infinity times zero sets a domain error");
    _FXp_setw_nid_postfix(p, 4, std::numeric_limits<float>::max());
    _FXp_mulh_nid_postfix(p, 4, 4.0f);
    Require(X87Math::isinf(p[0]), "an overflowing product becomes infinity");
    _FXp_setw_nid_postfix(p, 4, 0x1.8p-140f);
    _FXp_mulh_nid_postfix(p, 4, 0x1p-8f);
    Require(p[0] == 0x1.8p-148f && p[1] == 0.0f, "a subnormal product keeps its exact bits");
    _FXp_setw_nid_postfix(p, 4, 0x1.8p-140f);
    _FXp_mulh_nid_postfix(p, 4, 0x1p-10f);
    Require(p[0] == 0.0f, "bits below the smallest subnormal are dropped");
}

void CheckFloatMulx() {
    std::mt19937 random(4);
    std::uniform_real_distribution<float> unit(0.5f, 2.0f);
    for (int round = 0; round < 3000; ++round) {
        float a[6] = {};
        float b[6] = {};
        float scratch[12];
        const float a0 = unit(random);
        const float a1 = X87Math::ldexp(unit(random), -20);
        const float b0 = unit(random);
        const float b1 = X87Math::ldexp(unit(random), -20);
        float low[3] = {};
        _FXp_setw_nid_postfix(a, 6, a0);
        _FXp_setw_nid_postfix(low, 3, a1);
        _FXp_addx_nid_postfix(a, 6, low, 3);
        _FXp_setw_nid_postfix(b, 6, b0);
        _FXp_setw_nid_postfix(low, 3, b1);
        _FXp_addx_nid_postfix(b, 6, low, 3);
        Require(Total(a, 6) == static_cast<X87LongDouble>(a0) + a1, "addx of split words is exact");
        const X87LongDouble left = Total(a, 6);
        const X87LongDouble right = Total(b, 6);
        Require(_FXp_mulx_nid_postfix(a, 6, b, 6, scratch) == a, "mulx returns its first array");
        const X87LongDouble expected = left * right;
        Require(X87Math::fabs(Total(a, 6) - expected) <= X87Math::fabs(expected) * 0x1p-60_x87, "mulx keeps the product to six words");
    }
    float a[4] = {};
    float one[1] = {3.0f};
    float scratch[8];
    _FXp_setw_nid_postfix(a, 4, 1.5f);
    _FXp_mulx_nid_postfix(a, 4, one, 1, scratch);
    Require(Total(a, 4) == 4.5_x87, "mulx by a one-word value is a mulh");
    _FXp_mulx_nid_postfix(a, 0, one, 1, scratch);
    _FXp_mulx_nid_postfix(a, 4, one, 0, scratch);
    Require(Total(a, 4) == 4.5_x87, "mulx with an empty side changes nothing");
    _FXp_mulx_nid_postfix(a, 4, one, -1, scratch);
    Require(Total(a, 4) == 13.5_x87, "mulx with a negative count multiplies by the first word");
}

void CheckFloatMoveScaleAddSub() {
    float p[5] = {};
    float q[5] = {9, 9, 9, 9, 9};
    float low[3] = {};
    _FXp_setw_nid_postfix(p, 5, 1.0f / 7.0f);
    _FXp_setw_nid_postfix(low, 3, X87Math::ldexp(1.0f / 3.0f, -30));
    _FXp_addx_nid_postfix(p, 5, low, 3);
    Require(Words(p, 5) == 4, "a float and a far smaller float take four words");
    Require(_FXp_movx_nid_postfix(q, 5, p) == q, "movx returns its target");
    Require(std::memcmp(p, q, sizeof(p)) == 0, "movx copies every word");
    _FXp_movx_nid_postfix(q, 0, nullptr);
    const X87LongDouble before = Total(p, 5);
    Require(_FXp_ldexpx_nid_postfix(p, 5, 7) == p, "ldexpx returns its array");
    Require(Total(p, 5) == before * 128.0_x87, "ldexpx scales every word");
    _FXp_ldexpx_nid_postfix(p, 5, -7);
    Require(std::memcmp(p, q, sizeof(p)) == 0, "ldexpx scales back exactly");
    _FXp_ldexpx_nid_postfix(p, 5, -400);
    Require(p[0] == 0.0f && p[1] == q[1], "ldexpx stops at the first word that underflows");
    float sum[8] = {};
    _FXp_setw_nid_postfix(sum, 8, 2.0f);
    Require(_FXp_addx_nid_postfix(sum, 8, q, 5) == sum, "addx returns its array");
    Require(Total(sum, 8) == 2.0_x87 + Total(q, 5), "addx adds every word");
    Require(_FXp_subx_nid_postfix(sum, 8, q, 5) == sum, "subx returns its array");
    Require(Total(sum, 8) == 2.0_x87, "subx takes the words away again");
    _FXp_subx_nid_postfix(sum, 8, sum, 8);
    Require(sum[0] == 0.0f, "an array minus itself is zero");
    float stop[3] = {1.0f, 0.0f, 5.0f};
    float target[4] = {};
    _FXp_addx_nid_postfix(target, 4, stop, 3);
    Require(Total(target, 4) == 1.0_x87, "addx stops at the first zero word");
}

void CheckFloatInvx() {
    std::mt19937 random(5);
    std::uniform_real_distribution<float> unit(-1000.0f, 1000.0f);
    for (int round = 0; round < 5000; ++round) {
        const float x = unit(random);
        if (x == 0.0f) continue;
        float p[4] = {};
        float scratch[16];
        _FXp_setw_nid_postfix(p, 4, x);
        Require(_FXp_invx_nid_postfix(p, 4, scratch) == p, "invx returns its array");
        Require(X87Math::fabs(Total(p, 4) * x - 1.0_x87) < 0x1p-40_x87, "invx doubles the precision of the reciprocal");
        Require(WithinUlp(_FXp_getw_nid_postfix(p, 4), 1.0f / x), "invx reads back within an ulp of the rounded reciprocal");
    }
    float p[3] = {};
    float scratch[12];
    _FXp_setw_nid_postfix(p, 3, std::numeric_limits<float>::infinity());
    _FXp_invx_nid_postfix(p, 3, scratch);
    Require(p[0] == 0.0f, "the reciprocal of infinity is zero");
    _FXp_invx_nid_postfix(p, 3, scratch);
    Require(X87Math::isinf(p[0]) && p[0] > 0, "the reciprocal of zero is infinity");
    p[0] = std::numeric_limits<float>::quiet_NaN();
    _FXp_invx_nid_postfix(p, 3, scratch);
    Require(X87Math::isnan(p[0]), "the reciprocal of a value that is not a number stays one");
    float single[1] = {4.0f};
    _FXp_invx_nid_postfix(single, 1, scratch);
    Require(single[0] == 0.25f, "invx of one word keeps an exact reciprocal");
    single[0] = 3.0f;
    _FXp_invx_nid_postfix(single, 1, scratch);
    Require(single[0] == 0x1.554p-2f, "invx of one word keeps the leading twelve bits of the reciprocal");
}

void CheckFloatSqrtx() {
    std::mt19937 random(6);
    std::uniform_real_distribution<float> unit(0.0f, 1000.0f);
    for (int round = 0; round < 5000; ++round) {
        const float x = unit(random);
        if (x == 0.0f) continue;
        float p[4] = {};
        float scratch[16];
        _FXp_setw_nid_postfix(p, 4, x);
        Require(_FXp_sqrtx_nid_postfix(p, 4, scratch) == p, "sqrtx returns its array");
        const X87LongDouble root = Total(p, 4);
        Require(X87Math::fabs(root * root / x - 1.0_x87) < 0x1p-36_x87, "sqrtx refines the square root");
        Require(WithinUlp(_FXp_getw_nid_postfix(p, 4), X87Math::sqrt(x)), "sqrtx reads back within an ulp of the rounded square root");
    }
    float p[3] = {};
    float scratch[12];
    _FXp_setw_nid_postfix(p, 3, -2.0f);
    X87Math::feclearexcept(FE_ALL_EXCEPT);
    *__error_nid_postfix() = 0;
    _FXp_sqrtx_nid_postfix(p, 3, scratch);
    Require(X87Math::isnan(p[0]) && X87Math::fetestexcept(FE_INVALID) != 0, "the square root of a negative value is invalid");
    Require(*__error_nid_postfix() == DomainError, "the square root of a negative value sets a domain error");
    _FXp_setw_nid_postfix(p, 3, -0.0f);
    _FXp_sqrtx_nid_postfix(p, 3, scratch);
    Require(Same(p[0], -0.0f), "the square root of negative zero is negative zero");
    _FXp_setw_nid_postfix(p, 3, std::numeric_limits<float>::infinity());
    _FXp_sqrtx_nid_postfix(p, 3, scratch);
    Require(X87Math::isinf(p[0]) && p[0] > 0, "the square root of infinity is infinity");
    _FXp_setw_nid_postfix(p, 3, -std::numeric_limits<float>::infinity());
    X87Math::feclearexcept(FE_ALL_EXCEPT);
    _FXp_sqrtx_nid_postfix(p, 3, scratch);
    Require(X87Math::isnan(p[0]) && X87Math::fetestexcept(FE_INVALID) != 0, "the square root of minus infinity is invalid");
}

float FloatDtento(float x, std::int64_t power, int* error) {
    float p[3] = {};
    _FXp_setw_nid_postfix(p, 3, x);
    return _FDtento_nid_postfix(p, power, error);
}

void CheckDtento() {
    int error = 0;
    *__error_nid_postfix() = 0;
    Require(FloatDtento(1.5f, 3, &error) == 1500.0f, "_FDtento scales up by a power of ten");
    Require(FloatDtento(7.0f, 0, &error) == 7.0f, "_FDtento by ten to the zero reads the value back");
    Require(FloatDtento(0.0f, 30, &error) == 0.0f, "_FDtento leaves zero alone");
    Require(FloatDtento(1.0f, 10, &error) == 1e10f, "_FDtento gives ten to the tenth");
    Require(FloatDtento(1.0f, -1, &error) == 0.1f, "_FDtento gives one tenth");
    Require(FloatDtento(3.0f, -5, &error) == 3e-5f, "_FDtento scales down by a power of ten");
    Require(error == 0 && *__error_nid_postfix() == 0, "_FDtento in range reports no error");
    Require(X87Math::isinf(FloatDtento(1.0f, 39, &error)), "_FDtento overflows to infinity");
    Require(error == 1 && *__error_nid_postfix() == RangeError, "_FDtento reports overflow as a range error");
    error = 4;
    *__error_nid_postfix() = 0;
    Require(FloatDtento(1.0f, -60, &error) == 0.0f, "_FDtento underflows to zero");
    Require(error == 5 && *__error_nid_postfix() == RangeError, "_FDtento sets the low error bit on underflow");
    *__error_nid_postfix() = 0;
    Require(FloatDtento(1.0f, -60, nullptr) == 0.0f, "_FDtento accepts a null error pointer");
    Require(*__error_nid_postfix() == RangeError, "_FDtento without an error pointer still sets errno");
    *__error_nid_postfix() = 0;
    Require(FloatDtento(1.0f, std::numeric_limits<std::int64_t>::min(), &error) == 0.0f,
            "_FDtento by the most negative power underflows");

    error = 0;
    *__error_nid_postfix() = 0;
    double d[3] = {1.5, 0, 0};
    Require(_Dtento_nid_postfix(d, 3, &error) == 1500.0, "_Dtento scales up by a power of ten");
    for (int power = -22; power <= 22; ++power) {
        double v[3] = {1.0, 0, 0};
        const double expected = power >= 0 ? X87Math::pow(10.0, power) : 1.0 / X87Math::pow(10.0, -power);
        Require(_Dtento_nid_postfix(v, power, &error) == expected, "_Dtento gives the rounded power of ten");
    }
    Require(error == 0 && *__error_nid_postfix() == 0, "_Dtento in range reports no error");
    double big[3] = {1.0, 0, 0};
    Require(X87Math::isinf(_Dtento_nid_postfix(big, 309, &error)) && error == 1, "_Dtento overflows to infinity");

    error = 0;
    *__error_nid_postfix() = 0;
    X87LongDouble l[3] = {1.5_x87, 0, 0};
    Require(_LDtento_nid_postfix(l, 3, &error) == 1500.0_x87, "_LDtento scales up by a power of ten");
    for (int power = 0; power <= 27; ++power) {
        X87LongDouble v[3] = {1.0_x87, 0, 0};
        X87LongDouble expected = 1.0_x87;
        for (int i = 0; i < power; ++i) expected *= 10.0_x87;
        Require(_LDtento_nid_postfix(v, power, &error) == expected, "_LDtento gives exact powers of ten");
    }
    X87LongDouble tenth[3] = {1.0_x87, 0, 0};
    Require(_LDtento_nid_postfix(tenth, -1, &error) == 0.1_x87, "_LDtento gives one tenth");
    Require(error == 0 && *__error_nid_postfix() == 0, "_LDtento in range reports no error");
    float floatTenth[3] = {1.0f, 0, 0};
    _FDtento_nid_postfix(floatTenth, -1, &error);
    Require(floatTenth[0] == 0x1.998p-4f && floatTenth[1] == 0x1.998p-16f && floatTenth[2] == 0x1.99p-28f,
            "_FDtento leaves one tenth in twelve-bit words in its argument");
    double doubleTenth[3] = {1.0, 0, 0};
    _Dtento_nid_postfix(doubleTenth, -1, &error);
    Require(doubleTenth[0] == 0x1.9999998p-4 && doubleTenth[1] == 0x1.9999998p-32 && doubleTenth[2] == 0x1.99998p-60,
            "_Dtento leaves one tenth in 26-bit words in its argument");
    X87LongDouble longTenth[3] = {1.0_x87, 0, 0};
    _LDtento_nid_postfix(longTenth, -1, &error);
    Require(longTenth[0] == 0xc.cccccccp-7_x87 && longTenth[1] == 0xc.cccccccp-39_x87 && longTenth[2] == 0xc.cccccc8p-71_x87,
            "_LDtento leaves one tenth in 32-bit words in its argument");
    Require(error == 0, "reading one tenth back reports no error");
    X87LongDouble tiny[3] = {1.0_x87, 0, 0};
    Require(_LDtento_nid_postfix(tiny, -5000, &error) == 0.0_x87 && error == 1, "_LDtento underflows to zero");
    Require(*__error_nid_postfix() == RangeError, "_LDtento reports underflow as a range error");
}

void CheckLongDouble() {
    std::mt19937_64 random(7);
    for (int round = 0; round < 3000; ++round) {
        const X87LongDouble x = -1000 + 2000 * (X87LongDouble(random()) * 0x1p-64_x87);
        if (x == 0.0_x87) continue;
        X87LongDouble p[5] = {9, 9, 9, 9, 9};
        Require(_LXp_setw_nid_postfix(p, 5, x) == p, "_LXp_setw returns its array");
        const int used = Words(p, 5);
        Require(used >= 1 && used <= 2 && Total(p, used) == x && p[used] == 0.0_x87 && p[used + 1] == 9.0_x87,
                "_LXp_setw splits a long double into at most two words and one zero");
        Require(SignificantBits(p[0]) <= 32, "the leading long double word keeps half the significand");
        Require(Same(_LXp_getw_nid_postfix(p, 5), x), "_LXp_getw reads a split value back");

        X87LongDouble q[5] = {};
        X87LongDouble scratch[20];
        _LXp_setw_nid_postfix(q, 5, x);
        Require(_LXp_invx_nid_postfix(q, 5, scratch) == q, "_LXp_invx returns its array");
        Require(WithinUlp(_LXp_getw_nid_postfix(q, 5), 1.0_x87 / x), "_LXp_invx reads back within an ulp of the rounded reciprocal");

        X87LongDouble r[5] = {};
        const X87LongDouble square = X87Math::fabs(x);
        _LXp_setw_nid_postfix(r, 5, square);
        Require(_LXp_sqrtx_nid_postfix(r, 5, scratch) == r, "_LXp_sqrtx returns its array");
        Require(WithinUlp(_LXp_getw_nid_postfix(r, 5), X87Math::sqrt(square)), "_LXp_sqrtx reads back within an ulp of the rounded square root");
    }

    X87LongDouble p[8] = {};
    _LXp_setn_nid_postfix(p, 8, 9007199254740993LL);
    Require(_LXp_getw_nid_postfix(p, 8) == 9007199254740993.0_x87, "_LXp_setn holds a 64-bit integer");
    _LXp_mulh_nid_postfix(p, 8, 3.0_x87);
    Require(_LXp_getw_nid_postfix(p, 8) == 27021597764222979.0_x87, "_LXp_mulh keeps an exact product");
    _LXp_addh_nid_postfix(p, 8, 0x1p-80_x87);
    Require(p[Words(p, 8) - 1] == 0x1p-80_x87, "_LXp_addh keeps a tiny addend in its own word");
    X87LongDouble copy[8];
    Require(_LXp_movx_nid_postfix(copy, 8, p) == copy && std::memcmp(copy, p, sizeof(p)) == 0, "_LXp_movx copies every word");
    _LXp_ldexpx_nid_postfix(copy, 8, -3);
    Require(Total(copy, 8) == Total(p, 8) / 8.0_x87, "_LXp_ldexpx scales every word");
    X87LongDouble sum[8] = {};
    Require(_LXp_addx_nid_postfix(sum, 8, p, 8) == sum && Total(sum, 8) == Total(p, 8), "_LXp_addx adds every word");
    Require(_LXp_subx_nid_postfix(sum, 8, copy, 8) == sum, "_LXp_subx returns its array");
    Require(_LXp_getw_nid_postfix(sum, 8) == 23643898043695106.625_x87, "_LXp_subx takes every word away");

    X87LongDouble a[4] = {};
    X87LongDouble b[4] = {};
    X87LongDouble scratch[8];
    _LXp_setw_nid_postfix(a, 4, 3.0_x87);
    _LXp_addh_nid_postfix(a, 4, 0x1p-70_x87);
    _LXp_setw_nid_postfix(b, 4, 5.0_x87);
    _LXp_addh_nid_postfix(b, 4, 0x1p-70_x87);
    Require(_LXp_mulx_nid_postfix(a, 4, b, 4, scratch) == a, "_LXp_mulx returns its first array");
    Require(_LXp_getw_nid_postfix(a, 4) == 15.0_x87, "_LXp_mulx rounds the product to long double on read");
    Require(a[0] == 15.0_x87 && a[1] == 0x1p-67_x87 && a[2] == 0x1p-140_x87, "_LXp_mulx keeps the cross terms in the low words");

    X87LongDouble borrow[5] = {};
    _LXp_setw_nid_postfix(borrow, 5, 1.0_x87);
    _LXp_addh_nid_postfix(borrow, 5, -0x1p-100_x87);
    Require(borrow[0] == 0xffffffffp-32_x87 && borrow[1] == 0xffffffffp-64_x87 && borrow[2] == 0xffffffffp-96_x87 && borrow[3] == 0xfp-100_x87 &&
                borrow[4] == 0.0_x87,
            "_LXp_addh borrows across words and keeps them all of one sign");

    X87LongDouble special[3] = {};
    _LXp_setw_nid_postfix(special, 3, std::numeric_limits<X87LongDouble>::infinity());
    X87Math::feclearexcept(FE_ALL_EXCEPT);
    *__error_nid_postfix() = 0;
    _LXp_addh_nid_postfix(special, 3, -std::numeric_limits<X87LongDouble>::infinity());
    Require(X87Math::isnan(special[0]) && X87Math::fetestexcept(FE_INVALID) != 0, "long double infinity minus infinity is invalid");
    Require(*__error_nid_postfix() == DomainError, "long double infinity minus infinity sets a domain error");
    _LXp_setw_nid_postfix(special, 3, -1.0_x87);
    X87LongDouble sqrtScratch[12];
    X87Math::feclearexcept(FE_ALL_EXCEPT);
    *__error_nid_postfix() = 0;
    _LXp_sqrtx_nid_postfix(special, 3, sqrtScratch);
    Require(X87Math::isnan(special[0]) && X87Math::fetestexcept(FE_INVALID) != 0, "the long double square root of a negative value is invalid");
    Require(*__error_nid_postfix() == DomainError, "the long double square root of a negative value sets a domain error");
    Require(_LXp_getw_nid_postfix(special, 0) == 0.0_x87, "_LXp_getw of no words is zero");
    X87LongDouble tie[4] = {1.0_x87, 0x1p-64_x87, 0x1p-100_x87, -0x1p-99_x87};
    Require(_LXp_getw_nid_postfix(tie, 4) == 1.0_x87, "_LXp_getw adds the fourth word before rounding");
    Require(_LXp_getw_nid_postfix(tie, 3) == 1.0_x87 + 0x1p-63_x87, "_LXp_getw of three words ignores a fourth");
    X87LongDouble negative[3] = {2.0_x87, 0.5_x87, 0.0_x87};
    Require(_LXp_getw_nid_postfix(negative, -1) == 2.5_x87, "_LXp_getw tests only for a count of zero");
}

std::uintptr_t g_expectedHostWriteAddress = 0;
std::size_t g_expectedHostWriteHits = 0;

void ClobberErrnoHostWriteHook(std::uintptr_t address, std::size_t bytes) {
    if (address == g_expectedHostWriteAddress && bytes == sizeof(int)) ++g_expectedHostWriteHits;
    errno = EIO;
}

struct ScopedHostWriteHook {
    ScopedHostWriteHook() {
        GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(&ClobberErrnoHostWriteHook);
    }
    ~ScopedHostWriteHook() {
        GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);
    }
};

} // namespace

template <typename TCall>
void RequireRejected(TCall call, const char* message) {
    *__error_nid_postfix() = 71;
    bool rejected = false;
    try {
        call();
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    Require(rejected && *__error_nid_postfix() == 71, message);
}

template <typename T, typename TGetw, typename TSetw, typename TAddh, typename TMulh, typename TLdexpx, typename TMovx, typename TAddx, typename TSubx, typename TMulx, typename TInvx, typename TSqrtx, typename TSetn>
void CheckGuestPointerFamily(TGetw getw, TSetw setw, TAddh addh, TMulh mulh, TLdexpx ldexpx, TMovx movx, TAddx addx, TSubx subx, TMulx mulx, TInvx invx, TSqrtx sqrtx, TSetn setn) {
    auto* unmapped = reinterpret_cast<T*>(std::uintptr_t{0x10});
    const T value[4] = {T(1), T(0), T(0), T(0)};
    T words[4] = {T(1), T(0), T(0), T(0)};
    T scratch[16] = {};
    RequireRejected([&] { getw(unmapped, 4); }, "getw rejects unmapped words");
    RequireRejected([&] { setw(unmapped, 4, T(1)); }, "setw rejects unmapped words");
    RequireRejected([&] { setn(unmapped, 4, 3); }, "setn rejects unmapped words");
    RequireRejected([&] { addh(unmapped, 4, T(1)); }, "addh rejects unmapped words");
    RequireRejected([&] { mulh(unmapped, 4, T(3)); }, "mulh rejects unmapped words");
    RequireRejected([&] { ldexpx(unmapped, 4, 1); }, "ldexpx rejects unmapped words");
    RequireRejected([&] { movx(unmapped, 4, value); }, "movx rejects an unmapped destination");
    RequireRejected([&] { movx(words, 4, unmapped); }, "movx rejects an unmapped source");
    RequireRejected([&] { addx(words, 4, unmapped, 4); }, "addx rejects unmapped addend words");
    RequireRejected([&] { subx(unmapped, 4, value, 4); }, "subx rejects unmapped words");
    RequireRejected([&] { mulx(words, 4, unmapped, 4, scratch); }, "mulx rejects unmapped factor words");
    RequireRejected([&] { mulx(words, 4, unmapped, -1, scratch); }, "mulx with a negative count rejects an unmapped first factor word");
    RequireRejected([&] { invx(unmapped, 4, scratch); }, "invx rejects unmapped words");
    RequireRejected([&] { sqrtx(unmapped, 4, scratch); }, "sqrtx rejects unmapped words");
    Require(Same(words[0], value[0]) && Same(words[1], value[1]) && Same(words[2], value[2]) && Same(words[3], value[3]), "rejected calls leave the words alone");

    Require(getw(unmapped, 0) == T(0), "getw of no words reads nothing");
    Require(addh(unmapped, 4, T(0)) == unmapped, "addh of zero reads nothing");
    Require(addh(unmapped, 0, T(1)) == unmapped && mulh(unmapped, 0, T(1)) == unmapped && setw(unmapped, -1, T(1)) == unmapped, "no words reads nothing");
    Require(mulx(unmapped, 4, unmapped, 0, unmapped) == unmapped && movx(unmapped, 0, unmapped) == unmapped, "no factor or no words reads nothing");
    Require(addx(words, 4, unmapped, 0) == words && subx(words, 4, unmapped, -2) == words, "no addend words reads no addend");
    Require(invx(words, 4, unmapped) == words && sqrtx(words, 4, unmapped) == words, "the scratch argument is not read");
    const T one[4] = {T(1), T(0), T(0), T(0)};
    Require(getw(one, 4) == T(1), "getw reads its words");

    T aliased[4] = {T(3), T(0), T(0), T(0)};
    subx(aliased, 4, aliased, 4);
    Require(aliased[0] == T(0), "subx of an array from itself reads the words as they change");
}

void CheckGuestPointers() {
    CheckGuestPointerFamily<float>(_FXp_getw_nid_postfix, _FXp_setw_nid_postfix, _FXp_addh_nid_postfix, _FXp_mulh_nid_postfix, _FXp_ldexpx_nid_postfix, _FXp_movx_nid_postfix,
        _FXp_addx_nid_postfix, _FXp_subx_nid_postfix, _FXp_mulx_nid_postfix, _FXp_invx_nid_postfix, _FXp_sqrtx_nid_postfix, _FXp_setn_nid_postfix);
    CheckGuestPointerFamily<X87LongDouble>(_LXp_getw_nid_postfix, _LXp_setw_nid_postfix, _LXp_addh_nid_postfix, _LXp_mulh_nid_postfix, _LXp_ldexpx_nid_postfix, _LXp_movx_nid_postfix,
        _LXp_addx_nid_postfix, _LXp_subx_nid_postfix, _LXp_mulx_nid_postfix, _LXp_invx_nid_postfix, _LXp_sqrtx_nid_postfix, _LXp_setn_nid_postfix);

    auto* unmappedFloat = reinterpret_cast<float*>(std::uintptr_t{0x10});
    auto* unmappedDouble = reinterpret_cast<double*>(std::uintptr_t{0x10});
    auto* unmappedLong = reinterpret_cast<X87LongDouble*>(std::uintptr_t{0x10});
    auto* unmappedError = reinterpret_cast<int*>(std::uintptr_t{0x10});
    RequireRejected([&] { _FDtento_nid_postfix(unmappedFloat, 3, nullptr); }, "_FDtento rejects an unmapped accumulator");
    RequireRejected([&] { _Dtento_nid_postfix(unmappedDouble, 3, nullptr); }, "_Dtento rejects an unmapped accumulator");
    RequireRejected([&] { _LDtento_nid_postfix(unmappedLong, 3, nullptr); }, "_LDtento rejects an unmapped accumulator");
    float accumulator[3] = {1.0f, 0.0f, 0.0f};
    RequireRejected([&] { _FDtento_nid_postfix(accumulator, 2, unmappedError); }, "_FDtento rejects unmapped error flags before scaling");
    RequireRejected([&] { _FDtento_nid_postfix(accumulator, -60, unmappedError); }, "_FDtento rejects unmapped error flags before setting a range error");
    Require(accumulator[0] == 1.0f, "a rejected _FDtento leaves its accumulator alone");
    int error = 4;
    float underflow[3] = {1.0f, 0.0f, 0.0f};
    Require(_FDtento_nid_postfix(underflow, -60, &error) == 0.0f && error == 5, "_FDtento adds its range flag to the error flags");
    double scaled[3] = {1.5, 0.0, 0.0};
    Require(_Dtento_nid_postfix(scaled, 2, nullptr) == 150.0 && scaled[0] == 150.0, "_Dtento scales its accumulator");
    {
        const ScopedHostWriteHook hostWriteHook;
        int checkedError = 4;
        float unchanged[3] = {1.5f, 0.0f, 0.0f};
        g_expectedHostWriteAddress = reinterpret_cast<std::uintptr_t>(&checkedError);
        g_expectedHostWriteHits = 0;
        errno = EBUSY;
        Require(_FDtento_nid_postfix(unchanged, 0, &checkedError) == 1.5f && checkedError == 4, "_FDtento checks writable error flags under HostWrite hook");
        Require(g_expectedHostWriteHits == 1, "_FDtento opens HostWrite before checking error flags writability");
        Require(errno == EBUSY, "_FDtento preserves host errno across HostWrite check");
    }
}

int main() {
    CheckFloatSetw();
    CheckFloatSetn();
    CheckFloatAddh();
    CheckFloatMulh();
    CheckFloatMulx();
    CheckFloatMoveScaleAddSub();
    CheckFloatInvx();
    CheckFloatSqrtx();
    CheckDtento();
    CheckLongDouble();
    CheckGuestPointers();
    std::puts("libc internal extended precision: ok");
    return 0;
}
