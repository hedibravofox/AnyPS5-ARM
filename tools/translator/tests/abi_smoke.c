#include "abi_shapes.h"

void exit(int code);

static volatile double base = 1.5;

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
    exit(failed & 255 ? failed & 255 : failed >> 8 ? 128 | (failed >> 8) : 0);
}
