extern "C" int puts(const char*);
extern "C" [[noreturn]] void exit(int);
extern "C" void qsort(void*, unsigned long, unsigned long, int (*)(const void*, const void*));

struct Stop { int code; };

static int cleanups = 0;
struct Guard { ~Guard() { ++cleanups; } };

static int compare(const void* a, const void* b) {
    Guard guard;
    const int left = *static_cast<const int*>(a);
    const int right = *static_cast<const int*>(b);
    if (left == 7 || right == 7) throw Stop{60};
    return left - right;
}

[[gnu::noinline]] int run() {
    int values[] = {3, 9, 1, 7, 5, 2};
    Guard outer;
    try {
        qsort(values, sizeof(values) / sizeof(values[0]), sizeof(values[0]), compare);
    } catch (const Stop& stop) {
        return stop.code + (cleanups > 0 ? 4 : 0);
    }
    return 1;
}

extern "C" [[noreturn]] void _start(void*) {
    puts("guest exception through a host callback");
    const int result = run();
    exit(result + (cleanups > 1 ? 1 : 0));
}
