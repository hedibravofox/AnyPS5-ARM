typedef long JumpBuffer[12];

[[gnu::returns_twice]] int setjmp(JumpBuffer buffer);
[[noreturn]] void longjmp(JumpBuffer buffer, int value);
[[gnu::returns_twice]] int _setjmp(JumpBuffer buffer);
[[noreturn]] void _longjmp(JumpBuffer buffer, int value);
void exit(int code);

static JumpBuffer outer;
static JumpBuffer levels[8];
static volatile int unwound;
static volatile long arguments[9] = {1, 2, 3, 4, 5, 6, 7, 8, 9};

[[gnu::noinline]] static void Leave(JumpBuffer buffer, int value) {
    unwound = unwound + 1;
    longjmp(buffer, value);
}

[[gnu::noinline]] static long Many(long a, long b, long c, long d, long e, long f, long g, long h, long i) {
    if (a + b + c + d + e + f + g + h + i == 45) Leave(outer, 7);
    return a;
}

[[gnu::noinline]] static int Recurse(int depth) {
    volatile int mine = depth * 3;
    if (depth < 8) {
        if (setjmp(levels[depth]) != 0) return mine == depth * 3 ? 100 + depth : -1;
        const int below = Recurse(depth + 1);
        return below;
    }
    longjmp(levels[3], 1);
}

[[gnu::noinline]] static int Raw(void) {
    static JumpBuffer raw;
    volatile int count = 0;
    const int value = _setjmp(raw);
    count = count + 1;
    if (value == 0) _longjmp(raw, 0);
    return value == 1 && count == 2;
}

void _start(void* block) {
    (void)block;
    int failed = 0;
    volatile long kept = 0x1234;
    const int value = setjmp(outer);
    if (value == 0) {
        Many(arguments[0], arguments[1], arguments[2], arguments[3], arguments[4], arguments[5], arguments[6], arguments[7], arguments[8]);
        failed |= 1;
    } else if (value != 7 || kept != 0x1234 || unwound != 1) {
        failed |= 2;
    }
    if (Recurse(0) != 103) failed |= 4;
    if (!Raw()) failed |= 8;
    exit(failed);
}
