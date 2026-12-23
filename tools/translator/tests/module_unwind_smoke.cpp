#include "guest_signals.hpp"

struct Problem {
    int code;
};

struct UnwindInfo {
    uint64_t size;
    char name[256];
    uint64_t frameHeader, frames, frameBytes, segment, segmentBytes;
};

extern "C" {
void ThrowProblem(int code);
int CatchProblem(void (*call)(int), int code);
int ModuleCleanups();
[[noreturn]] void LeaveTo(uint64_t* context);
}

struct Counted {
    int* count;
    ~Counted() { ++*count; }
};

#if defined(THROWER)

static int cleanups = 0;

[[gnu::noinline]] static void Inner(int code) {
    Counted counted {&cleanups};
    if (code != 0) throw Problem {code};
}

extern "C" void ThrowProblem(int code) {
    Counted counted {&cleanups};
    Inner(code);
}

extern "C" int CatchProblem(void (*call)(int), int code) {
    try {
        call(code);
    } catch (const Problem& problem) {
        return problem.code * 2;
    }
    return -1;
}

extern "C" int ModuleCleanups() {
    return cleanups;
}

#elif defined(JUMPER)

asm(".text\n"
    "    .globl setjmp\n"
    "    .type setjmp, @function\n"
    "setjmp:\n"
    "    movq (%rsp), %rdx\n"
    "    movq %rdx, (%rdi)\n"
    "    movq %rbx, 8(%rdi)\n"
    "    movq %rsp, 16(%rdi)\n"
    "    movq %rbp, 24(%rdi)\n"
    "    movq %r12, 32(%rdi)\n"
    "    movq %r13, 40(%rdi)\n"
    "    movq %r14, 48(%rdi)\n"
    "    movq %r15, 56(%rdi)\n"
    "    xorl %eax, %eax\n"
    "    ret\n"
    "    .size setjmp, .-setjmp\n"
    "    .globl longjmp\n"
    "    .type longjmp, @function\n"
    "longjmp:\n"
    "    movl %esi, %eax\n"
    "    movq (%rdi), %rcx\n"
    "    movq 8(%rdi), %rbx\n"
    "    movq 16(%rdi), %rsp\n"
    "    movq 24(%rdi), %rbp\n"
    "    movq 32(%rdi), %r12\n"
    "    movq 40(%rdi), %r13\n"
    "    movq 48(%rdi), %r14\n"
    "    movq 56(%rdi), %r15\n"
    "    movq %rcx, (%rsp)\n"
    "    ret\n"
    "    .size longjmp, .-longjmp\n"
    "    .globl LeaveTo\n"
    "    .type LeaveTo, @function\n"
    "LeaveTo:\n"
    "    movq (%rdi), %rax\n"
    "    movq 8(%rdi), %rdx\n"
    "    movq 16(%rdi), %rbx\n"
    "    movq 24(%rdi), %rsp\n"
    "    popq %rdi\n"
    "    ret\n"
    "    .size LeaveTo, .-LeaveTo\n");

#else

extern "C" int sceKernelGetModuleInfoForUnwind(uint64_t address, int flags, UnwindInfo* info);
extern "C" int LandByHand(uint64_t* context);

asm(".text\n"
    "    .globl LandByHand\n"
    "    .type LandByHand, @function\n"
    "LandByHand:\n"
    "    .cfi_startproc\n"
    "    .cfi_personality 155, DW.ref.__gxx_personality_v0\n"
    "    .cfi_lsda 27, .Lexceptions\n"
    "    pushq %rbx\n"
    "    .cfi_def_cfa_offset 16\n"
    "    .cfi_offset %rbx, -16\n"
    "    leaq .Lpad(%rip), %rsi\n"
    "    movq %rsp, %rdx\n"
    ".Lcall:\n"
    "    callq FillAndLeave\n"
    ".Lreturned:\n"
    "    movl $-1, %eax\n"
    "    popq %rbx\n"
    "    .cfi_def_cfa_offset 8\n"
    "    retq\n"
    "    .cfi_def_cfa_offset 16\n"
    ".Lpad:\n"
    "    addq %rbx, %rax\n"
    "    addq %rdx, %rax\n"
    "    addq %rdi, %rax\n"
    "    popq %rbx\n"
    "    .cfi_def_cfa_offset 8\n"
    "    retq\n"
    "    .cfi_endproc\n"
    "    .size LandByHand, .-LandByHand\n"
    "    .section .gcc_except_table,\"a\",@progbits\n"
    ".Lexceptions:\n"
    "    .byte 255\n"
    "    .byte 255\n"
    "    .byte 1\n"
    "    .uleb128 .LsitesEnd-.Lsites\n"
    ".Lsites:\n"
    "    .uleb128 .Lcall-LandByHand\n"
    "    .uleb128 .Lreturned-.Lcall\n"
    "    .uleb128 .Lpad-LandByHand\n"
    "    .uleb128 0\n"
    ".LsitesEnd:\n"
    "    .text\n");

static int depth = 0;

[[gnu::noinline]] static void Deeper(uint64_t* context, int frames) {
    if (frames == 0) LeaveTo(context);
    Deeper(context, frames - 1);
    ++depth;
}

extern "C" [[gnu::used]] void FillAndLeave(uint64_t* context, uint64_t pad, uint64_t* rsp) {
    context[0] = 1;
    context[1] = 20;
    context[2] = 300;
    context[3] = reinterpret_cast<uint64_t>(rsp - 2);
    rsp[-2] = 4000;
    rsp[-1] = pad;
    Deeper(context, 3);
}

static int programCleanups = 0;

static void Forward(int code) {
    Counted counted {&programCleanups};
    ThrowProblem(code);
}

static void ThrowHere(int code) {
    Counted counted {&programCleanups};
    throw Problem {code};
}

static int CatchHere(int code) {
    try {
        Forward(code);
    } catch (const Problem& problem) {
        return problem.code;
    }
    return 0;
}

static uint64_t jump[16];

[[gnu::noinline]] static void JumpFrom(int frames, int value) {
    if (frames == 0) longjmp(jump, value);
    JumpFrom(frames - 1, value);
    ++depth;
}

static int Jumped(int frames) {
    volatile int visits = 0;
    const int value = setjmp(jump);
    visits = visits + 1;
    if (visits == 1) {
        if (frames < 0) longjmp(jump, 70);
        JumpFrom(frames, 70 + frames);
    }
    return visits == 2 ? value : -1;
}

extern "C" [[noreturn]] void _start(void*) {
    static UnwindInfo info;
    const uint64_t addresses[] = {reinterpret_cast<uint64_t>(&ThrowProblem), reinterpret_cast<uint64_t>(&_start)};
    for (const auto address : addresses) {
        info = {};
        info.size = sizeof(info);
        Require(sceKernelGetModuleInfoForUnwind(address, 1, &info) == 0);
        Require(address >= info.segment && address - info.segment < 0x100000);
        Require(info.frameHeader != 0 && info.frames != 0 && info.frameBytes > 4);
    }
    Require(CatchHere(0) == 0 && ModuleCleanups() == 2 && programCleanups == 1);
    Require(CatchHere(41) == 41 && ModuleCleanups() == 4 && programCleanups == 2);
    Require(CatchProblem(ThrowHere, 21) == 42 && programCleanups == 3);
    Require(CatchProblem(Forward, 30) == 60 && ModuleCleanups() == 6 && programCleanups == 4);
    for (int round = 0; round < 100; ++round) Require(CatchHere(round + 1) == round + 1);
    Require(Jumped(-1) == 70 && Jumped(0) == 70 && Jumped(5) == 75);
    uint64_t context[4];
    for (int round = 0; round < 100; ++round) Require(LandByHand(context) == 4321);
    Require(depth == 0);
    OnOtherThread([] {
        Require(CatchHere(9) == 9 && Jumped(2) == 72);
    });
    exit(0);
}

#endif
