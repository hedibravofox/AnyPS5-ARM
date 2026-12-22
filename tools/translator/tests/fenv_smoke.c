typedef struct {
    unsigned x87[7];
    unsigned mxcsr;
} Environment;

int fegetenv(Environment* environment);
int fesetenv(const Environment* environment);
int feupdateenv(const Environment* environment);
int* __error(void);
void* mmap(void* address, unsigned long length, int protection, int flags, int descriptor, long offset);
int mprotect(void* address, unsigned long length, int protection);
int munmap(void* address, unsigned long length);
int pthread_create(void** thread, const void* attributes, void* (*entry)(void*), void* argument);
int pthread_join(void* thread, void** result);
void exit(int code);
extern const Environment __fe_dfl_env;

static int failure;

static void Require(int condition, int code) {
    if (!condition && failure == 0) failure = code;
}

static Environment Read(void) {
    Environment state;
    __asm__ volatile("fnstenv %0\n\tfldenv %0" : "=m"(state.x87));
    __asm__ volatile("stmxcsr %0" : "=m"(state.mxcsr));
    return state;
}

static void Write(const Environment* state) {
    __asm__ volatile("fldenv %0" : : "m"(state->x87));
    __asm__ volatile("ldmxcsr %0" : : "m"(state->mxcsr));
}

static int Same(const Environment* a, const Environment* b) {
    for (int i = 0; i < 7; ++i) {
        if (a->x87[i] != b->x87[i]) return 0;
    }
    return a->mxcsr == b->mxcsr;
}

static int SameBytes(const void* a, const void* b, unsigned long size) {
    const unsigned char* left = a;
    const unsigned char* right = b;
    for (unsigned long i = 0; i < size; ++i) {
        if (left[i] != right[i]) return 0;
    }
    return 1;
}

static void Copy(void* to, const void* from, unsigned long size) {
    unsigned char* target = to;
    const unsigned char* source = from;
    for (unsigned long i = 0; i < size; ++i) target[i] = source[i];
}

static Environment Clean(Environment state) {
    state.x87[0] |= 0x3f;
    state.x87[1] &= ~0xffu;
    state.mxcsr = (state.mxcsr & ~0x3fu) | (0x3fu << 7);
    return state;
}

static unsigned SupportedMxcsr(void) {
    _Alignas(16) unsigned extended[128];
    __asm__ volatile("fxsave %0" : "=m"(extended));
    return extended[7] != 0 ? extended[7] : 0xffbfu;
}

static int KeepsSseMasks(void) {
    const Environment saved = Read();
    Environment unmasked = saved;
    unmasked.mxcsr &= ~(0x01u << 7);
    Write(&unmasked);
    const int kept = (Read().mxcsr & (0x01u << 7)) == 0;
    Write(&saved);
    return kept;
}

static void SetMatrix(void) {
    const Environment original = Read();
    const Environment clean = Clean(original);
    static const unsigned precisions[3] = {0, 0x200, 0x300};
    for (unsigned p = 0; p < 3; ++p) {
        for (unsigned rounding = 0; rounding < 16; ++rounding) {
            for (unsigned x87 = 0; x87 < 64; ++x87) {
                for (unsigned sse = 0; sse < 64; ++sse) {
                    Environment desired = clean;
                    desired.x87[0] = (desired.x87[0] & ~0xf00u) | precisions[p] | ((rounding & 3) << 10);
                    desired.x87[1] = (desired.x87[1] & ~0x3fu) | x87;
                    desired.mxcsr = (desired.mxcsr & ~0x603fu) | ((rounding >> 2) << 13) | sse;
                    Write(&desired);
                    desired = Read();
                    Write(&clean);
                    const Environment input = desired;
                    *__error() = 123;
                    const int result = fesetenv(&desired);
                    const Environment after = Read();
                    Write(&clean);
                    Require(result == 0 && *__error() == 123, 1);
                    Require(Same(&after, &input), 2);
                    Require(SameBytes(&desired, &input, sizeof input), 3);
                }
            }
        }
    }
    Write(&original);
}

static void UpdateMatrix(void) {
    const Environment original = Read();
    const Environment clean = Clean(original);
    static const unsigned precisions[4] = {0, 0x200, 0x300, 0};
    static const unsigned savedX87[4] = {0, 0x15, 0x2a, 0x3f};
    static const unsigned savedSse[4] = {0x3f, 0x2a, 0x15, 0};
    for (unsigned x87 = 0; x87 < 64; ++x87) {
        for (unsigned sse = 0; sse < 64; ++sse) {
            for (unsigned pattern = 0; pattern < 4; ++pattern) {
                for (unsigned rounding = 0; rounding < 16; ++rounding) {
                    Environment saved = clean;
                    saved.x87[0] = (saved.x87[0] & ~0xf00u) | precisions[pattern] | ((rounding & 3) << 10);
                    saved.mxcsr = (saved.mxcsr & ~0x6000u) | ((rounding >> 2) << 13);
                    saved.x87[1] |= savedX87[pattern];
                    saved.mxcsr |= savedSse[pattern];
                    Write(&saved);
                    saved = Read();
                    Environment pending = clean;
                    pending.x87[1] |= x87;
                    pending.mxcsr |= sse;
                    Write(&pending);
                    const Environment input = saved;
                    *__error() = 123;
                    const int result = feupdateenv(&saved);
                    const Environment after = Read();
                    const int error = *__error();
                    Write(&clean);
                    Environment expected = input;
                    expected.x87[1] |= x87 | sse;
                    expected.mxcsr |= x87 | sse;
                    Require(result == 0 && error == 123, 4);
                    Require(Same(&after, &expected), 5);
                    Require(SameBytes(&input, &saved, sizeof input), 6);
                }
            }
        }
    }
    Write(&original);
}

static void Masks(int (*restore)(const Environment*), int code) {
    const Environment original = Read();
    const Environment clean = Clean(original);
    const int kept = KeepsSseMasks();
    for (unsigned x87 = 0; x87 < 64; ++x87) {
        for (unsigned sse = 0; sse < 64; ++sse) {
            Environment desired = clean;
            desired.x87[0] = (desired.x87[0] & ~0x3fu) | x87;
            desired.mxcsr = (desired.mxcsr & ~(0x3fu << 7)) | (sse << 7);
            Write(&clean);
            const int result = restore(&desired);
            const Environment after = Read();
            Write(&clean);
            Environment expected = desired;
            if (!kept) expected.mxcsr |= 0x3fu << 7;
            Require(result == 0 && Same(&after, &expected), code);
        }
    }
    const unsigned supported = SupportedMxcsr();
    static const unsigned modes[4] = {0, 0x40, 0x8000, 0x8040};
    for (unsigned i = 0; i < 4; ++i) {
        if ((modes[i] & ~supported) != 0) continue;
        Environment desired = clean;
        desired.mxcsr = (desired.mxcsr & ~0x8040u) | modes[i];
        const int result = restore(&desired);
        const Environment after = Read();
        Write(&clean);
        Require(result == 0 && Same(&after, &desired), code + 1);
    }
    Write(&original);
}

static void Tags(int (*restore)(const Environment*), int code) {
    const Environment entry = Read();
    const Environment original = Clean(entry);
    Write(&original);
    __asm__ volatile("fninit\n\tfld1\n\tfldpi" : : : "st", "st(1)");
    const Environment desired = Read();
    __asm__ volatile("fninit" : : : "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)");
    const int result = restore(&desired);
    const Environment after = Read();
    Write(&original);
    Require(result == 0 && Same(&after, &desired), code);
    Environment saved;
    Require(fegetenv(&saved) == 0, code + 1);
    __asm__ volatile("fninit" : : : "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)");
    Require(restore(&saved) == 0, code + 1);
    const Environment restored = Read();
    Write(&original);
    Require(Same(&saved, &restored), code + 2);
    Write(&entry);
}

static void Bounds(int (*restore)(const Environment*), int code) {
    const Environment entry = Read();
    const Environment original = Clean(entry);
    Write(&original);
    const unsigned long span = 0x10000;
    unsigned char* memory = mmap(0, 2 * span, 3, 0x1002, -1, 0);
    Require(memory != (unsigned char*)-1, code);
    if (memory == (unsigned char*)-1) return;
    Require(mprotect(memory + span, span, 0) == 0, code);
    Environment* end = (Environment*)(memory + span - sizeof(Environment));
    Copy(end, &original, sizeof original);
    Require(mprotect(memory, span, 1) == 0, code);
    const int result = restore(end);
    const Environment after = Read();
    Require(result == 0 && Same(&after, &original), code + 1);
    Require(munmap(memory, 2 * span) == 0, code);
    Write(&entry);
}

static Environment threadClean;
static volatile int arrived;

static void Arrive(int count) {
    __atomic_add_fetch(&arrived, 1, __ATOMIC_SEQ_CST);
    while (__atomic_load_n(&arrived, __ATOMIC_SEQ_CST) < count) {
    }
}

typedef struct {
    unsigned rounding;
    unsigned flags;
    int update;
    int failed;
} Worker;

static void* Work(void* argument) {
    Worker* worker = argument;
    const Environment entry = Read();
    Environment desired = threadClean;
    desired.x87[0] = (desired.x87[0] & ~0xc00u) | (worker->rounding << 10);
    desired.mxcsr = (desired.mxcsr & ~0x6000u) | (worker->rounding << 13);
    Environment pending = threadClean;
    pending.mxcsr |= worker->flags;
    Arrive(2);
    Write(&pending);
    *__error() = (int)worker->flags;
    const int result = worker->update ? feupdateenv(&desired) : fesetenv(&desired);
    const int error = *__error();
    const Environment after = Read();
    Arrive(4);
    Write(&entry);
    if (worker->update) {
        desired.x87[1] |= worker->flags;
        desired.mxcsr |= worker->flags;
    }
    worker->failed = result != 0 || error != (int)worker->flags || !Same(&after, &desired);
    return 0;
}

static void Threads(int update, int code) {
    threadClean = Clean(Read());
    Worker workers[2] = {{1, 4, update, 1}, {2, 8, update, 1}};
    void* threads[2];
    arrived = 0;
    for (int i = 0; i < 2; ++i) Require(pthread_create(&threads[i], 0, Work, &workers[i]) == 0, code);
    for (int i = 0; i < 2; ++i) Require(pthread_join(threads[i], 0) == 0, code);
    Require(!workers[0].failed && !workers[1].failed, code + 1);
}

static void Default(void) {
    static const unsigned char measured[32] = {0x7f, 0x03, 0xff, 0xff, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0,
                                               0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 0xc0, 0x9f, 0x00, 0x00};
    Require(SameBytes(&__fe_dfl_env, measured, sizeof measured), 40);
    const Environment original = Read();
    Environment disturbed = original;
    disturbed.x87[0] = (disturbed.x87[0] & ~0xf3fu) | 0xc00u | 0x3fu;
    disturbed.x87[1] &= ~0xffu;
    disturbed.mxcsr = (disturbed.mxcsr & ~0x7fffu) | 0x6000u | (0x3fu << 7);
    Write(&disturbed);
    Require(feupdateenv(&__fe_dfl_env) == 0, 41);
    const Environment restored = Read();
    Require((restored.x87[0] & 0xffffu) == 0x037fu, 42);
    Require((restored.x87[1] & 0x3fu) == 0 && restored.mxcsr == 0x9fc0u, 43);
    Write(&original);
}

#ifdef REJECT
static void Reject(int which) {
    Environment desired = Clean(Read());
    unsigned reserved = 0;
    const unsigned supported = SupportedMxcsr();
    for (unsigned bit = 0; bit < 32 && reserved == 0; ++bit) {
        if ((supported & (1u << bit)) == 0) reserved = 1u << bit;
    }
    desired.mxcsr |= reserved;
    if (which == 1) fesetenv(0);
    if (which == 2) feupdateenv(0);
    if (which == 3) fesetenv(&desired);
    if (which == 4) feupdateenv(&desired);
}
#endif

void _start(void* block) {
    (void)block;
#ifdef REJECT
    Reject(REJECT);
    exit(99);
#else
    SetMatrix();
    UpdateMatrix();
    Masks(fesetenv, 10);
    Masks(feupdateenv, 12);
    Tags(fesetenv, 20);
    Tags(feupdateenv, 23);
    Bounds(fesetenv, 30);
    Bounds(feupdateenv, 32);
    Threads(0, 34);
    Threads(1, 36);
    Default();
    exit(failure);
#endif
}
