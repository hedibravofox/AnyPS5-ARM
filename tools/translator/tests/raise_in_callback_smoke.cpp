#include "guest_signals.hpp"

extern "C" void qsort(void* base, size_t count, size_t bytes, int (*compare)(const void*, const void*));

static Atomic<int> raised{0};
static Atomic<int> faults{0};
static Atomic<bool> sorting{false};
static Atomic<bool> stop{false};
static Atomic<uint64_t> loopRip{0};

static void Raised(int signal, void* context) {
    Require(signal == 30);
    loopRip.store(static_cast<UserUcontext*>(context)->mcontext.rip);
    raised.fetch_add(1);
}

static void Fault(int, void*) {
    faults.fetch_add(1);
}

static int Compare(const void* left, const void* right) {
    const auto a = *static_cast<const uint32_t*>(left);
    const auto b = *static_cast<const uint32_t*>(right);
    return a < b ? -1 : a > b;
}

static void* Sorting(void*) {
    static uint32_t values[512];
    sorting.store(true);
    for (uint32_t round = 1; !stop.load(); ++round) {
        for (uint32_t i = 0; i < 512; ++i) values[i] = (i * 2654435761u) ^ round;
        qsort(values, 512, sizeof(uint32_t), Compare);
        for (uint32_t i = 1; i < 512; ++i) Require(values[i - 1] <= values[i]);
    }
    return nullptr;
}

extern "C" uint64_t SpinWithRegisters(uint32_t* started);
extern "C" const char SpinLoop[];
asm(".text\n"
    "    .globl SpinWithRegisters\n"
    "SpinWithRegisters:\n"
    "    pushq %rbx\n"
    "    movl $0x1111, %eax\n"
    "    movl $0x2222, %ebx\n"
    "    movl $0x3333, %ecx\n"
    "    movl $0x4444, %edx\n"
    "    movl $1, (%rdi)\n"
    "    .globl SpinLoop\n"
    "SpinLoop:\n"
    "    testq %rsi, %rsi\n"
    "    je SpinLoop\n"
    "    addq %rbx, %rax\n"
    "    addq %rcx, %rax\n"
    "    addq %rdx, %rax\n"
    "    popq %rbx\n"
    "    ret\n");

static uint32_t spinStarted = 0;
static uint64_t spinSum = 0;

static void Release(int, void* context) {
    auto& m = static_cast<UserUcontext*>(context)->mcontext;
    Require(m.rip == reinterpret_cast<uint64_t>(SpinLoop));
    Require(m.rax == 0x1111 && m.rbx == 0x2222 && m.rcx == 0x3333 && m.rdx == 0x4444);
    m.rcx = 0x5555;
    m.rsi = 1;
}

static void* Spinning(void*) {
    register uint64_t none asm("rsi") = 0;
    uint64_t sum = 0;
    asm volatile("call SpinWithRegisters@PLT" : "=a"(sum), "+r"(none) : "D"(&spinStarted) : "rcx", "rdx", "r8", "r9", "r10", "r11", "memory", "cc");
    spinSum = sum;
    return nullptr;
}

extern "C" [[noreturn]] void _start(void*) {
    Require(sceKernelInstallExceptionHandler(11, Fault) == 0);
    Require(sceKernelInstallExceptionHandler(10, Fault) == 0);
    Require(sceKernelInstallExceptionHandler(30, Raised) == 0);
    void* thread = nullptr;
    Require(scePthreadCreate(&thread, nullptr, Sorting, nullptr, "sorting") == 0);
    while (!sorting.load()) scePthreadYield();
    for (int round = 0; round < 2000; ++round) {
        Require(sceKernelRaiseException(thread, 30) == 0);
        for (int wait = 0; raised.load() == round; ++wait) {
            Require(wait < 50000);
            sceKernelUsleep(1 + round % 7);
        }
        Require(raised.load() == round + 1 && loopRip.load() != 0);
    }
    stop.store(true);
    Require(scePthreadJoin(thread, nullptr) == 0);
    Require(faults.load() == 0);
    Require(sceKernelRemoveExceptionHandler(30) == 0);

    Require(sceKernelInstallExceptionHandler(30, Release) == 0);
    Require(scePthreadCreate(&thread, nullptr, Spinning, nullptr, "spinning") == 0);
    while (__atomic_load_n(&spinStarted, __ATOMIC_SEQ_CST) == 0) scePthreadYield();
    Require(sceKernelRaiseException(thread, 30) == 0);
    Require(scePthreadJoin(thread, nullptr) == 0);
    Require(spinSum == 0x1111 + 0x2222 + 0x5555 + 0x4444);
    exit(0);
}
