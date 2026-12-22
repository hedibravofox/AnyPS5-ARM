#include <stdint.h>
#include <immintrin.h>

void BenchCheck(const char* name, unsigned long long value);
void exit(int code);

#define EXPAND(k, rcon) Expand(k, _mm_aeskeygenassist_si128(k, rcon))

static __m128i Expand(__m128i key, __m128i assist) {
    assist = _mm_shuffle_epi32(assist, 0xff);
    key = _mm_xor_si128(key, _mm_slli_si128(key, 4));
    key = _mm_xor_si128(key, _mm_slli_si128(key, 4));
    key = _mm_xor_si128(key, _mm_slli_si128(key, 4));
    return _mm_xor_si128(key, assist);
}

static int Equal(__m128i a, const uint8_t* expected) {
    uint8_t bytes[16];
    _mm_storeu_si128((__m128i*)bytes, a);
    int same = 1;
    for (int i = 0; i < 16; ++i) same &= bytes[i] == expected[i];
    return same;
}

static uint64_t ClmulReference(uint64_t a, uint64_t b, uint64_t* high) {
    uint64_t lo = 0, hi = 0;
    for (int i = 0; i < 64; ++i) {
        if ((b >> i) & 1) {
            lo ^= a << i;
            if (i) hi ^= a >> (64 - i);
        }
    }
    *high = hi;
    return lo;
}

static uint64_t state = 0x243f6a8885a308d3ull;

static uint64_t Random(void) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

void _start(void* block) {
    (void)block;
    static const uint8_t keyBytes[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    static const uint8_t plainBytes[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
    static const uint8_t cipherBytes[16] = {0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30, 0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a};
    __m128i k[11];
    k[0] = _mm_loadu_si128((const __m128i*)keyBytes);
    k[1] = EXPAND(k[0], 0x01);
    k[2] = EXPAND(k[1], 0x02);
    k[3] = EXPAND(k[2], 0x04);
    k[4] = EXPAND(k[3], 0x08);
    k[5] = EXPAND(k[4], 0x10);
    k[6] = EXPAND(k[5], 0x20);
    k[7] = EXPAND(k[6], 0x40);
    k[8] = EXPAND(k[7], 0x80);
    k[9] = EXPAND(k[8], 0x1b);
    k[10] = EXPAND(k[9], 0x36);
    __m128i block128 = _mm_xor_si128(_mm_loadu_si128((const __m128i*)plainBytes), k[0]);
    for (int r = 1; r < 10; ++r) block128 = _mm_aesenc_si128(block128, k[r]);
    block128 = _mm_aesenclast_si128(block128, k[10]);
    BenchCheck("aes128_encrypt_ok", Equal(block128, cipherBytes));
    __m128i back = _mm_xor_si128(block128, k[10]);
    for (int r = 9; r > 0; --r) back = _mm_aesdec_si128(back, _mm_aesimc_si128(k[r]));
    back = _mm_aesdeclast_si128(back, k[0]);
    BenchCheck("aes128_decrypt_ok", Equal(back, plainBytes));
    int clmulOk = 1;
    for (int i = 0; i < 1000; ++i) {
        uint64_t a0 = Random(), a1 = Random(), b0 = Random(), b1 = Random();
        __m128i a = _mm_set_epi64x((long long)a1, (long long)a0), b = _mm_set_epi64x((long long)b1, (long long)b0);
        uint64_t hi, lo;
        __m128i r = _mm_clmulepi64_si128(a, b, 0x11);
        lo = ClmulReference(a1, b1, &hi);
        clmulOk &= (uint64_t)_mm_cvtsi128_si64(r) == lo && (uint64_t)_mm_extract_epi64(r, 1) == hi;
        r = _mm_clmulepi64_si128(a, b, 0x01);
        lo = ClmulReference(a1, b0, &hi);
        clmulOk &= (uint64_t)_mm_cvtsi128_si64(r) == lo && (uint64_t)_mm_extract_epi64(r, 1) == hi;
    }
    BenchCheck("pclmulqdq_ok", clmulOk);
    exit(0);
}
