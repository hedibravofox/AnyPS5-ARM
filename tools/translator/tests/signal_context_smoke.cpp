#include "guest_signals.hpp"

using SignalHandler = void (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);

namespace {

constexpr int GuestSigBlock = 1;
constexpr int GuestSigSetmask = 3;
constexpr int Signal = 5;
constexpr size_t StackBytes = 256 * 1024;
constexpr size_t SignalInfoBytes = 80;
constexpr uint32_t SignalBit = 0x10;
constexpr uint32_t OtherBit = 0x20;
constexpr uint32_t SecondWordBit = 0x8000;
constexpr uint32_t LastBit = 0x80000000u;

struct alignas(16) Stack {
    unsigned char bytes[StackBytes];
};

Stack g_stack;
UserUcontext g_main = {};
UserUcontext g_context = {};
UserUcontext g_snapshot = {};
uint32_t g_original[4] = {};
int g_handlerRuns = 0;
uint64_t g_handlerArguments[3] = {};
uint32_t g_handlerMask = 0;
bool g_handlerAligned = false;
bool g_handlerInfoClean = false;
bool g_handlerCopySane = false;

uint64_t StackTop() {
    return (reinterpret_cast<uint64_t>(g_stack.bytes) + StackBytes) & ~static_cast<uint64_t>(15);
}

}

extern "C" void Handler(uint64_t first, uint64_t second, uint64_t third) {
    ++g_handlerRuns;
    g_handlerArguments[0] = first;
    g_handlerArguments[1] = second;
    g_handlerArguments[2] = third;
    uint32_t current[4] = {};
    sigprocmask(GuestSigBlock, nullptr, current);
    g_handlerMask = current[0];
    g_handlerAligned = reinterpret_cast<uintptr_t>(__builtin_frame_address(0)) % 16 == 0;
    const auto* info = reinterpret_cast<const uint8_t*>(second);
    int32_t number = 0;
    memcpy(&number, info, sizeof(number));
    g_handlerInfoClean = number == Signal;
    for (size_t index = sizeof(number); index < SignalInfoBytes; ++index) g_handlerInfoClean = g_handlerInfoClean && info[index] == 0;
    g_handlerCopySane = memcmp(reinterpret_cast<const void*>(third), &g_snapshot, sizeof(UserUcontext)) == 0;
}

extern "C" void Resumed() {
    Require(g_handlerRuns == 1);
    uint32_t current[4] = {};
    Require(sigprocmask(GuestSigBlock, nullptr, current) == 0 && current[0] == (SignalBit | OtherBit));
    Require(sigprocmask(GuestSigSetmask, g_original, nullptr) == 0);
    setcontext(&g_main);

    Require(false);
}

namespace {

SignalHandler HandlerPointer() {
    return reinterpret_cast<SignalHandler>(&Handler);
}

void PrepareContext(UserUcontext* context) {
    Require(getcontext(context) == 0);
    context->mcontext.rsp = StackTop() - 8;
    context->mcontext.rip = reinterpret_cast<uint64_t>(&Resumed);
    context->mcontext.rdi = 0x1111;
    context->mcontext.r12 = 0x2222;
    context->mcontext.rax = 0x3333;
    context->link = reinterpret_cast<UserUcontext*>(0x4444);
    context->sigmask[0] = SignalBit | OtherBit;
    context->sigmask[1] = SecondWordBit;
    context->sigmask[3] = LastBit;
}

uint64_t CopyAddress(uint64_t rsp) {
    return (rsp - 128 - sizeof(UserUcontext)) & ~static_cast<uint64_t>(15);
}

uint64_t InfoAddress(uint64_t rsp) {
    return (CopyAddress(rsp) - SignalInfoBytes) & ~static_cast<uint64_t>(15);
}

void CheckLayout() {
    PrepareContext(&g_context);
    g_snapshot = g_context;
    const auto rsp = g_context.mcontext.rsp;
    Require(signalcontext(&g_context, Signal, HandlerPointer()) == 0);
    const auto copy = CopyAddress(rsp);
    const auto info = InfoAddress(rsp);
    const auto arguments = info - 3 * sizeof(uint64_t);
    const auto start = arguments - 16;
    Require(reinterpret_cast<uint64_t>(g_context.link) == copy);
    Require(memcmp(g_context.link, &g_snapshot, sizeof(UserUcontext)) == 0);
    const auto& machine = g_context.mcontext;
    Require(machine.len == sizeof(UserMcontext) && machine.fpformat == 0x10000 && machine.ownedfp == 0x20000);
    Require(machine.rdi == reinterpret_cast<uint64_t>(&g_context) && machine.rsi == reinterpret_cast<uint64_t>(&Handler) && machine.rdx == arguments);
    Require(machine.rsp == start && machine.rbp == start && machine.rbx == start && (machine.rsp + 8) % 16 == 0);
    Require(machine.rax == 0 && machine.r12 == 0 && machine.rcx == 0 && machine.rflags == 0 && machine.trapno == 0 && machine.fsbase == 0);
    for (const auto word : machine.fpstate) Require(word == 0);
    const auto* block = reinterpret_cast<const uint64_t*>(arguments);
    Require(block[0] == Signal && block[1] == info && block[2] == copy);
    Require(g_context.sigmask[0] == OtherBit && g_context.sigmask[1] == SecondWordBit && g_context.sigmask[3] == LastBit);
    Require(g_context.stackPointer == g_snapshot.stackPointer && g_context.stackSize == g_snapshot.stackSize && g_context.flags == g_snapshot.flags);
}

void CheckSignalRange() {
    static constexpr int signalValues[] = {0, -1, 129};
    for (const int signal : signalValues) {
        PrepareContext(&g_context);
        const auto rsp = g_context.mcontext.rsp;
        Require(signalcontext(&g_context, signal, HandlerPointer()) == 0);
        Require(g_context.sigmask[0] == (SignalBit | OtherBit) && g_context.sigmask[1] == SecondWordBit && g_context.sigmask[3] == LastBit);
        int32_t number = 0;
        memcpy(&number, reinterpret_cast<const void*>(InfoAddress(rsp)), sizeof(number));
        Require(number == signal);
    }
    PrepareContext(&g_context);
    Require(signalcontext(&g_context, 128, HandlerPointer()) == 0 && g_context.sigmask[3] == 0);
    PrepareContext(&g_context);
    g_context.sigmask[1] = LastBit;
    Require(signalcontext(&g_context, 64, HandlerPointer()) == 0 && g_context.sigmask[1] == 0 && g_context.sigmask[3] == LastBit);
}

void CheckRun() {
    Require(sigprocmask(GuestSigBlock, nullptr, g_original) == 0);
    volatile int phase = 0;
    Require(getcontext(&g_main) == 0);
    if (phase == 0) {
        phase = 1;
        PrepareContext(&g_context);
        g_snapshot = g_context;
        Require(signalcontext(&g_context, Signal, HandlerPointer()) == 0);
        const uint32_t mask[4] = {SignalBit | OtherBit, 0, 0, 0};
        Require(sigprocmask(GuestSigSetmask, mask, nullptr) == 0);
        setcontext(&g_context);

        Require(false);
    }
    Require(g_handlerRuns == 1);
    Require(g_handlerArguments[0] == Signal && g_handlerArguments[1] != 0);
    Require(g_handlerArguments[2] == reinterpret_cast<uint64_t>(g_context.link));
    Require(g_handlerInfoClean);
    Require(g_handlerCopySane);
    Require(g_handlerMask == OtherBit);
    Require(g_handlerAligned);
}

volatile int g_ownRuns = 0;

void OwnStackHandler(uint64_t signal, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) {
    UserUcontext again;
    volatile int passes = 0;
    Require(getcontext(&again) == 0);
    passes = passes + 1;
    if (passes < 3) setcontext(&again);
    Require(signal == Signal && passes == 3);
    g_ownRuns = g_ownRuns + 1;
}

[[gnu::noinline]] int RepeatBelow(int depth) {
    volatile unsigned char frame[4096];
    frame[depth] = 1;
    if (depth > 0) return RepeatBelow(depth - 1) + frame[depth];
    UserUcontext context;
    volatile int passes = 0;
    Require(getcontext(&context) == 0);
    passes = passes + 1;
    if (passes < 3) setcontext(&context);
    return passes;
}

void CheckOwnStack() {
    for (volatile int round = 0; round < 4; round = round + 1) {
        UserUcontext context;
        volatile int returned = 0;
        volatile uint64_t kept = 0x1234 + round;
        Require(getcontext(&context) == 0);
        if (returned == 0) {
            returned = 1;
            UserUcontext handler = context;
            handler.mcontext.rsp -= 0x4000;
            Require(signalcontext(&handler, Signal, OwnStackHandler) == 0);
            *handler.link = context;
            setcontext(&handler);
            Require(false);
        }
        Require(g_ownRuns == round + 1 && kept == 0x1234 + static_cast<uint64_t>(round));
        Require(RepeatBelow(8) == 11);
    }
}

}

extern "C" [[noreturn]] void _start(void*) {
    CheckLayout();
    CheckSignalRange();
    CheckRun();
    CheckOwnStack();
    exit(0);
}
