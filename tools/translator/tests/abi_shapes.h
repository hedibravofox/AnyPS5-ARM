struct Mixed {
    double d;
    int i;
};

struct Quad {
    float a, b, c, d;
};

struct Big {
    long a, b, c;
};

struct Tagged {
    int tag;
    long double value;
};

#if defined(__aarch64__)
typedef struct {
    _Alignas(16) unsigned long long mantissa;
    unsigned short signExponent;
} Extended;

typedef struct {
    Extended real;
    Extended imaginary;
} ExtendedComplex;
#else
typedef long double Extended;
typedef long double _Complex ExtendedComplex;
#endif

struct Rect {
    double x, y, w, h;
};

long MixedSum(struct Mixed a, long b, struct Mixed c);
float QuadSum(struct Quad q, float k);
struct Quad QuadMake(float base);
long BigSum(int x, struct Big b, long y);
struct Rect RectMake(double base);
float _Complex Twice(float _Complex z);
long Crowded(long a, long b, long c, long d, long e, long f, struct Mixed m, struct Quad q, struct Big g, long z);
struct Mixed MixedMake(double d, int i);
long double LongHalf(long double x, long n);
long double TaggedValue(struct Tagged tagged, long double scale);
long double _Complex LongTwice(long double _Complex z);
double VariadicMix(const char* kinds, ...);
long Wide(long a, long b, long c, long d, long e, long f, int g, int h, int i, short j, signed char k, int l, long m, unsigned char n);
double WideMixed(double a, double b, double c, double d, double e, double f, double g, double h, float i, double j, long k, long l, long m, long n, long o, long p, long q, long r, int s, int t);
struct Rect WideRect(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j);
long ExtendedBits(Extended x, long n);
Extended ExtendedHalf(Extended x);
ExtendedComplex ExtendedSwap(ExtendedComplex z);
long ExtendedComplexBits(int k, ExtendedComplex z);
