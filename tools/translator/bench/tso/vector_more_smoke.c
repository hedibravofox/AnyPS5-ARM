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

void _start(void* block) {
    (void)block;
    unsigned bad = 0;
    for (int i = 0; i < 2000; ++i) {
        float in[8];
        uint16_t halves[8];
        for (int k = 0; k < 8; ++k) in[k] = RandomFloat() * (float)(1 << (Random() % 12));
        __m128i packed = _mm256_cvtps_ph(_mm256_loadu_ps(in), _MM_FROUND_TO_NEAREST_INT);
        _mm_storeu_si128((__m128i*)halves, packed);
        for (int k = 0; k < 8; ++k) bad += halves[k] != HalfOf(in[k]);
        float out[8];
        _mm256_storeu_ps(out, _mm256_cvtph_ps(packed));
        for (int k = 0; k < 8; ++k) bad += out[k] != FloatOf(halves[k]);
    }
    BenchCheck("f16c_mismatches", bad);
    bad = 0;
    for (int i = 0; i < 2000; ++i) {
        uint8_t a[32], b[32];
        for (int k = 0; k < 32; ++k) { a[k] = (uint8_t)Random(); b[k] = (uint8_t)Random(); }
        uint64_t r[4];
        _mm256_storeu_si256((__m256i*)r, _mm256_sad_epu8(_mm256_loadu_si256((const __m256i*)a), _mm256_loadu_si256((const __m256i*)b)));
        for (int g = 0; g < 4; ++g) {
            uint64_t sum = 0;
            for (int k = 0; k < 8; ++k) sum += a[g * 8 + k] > b[g * 8 + k] ? a[g * 8 + k] - b[g * 8 + k] : b[g * 8 + k] - a[g * 8 + k];
            bad += r[g] != sum;
        }
        int16_t m[16];
        _mm256_storeu_si256((__m256i*)m, _mm256_maddubs_epi16(_mm256_loadu_si256((const __m256i*)a), _mm256_loadu_si256((const __m256i*)b)));
        for (int k = 0; k < 16; ++k) {
            int32_t v = a[2 * k] * (int8_t)b[2 * k] + a[2 * k + 1] * (int8_t)b[2 * k + 1];
            if (v > 32767) v = 32767;
            if (v < -32768) v = -32768;
            bad += m[k] != v;
        }
        uint16_t w[8];
        for (int k = 0; k < 8; ++k) w[k] = (uint16_t)(Random() % 5000);
        uint16_t p[8];
        _mm_storeu_si128((__m128i*)p, _mm_minpos_epu16(_mm_loadu_si128((const __m128i*)w)));
        uint16_t best = w[0], index = 0;
        for (int k = 1; k < 8; ++k) if (w[k] < best) { best = w[k]; index = (uint16_t)k; }
        bad += p[0] != best || p[1] != index || p[2] != 0 || p[7] != 0;
    }
    BenchCheck("integer_mismatches", bad);
    bad = 0;
    for (int i = 0; i < 2000; ++i) {
        float a[8], b[8], r[8];
        for (int k = 0; k < 8; ++k) { a[k] = RandomFloat(); b[k] = RandomFloat(); }
        _mm256_storeu_ps(r, _mm256_addsub_ps(_mm256_loadu_ps(a), _mm256_loadu_ps(b)));
        for (int k = 0; k < 8; ++k) bad += r[k] != (k % 2 ? a[k] + b[k] : a[k] - b[k]);
        _mm256_storeu_ps(r, _mm256_hadd_ps(_mm256_loadu_ps(a), _mm256_loadu_ps(b)));
        for (int lane = 0; lane < 2; ++lane) {
            const float* x = a + lane * 4;
            const float* y = b + lane * 4;
            bad += r[lane * 4 + 0] != x[0] + x[1];
            bad += r[lane * 4 + 1] != x[2] + x[3];
            bad += r[lane * 4 + 2] != y[0] + y[1];
            bad += r[lane * 4 + 3] != y[2] + y[3];
        }
        _mm256_storeu_ps(r, _mm256_hsub_ps(_mm256_loadu_ps(a), _mm256_loadu_ps(b)));
        bad += r[0] != a[0] - a[1] || r[3] != b[2] - b[3] || r[6] != b[4] - b[5];
    }
    BenchCheck("float_mismatches", bad);
    unsigned mxcsr = _mm_getcsr();
    _mm_setcsr(mxcsr | 0x8040);
    BenchCheck("mxcsr_roundtrip", _mm_getcsr() == (mxcsr | 0x8040));
    _mm_setcsr(mxcsr);
    exit(0);
}
