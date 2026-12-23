#include <dlfcn.h>
#include <stdarg.h>
#include <string.h>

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

static unsigned long long Mantissa(const void* value) {
    unsigned long long mantissa;
    memcpy(&mantissa, value, 8);
    return mantissa;
}

static unsigned short Exponent(const void* value) {
    unsigned short exponent;
    memcpy(&exponent, (const unsigned char*)value + 8, 2);
    return exponent;
}

long ExtendedBits(Extended x, long n) {
    return (long)(Mantissa(&x) >> 32) + ((long)Exponent(&x) << 32) + n;
}

Extended ExtendedHalf(Extended x) {
    const unsigned short exponent = Exponent(&x) - 1;
    memcpy((unsigned char*)&x + 8, &exponent, 2);
    return x;
}

ExtendedComplex ExtendedSwap(ExtendedComplex z) {
    ExtendedComplex swapped;
    memcpy(&swapped, (const unsigned char*)&z + 16, 16);
    memcpy((unsigned char*)&swapped + 16, &z, 16);
    return swapped;
}

long ExtendedComplexBits(int k, ExtendedComplex z) {
    return (long)(Mantissa(&z) & 0xffff) + 0x10000 * (long)(Mantissa((const unsigned char*)&z + 16) & 0xffff) + k;
}

struct GuestVaList {
    unsigned gpOffset;
    unsigned fpOffset;
    const unsigned char* overflowArea;
    const unsigned char* registerSaveArea;
};

typedef int (*GuestVaListStart)(const void* hostArguments, struct GuestVaList* list, void* saveArea);

static long GuestInteger(struct GuestVaList* list) {
    const unsigned char* address;
    if (list->gpOffset < 48) {
        address = list->registerSaveArea + list->gpOffset;
        list->gpOffset += 8;
    } else {
        address = list->overflowArea;
        list->overflowArea += 8;
    }
    return *(const long*)address;
}

static double GuestDouble(struct GuestVaList* list) {
    const unsigned char* address;
    if (list->fpOffset < 176) {
        address = list->registerSaveArea + list->fpOffset;
        list->fpOffset += 16;
    } else {
        address = list->overflowArea;
        list->overflowArea += 8;
    }
    return *(const double*)address;
}

double VariadicMix(const char* kinds, ...) {
    _Alignas(16) unsigned char saveArea[176];
    struct GuestVaList list;
    va_list host;
    va_start(host, kinds);
    const GuestVaListStart start = (GuestVaListStart)dlsym(RTLD_DEFAULT, "aps5_guest_va_list");
    const int found = start != 0 && start(host, &list, saveArea) == 0;
    va_end(host);
    if (!found) return -1;
    double total = 0;
    for (const char* kind = kinds; *kind != 0; ++kind) total = total * 3 + (*kind == 'd' ? GuestDouble(&list) : (double)GuestInteger(&list));
    return total;
}

long Wide(long a, long b, long c, long d, long e, long f, int g, int h, int i, short j, signed char k, int l, long m, unsigned char n) {
    const long values[] = {a, b, c, d, e, f, g, h, i, j, k, l, m, n};
    long total = 0;
    for (int index = 0; index < 14; ++index) total = total * 7 + values[index];
    return total;
}

double WideMixed(double a, double b, double c, double d, double e, double f, double g, double h, float i, double j, long k, long l, long m, long n, long o, long p, long q, long r, int s, int t) {
    const double values[] = {a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p, q, r, s, t};
    double total = 0;
    for (int index = 0; index < 20; ++index) total = total * 3 + values[index];
    return total;
}

struct Rect WideRect(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j) {
    struct Rect r = {a + b + c, d + e + f, g * 100 + h, i * 100 + j};
    return r;
}
