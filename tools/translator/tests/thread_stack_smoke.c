typedef unsigned long u64;

int scePthreadAttrInit(void** attributes);
int scePthreadAttrDestroy(void** attributes);
int scePthreadAttrSetstacksize(void** attributes, u64 size);
int scePthreadAttrGet(void* thread, void** attributes);
int scePthreadAttrGetstack(void* const* attributes, void** address, u64* size);
int scePthreadAttrGetstackaddr(void* const* attributes, void** address);
int scePthreadAttrGetstacksize(void* const* attributes, u64* size);
int pthread_attr_get_np(void* thread, void** attributes);
int pthread_attr_getstack(void* const* attributes, void** address, u64* size);
int pthread_getstack_np(void** address, u64* size);
int scePthreadCreate(void** thread, void* const* attributes, void* (*entry)(void*), void* argument, const char* name);
int scePthreadJoin(void* thread, void** result);
void* scePthreadSelf(void);
int sceKernelIsStack(void* address, void** start, void** end);
void exit(int code);

typedef struct {
    unsigned char* low;
    u64 size;
} Stack;

typedef struct {
    u64 requested;
    volatile int release;
    Stack seen;
    int failed;
} Worker;

static int Query(void* thread, Stack* stack) {
    void* attributes = 0;
    void* address = 0;
    void* again = 0;
    u64 size = 0;
    if (scePthreadAttrInit(&attributes) != 0) return 1;
    if (scePthreadAttrGet(thread, &attributes) != 0) return 2;
    if (scePthreadAttrGetstack(&attributes, &address, &size) != 0) return 3;
    stack->low = address;
    stack->size = size;
    if (scePthreadAttrGetstackaddr(&attributes, &again) != 0 || again != address) return 4;
    if (scePthreadAttrGetstacksize(&attributes, &size) != 0 || size != stack->size) return 5;
    if (pthread_attr_get_np(thread, &attributes) != 0) return 6;
    if (pthread_attr_getstack(&attributes, &again, &size) != 0 || again != address || size != stack->size) return 7;
    return scePthreadAttrDestroy(&attributes) == 0 ? 0 : 8;
}

[[gnu::noinline]] static int Descend(volatile unsigned char* floor) {
    volatile unsigned char frame[1024];
    frame[0] = 1;
    frame[1023] = 2;
    if (&frame[0] < floor + 4096) return frame[0] + frame[1023];
    return Descend(floor) + frame[0] - 1;
}

[[gnu::noinline]] static int Check(Stack* stack) {
    const int queried = Query(scePthreadSelf(), stack);
    if (queried != 0) return queried;
    unsigned char* here = __builtin_frame_address(0);
    unsigned char* high = stack->low + stack->size;
    if (here < stack->low || here >= high) return 10;
    if (high - here > 0x4000) return 11;
    void* address = 0;
    u64 size = 0;
    pthread_getstack_np(&address, &size);
    if (address != stack->low || size != stack->size) return 12;
    void* start = 0;
    void* end = 0;
    if (sceKernelIsStack(here, &start, &end) != 0 || start != stack->low || end != high) return 13;
    u64 sum = 0;
    for (volatile unsigned char* byte = here; byte < high; ++byte) sum += *byte;
    if (sum == 0) return 14;
    return Descend(stack->low) == 3 ? 0 : 15;
}

static void* Work(void* argument) {
    Worker* worker = argument;
    while (!__atomic_load_n(&worker->release, __ATOMIC_ACQUIRE)) {
    }
    worker->failed = Check(&worker->seen);
    return 0;
}

static int Created(u64 requested) {
    Worker workers[2] = {{requested, 0, {0, 0}, 1}, {requested, 0, {0, 0}, 1}};
    void* threads[2];
    Stack outside[2];
    void* attributes = 0;
    if (requested != 0 && (scePthreadAttrInit(&attributes) != 0 || scePthreadAttrSetstacksize(&attributes, requested) != 0)) return 20;
    for (int i = 0; i < 2; ++i) {
        if (scePthreadCreate(&threads[i], requested != 0 ? &attributes : 0, Work, &workers[i], "stack") != 0) return 21;
        const int queried = Query(threads[i], &outside[i]);
        if (queried != 0) return queried;
    }
    for (int i = 0; i < 2; ++i) __atomic_store_n(&workers[i].release, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < 2; ++i) {
        if (scePthreadJoin(threads[i], 0) != 0) return 22;
    }
    for (int i = 0; i < 2; ++i) {
        if (workers[i].failed != 0) return workers[i].failed;
        if (workers[i].seen.low != outside[i].low || workers[i].seen.size != outside[i].size) return 23;
        if (requested != 0 && workers[i].seen.size != requested) return 24;
    }
    if (outside[0].low < outside[1].low + outside[1].size && outside[1].low < outside[0].low + outside[0].size) return 25;
    return requested == 0 || scePthreadAttrDestroy(&attributes) == 0 ? 0 : 26;
}

void _start(void* block) {
    (void)block;
    static const u64 sizes[] = {0, 0x4000, 0x10000, 0x12340, 0x1000000};
    Stack own;
    int failed = Check(&own);
    for (int i = 0; i < 5 && failed == 0; ++i) {
        failed = Created(sizes[i]);
        if (failed != 0) failed += 40 * (i + 1);
    }
    exit(failed);
}
