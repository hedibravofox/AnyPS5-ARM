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
