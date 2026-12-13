#include <immintrin.h>

typedef unsigned long long u64;

int puts(const char*);
void exit(int);

#ifndef GROUPS
#define GROUPS 0x1f
#endif

static u64 hash = 0xcbf29ce484222325ull;

static void mix(u64 value) {
    for (int i = 0; i < 8; ++i) {
        hash ^= (value >> (8 * i)) & 0xff;
        hash *= 0x100000001b3ull;
    }
}

static void mixDouble(double value) {
    u64 bits;
    __builtin_memcpy(&bits, &value, 8);
    mix(bits);
}

static void mixLong(long double value) {
    mixDouble((double)value);
}

static __attribute__((noinline)) long double Add(long double a, long double b) { return a + b; }
static __attribute__((noinline)) long double Sub(long double a, long double b) { return a - b; }
static __attribute__((noinline)) long double Mul(long double a, long double b) { return a * b; }
static __attribute__((noinline)) long double Div(long double a, long double b) { return a / b; }
static __attribute__((noinline)) long double Max(long double a, long double b) { return a > b ? a : b; }

static void arithmetic(void) {
    static const double values[] = {0.0, -0.0, 1.0, -1.0, 2.5, -3.75, 1024.0, 0.125, 6.0, -65536.0, 1e300, -1e-300, 3.0, 7.0};
    const unsigned count = sizeof(values) / sizeof(values[0]);
    for (unsigned i = 0; i < count; ++i) {
        for (unsigned j = 0; j < count; ++j) {
            long double a = values[i], b = values[j];
            mixLong(Add(a, b));
            mixLong(Sub(a, b));
            mixLong(Sub(b, a));
            mixLong(Mul(a, b));
            if (values[j] == 1.0 || values[j] == 2.5 || values[j] == 0.125 || values[j] == -1.0 || values[j] == 1024.0) mixLong(Div(a, b));
            mixLong(Max(a, b));
            mix(a < b);
            mix(a == b);
            mix(a >= b);
            long long whole = (long long)(a * 3);
            mix((u64)whole);
            int narrow = (int)(a / 4);
            mix((u64)(unsigned)narrow);
            short small = (short)(a * 0.5L);
            mix((u64)(unsigned short)small);
        }
        long double fromInt = (long double)(long long)(i * 1000003ull - 500000);
        mixLong(fromInt);
        mixLong((long double)(int)(i * 7 - 40));
        mixLong(-values[i]);
        mixLong(__builtin_fabsl(values[i]));
    }
}

static void memory(void) {
    static const double values[] = {0.0, -2.0, 1.5, 1e-310, -1e308, 12345.6789};
    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
        volatile long double stored = values[i];
        long double loaded = stored;
        unsigned char bytes[16] = {0};
        __builtin_memcpy(bytes, (const void*)&stored, 10);
        u64 low, high = 0;
        __builtin_memcpy(&low, bytes, 8);
        __builtin_memcpy(&high, bytes + 8, 2);
        mix(low);
        mix(high);
        mixLong(loaded);
        float single = (float)loaded;
        u64 bits = 0;
        __builtin_memcpy(&bits, &single, 4);
        mix(bits);
    }
}

static void explicitInstructions(void) {
    static const double values[] = {5.5, -5.5, 2.5, 3.5, -0.5, 100.25, 8.0, 0.0};
    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
        double x = values[i], result = 0.0;
        unsigned short status = 0, control = 0;
        for (unsigned mode = 0; mode < 4; ++mode) {
            unsigned short saved = 0, changed = 0;
            __asm__ volatile("fnstcw %0" : "=m"(saved));
            changed = (unsigned short)((saved & ~0x0C00) | (mode << 10));
            __asm__ volatile("fldcw %1\n\tfldl %2\n\tfrndint\n\tfstpl %0\n\tfldcw %3" : "=m"(result) : "m"(changed), "m"(x), "m"(saved));
            mixDouble(result);
            long long integer = 0;
            __asm__ volatile("fldcw %1\n\tfldl %2\n\tfistpll %0\n\tfldcw %3" : "=m"(integer) : "m"(changed), "m"(x), "m"(saved));
            mix((u64)integer);
        }
        double y = 3.0;
        __asm__ volatile("fldl %2\n\tfldl %3\n\tfprem1\n\tfnstsw %1\n\tfstpl %0\n\tfstp %%st(0)" : "=m"(result), "=m"(status) : "m"(y), "m"(x));
        mixDouble(result);
        mix(status & 0x4700);
        __asm__ volatile("fldl %2\n\tfldl %3\n\tfprem\n\tfnstsw %1\n\tfstpl %0\n\tfstp %%st(0)" : "=m"(result), "=m"(status) : "m"(y), "m"(x));
        mixDouble(result);
        mix(status & 0x4700);
        double scale = (double)(int)(i) - 3.0;
        __asm__ volatile("fldl %1\n\tfldl %2\n\tfscale\n\tfstpl %0\n\tfstp %%st(0)" : "=m"(result) : "m"(scale), "m"(x));
        mixDouble(result);
        if (x != 0.0) {
            double exponent = 0.0;
            __asm__ volatile("fldl %2\n\tfxtract\n\tfstpl %0\n\tfstpl %1" : "=m"(result), "=m"(exponent) : "m"(x));
            mixDouble(result);
            mixDouble(exponent);
        }
        __asm__ volatile("fldl %1\n\tfxam\n\tfnstsw %0\n\tfstp %%st(0)" : "=m"(status) : "m"(x));
        mix(status & 0x4700);
        __asm__ volatile("fldl %1\n\tftst\n\tfnstsw %0\n\tfstp %%st(0)" : "=m"(status) : "m"(x));
        mix(status & 0x4500);
        __asm__ volatile("fldl %1\n\tfldl %2\n\tfsubrp %%st, %%st(1)\n\tfstpl %0" : "=m"(result) : "m"(y), "m"(x));
        mixDouble(result);
        __asm__ volatile("fldl %1\n\tfldl %2\n\tfsubp %%st, %%st(1)\n\tfstpl %0" : "=m"(result) : "m"(y), "m"(x));
        mixDouble(result);
        __asm__ volatile("fldl %1\n\tfldl %2\n\tfdivrp %%st, %%st(1)\n\tfstpl %0" : "=m"(result) : "m"(y), "m"(x));
        mixDouble(result);
        __asm__ volatile("fldl %1\n\tfldl %2\n\tfdivp %%st, %%st(1)\n\tfstpl %0" : "=m"(result) : "m"(y), "m"(x));
        mixDouble(result);
        __asm__ volatile("fldl %1\n\tfldl %2\n\tfsub %%st(1), %%st\n\tfstpl %0\n\tfstp %%st(0)" : "=m"(result) : "m"(y), "m"(x));
        mixDouble(result);
        __asm__ volatile("fldl %1\n\tfldl %2\n\tfsubr %%st(1), %%st\n\tfstpl %0\n\tfstp %%st(0)" : "=m"(result) : "m"(y), "m"(x));
        mixDouble(result);
        __asm__ volatile("fldl %1\n\tfldl %2\n\tfsub %%st, %%st(1)\n\tfstp %%st(0)\n\tfstpl %0" : "=m"(result) : "m"(y), "m"(x));
        mixDouble(result);
        __asm__ volatile("fldl %1\n\tfldl %2\n\tfdivr %%st, %%st(1)\n\tfstp %%st(0)\n\tfstpl %0" : "=m"(result) : "m"(y), "m"(x));
        mixDouble(result);
        __asm__ volatile("fldl %1\n\tfisubl %2\n\tfstpl %0" : "=m"(result) : "m"(x), "m"(i));
        mixDouble(result);
        __asm__ volatile("fldl %1\n\tfiaddl %2\n\tfstpl %0" : "=m"(result) : "m"(x), "m"(i));
        mixDouble(result);
        __asm__ volatile("fldl %1\n\tfsqrt\n\tfstpl %0" : "=m"(result) : "m"(values[6]));
        mixDouble(result);
        __asm__ volatile("fldl %1\n\tfld1\n\tfldz\n\tfxch %%st(2)\n\tfstpl %0\n\tfstp %%st(0)\n\tfstp %%st(0)" : "=m"(result) : "m"(x));
        mixDouble(result);
        unsigned char env[28];
        __asm__ volatile("fnstenv %0\n\tfnstcw %1\n\tfldenv %0" : "=m"(env), "=m"(control));
        mix(control);
        mix(env[0] | (env[1] << 8));
    }
}

static void strings(void) {
    static const char* texts[] = {"hello world", "", "abc", "zzzzzzzzzzzzzzzzzzzz", "Hello, World!", "a\tb c", "0123456789abcdef", "ABCxyz"};
    static const char* sets[] = {"lo", "", "az", "AZaz09", " \t", "abcdefghijklmnop", "xyz", "z"};
    for (unsigned i = 0; i < sizeof(texts) / sizeof(texts[0]); ++i) {
        for (unsigned j = 0; j < sizeof(sets) / sizeof(sets[0]); ++j) {
            char text[16] = {0}, set[16] = {0};
            for (unsigned k = 0; k < 16 && texts[i][k]; ++k) text[k] = texts[i][k];
            for (unsigned k = 0; k < 16 && sets[j][k]; ++k) set[k] = sets[j][k];
            __m128i t = _mm_loadu_si128((const __m128i*)text), s = _mm_loadu_si128((const __m128i*)set);
#define CHECK(mode)                                                   \
    mix((u64)_mm_cmpistri(s, t, mode));                               \
    mix((u64)_mm_cmpistrc(s, t, mode));                               \
    mix((u64)_mm_cmpistrz(s, t, mode));                               \
    mix((u64)_mm_cmpistrs(s, t, mode));                               \
    mix((u64)_mm_cmpistro(s, t, mode));                               \
    {                                                                 \
        __m128i m = _mm_cmpistrm(s, t, mode);                         \
        mix((u64)_mm_extract_epi64(m, 0));                            \
        mix((u64)_mm_extract_epi64(m, 1));                            \
    }                                                                 \
    mix((u64)_mm_cmpestri(s, (int)j - 2, t, (int)i * 3 - 5, mode));  \
    mix((u64)_mm_cmpestrc(s, (int)j - 2, t, (int)i * 3 - 5, mode));
            CHECK(_SIDD_UBYTE_OPS | _SIDD_CMP_EQUAL_ANY)
            CHECK(_SIDD_UBYTE_OPS | _SIDD_CMP_EQUAL_ANY | _SIDD_NEGATIVE_POLARITY)
            CHECK(_SIDD_UBYTE_OPS | _SIDD_CMP_EQUAL_ANY | _SIDD_MASKED_NEGATIVE_POLARITY | _SIDD_MOST_SIGNIFICANT)
            CHECK(_SIDD_UBYTE_OPS | _SIDD_CMP_RANGES)
            CHECK(_SIDD_UBYTE_OPS | _SIDD_CMP_RANGES | _SIDD_UNIT_MASK)
            CHECK(_SIDD_UBYTE_OPS | _SIDD_CMP_EQUAL_EACH)
            CHECK(_SIDD_UBYTE_OPS | _SIDD_CMP_EQUAL_EACH | _SIDD_NEGATIVE_POLARITY)
            CHECK(_SIDD_UBYTE_OPS | _SIDD_CMP_EQUAL_ORDERED)
            CHECK(_SIDD_SBYTE_OPS | _SIDD_CMP_RANGES | _SIDD_MOST_SIGNIFICANT)
            CHECK(_SIDD_UWORD_OPS | _SIDD_CMP_EQUAL_ANY | _SIDD_UNIT_MASK)
            CHECK(_SIDD_SWORD_OPS | _SIDD_CMP_EQUAL_ORDERED)
#undef CHECK
        }
    }
}

static void streaming(void) {
    __attribute__((aligned(32))) unsigned char source[64], destination[64];
    for (int i = 0; i < 64; ++i) source[i] = (unsigned char)(i * 37 + 11);
    __m128i v = _mm_stream_load_si128((__m128i*)source);
    _mm_stream_si128((__m128i*)destination, v);
    __m128i u = _mm_stream_load_si128((__m128i*)(source + 16));
    _mm_stream_si128((__m128i*)(destination + 16), u);
    __m256i w = _mm256_stream_load_si256((const __m256i*)(source + 32));
    _mm256_stream_si256((__m256i*)(destination + 32), w);
    for (int i = 0; i < 64; i += 8) {
        u64 value;
        __builtin_memcpy(&value, destination + i, 8);
        mix(value);
    }
}

void _start(void* block) {
    (void)block;
    if (GROUPS & 1) arithmetic();
    if (GROUPS & 2) memory();
    if (GROUPS & 4) explicitInstructions();
    if (GROUPS & 8) strings();
    if (GROUPS & 16) streaming();
    char text[17];
    for (int i = 0; i < 16; ++i) text[i] = "0123456789abcdef"[(hash >> (60 - 4 * i)) & 15];
    text[16] = 0;
    puts(text);
    exit((int)(hash & 0x7f));
}

#ifdef MAIN_WRAPPER
int main(void) {
    _start(0);
    return 0;
}
#endif
