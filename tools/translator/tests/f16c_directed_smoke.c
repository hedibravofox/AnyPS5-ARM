#include <stdint.h>
#include <immintrin.h>
void BenchCheck(const char* name, unsigned long long value);
void exit(int code);
static uint64_t state = 0x6a09e667f3bcc908ull;

static uint64_t Random(void) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

static float RandomFloat(void) {
    return (float)((int64_t)(Random() % 2000001) - 1000000) / 1024.0f;
}

static uint16_t HalfOf(float value) {
    union { float f; uint32_t u; } bits = {value};
    uint32_t sign = (bits.u >> 16) & 0x8000, exponent = (bits.u >> 23) & 0xff, mantissa = bits.u & 0x7fffff;
    if (exponent == 0xff) return (uint16_t)(sign | 0x7c00 | (mantissa ? 0x200 : 0));
    int e = (int)exponent - 127 + 15;
    if (e >= 31) return (uint16_t)(sign | 0x7c00);
    if (e <= 0) {
        if (e < -10) return (uint16_t)sign;
        mantissa |= 0x800000;
        uint32_t shift = (uint32_t)(14 - e);
        uint32_t half = mantissa >> shift, rest = mantissa & ((1u << shift) - 1), midpoint = 1u << (shift - 1);
        if (rest > midpoint || (rest == midpoint && (half & 1))) ++half;
        return (uint16_t)(sign | half);
    }
    uint32_t half = (uint32_t)e << 10 | mantissa >> 13, rest = mantissa & 0x1fff;
    if (rest > 0x1000 || (rest == 0x1000 && (half & 1))) ++half;
    return (uint16_t)(sign | half);
}

static float FloatOf(uint16_t half) {
    uint32_t sign = (uint32_t)(half & 0x8000) << 16, exponent = (half >> 10) & 0x1f, mantissa = half & 0x3ff;
    union { uint32_t u; float f; } bits;
    if (exponent == 0) {
        if (mantissa == 0) { bits.u = sign; return bits.f; }
        int e = -1;
        do { ++e; mantissa <<= 1; } while ((mantissa & 0x400) == 0);
        bits.u = sign | (uint32_t)(127 - 15 - e) << 23 | (mantissa & 0x3ff) << 13;
        return bits.f;
    }
    if (exponent == 31) { bits.u = sign | 0x7f800000 | mantissa << 13; return bits.f; }
    bits.u = sign | (exponent + 127 - 15) << 23 | mantissa << 13;
    return bits.f;
}


static double Value(uint16_t h) { return (double)FloatOf(h); }

static uint16_t Directed(float f, int mode) {
    uint16_t n = HalfOf(f);
    if ((n & 0x7c00) == 0x7c00 && (n & 0x3ff)) return n;
    uint16_t best = n;
    double target = (double)f;
    uint16_t candidates[5];
    int count = 0;
    for (int d = -2; d <= 2; ++d) {
        int magnitude = (int)(n & 0x7fff) + d;
        if (magnitude < 0 || magnitude > 0x7c00) continue;
        candidates[count++] = (uint16_t)((n & 0x8000) | magnitude);
    }
    if ((n & 0x7fff) <= 2) { candidates[count++] = (uint16_t)((n ^ 0x8000) & 0x8000 ? 0x8001 : 0x0001); candidates[count++] = (n & 0x8000) ? 0x0000 : 0x8000; }
    int found = 0;
    for (int i = 0; i < count; ++i) {
        double v = Value(candidates[i]);
        int ok = mode == 3 ? (v >= 0 ? v <= target : v >= target) && ((target >= 0) == !(candidates[i] & 0x8000) || v == 0)
               : mode == 1 ? v <= target : v >= target;
        if (!ok) continue;
        if (!found) { best = candidates[i]; found = 1; continue; }
        double b = Value(best);
        if (mode == 3 ? (v < 0 ? -v : v) > (b < 0 ? -b : b) : mode == 1 ? v > b : v < b) best = candidates[i];
    }
    return best;
}

void _start(void* block) {
    (void)block;
    unsigned bad = 0;
    for (int i = 0; i < 20000; ++i) {
        float in[4];
        for (int k = 0; k < 4; ++k) in[k] = RandomFloat() * (float)(1 << (Random() % 14)) / (float)(1 << (Random() % 20));
        uint16_t out[8];
        _mm_storeu_si128((__m128i*)out, _mm_cvtps_ph(_mm_loadu_ps(in), 3));
        for (int k = 0; k < 4; ++k) bad += out[k] != Directed(in[k], 3);
        _mm_storeu_si128((__m128i*)out, _mm_cvtps_ph(_mm_loadu_ps(in), 1));
        for (int k = 0; k < 4; ++k) bad += out[k] != Directed(in[k], 1);
        _mm_storeu_si128((__m128i*)out, _mm_cvtps_ph(_mm_loadu_ps(in), 2));
        for (int k = 0; k < 4; ++k) bad += out[k] != Directed(in[k], 2);
    }
    BenchCheck("f16c_directed_mismatches", bad);
    exit(0);
}
