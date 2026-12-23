typedef unsigned long u64;

void Record(int event);
int Recorded(int index);
int SlowReady(void);

#if defined(DEEP)

static int events[32];
static int count;

void Record(int event) {
    events[count++] = event;
}

int Recorded(int index) {
    return index < count ? events[index] : 0;
}

int _init(u64 bytes, const void* argument) {
    Record(bytes == 0 && argument == 0 ? 1 : 91);
    return 0;
}

#elif defined(FIRST)

int _init(u64 bytes, const void* argument) {
    Record(bytes == 0 && argument == 0 ? 2 : 92);
    return 0;
}

#elif defined(HELPER)

int _init(u64 bytes, const void* argument) {
    Record(bytes == 0 && argument == 0 ? 3 : 93);
    return 33;
}

#elif defined(PLUGIN)

static int value;

int PluginValue(void) {
    return value;
}

int _init(u64 bytes, const void* argument) {
    const int* numbers = argument;
    value = bytes == 2 * sizeof(int) && numbers != 0 ? numbers[0] + numbers[1] : 0;
    Record(value == 42 ? 4 : 94);
    return 77;
}

[[gnu::constructor]] static void Construct(int count, char** arguments) {
    Record(count == 0 && arguments == 0 ? 5 : 95);
}

#elif defined(SLOW)

static volatile int ready;

int SlowReady(void) {
    return ready;
}

int _init(u64 bytes, const void* argument) {
    (void)bytes;
    (void)argument;
    for (volatile int i = 0; i < 20000000; ++i) {
    }
    Record(6);
    ready = 1;
    return 0;
}

#else

int sceKernelLoadStartModule(const char* path, u64 bytes, const void* argument, unsigned flags, const void* option, int* result);
int sceKernelDlsym(int handle, const char* name, void** address);
void* dlopen(const char* path, int flags);
int scePthreadCreate(void** thread, void* const* attributes, void* (*entry)(void*), void* argument, const char* name);
int scePthreadJoin(void* thread, void** result);
void exit(int code);

static volatile int waiting;

static void* LoadSlow(void* argument) {
    int* failed = argument;
    __atomic_add_fetch(&waiting, 1, __ATOMIC_ACQ_REL);
    while (__atomic_load_n(&waiting, __ATOMIC_ACQUIRE) != 2) {
    }
    int result = 5;
    *failed = sceKernelLoadStartModule("/app0/slow.prx", 0, 0, 0, 0, &result) <= 0 || result != 0 || !SlowReady();
    return 0;
}

static int Run(void) {
    const int numbers[2] = {40, 2};
    int result = -1;
    if (Recorded(0) != 1 || Recorded(1) != 2) return 1;
    if (Recorded(2) != 0) return 2;
    if (dlopen("/app0/Media/plugin.prx", 0x2002) != 0) return 3;
    if (sceKernelLoadStartModule("/app0/Media/missing.prx", 0, 0, 0, 0, &result) > 0) return 4;
    if (sceKernelLoadStartModule("/app0/afirst.prx", sizeof(numbers), numbers, 0, 0, &result) <= 0 || result != 0 || Recorded(2) != 0) return 5;
    const int handle = sceKernelLoadStartModule("/app0/Media/PLUGIN.prx", sizeof(numbers), numbers, 0, 0, &result);
    if (handle <= 0) return 6;
    if (result != 77) return 7;
    if (Recorded(2) != 3 || Recorded(3) != 4 || Recorded(4) != 5 || Recorded(5) != 0) return 8;
    int (*value)(void) = 0;
    if (sceKernelDlsym(handle, "PluginValue", (void**)&value) != 0 || value() != 42) return 9;
    if (sceKernelLoadStartModule("/app0/Media/plugin.prx", 0, 0, 0, 0, &result) <= 0 || result != 0 || Recorded(5) != 0) return 10;
    if (dlopen("/app0/Media/plugin.prx", 0x2002) == 0) return 11;
    void* threads[2];
    int failed[2] = {1, 1};
    for (int i = 0; i < 2; ++i) {
        if (scePthreadCreate(&threads[i], 0, LoadSlow, &failed[i], "slow") != 0) return 12;
    }
    for (int i = 0; i < 2; ++i) {
        if (scePthreadJoin(threads[i], 0) != 0) return 13;
    }
    if (failed[0] || failed[1]) return 14;
    return Recorded(5) == 6 && Recorded(6) == 0 ? 0 : 15;
}

void _start(void* block) {
    (void)block;
    exit(Run());
}

#endif
