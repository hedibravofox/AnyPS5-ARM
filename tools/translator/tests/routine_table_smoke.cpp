#include "guest_signals.hpp"

struct Machine {
    uint64_t pendingPc, pendingRsp, pendingRbp;
    uint64_t interpreterRsp, interpreterRbp;
    uint64_t entryRsp;
    uint64_t (*step)(Machine*, uint64_t);
    uint64_t interpreterReturn;
    uint64_t routineRsp, routineRbp;
    const uint8_t* resumeAt;
    int budget;
};

struct Routine {
    uint32_t code, size, metadata, metadataSize;
};

extern "C" const uint8_t RoutineCode[];
extern "C" const Routine RoutineTable[];
extern "C" const uint32_t RoutineMarks[];

asm(".macro ROUTINE name\n"
    "    .p2align 5, 0xcc\n"
    "\\name:\n"
    ".endm\n"
    ".macro FINISH name\n"
    "\\name\\()End:\n"
    "    .byte 0xcc\n"
    ".endm\n"
    ".macro ENTRY name\n"
    "    .long \\name - RoutineCode, \\name\\()End - \\name, (. - RoutineTable - 8) / 2, 8\n"
    ".endm\n"
    ".macro FILLER index\n"
    "    ROUTINE Filler\\index\n"
    "    leal \\index(%rdi), %eax\n"
    "    ret\n"
    "    FINISH Filler\\index\n"
    ".endm\n"
    ".macro DISPATCH\n"
    "    movzbl (%r12), %eax\n"
    "    movq (%r14,%rax,8), %rcx\n"
    "    jmpq *%rcx\n"
    ".endm\n"
    "    .text\n"
    "    .p2align 5, 0xcc\n"
    "RoutineCode:\n"
    "    ROUTINE Enter\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    pushq %rbx\n"
    "    pushq %r12\n"
    "    pushq %r13\n"
    "    pushq %r14\n"
    "    pushq %r15\n"
    "    subq $8, %rsp\n"
    "    movq %rdi, %r13\n"
    "    movq %rsi, %r12\n"
    "    movq %rdx, %r14\n"
    "    xorl %ebx, %ebx\n"
    "    movq %rsp, 40(%r13)\n"
    "    pushq $1\n"
    "    pushq $2\n"
    "    pushq $3\n"
    "    callq Interpret\n"
    ".Lleave:\n"
    "    addq $8, %rsp\n"
    "    popq %r15\n"
    "    popq %r14\n"
    "    popq %r13\n"
    "    popq %r12\n"
    "    popq %rbx\n"
    "    popq %rbp\n"
    "    ret\n"
    ".LentryHandler:\n"
    "    leaq 1000000(%rbx), %rax\n"
    "    jmp .Lleave\n"
    "    FINISH Enter\n"
    "    ROUTINE Interpret\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    subq $16, %rsp\n"
    "    movq %rsp, 24(%r13)\n"
    "    movq %rbp, 32(%r13)\n"
    "    movzbl (%r12), %eax\n"
    "    movq (%r14,%rax,8), %rcx\n"
    "    callq *%rcx\n"
    ".LinterpreterReturn:\n"
    "    movq %rbx, %rax\n"
    "    movl $3, %edx\n"
    "    leave\n"
    "    popq %rcx\n"
    "    leaq (%rsp,%rdx,8), %rsp\n"
    "    pushq %rcx\n"
    "    ret\n"
    "    FINISH Interpret\n"
    "    ROUTINE Reenter\n"
    "    movq 56(%r13), %rdx\n"
    "    pushq %rdx\n"
    "    movq 80(%r13), %r12\n"
    "    DISPATCH\n"
    "    FINISH Reenter\n"
    "    ROUTINE CallHost\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    andq $-16, %rsp\n"
    "    movq %r13, %rdi\n"
    "    movq %rbx, %rsi\n"
    "    movq 48(%r13), %rax\n"
    "    callq *%rax\n"
    "    cmpq $-1, %rax\n"
    "    je .Lthrown\n"
    "    leave\n"
    "    ret\n"
    ".Lthrown:\n"
    "    movq 8(%r13), %rsp\n"
    "    movq 16(%r13), %rbp\n"
    "    movq (%r13), %rdi\n"
    "    jmpq *%rdi\n"
    "    FINISH CallHost\n"
    "    ROUTINE DoIncrement\n"
    "    incq %rbx\n"
    "    incq %r12\n"
    "    DISPATCH\n"
    "    FINISH DoIncrement\n"
    "    ROUTINE DoRepeat\n"
    "    movzbl 1(%r12), %eax\n"
    "    decl 88(%r13)\n"
    "    js .Lpast\n"
    "    subq %rax, %r12\n"
    "    DISPATCH\n"
    ".Lpast:\n"
    "    addq $2, %r12\n"
    "    DISPATCH\n"
    "    FINISH DoRepeat\n"
    "    ROUTINE DoStep\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    callq CallHost\n"
    "    addq %rax, %rbx\n"
    "    incq %r12\n"
    "    leave\n"
    "    DISPATCH\n"
    "    FINISH DoStep\n"
    "    ROUTINE DoGuardedStep\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    subq $32, %rsp\n"
    "    movq %rsp, 64(%r13)\n"
    "    movq %rbp, 72(%r13)\n"
    "    callq CallHost\n"
    ".Lguarded:\n"
    "    addq %rax, %rbx\n"
    "    incq %r12\n"
    "    leave\n"
    "    DISPATCH\n"
    "    int3\n"
    ".LroutineHandler:\n"
    "    movl $500, %eax\n"
    "    jmp .Lguarded\n"
    "    FINISH DoGuardedStep\n"
    "    ROUTINE DoReturn\n"
    "    ret\n"
    "    FINISH DoReturn\n"
    "    FILLER 9\n    FILLER 10\n    FILLER 11\n    FILLER 12\n    FILLER 13\n    FILLER 14\n    FILLER 15\n    FILLER 16\n    FILLER 17\n    FILLER 18\n"
    "    ROUTINE Unused\n    int3\n    FINISH Unused\n"
    "    .p2align 4, 0x90\n"
    "    .section .rodata\n"
    "    .p2align 3\n"
    "    .quad 0x1122334455667788\n"
    "RoutineTable:\n"
    "    ENTRY Enter\n    ENTRY Interpret\n    ENTRY Reenter\n    ENTRY CallHost\n    ENTRY DoIncrement\n    ENTRY DoRepeat\n"
    "    ENTRY DoStep\n    ENTRY DoGuardedStep\n    ENTRY DoReturn\n    ENTRY Filler9\n    ENTRY Filler10\n    ENTRY Filler11\n"
    "    ENTRY Filler12\n    ENTRY Filler13\n    ENTRY Filler14\n    ENTRY Filler15\n    ENTRY Filler16\n    ENTRY Filler17\n    ENTRY Filler18\n    ENTRY Unused\n"
    "    .quad 0, 0\n"
    "RoutineMarks:\n"
    "    .long .LentryHandler - RoutineCode, .LinterpreterReturn - RoutineCode, .LroutineHandler - RoutineCode\n"
    "    .text\n");

enum { Enter, Interpret, Reenter, CallHost, FirstHandler, LastHandler = 8, FirstFiller = 9, Routines = 19 };
enum : uint8_t { Increment, Repeat, Step, GuardedStep, Return };
enum { EntryHandler, InterpreterReturn, RoutineHandler };

using EnterMachine = uint64_t (*)(Machine*, const uint8_t*, const uint64_t*);
using Filler = int (*)(int);

static uint64_t Address(int routine) {
    return reinterpret_cast<uint64_t>(RoutineCode) + RoutineTable[routine].code;
}

static uint64_t Mark(int mark) {
    return reinterpret_cast<uint64_t>(RoutineCode) + RoutineMarks[mark];
}

static uint64_t Run(const uint8_t* program, uint64_t (*step)(Machine*, uint64_t), const uint8_t* resumeAt = nullptr, int budget = 0) {
    uint64_t handlers[5];
    for (int index = 0; index < 5; ++index) handlers[index] = Address(FirstHandler + index);
    Machine machine {};
    machine.step = step;
    machine.interpreterReturn = Mark(InterpreterReturn);
    machine.resumeAt = resumeAt;
    machine.budget = budget;
    return reinterpret_cast<EnterMachine>(Address(Enter))(&machine, program, handlers);
}

static uint64_t Ten(Machine*, uint64_t) {
    return 10;
}

static uint64_t ThrowToEntry(Machine* machine, uint64_t) {
    machine->pendingPc = Mark(EntryHandler);
    machine->pendingRsp = machine->entryRsp;
    return ~0ull;
}

static uint64_t ThrowToInterpreter(Machine* machine, uint64_t) {
    machine->pendingPc = Address(Reenter);
    machine->pendingRsp = machine->interpreterRsp;
    machine->pendingRbp = machine->interpreterRbp;
    return ~0ull;
}

static uint64_t ThrowToRoutine(Machine* machine, uint64_t) {
    machine->pendingPc = Mark(RoutineHandler);
    machine->pendingRsp = machine->routineRsp;
    machine->pendingRbp = machine->routineRbp;
    return ~0ull;
}

static const uint8_t Plain[] = {Increment, Step, Increment, Return};
static const uint8_t Guarded[] = {Increment, GuardedStep, Increment, GuardedStep, Return};
static const uint8_t Throwing[] = {Increment, Step, Return, Increment, Increment, Return};
static const uint8_t Catching[] = {Increment, Step, Increment, Repeat, 2, Return};
static const uint8_t Counting[] = {Increment, Repeat, 1, Return};

static uint64_t ThrowFromInside(Machine* machine, uint64_t value) {
    Require(Run(Throwing, ThrowToInterpreter, Throwing + 3) == 3);
    Require(Run(Guarded, ThrowToRoutine) == 1002);
    if (Run(Plain, ThrowToEntry) != 1000001) return 0;
    return ThrowToInterpreter(machine, value);
}

static void Everything() {
    Require(Run(Plain, Ten) == 12);
    Require(Run(Guarded, Ten) == 22);
    Require(Run(Plain, ThrowToEntry) == 1000001);
    Require(Run(Guarded, ThrowToRoutine) == 1002);
    Require(Run(Throwing, ThrowToInterpreter, Throwing + 3) == 3);
    Require(Run(Throwing, ThrowFromInside, Throwing + 3) == 3);
    Require(Run(Catching, ThrowToInterpreter, Catching + 2, 300) == 302);
}

extern "C" [[noreturn]] void _start(void*) {
    for (int index = FirstFiller; index < Routines; ++index) Require(reinterpret_cast<Filler>(Address(index))(100) == 100 + index);
    for (int round = 0; round < 50; ++round) Everything();
    Require(Run(Counting, Ten, nullptr, 3000000) == 3000001);
    OnOtherThread(Everything);
    exit(0);
}
