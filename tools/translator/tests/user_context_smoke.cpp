#include "guest_signals.hpp"

using ContextEntry = void (*)();

extern "C" {
void makecontext(UserUcontext* context, ContextEntry entry, int count, ...);
int swapcontext(UserUcontext* saved, const UserUcontext* next);
int sigreturn(const UserUcontext* context);
void* memset(void* destination, int value, size_t bytes);

int CaptureKnownRegisters(UserUcontext* context);
void CaptureReturnAddress();
void RecordRegisters();
void EntryThunk();

uint64_t CapturedStackPointer = 0;
uint64_t EntryStackPointer = 0;
uint64_t RecordedRegisters[18] = {};
uint32_t RecordedMxcsr = 0;
uint16_t RecordedControlWord = 0;
alignas(16) uint8_t RecordedXmm[16 * 16] = {};
UserUcontext ReturnContext = {};
}

asm(".text\n"
    "    .globl CaptureKnownRegisters\nCaptureKnownRegisters:\n"
    "    push %rbx\n"
    "    push %rbp\n"
    "    push %r12\n"
    "    push %r13\n"
    "    push %r14\n"
    "    push %r15\n"
    "    sub $8, %rsp\n"
    "    movabsq $0x1111111111111111, %rbx\n"
    "    movabsq $0x2222222222222222, %rbp\n"
    "    movabsq $0x3333333333333333, %r12\n"
    "    movabsq $0x4444444444444444, %r13\n"
    "    movabsq $0x5555555555555555, %r14\n"
    "    movabsq $0x6666666666666666, %r15\n"
    "    movabsq $0x7777777777777777, %rcx\n"
    "    movabsq $0x8888888888888888, %rsi\n"
    "    movabsq $0x9999999999999999, %r8\n"
    "    movabsq $0xaaaaaaaaaaaaaaaa, %r9\n"
    "    movabsq $0xbbbbbbbbbbbbbbbb, %r10\n"
    "    movabsq $0xcccccccccccccccc, %r11\n"
    "    movabsq $0xdddddddddddddddd, %rdx\n"
    "    movabsq $0xeeeeeeeeeeeeeeee, %rax\n"
    "    mov %rsp, CapturedStackPointer(%rip)\n"
    "    stc\n"
    "    call getcontext@PLT\n"
    "    .globl CaptureReturnAddress\nCaptureReturnAddress:\n"
    "    add $8, %rsp\n"
    "    pop %r15\n"
    "    pop %r14\n"
    "    pop %r13\n"
    "    pop %r12\n"
    "    pop %rbp\n"
    "    pop %rbx\n"
    "    ret\n"
    "    .globl RecordRegisters\nRecordRegisters:\n"
    "    pushfq\n"
    "    mov %rax, RecordedRegisters+0x00(%rip)\n"
    "    pop %rax\n"
    "    mov %rax, RecordedRegisters+0x88(%rip)\n"
    "    mov %rbx, RecordedRegisters+0x08(%rip)\n"
    "    mov %rcx, RecordedRegisters+0x10(%rip)\n"
    "    mov %rdx, RecordedRegisters+0x18(%rip)\n"
    "    mov %rsi, RecordedRegisters+0x20(%rip)\n"
    "    mov %rdi, RecordedRegisters+0x28(%rip)\n"
    "    mov %rbp, RecordedRegisters+0x30(%rip)\n"
    "    mov %rsp, RecordedRegisters+0x38(%rip)\n"
    "    mov %r8, RecordedRegisters+0x40(%rip)\n"
    "    mov %r9, RecordedRegisters+0x48(%rip)\n"
    "    mov %r10, RecordedRegisters+0x50(%rip)\n"
    "    mov %r11, RecordedRegisters+0x58(%rip)\n"
    "    mov %r12, RecordedRegisters+0x60(%rip)\n"
    "    mov %r13, RecordedRegisters+0x68(%rip)\n"
    "    mov %r14, RecordedRegisters+0x70(%rip)\n"
    "    mov %r15, RecordedRegisters+0x78(%rip)\n"
    "    stmxcsr RecordedMxcsr(%rip)\n"
    "    fnstcw RecordedControlWord(%rip)\n"
    "    movdqu %xmm0, RecordedXmm+0x00(%rip)\n"
    "    movdqu %xmm1, RecordedXmm+0x10(%rip)\n"
    "    movdqu %xmm2, RecordedXmm+0x20(%rip)\n"
    "    movdqu %xmm3, RecordedXmm+0x30(%rip)\n"
    "    movdqu %xmm4, RecordedXmm+0x40(%rip)\n"
    "    movdqu %xmm5, RecordedXmm+0x50(%rip)\n"
    "    movdqu %xmm6, RecordedXmm+0x60(%rip)\n"
    "    movdqu %xmm7, RecordedXmm+0x70(%rip)\n"
    "    movdqu %xmm8, RecordedXmm+0x80(%rip)\n"
    "    movdqu %xmm9, RecordedXmm+0x90(%rip)\n"
    "    movdqu %xmm10, RecordedXmm+0xa0(%rip)\n"
    "    movdqu %xmm11, RecordedXmm+0xb0(%rip)\n"
    "    movdqu %xmm12, RecordedXmm+0xc0(%rip)\n"
    "    movdqu %xmm13, RecordedXmm+0xd0(%rip)\n"
    "    movdqu %xmm14, RecordedXmm+0xe0(%rip)\n"
    "    movdqu %xmm15, RecordedXmm+0xf0(%rip)\n"
    "    cld\n"
    "    lea ReturnContext(%rip), %rdi\n"
    "    and $-16, %rsp\n"
    "    call setcontext@PLT\n"
    "    ud2\n"
    "    .globl EntryThunk\nEntryThunk:\n"
    "    mov %rsp, EntryStackPointer(%rip)\n"
    "    jmp ContextBody\n");

namespace {

constexpr int GuestEfault = 14;
constexpr int GuestEinval = 22;
constexpr int GuestSigBlock = 1;
constexpr int GuestSigSetmask = 3;
constexpr uint64_t UserChangeableFlags = 0x254dd5;
constexpr uint64_t InterruptFlag = 0x200;
constexpr size_t FxsaveMxcsr = 24;
constexpr size_t FxsaveXmm = 160;
constexpr size_t StackBytes = 256 * 1024;

struct alignas(16) Stack {
    unsigned char bytes[StackBytes];
};

struct Fibre {
    UserUcontext context;
    uint64_t jump[12];
    int started;
};

Stack g_restoreStack;
Stack g_contextStack;
Stack g_signalFailureStack;
Stack g_originalStack;
Stack g_jobStack;
Stack g_exitStack;
uint64_t g_arguments[6] = {};
int g_entries = 0;
bool g_contextChainEnded = false;
Fibre g_dispatcher = {};
Fibre g_job = {};
int g_jobRuns = 0;
bool g_signalJumps = false;

constexpr size_t SystemPageSize() {
    return 0x4000;
}

void CheckSignalcontextPartialWrite() {
    const auto pageSize = SystemPageSize();
    Require(pageSize > sizeof(UserUcontext) + 144);
    const auto base = reinterpret_cast<uintptr_t>(g_signalFailureStack.bytes);
    const auto end = base + StackBytes;
    const auto firstPage = (base + pageSize - 1) & ~(static_cast<uintptr_t>(pageSize) - 1);
    const auto readOnlyPage = firstPage + pageSize;
    const auto writablePage = readOnlyPage + pageSize;
    Require(writablePage + 128 + sizeof(UserUcontext) + 16 < end);
    memset(g_signalFailureStack.bytes, 0x5a, StackBytes);
    UserUcontext context{};
    context.mcontext.rsp = writablePage + 128 + sizeof(UserUcontext) + 16;
    context.sigmask[0] = 0xffffffffu;
    context.link = reinterpret_cast<UserUcontext*>(uintptr_t{0x12345678});
    const UserUcontext originalContext = context;
    memcpy(g_originalStack.bytes, g_signalFailureStack.bytes, StackBytes);
    Require(mprotect(reinterpret_cast<void*>(readOnlyPage), pageSize, 1) == 0);
    *__error() = 0;
    const int result = signalcontext(&context, 15, nullptr);
    const int guestError = *__error();
    const bool restored = mprotect(reinterpret_cast<void*>(readOnlyPage), pageSize, 3) == 0;
    Require(restored);
    Require(result == -1 && guestError == GuestEfault);
    Require(memcmp(&context, &originalContext, sizeof(context)) == 0);
    Require(memcmp(g_signalFailureStack.bytes, g_originalStack.bytes, StackBytes) == 0);
}

void CheckSignalcontextMinimumHeadroom() {
    constexpr uint64_t MinimumHeadroom = 128 + sizeof(UserUcontext) + 80 + 15 + 3 * sizeof(uint64_t) + 16;
    const auto base = reinterpret_cast<uintptr_t>(g_signalFailureStack.bytes) + 8;
    memset(g_signalFailureStack.bytes, 0x6b, StackBytes);
    UserUcontext context{};
    context.mcontext.rsp = base + MinimumHeadroom;
    context.sigmask[0] = 0xffffffffu;
    const UserUcontext originalContext = context;
    *__error() = 0;
    Require(signalcontext(&context, 15, nullptr) == 0);
    const auto savedAddress = (originalContext.mcontext.rsp - 128 - sizeof(UserUcontext)) & ~static_cast<uint64_t>(15);
    Require(context.mcontext.rsp == base);
    Require(context.link == reinterpret_cast<UserUcontext*>(savedAddress));
    Require(memcmp(reinterpret_cast<const void*>(savedAddress), &originalContext, sizeof(originalContext)) == 0);
}

void CheckSignalcontextHighStackPointer() {
    memset(g_signalFailureStack.bytes, 0x7c, StackBytes);
    memcpy(g_originalStack.bytes, g_signalFailureStack.bytes, StackBytes);
    UserUcontext context{};
    context.mcontext.rsp = ~uint64_t{0};
    context.sigmask[0] = 0xffffffffu;
    context.link = reinterpret_cast<UserUcontext*>(uintptr_t{0x12345678});
    const UserUcontext originalContext = context;
    *__error() = 0;
    const int result = signalcontext(&context, 15, nullptr);
    const int guestError = *__error();
    Require(result == -1 && guestError == GuestEfault);
    Require(memcmp(&context, &originalContext, sizeof(context)) == 0);
    Require(memcmp(g_signalFailureStack.bytes, g_originalStack.bytes, StackBytes) == 0);
}

uint32_t ReadCsr() {
    uint32_t value = 0;
    asm volatile("stmxcsr %0" : "=m"(value));
    return value;
}

uint16_t ControlWord() {
    uint16_t control = 0;
    asm volatile("fnstcw %0" : "=m"(control));
    return control;
}

uint64_t Pattern(unsigned index) {
    return 0x0101010101010101ull * (index + 1) + 0x0f00000000000000ull;
}

void ThrowAndCatch() {
    bool caught = false;
    try {
        throw 7;
    } catch (int) {
        caught = true;
    }
    Require(caught);
}

[[gnu::noinline]] void WalkContextChain() {
    auto* frame = static_cast<uintptr_t*>(__builtin_frame_address(0));
    const auto low = reinterpret_cast<uintptr_t>(g_contextStack.bytes);
    const auto high = low + StackBytes;
    for (int depth = 0; depth < 100; ++depth) {
        const auto address = reinterpret_cast<uintptr_t>(frame);
        if (address < low || address + 2 * sizeof(uintptr_t) > high) return;
        if (frame[1] == 0) {
            g_contextChainEnded = frame[0] == 0;
            return;
        }
        auto* next = reinterpret_cast<uintptr_t*>(frame[0]);
        if (reinterpret_cast<uintptr_t>(next) <= address) return;
        frame = next;
    }
}

[[gnu::noinline]] void GrowStack(int depth) {
    volatile unsigned char page[16 * 1024];
    page[0] = static_cast<unsigned char>(depth);
    page[sizeof(page) - 1] = static_cast<unsigned char>(depth);
    if (depth > 0) GrowStack(depth - 1);
    Require(page[0] == static_cast<unsigned char>(depth));
}

void CheckErrors() {
    *__error() = 0;
    Require(getcontext(nullptr) == -1 && *__error() == GuestEinval);
    *__error() = 0;
    Require(setcontext(nullptr) == -1 && *__error() == GuestEinval);
    *__error() = 0;
    Require(getcontext(reinterpret_cast<UserUcontext*>(0x10)) == -1 && *__error() == GuestEfault);
    *__error() = 0;
    Require(setcontext(reinterpret_cast<const UserUcontext*>(0x10)) == -1 && *__error() == GuestEfault);
    *__error() = 0;
    Require(sigreturn(nullptr) == -1 && *__error() == GuestEfault);
    *__error() = 0;
    Require(sigreturn(reinterpret_cast<const UserUcontext*>(0x10)) == -1 && *__error() == GuestEfault);
    *__error() = 0;
    Require(swapcontext(reinterpret_cast<UserUcontext*>(0x10), nullptr) == -1 && *__error() == GuestEinval);
    UserUcontext context{};
    Require(getcontext(&context) == 0);
    *__error() = 0;
    Require(swapcontext(reinterpret_cast<UserUcontext*>(0x10), &context) == -1 && *__error() == GuestEfault);
    UserUcontext savedContext{};
    *__error() = 0;
    Require(swapcontext(&savedContext, reinterpret_cast<const UserUcontext*>(0x10)) == -1 && *__error() == GuestEfault);
    Require(savedContext.mcontext.len == sizeof(UserMcontext) && savedContext.mcontext.rip != 0);
    Require(getcontext(&context) == 0);
    context.mcontext.len = 0;
    *__error() = 0;
    Require(setcontext(&context) == -1 && *__error() == GuestEinval);
    context.mcontext.len = sizeof(UserMcontext);
    context.mcontext.flags = 0x8;
    *__error() = 0;
    Require(setcontext(&context) == -1 && *__error() == GuestEinval);
    context.mcontext.flags = 0;
    UserUcontext invalid = context;
    invalid.stackPointer = g_contextStack.bytes;
    invalid.stackSize = StackBytes;
    makecontext(&invalid, &EntryThunk, 7);

    Require(invalid.mcontext.len == 0);
    invalid = context;
    invalid.stackPointer = g_contextStack.bytes;
    invalid.stackSize = 2047;
    makecontext(&invalid, &EntryThunk, 0);

    Require(invalid.mcontext.len == 0);
    invalid = context;
    invalid.stackPointer = nullptr;
    invalid.stackSize = StackBytes;
    makecontext(&invalid, &EntryThunk, 0);

    Require(invalid.mcontext.len == 0);
    invalid = context;
    invalid.stackPointer = g_contextStack.bytes;
    invalid.stackSize = StackBytes;
    invalid.mcontext.len = 0;
    makecontext(&invalid, &EntryThunk, 0);

    Require(invalid.mcontext.len == 0 && invalid.mcontext.rip == context.mcontext.rip);
    makecontext(nullptr, &EntryThunk, 0);

    *__error() = 0;
    Require(signalcontext(nullptr, 15, nullptr) == -1 && *__error() == GuestEinval);
    *__error() = 0;
    Require(signalcontext(reinterpret_cast<UserUcontext*>(0x10), 15, nullptr) == -1 && *__error() == GuestEfault);
    UserUcontext badStack = context;
    badStack.mcontext.rsp = 0x10;
    *__error() = 0;
    Require(signalcontext(&badStack, 15, nullptr) == -1 && *__error() == GuestEfault);
    UserUcontext unmappedStack = context;
    unmappedStack.mcontext.rsp = 0x10000;
    *__error() = 0;
    Require(signalcontext(&unmappedStack, 15, nullptr) == -1 && *__error() == GuestEfault);
    Require(unmappedStack.link == context.link && unmappedStack.mcontext.rip == context.mcontext.rip);

    UserUcontext signalContext = context;
    signalContext.mcontext.rsp = reinterpret_cast<uint64_t>(g_contextStack.bytes + StackBytes);
    signalContext.sigmask[0] = 0xffffffffu;
    *__error() = 42;
    Require(signalcontext(&signalContext, 15, nullptr) == 0 && *__error() == 42);
    Require(signalContext.link != nullptr && signalContext.mcontext.len == sizeof(UserMcontext));
    Require((signalContext.sigmask[0] & (1u << 14)) == 0);
    Require(signalContext.mcontext.rdi == reinterpret_cast<uint64_t>(&signalContext));
    CheckSignalcontextPartialWrite();
    CheckSignalcontextMinimumHeadroom();
    CheckSignalcontextHighStackPointer();
}

void CheckCapture() {
    UserUcontext context;
    memset(&context, 0xa5, sizeof(context));
    UserUcontext untouched;
    memset(&untouched, 0xa5, sizeof(untouched));
    uint32_t previous[4] = {};
    const uint32_t blocked[4] = {0x24, 0, 0, 0};
    Require(sigprocmask(GuestSigSetmask, blocked, previous) == 0);
    Require(CaptureKnownRegisters(&context) == 0);
    Require(sigprocmask(GuestSigSetmask, previous, nullptr) == 0);
    const auto& machine = context.mcontext;
    Require(machine.rbx == 0x1111111111111111ull && machine.rbp == 0x2222222222222222ull);
    Require(machine.r12 == 0x3333333333333333ull && machine.r13 == 0x4444444444444444ull);
    Require(machine.r14 == 0x5555555555555555ull && machine.r15 == 0x6666666666666666ull);
    Require(machine.rcx == 0x7777777777777777ull && machine.rsi == 0x8888888888888888ull);
    Require(machine.r8 == 0x9999999999999999ull && machine.r9 == 0xaaaaaaaaaaaaaaaaull);
    Require(machine.r10 == 0xbbbbbbbbbbbbbbbbull && machine.r11 == 0xccccccccccccccccull);
    Require(machine.rdi == reinterpret_cast<uint64_t>(&context));
    Require(machine.rax == 0 && machine.rdx == 0);
    Require((machine.rflags & 1) == 0);
    Require(machine.rip == reinterpret_cast<uint64_t>(&CaptureReturnAddress));
    Require(machine.rsp == CapturedStackPointer);
    Require(machine.len == sizeof(UserMcontext) && machine.fpformat == 0x10002 && machine.ownedfp == 0x20001);
    Require(machine.onstack == 0 && machine.trapno == 0 && machine.addr == 0 && machine.flags == 0 && machine.err == 0);
    Require(machine.fsbase == 0 && machine.gsbase == 0 && machine.lbrfrom == 0 && machine.lbrto == 0 && machine.aux1 == 0 && machine.aux2 == 0);
    for (const auto word : machine.spare) Require(word == 0);
    Require(context.sigmask[0] == 0x24 && context.sigmask[1] == 0 && context.sigmask[2] == 0 && context.sigmask[3] == 0);
    uint32_t mxcsr = 0;
    memcpy(&mxcsr, reinterpret_cast<const uint8_t*>(machine.fpstate) + FxsaveMxcsr, sizeof(mxcsr));
    uint16_t control = 0;
    memcpy(&control, machine.fpstate, sizeof(control));
    Require(mxcsr == ReadCsr() && control == ControlWord());
    Require(memcmp(&context.link, &untouched.link, sizeof(UserUcontext) - offsetof(UserUcontext, link)) == 0);
}

void CheckRestore() {
    const auto mxcsrBefore = ReadCsr();
    const auto controlBefore = ControlWord();
    UserUcontext target{};
    volatile int phase = 0;
    Require(getcontext(&ReturnContext) == 0);
    if (phase == 0) {
        phase = 1;
        Require(getcontext(&target) == 0);
        auto& machine = target.mcontext;
        machine.rax = Pattern(0);
        machine.rbx = Pattern(1);
        machine.rcx = Pattern(2);
        machine.rdx = Pattern(3);
        machine.rsi = Pattern(4);
        machine.rdi = Pattern(5);
        machine.rbp = Pattern(6);
        machine.r8 = Pattern(8);
        machine.r9 = Pattern(9);
        machine.r10 = Pattern(10);
        machine.r11 = Pattern(11);
        machine.r12 = Pattern(12);
        machine.r13 = Pattern(13);
        machine.r14 = Pattern(14);
        machine.r15 = Pattern(15);
        machine.rsp = reinterpret_cast<uint64_t>(g_restoreStack.bytes + StackBytes - 256);
        machine.rip = reinterpret_cast<uint64_t>(&RecordRegisters);
        machine.rflags = (machine.rflags & ~UserChangeableFlags) | 0x8c1;
        auto* image = reinterpret_cast<uint8_t*>(machine.fpstate);
        const uint16_t control = 0x027f;
        memcpy(image, &control, sizeof(control));
        const uint32_t mxcsr = 0x80007f80u;
        memcpy(image + FxsaveMxcsr, &mxcsr, sizeof(mxcsr));
        for (unsigned index = 0; index < 32; ++index) {
            const auto value = Pattern(index + 16);
            memcpy(image + FxsaveXmm + index * 8, &value, sizeof(value));
        }
        setcontext(&target);

        Require(false);
    }
    const auto& machine = target.mcontext;
    Require(RecordedRegisters[0] == Pattern(0) && RecordedRegisters[1] == Pattern(1) && RecordedRegisters[2] == Pattern(2) && RecordedRegisters[3] == Pattern(3));
    Require(RecordedRegisters[4] == Pattern(4) && RecordedRegisters[5] == Pattern(5) && RecordedRegisters[6] == Pattern(6));
    for (unsigned index = 8; index < 16; ++index) Require(RecordedRegisters[index] == Pattern(index));
    Require(RecordedRegisters[7] == machine.rsp);
    Require(RecordedMxcsr == 0x7f80u);
    Require(RecordedControlWord == 0x027f);
    for (unsigned index = 0; index < 32; ++index) {
        uint64_t value = 0;
        memcpy(&value, RecordedXmm + index * 8, sizeof(value));
        Require(value == Pattern(index + 16));
    }
    Require(ReadCsr() == mxcsrBefore && ControlWord() == controlBefore);
}

}

extern "C" void ContextBody(uint64_t first, uint64_t second, uint64_t third, uint64_t fourth, uint64_t fifth, uint64_t sixth) {
    g_arguments[0] = first;
    g_arguments[1] = second;
    g_arguments[2] = third;
    g_arguments[3] = fourth;
    g_arguments[4] = fifth;
    g_arguments[5] = sixth;
    WalkContextChain();
    ThrowAndCatch();
    ++g_entries;
}

extern "C" void ReturnWithoutLink() {}

namespace {

[[gnu::noinline]] void Switch(Fibre* from, Fibre* to) {
    from->started = 1;
    if (g_signalJumps) {
        if (sigsetjmp(from->jump, 1) == 0) {
            if (to->started) siglongjmp(to->jump, 1);
            setcontext(&to->context);

            Require(false);
        }
        return;
    }
    if (setjmp(from->jump) == 0) {
        if (to->started) longjmp(to->jump, 1);
        setcontext(&to->context);

        Require(false);
    }
}

}

extern "C" void JobEntry() {
    for (;;) {
        ++g_jobRuns;
        ThrowAndCatch();
        Switch(&g_job, &g_dispatcher);
    }
}

namespace {

Stack g_fiberStack;
UserUcontext g_fiberCaller = {};
alignas(64) unsigned char g_fiberContext[2048] = {};
int g_fiberRuns = 0;

void StoreWord(size_t offset, uint64_t value) {
    memcpy(g_fiberContext + offset, &value, sizeof(value));
}

}

extern "C" void ConsoleFiberEntry() {
    for (;;) {
        ++g_fiberRuns;
        swapcontext(reinterpret_cast<UserUcontext*>(g_fiberContext), &g_fiberCaller);
    }
}

namespace {

void CheckConsoleOffsets() {
    auto* fiber = reinterpret_cast<UserUcontext*>(g_fiberContext);
    Require(getcontext(fiber) == 0);
    uint64_t length = 0;
    memcpy(&length, g_fiberContext + 0x108, sizeof(length));
    Require(length == 1152);
    for (size_t offset = 0x4c0; offset < sizeof(g_fiberContext); ++offset) Require(g_fiberContext[offset] == 0);
    const auto top = ((reinterpret_cast<uintptr_t>(g_fiberStack.bytes) + StackBytes) & ~uintptr_t{15}) - sizeof(uint64_t);
    memset(reinterpret_cast<void*>(top), 0, sizeof(uint64_t));
    StoreWord(0xf8, top);
    StoreWord(0x88, 0);
    StoreWord(0xe0, reinterpret_cast<uint64_t>(&ConsoleFiberEntry));
    for (int round = 1; round <= 3; ++round) {
        Require(swapcontext(&g_fiberCaller, fiber) == 0);
        Require(g_fiberRuns == round);
    }
}

void CheckMakecontext() {
    UserUcontext caller{};
    UserUcontext context{};
    volatile int phase = 0;
    Require(getcontext(&caller) == 0);
    if (phase == 0) {
        phase = 1;
        Require(getcontext(&context) == 0);
        context.stackPointer = g_contextStack.bytes;
        context.stackSize = StackBytes;
        context.link = &caller;
        makecontext(&context, &EntryThunk, 6, 0x8000000000000001ull, 0x8000000000000002ull, 0x8000000000000003ull, 0x8000000000000004ull, 0x8000000000000005ull, 0x8000000000000006ull);

        Require(context.mcontext.len == sizeof(UserMcontext));
        setcontext(&context);

        Require(false);
    }
    Require(g_entries == 1);
    Require(g_contextChainEnded);
    for (unsigned index = 0; index < 6; ++index) Require(g_arguments[index] == 0x8000000000000001ull + index);
    const auto stackLow = reinterpret_cast<uint64_t>(g_contextStack.bytes);
    Require(EntryStackPointer > stackLow && EntryStackPointer < stackLow + StackBytes);
    Require((EntryStackPointer + 8) % 16 == 0);
}

void CheckJumpBuffers(bool signalJumps) {
    g_signalJumps = signalJumps;
    g_jobRuns = 0;
    g_dispatcher = {};
    g_job = {};
    Require(getcontext(&g_job.context) == 0);
    g_job.context.stackPointer = g_jobStack.bytes;
    g_job.context.stackSize = StackBytes;
    g_job.context.link = nullptr;
    makecontext(&g_job.context, &JobEntry, 0);

    for (int round = 1; round <= 4; ++round) {
        Switch(&g_dispatcher, &g_job);
        Require(g_jobRuns == round);
    }
}

void CheckSignalMask() {
    uint32_t original[4] = {};
    Require(sigprocmask(GuestSigBlock, nullptr, original) == 0);
    const uint32_t first[4] = {0x10, 0, 0, 0};
    const uint32_t second[4] = {0x20, 0, 0, 0};
    UserUcontext context{};
    volatile int phase = 0;
    Require(sigprocmask(GuestSigSetmask, first, nullptr) == 0);
    Require(getcontext(&context) == 0);
    if (phase == 0) {
        phase = 1;
        Require(sigprocmask(GuestSigSetmask, second, nullptr) == 0);
        setcontext(&context);

        Require(false);
    }
    uint32_t current[4] = {};
    Require(sigprocmask(GuestSigBlock, nullptr, current) == 0 && current[0] == 0x10);
    Require(sigprocmask(GuestSigSetmask, original, nullptr) == 0);
}

int ExitFromContext() {
    UserUcontext context{};
    Require(getcontext(&context) == 0);
    context.stackPointer = g_exitStack.bytes;
    context.stackSize = StackBytes;
    context.link = nullptr;
    makecontext(&context, &ReturnWithoutLink, 0);
    setcontext(&context);

    return 1;
}

}

extern "C" [[noreturn]] void _start(void*) {
#if defined(EXIT_ON_RETURN)
    ExitFromContext();
    exit(1);
#endif
    CheckErrors();
    CheckCapture();
    CheckRestore();
    CheckSignalMask();
    OnOtherThread([] {
        CheckConsoleOffsets();
        CheckMakecontext();
        CheckJumpBuffers(false);
        CheckJumpBuffers(true);
        GrowStack(32);
    });
    exit(0);
}
