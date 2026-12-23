#include "abi_shapes.h"

void exit(int code);

static volatile double base = 1.5;

struct PreciseComplex {
    _Alignas(16) unsigned long long words[4];
};

static volatile unsigned long long preciseWords[4] = {0x8000000000000003ull, 0x3fff, 0xc000000000000005ull, 0x3fff};

void _start(void* block) {
    (void)block;
    int failed = 0;
    struct Mixed a = {2.5, 3};
    struct Mixed c = {0.25, 4};
    if (MixedSum(a, 7, c) != 25 + 3 + 7 + 25 + 4000) failed |= 1;
    struct Quad q = {1, 2, 3, 4};
    if (QuadSum(q, 0.5f) != 1 + 4 + 12 + 32 + 0.5f) failed |= 2;
    struct Quad made = QuadMake(10);
    if (made.a != 10 || made.b != 11 || made.c != 12 || made.d != 13) failed |= 4;
    struct Big big = {1, 2, 3};
    if (BigSum(5, big, 6) != 5 + 10 + 200 + 3000 + 60000) failed |= 8;
    struct Rect rect = RectMake(base);
    if (rect.x != 1.5 || rect.y != 3 || rect.w != 4.5 || rect.h != 6) failed |= 16;
    float _Complex twice = Twice(1.25f + 2.5f * 1.0iF);
    if (__real__ twice != 2.5f || __imag__ twice != 5) failed |= 32;
    struct Mixed m = {9.75, 2};
    if (Crowded(1, 2, 3, 4, 5, 6, m, q, big, 7) != 21 + 9 + 2 + 10 + 6 + 7000) failed |= 64;
    struct Mixed mixed = MixedMake(base, 5);
    if (mixed.d != 3 || mixed.i != 15) failed |= 128;
    if (LongHalf(base * 3, 7) != 9.25L) failed |= 256;
    struct Tagged tagged = {4, 2.5L};
    if (TaggedValue(tagged, base) != 7.75L) failed |= 512;
    long double _Complex doubled = LongTwice(1.5L + 0.25L * 1.0iL);
    if (__real__ doubled != 3 || __imag__ doubled != 0.5L) failed |= 1024;
    const double variadic = VariadicMix("idiidiiddiddddiiddd", 1L, 0.5, 2L, 3L, 1.25, 4L, 5L, 2.5, 3.75, 6L, 4.5, 5.25, 6.5, 7.75, 7L, 8L, 8.5, 9.25, 10.5);
    const char* kinds = "idiidiiddiddddiiddd";
    const double values[] = {1, 0.5, 2, 3, 1.25, 4, 5, 2.5, 3.75, 6, 4.5, 5.25, 6.5, 7.75, 7, 8, 8.5, 9.25, 10.5};
    double expected = 0;
    for (int index = 0; kinds[index] != 0; ++index) expected = expected * 3 + values[index];
    if (variadic != expected) failed |= 2048;
    if (ExtendedBits(base * 3, 7) != 0x400190000000L + 7) failed |= 4096;
    if (ExtendedHalf(base * 3) != 2.25L) failed |= 8192;
    long double _Complex swapped = ExtendedSwap(1.5L + 0.25L * 1.0iL);
    if (__real__ swapped != 0.25L || __imag__ swapped != 1.5L) failed |= 16384;
    struct PreciseComplex precise;
    for (int index = 0; index < 4; ++index) precise.words[index] = preciseWords[index];
    if (((long (*)(int, struct PreciseComplex))ExtendedComplexBits)(9, precise) != 3 + 0x50000 + 9) failed |= 32768;
    const long wideValues[] = {1, 2, 3, 4, 5, 6, -7, 8, -9, -10, -11, 12, -13, 200};
    long wide = 0;
    for (int index = 0; index < 14; ++index) wide = wide * 7 + wideValues[index];
    if (Wide(1, 2, 3, 4, 5, 6, -7, 8, -9, -10, -11, 12, -13, 200) != wide) failed |= 65536;
    const double mixedValues[] = {1, 2, 3, 4, 5, 6, 7, 8, 9.5, 10, 11, 12, 13, 14, 15, 16, 17, 18, -19, 20};
    double wideMixed = 0;
    for (int index = 0; index < 20; ++index) wideMixed = wideMixed * 3 + mixedValues[index];
    if (WideMixed(1, 2, 3, 4, 5, 6, 7, 8, 9.5f, 10, 11, 12, 13, 14, 15, 16, 17, 18, -19, 20) != wideMixed) failed |= 131072;
    const struct Rect wideRect = WideRect(1, 2, 3, 4, 5, 6, 7, 8, 9, 10);
    if (wideRect.x != 6 || wideRect.y != 15 || wideRect.w != 708 || wideRect.h != 910) failed |= 262144;
    if (failed >> 16) exit(64 | (failed >> 16));
    exit(failed & 255 ? failed & 255 : failed >> 8 ? 128 | (failed >> 8) : 0);
}
