extern "C" int puts(const char*);
extern "C" [[noreturn]] void exit(int);

struct First { int code; };
struct Second { int code; };

static int cleanups = 0;
struct Guard { ~Guard() { ++cleanups; } };

[[gnu::noinline]] void raise(int which) {
    if (which == 1) throw First{1};
    if (which == 2) throw Second{2};
    if (which == 3) throw 3;
}

[[gnu::noinline]] int sites(int which) {
    int seen = 0;
    try {
        Guard guard;
        raise(which == 1 ? 1 : 0);
        seen += 1;
    } catch (const First& first) {
        seen += 16 * first.code;
    }
    try {
        raise(which == 2 ? 2 : 0);
        seen += 2;
        try {
            Guard guard;
            raise(which == 3 ? 3 : 0);
            seen += 4;
        } catch (const Second&) {
            seen += 64;
        }
    } catch (const Second& second) {
        seen += 16 * second.code;
    } catch (int value) {
        seen += 32 * value;
    }
    raise(which == 4 ? 1 : 0);
    return seen + 8;
}

[[gnu::noinline]] int outer(int which) {
    try {
        return sites(which);
    } catch (const First& first) {
        return 200 + first.code;
    }
}

extern "C" [[noreturn]] void _start(void*) {
    puts("each guest call unwinds to its own landing pad");
    static const int expected[] = {15, 30, 41, 107, 201};
    int result = 0;
    for (int which = 0; which < 5; ++which) {
        if (outer(which) == expected[which]) result |= 1 << which;
    }
    exit(result + (cleanups == 9 ? 32 : 0));
}
