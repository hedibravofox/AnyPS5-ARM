#include "abi_shapes.h"

long MixedSum(struct Mixed a, long b, struct Mixed c) {
    return (long)(a.d * 10) + a.i + b + (long)(c.d * 100) + c.i * 1000;
}

float QuadSum(struct Quad q, float k) {
    return q.a + 2 * q.b + 4 * q.c + 8 * q.d + k;
}

struct Quad QuadMake(float base) {
    struct Quad q = {base, base + 1, base + 2, base + 3};
    return q;
}

long BigSum(int x, struct Big b, long y) {
    return x + b.a * 10 + b.b * 100 + b.c * 1000 + y * 10000;
}

struct Rect RectMake(double base) {
    struct Rect r = {base, base * 2, base * 3, base * 4};
    return r;
}

float _Complex Twice(float _Complex z) {
    return z * 2;
}

long Crowded(long a, long b, long c, long d, long e, long f, struct Mixed m, struct Quad q, struct Big g, long z) {
    return a + b + c + d + e + f + (long)m.d + m.i + (long)(q.a + q.b + q.c + q.d) + g.a + g.b + g.c + z * 1000;
}

struct Mixed MixedMake(double d, int i) {
    struct Mixed m = {d * 2, i * 3};
    return m;
}

long double LongHalf(long double x, long n) {
    return x / 2 + n;
}

long double TaggedValue(struct Tagged tagged, long double scale) {
    return tagged.value * scale + tagged.tag;
}

long double _Complex LongTwice(long double _Complex z) {
    return z * 2;
}
