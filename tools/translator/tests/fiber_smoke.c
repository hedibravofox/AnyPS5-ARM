typedef unsigned long u64;
typedef struct {
    _Alignas(8) unsigned char bytes[256];
} Fiber;
typedef void (*FiberEntry)(u64 argOnInitialize, u64 argOnRun);

int _sceFiberInitializeImpl(Fiber* fiber, const char* name, FiberEntry entry, u64 argOnInitialize, void* context, u64 contextSize, const void* options, unsigned buildVersion);
int sceFiberRun(Fiber* fiber, u64 argOnRun, u64* argOnReturn);
int sceFiberSwitch(Fiber* fiber, u64 argOnRun, u64* argOnRunOut);
int sceFiberReturnToThread(u64 argOnReturn, u64* argOnRun);
int sceFiberFinalize(Fiber* fiber);
void exit(int code);

static Fiber first, second, contextless;
static _Alignas(16) unsigned char firstContext[64 * 1024];
static _Alignas(16) unsigned char secondContext[64 * 1024];
static volatile int failed;

static int OnContext(const volatile void* address, const unsigned char* context) {
    const unsigned char* at = (const unsigned char*)address;
    return at >= context && at < context + sizeof(firstContext);
}

[[gnu::noinline]] static u64 Depth(u64 depth, u64 value) {
    volatile u64 local = value + depth;
    if (depth == 0) {
        u64 received = 0;
        if (sceFiberSwitch(&second, value, &received) != 0) failed |= 1;
        return local + received;
    }
    return Depth(depth - 1, value) + (local - value - depth);
}

static void FirstEntry(u64 argOnInitialize, u64 argOnRun) {
    volatile u64 kept = argOnInitialize * 3;
    if (!OnContext(&kept, firstContext)) failed |= 2;
    if (argOnInitialize != 11 || argOnRun != 100) failed |= 4;
    const u64 sum = Depth(6, 40);
    if (sum != 40 + 7) failed |= 8;
    if (kept != 33) failed |= 16;
    u64 received = 0;
    sceFiberReturnToThread(sum, &received);
    if (received != 300 || kept != 33) failed |= 32;
    sceFiberReturnToThread(received + 1, 0);
    failed |= 64;
    exit(failed);
}

static void SecondEntry(u64 argOnInitialize, u64 argOnRun) {
    volatile u64 kept = argOnInitialize + argOnRun;
    if (!OnContext(&kept, secondContext)) failed |= 128;
    if (argOnInitialize != 22 || argOnRun != 40) failed |= 256;
    sceFiberSwitch(&first, 7, 0);
    if (kept != 62) failed |= 512;
    sceFiberReturnToThread(kept, 0);
    failed |= 1024;
    exit(failed);
}

static void ContextlessEntry(u64 argOnInitialize, u64 argOnRun) {
    volatile u64 kept = argOnInitialize ^ argOnRun;
    sceFiberReturnToThread(kept, 0);
    failed |= 2048;
    exit(failed);
}

void _start(void* block) {
    (void)block;
    volatile u64 kept = 0x5a5a;
    if (_sceFiberInitializeImpl(&first, "first", FirstEntry, 11, firstContext, sizeof(firstContext), 0, 0) != 0) failed |= 4096;
    if (_sceFiberInitializeImpl(&second, "second", SecondEntry, 22, secondContext, sizeof(secondContext), 0, 0) != 0) failed |= 4096;
    if (_sceFiberInitializeImpl(&contextless, "contextless", ContextlessEntry, 5, 0, 0, 0, 0) != 0) failed |= 4096;
    u64 returned = 0;
    if (sceFiberRun(&first, 100, &returned) != 0 || returned != 47) failed |= 8192;
    if (sceFiberRun(&first, 300, &returned) != 0 || returned != 301) failed |= 16384;
    if (sceFiberRun(&second, 0, &returned) != 0 || returned != 62) failed |= 32768;
    if (sceFiberRun(&contextless, 3, &returned) != 0 || returned != 6) failed |= 65536;
    if (kept != 0x5a5a) failed |= 131072;
    exit(failed);
}
