typedef unsigned long u64;

typedef struct Ucontext {
    _Alignas(16) unsigned char machine[0x4c0];
    struct Ucontext* link;
    void* stackPointer;
    u64 stackSize;
    int rest[9];
} Ucontext;

_Static_assert(sizeof(Ucontext) == 0x500, "ucontext_t size");

[[gnu::returns_twice]] int getcontext(Ucontext* context);
int setcontext(const Ucontext* context);
[[gnu::returns_twice]] int swapcontext(Ucontext* saved, const Ucontext* next);
void makecontext(Ucontext* context, void (*start)(void), int count, ...);
int sigreturn(const Ucontext* context);
void exit(int code);

static Ucontext mainContext, first, second, loop, returning, rejected;
static _Alignas(16) unsigned char firstStack[64 * 1024];
static _Alignas(16) unsigned char secondStack[64 * 1024];
static volatile int failed;
static volatile u64 trail;

static int OnStack(const volatile void* address, const unsigned char* stack) {
    const unsigned char* at = (const unsigned char*)address;
    return at >= stack && at < stack + sizeof(firstStack);
}

static void FirstEntry(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) {
    volatile u64 kept = a + b + c + d + e + f;
    if (a != 1 || b != 2 || c != 3 || d != 4 || e != 5 || f != 6) failed |= 2;
    if (!OnStack(&kept, firstStack)) failed |= 4;
    trail = trail * 10 + 1;
    if (swapcontext(&first, &second) != 0) failed |= 8;
    trail = trail * 10 + 3;
    if (kept != 21) failed |= 16;
}

static void SecondEntry(u64 value) {
    volatile u64 kept = value;
    if (value != 42 || !OnStack(&kept, secondStack)) failed |= 32;
    trail = trail * 10 + 2;
    swapcontext(&second, &first);
    failed |= 64;
}

static u64* Machine(Ucontext* context, unsigned offset) {
    return (u64*)(context->machine + offset);
}

static void ReturnThroughSigreturn(void) {
    volatile int rounds = 0;
    volatile int value = getcontext(&returning);
    rounds = rounds + 1;
    if (rounds == 1) {
        if (value != 0) failed |= 1024;
        rejected = returning;
        *Machine(&rejected, 0xf0) ^= 0x2;
        if (sigreturn(&rejected) != -1) failed |= 2048;
        *Machine(&returning, 0x78) = 7;
        sigreturn(&returning);
        failed |= 4096;
    }
    if (rounds != 2 || value != 7) failed |= 8192;
}

void _start(void* block) {
    (void)block;
    volatile int count = 0;
    getcontext(&loop);
    count = count + 1;
    if (count < 3) setcontext(&loop);
    if (count != 3) failed |= 1;
    getcontext(&first);
    first.stackPointer = firstStack;
    first.stackSize = sizeof(firstStack);
    first.link = &mainContext;
    makecontext(&first, (void (*)(void))FirstEntry, 6, 1ul, 2ul, 3ul, 4ul, 5ul, 6ul);
    getcontext(&second);
    second.stackPointer = secondStack;
    second.stackSize = sizeof(secondStack);
    second.link = &mainContext;
    makecontext(&second, (void (*)(void))SecondEntry, 1, 42ul);
    volatile u64 before = 77;
    if (swapcontext(&mainContext, &first) != 0) failed |= 128;
    if (trail != 123) failed |= 256;
    if (before != 77) failed |= 512;
    ReturnThroughSigreturn();
    exit(failed);
}
