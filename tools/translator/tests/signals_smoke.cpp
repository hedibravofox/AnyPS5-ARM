#include "guest_signals.hpp"

using Handler = void (*)(int);

struct GuestTimespec {
    int64_t seconds, nanoseconds;
};

struct GuestItimerspec {
    GuestTimespec interval, value;
};

struct GuestSigevent {
    int notify, signo;
    int64_t value;
    int64_t extra[8];
};

struct GuestStack {
    void* sp;
    size_t size;
    int flags;
};

extern "C" {
extern GuestSignalSet _sigintr;
Handler signal(int signal, Handler handler);
int kill(int process, int signal);
int getpid();
int pause();
int pthread_kill(void* thread, int signal);
int pthread_sigmask(int how, const GuestSignalSet* set, GuestSignalSet* previous);
int sigaltstack(const GuestStack* stack, GuestStack* previous);
int siginterrupt(int signal, int interrupts);
int sigpending(GuestSignalSet* set);
int sigsuspend(const GuestSignalSet* mask);
int _sigsuspend(const GuestSignalSet* mask);
int sigtimedwait(const GuestSignalSet* set, void* info, const GuestTimespec* timeout);
int _is_signal_return(uint64_t address);
int ktimer_create(int clock, const GuestSigevent* event, int* timer);
int ktimer_delete(int timer);
int ktimer_settime(int timer, int flags, const GuestItimerspec* value, GuestItimerspec* previous);
int sceKernelMapFlexibleMemory(void** address, size_t length, int protection, int flags);
int sceKernelMprotect(const void* address, size_t length, int protection);
unsigned int alarm(unsigned int seconds);
void* memset(void* destination, int value, size_t bytes);
}

static bool Same(const GuestSigaction& left, const GuestSigaction& right) {
    return left.handler == right.handler && left.flags == right.flags && memcmp(&left.mask, &right.mask, sizeof(left.mask)) == 0;
}
volatile int received = 0;
volatile uintptr_t handlerReturn = 0;
struct InfoRecord {
    int runs = 0;
    int signal = 0;
    int32_t info[20]{};
    UserUcontext context{};
    GuestSignalSet mask{};
};
InfoRecord infoSeen{};
GuestSignalSet contextMaskAddition{};
UserUcontext escape{};
volatile int escapes = 0;
void InfoCallback(int value, void* info, UserUcontext* context) {
    ++infoSeen.runs;
    infoSeen.signal = value;
    memcpy(infoSeen.info, info, sizeof(infoSeen.info));
    memcpy(&infoSeen.context, context, sizeof(infoSeen.context));
    sigprocmask(1, nullptr, &infoSeen.mask);
    for (int word = 0; word < 4; ++word) context->sigmask[word] |= contextMaskAddition.bits[word];
}
void EscapeCallback(int value, void* info, UserUcontext* context) {
    InfoCallback(value, info, context);
    context->mcontext = escape.mcontext;
}
void RejectedContextCallback(int value, void* info, UserUcontext* context) {
    EscapeCallback(value, info, context);
    context->mcontext.flags = 0x8;
}
extern "C" void EndResumed();
asm(".text\n"
    ".globl EndResumed\n"
    "EndResumed:\n"
    "    and $-16, %rsp\n"
    "    mov $7, %edi\n"
    "    call exit\n"
    "    ud2\n");
int frameChange = 0;
void DeliveryFrameCallback(int value, void* info, UserUcontext* context) {
    InfoCallback(value, info, context);
    auto& machine = context->mcontext;
    if (frameChange == 0) machine.rax ^= 1;
    else if (frameChange == 1) machine.rbx ^= 1;
    else if (frameChange == 2) machine.rip = reinterpret_cast<uint64_t>(&EndResumed);
    else machine.rsp -= 0x1000;
}
struct NestedSuspend {
    int runs = 0;
    int runsAfterRaise = 0;
    int result = 0;
    int error = 0;
    GuestSignalSet mask{};
};
NestedSuspend nested{};
void NestedSuspendCallback(int) {
    if (++nested.runs != 1) return;
    const GuestSignalSet none{{0, 0, 0, 0}};
    *__error() = 0;
    nested.result = sigsuspend(&none);
    nested.error = *__error();
    sigprocmask(1, nullptr, &nested.mask);
    raise(30);
    nested.runsAfterRaise = nested.runs;
}
struct SuspendWait {
    const GuestSignalSet* mask = nullptr;
    int result = 0;
    int error = 0;
};
void* SuspendEntry(void* arg) {
    auto& wait = *static_cast<SuspendWait*>(arg);
    wait.result = sigsuspend(wait.mask);
    wait.error = *__error();
    return nullptr;
}
struct SuspendSender {
    void* target = nullptr;
    int result = -1;
};
struct EndingThread {
    Atomic<bool> release{false};
};
void* EndingEntry(void* arg) {
    auto& state = *static_cast<EndingThread*>(arg);
    while (!state.release.load()) sceKernelUsleep(1000);
    return nullptr;
}
struct MaskProbe {
    GuestSignalSet inherited{};
    GuestSignalSet changed{};
    GuestSignalSet afterUnblock{};
    int waited = 0;
};
void* ChildChangesMask(void* arg) {
    auto& probe = *static_cast<MaskProbe*>(arg);
    const GuestSignalSet hangup{{0x2, 0, 0, 0}};
    sigprocmask(1, nullptr, &probe.inherited);
    sigprocmask(3, &hangup, nullptr);
    sigprocmask(1, nullptr, &probe.changed);
    return nullptr;
}
void* ChildTakesPending(void* arg) {
    auto& probe = *static_cast<MaskProbe*>(arg);
    const GuestSignalSet user2{{1u << 30, 0, 0, 0}};
    const GuestTimespec none{0, 0};
    probe.waited = sigtimedwait(&user2, nullptr, &none);
    return nullptr;
}
void* ChildUnblocks(void* arg) {
    auto& probe = *static_cast<MaskProbe*>(arg);
    const GuestSignalSet user2{{1u << 30, 0, 0, 0}};
    sigprocmask(2, &user2, nullptr);
    sigprocmask(1, nullptr, &probe.afterUnblock);
    return nullptr;
}
void* SuspendSend(void* arg) {
    auto& sender = *static_cast<SuspendSender*>(arg);
    sceKernelUsleep(50000);
    sender.result = pthread_kill(sender.target, 30);
    return nullptr;
}
void Callback(int value) {
    received = value;
    handlerReturn = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
}
GuestSignalSet maskInHandler{};
void MaskCallback(int value) {
    received = value;
    sigprocmask(1, nullptr, &maskInHandler);

}
static bool SameSet(const GuestSignalSet& left, const GuestSignalSet& right) {
    return memcmp(&left, &right, sizeof(left)) == 0;
}
static bool ContextHasMask(const UserUcontext& context, const GuestSignalSet& set) {
    return memcmp(context.sigmask, set.bits, sizeof(set.bits)) == 0;
}
static void CheckInfo(int signal, int32_t code) {
    Require(infoSeen.runs == 1 && infoSeen.signal == signal);
    Require(infoSeen.info[0] == signal && infoSeen.info[1] == 0 && infoSeen.info[2] == code);
    Require(infoSeen.info[3] == getpid() && infoSeen.info[4] == 0);
    for (int index = 5; index < 20; ++index) Require(infoSeen.info[index] == 0);
    Require(infoSeen.context.mcontext.len == 0x480 && infoSeen.context.mcontext.fpformat == 0x10002);
    Require(infoSeen.context.stackPointer == nullptr && infoSeen.context.stackSize == 0 && infoSeen.context.stackFlags == 4);
    infoSeen = {};
}
static void CheckSiginfoDelivery() {
    const auto infoCallback = reinterpret_cast<uintptr_t>(InfoCallback);
    const GuestSignalSet none{{0, 0, 0, 0}};
    const GuestSignalSet before{{1u << 27, 0, 1u << 5, 0}};
    GuestSignalSet current{};
    GuestSigaction action{};
    Require(sigprocmask(3, &before, nullptr) == 0);

    const GuestSigaction abortInfo{infoCallback, 0x40, {{0, 1u << 3, 0, 0}}};
    Require(sigaction(6, &abortInfo, nullptr) == 0);
    Require(raise(6) == 0);
    Require(ContextHasMask(infoSeen.context, before));
    Require(SameSet(infoSeen.mask, GuestSignalSet{{(1u << 27) | (1u << 5), 1u << 3, 1u << 5, 0}}));
    CheckInfo(6, 0x10007);
    Require(sigprocmask(1, nullptr, &current) == 0 && SameSet(current, before));
    Require(pthread_kill(scePthreadSelf(), 6) == 0);
    CheckInfo(6, 0x10007);
    Require(kill(getpid(), 6) == 0);
    CheckInfo(6, 0x10001);
    const GuestSigaction abortNodefer{infoCallback, 0x40 | 0x10, {}};
    Require(sigaction(6, &abortNodefer, nullptr) == 0);
    Require(raise(6) == 0 && SameSet(infoSeen.mask, before));
    CheckInfo(6, 0x10007);
    Require(sigaction(6, nullptr, &action) == 0 && Same(action, abortNodefer));

    const GuestSigaction userReset{infoCallback, 0x40 | 0x4, {}};
    Require(sigaction(30, &userReset, nullptr) == 0);
    Require(kill(getpid(), 30) == 0);
    Require(ContextHasMask(infoSeen.context, before));
    Require(SameSet(infoSeen.mask, GuestSignalSet{{(1u << 27) | (1u << 29), 0, 1u << 5, 0}}));
    CheckInfo(30, 0x10001);
    Require(sigaction(30, nullptr, &action) == 0 && action.handler == 0 && (action.flags & 0x40) == 0);

    const GuestSignalSet user2{{1u << 30, 0, 0, 0}};
    const GuestSigaction userInfo{infoCallback, 0x40, {}};
    Require(sigaction(31, &userInfo, nullptr) == 0);
    Require(sigprocmask(1, &user2, nullptr) == 0);
    Require(kill(getpid(), 31) == 0 && infoSeen.runs == 0);
    Require(sigprocmask(2, &user2, nullptr) == 0);
    Require(ContextHasMask(infoSeen.context, before));
    Require(SameSet(infoSeen.mask, GuestSignalSet{{(1u << 27) | (1u << 30), 0, 1u << 5, 0}}));
    CheckInfo(31, 0x10001);

    Require(sigprocmask(1, &user2, nullptr) == 0);
    Require(raise(31) == 0 && infoSeen.runs == 0);
    *__error() = 0;
    Require(sigsuspend(&none) == -1 && *__error() == 4);
    Require(ContextHasMask(infoSeen.context, GuestSignalSet{{(1u << 27) | (1u << 30), 0, 1u << 5, 0}}));
    Require(SameSet(infoSeen.mask, user2));
    CheckInfo(31, 0x10007);
    Require(sigprocmask(1, nullptr, &current) == 0 && SameSet(current, GuestSignalSet{{(1u << 27) | (1u << 30), 0, 1u << 5, 0}}));
    Require(sigprocmask(3, &before, nullptr) == 0);

    contextMaskAddition = GuestSignalSet{{1u << 15, 0, 0, 1u << 31}};
    Require(raise(31) == 0);
    CheckInfo(31, 0x10007);
    Require(sigprocmask(1, nullptr, &current) == 0 && SameSet(current, GuestSignalSet{{(1u << 27) | (1u << 15), 0, 1u << 5, 1u << 31}}));
    Require(sigprocmask(3, &before, nullptr) == 0);
    Require(sigprocmask(1, &user2, nullptr) == 0);
    Require(raise(31) == 0 && infoSeen.runs == 0);
    Require(sigsuspend(&none) == -1 && *__error() == 4);
    CheckInfo(31, 0x10007);
    Require(sigprocmask(1, nullptr, &current) == 0 && SameSet(current, GuestSignalSet{{(1u << 27) | (1u << 30) | (1u << 15), 0, 1u << 5, 1u << 31}}));
    contextMaskAddition = {};
    Require(sigprocmask(3, &before, nullptr) == 0);

    const GuestSigaction escaping{reinterpret_cast<uintptr_t>(EscapeCallback), 0x40, {}};
    Require(sigaction(31, &escaping, nullptr) == 0);
    escapes = 0;
    Require(getcontext(&escape) == 0);
    const int escaped = escapes;
    escapes = escaped + 1;
    if (escaped == 0) {
        raise(31);
        Require(false);
    }
    Require(escapes == 2);
    CheckInfo(31, 0x10007);
    Require(sigprocmask(1, nullptr, &current) == 0 && SameSet(current, before));

    const GuestSigaction user1Info{infoCallback, 0x40, {}};
    Require(sigaction(30, &user1Info, nullptr) == 0);
    SuspendSender sender{scePthreadSelf(), -1};
    void* senderThread = nullptr;
    Require(scePthreadCreate(&senderThread, nullptr, SuspendSend, &sender, nullptr) == 0);
    *__error() = 0;
    Require(pause() == -1 && *__error() == 4);
    Require(scePthreadJoin(senderThread, nullptr) == 0 && sender.result == 0);
    Require(ContextHasMask(infoSeen.context, before));
    Require(SameSet(infoSeen.mask, GuestSignalSet{{(1u << 27) | (1u << 29), 0, 1u << 5, 0}}));
    CheckInfo(30, 0x10007);

    constexpr int64_t timerValue = 0x123456789abcdefLL;
    const GuestSigaction timerInfo{infoCallback, 0x40, {}};
    Require(sigaction(31, &timerInfo, nullptr) == 0);
    Require(sigprocmask(1, &user2, nullptr) == 0);
    const GuestSigevent event{1, 31, timerValue, {}};
    int timer = -1;
    Require(ktimer_create(4, &event, &timer) == 0);
    const GuestItimerspec once{{0, 0}, {0, 10000000}};
    Require(ktimer_settime(timer, 0, &once, nullptr) == 0);
    GuestSignalSet pending{};
    for (int attempt = 0; attempt < 2000 && sigpending(&pending) == 0 && (pending.bits[0] & user2.bits[0]) == 0; ++attempt) sceKernelUsleep(1000);
    Require((pending.bits[0] & user2.bits[0]) != 0 && infoSeen.runs == 0);
    Require(sigprocmask(2, &user2, nullptr) == 0);
    Require(infoSeen.runs == 1 && infoSeen.signal == 31 && ContextHasMask(infoSeen.context, before));
    Require(infoSeen.info[0] == 31 && infoSeen.info[1] == 0 && infoSeen.info[2] == 0x10003 && infoSeen.info[3] == 0 && infoSeen.info[4] == 0);
    int64_t value = 0;
    memcpy(&value, &infoSeen.info[8], sizeof(value));
    Require(value == timerValue && infoSeen.info[10] == timer && infoSeen.info[11] == 0);
    infoSeen = {};
    Require(ktimer_delete(timer) == 0);

    const GuestSigaction outer{reinterpret_cast<uintptr_t>(NestedSuspendCallback), 0, {{0, 1u << 7, 0, 0}}};
    Require(sigaction(30, &outer, nullptr) == 0);
    Require(sigaction(31, &userInfo, nullptr) == 0);
    Require(sigprocmask(3, &user2, nullptr) == 0);
    contextMaskAddition = GuestSignalSet{{1u << 23, 0, 0, 0}};
    Require(raise(31) == 0 && infoSeen.runs == 0);
    Require(raise(30) == 0);
    Require(nested.runs == 2 && nested.runsAfterRaise == 1 && nested.result == -1 && nested.error == 4);
    Require(ContextHasMask(infoSeen.context, GuestSignalSet{{(1u << 29) | (1u << 30), 1u << 7, 0, 0}}));
    Require(SameSet(infoSeen.mask, GuestSignalSet{{(1u << 29) | (1u << 30), 1u << 7, 0, 0}}));
    CheckInfo(31, 0x10007);
    Require(SameSet(nested.mask, GuestSignalSet{{(1u << 29) | (1u << 30) | (1u << 23), 1u << 7, 0, 0}}));
    Require(sigprocmask(1, nullptr, &current) == 0 && SameSet(current, GuestSignalSet{{(1u << 30) | (1u << 23), 0, 0, 0}}));
    contextMaskAddition = {};

    const GuestSigaction defaults{0, 0, {}};
    static constexpr int guests1[] = {6, 30, 31};
    for (const int guest : guests1) Require(sigaction(guest, &defaults, nullptr) == 0);
    Require(sigprocmask(3, &none, nullptr) == 0);
}
static void CheckSignalPointerFaults() {
    constexpr size_t page = 0x4000;
    void* memory = nullptr;
    Require(sceKernelMapFlexibleMemory(&memory, page, 3, 0) == 0 && memory != nullptr);
    Require(sceKernelMprotect(memory, page, 1) == 0);
    const auto readOnly = memory;
    const auto unreadable = reinterpret_cast<void*>(uintptr_t{0x10});
    const auto fails = [](int result) { return result == -1 && *__error() == 14; };
    constexpr int user = 30;
    GuestSigaction previous{};
    Require(fails(sigaction(user, static_cast<const GuestSigaction*>(unreadable), nullptr)));
    Require(fails(sigaction(0, static_cast<const GuestSigaction*>(unreadable), nullptr)));
    Require(fails(sigaction(user, nullptr, static_cast<GuestSigaction*>(unreadable))));
    Require(fails(sigaction(user, nullptr, static_cast<GuestSigaction*>(readOnly))));
    Require(sigaction(0, nullptr, &previous) == -1 && *__error() == 22);
    Require(sigaction(user, nullptr, &previous) == 0);
    GuestSignalSet blocked{}, set{{1u << (user - 1), 0, 0, 0}}, none{};
    Require(sigprocmask(3, nullptr, &blocked) == 0);
    Require(fails(sigprocmask(1, unreadable, nullptr)));
    Require(fails(sigprocmask(9, unreadable, nullptr)));
    Require(sigprocmask(9, &set, nullptr) == -1 && *__error() == 22);
    Require(fails(sigprocmask(1, nullptr, unreadable)));
    Require(fails(sigprocmask(1, nullptr, readOnly)));
    Require(sigprocmask(1, nullptr, &none) == 0 && memcmp(&none, &blocked, sizeof(none)) == 0);
    Require(fails(sigprocmask(1, &set, readOnly)));
    Require(sigprocmask(1, nullptr, &none) == 0 && (none.bits[0] & set.bits[0]) != 0);
    Require(sigprocmask(3, &blocked, nullptr) == 0);
    Require(pthread_sigmask(1, static_cast<const GuestSignalSet*>(unreadable), nullptr) == 14);
    Require(pthread_sigmask(1, nullptr, static_cast<GuestSignalSet*>(readOnly)) == 14);
    Require(pthread_sigmask(9, static_cast<const GuestSignalSet*>(unreadable), nullptr) == 14);
    Require(pthread_sigmask(9, &set, nullptr) == 22);
    Require(sigprocmask(3, &blocked, nullptr) == 0);
    Require(fails(sigaltstack(static_cast<const GuestStack*>(unreadable), nullptr)));
    Require(fails(sigaltstack(nullptr, static_cast<GuestStack*>(unreadable))));
    Require(fails(sigaltstack(nullptr, static_cast<GuestStack*>(readOnly))));
    Require(fails(sigpending(static_cast<GuestSignalSet*>(unreadable))));
    Require(fails(sigpending(static_cast<GuestSignalSet*>(readOnly))));
    Require(fails(sigpending(nullptr)));
    Require(fails(sigsuspend(static_cast<const GuestSignalSet*>(unreadable))));
    Require(fails(sigsuspend(nullptr)));
    Require(fails(_sigsuspend(static_cast<const GuestSignalSet*>(unreadable))));
    Require(fails(_sigsuspend(nullptr)));
}

static void Everything() {
    const auto invalid = reinterpret_cast<Handler>(static_cast<uintptr_t>(-1));
    CheckSignalPointerFaults();
    const auto ignore = reinterpret_cast<Handler>(uintptr_t{1});
    Require(signal(9, Callback) == invalid);
    Require(*__error() == 22);
    Require(signal(15, Callback) != invalid);
    Require(raise(15) == 0 && received == 15);
    Require(handlerReturn != 0 && _is_signal_return(handlerReturn) == 0);
    Require(_is_signal_return(reinterpret_cast<uintptr_t>(Callback)) == 0);
    Require(_is_signal_return(0) == 0);
    received = 0;
    Require(raise(15) == 0 && received == 15);
    received = 0;
    Require(pthread_kill(scePthreadSelf(), 15) == 0 && received == 15);
    received = 0;
    Require(pthread_kill(scePthreadSelf(), 0) == 0 && received == 0);
    Require(pthread_kill(scePthreadSelf(), 200) == 22);
    Require(pthread_kill(scePthreadSelf(), -1) == 22);
    Require(pthread_kill(nullptr, 15) == 22);
    Require(pthread_kill(nullptr, 128) == 22);
    Require(pthread_kill(nullptr, 0) == 22);
    Require(pthread_kill(nullptr, 129) == 22);
    Require(pthread_kill(reinterpret_cast<void*>(uintptr_t{0x10}), 15) == 3);
    Require(pthread_kill(reinterpret_cast<void*>(uintptr_t{0x10}), 0) == 3);
    {
        EndingThread ending;
        void* thread = nullptr;
        Require(scePthreadCreate(&thread, nullptr, EndingEntry, &ending, nullptr) == 0);
        Require(pthread_kill(thread, 0) == 0);
        ending.release.store(true);
        int answer = 0;
        for (int attempt = 0; attempt < 2000 && (answer = pthread_kill(thread, 0)) != 3; ++attempt)
            sceKernelUsleep(1000);
        Require(answer == 3);
        Require(pthread_kill(thread, 15) == 3);
        Require(scePthreadJoin(thread, nullptr) == 0);
        Require(pthread_kill(thread, 0) == 3);
    }
    Require(received == 0);
    Require(signal(15, ignore) != invalid);
    received = 0;
    Require(raise(15) == 0 && received == 0);
    Require(signal(15, nullptr) == ignore);
    Require(raise(100) == -1 && *__error() == 22);
    *__error() = 0;
    received = 0;
    Require(raise(0) == 0 && received == 0 && *__error() == 0);
    Require(raise(129) == -1 && *__error() == 22);
    Require(raise(-1) == -1 && *__error() == 22);
    GuestSignalSet blocked{{0x20, 0, 0, 0}};
    GuestSignalSet previous{{}};
    Require(sigprocmask(3, &blocked, &previous) == 0);
    Require(previous.bits[0] == 0);
    Require(sigprocmask(1, nullptr, &previous) == 0);
    Require(previous.bits[0] == 0x20);
    Require(sigprocmask(2, &blocked, nullptr) == 0);
    Require(sigprocmask(1, nullptr, &previous) == 0);
    Require(previous.bits[0] == 0);
    *__error() = 0;
    Require(pthread_sigmask(1, &blocked, nullptr) == 0);
    Require(pthread_sigmask(0, &blocked, &previous) == 22);
    Require(pthread_sigmask(4, &blocked, &previous) == 22);
    Require(*__error() == 0);
    Require(pthread_sigmask(0, nullptr, &previous) == 0);
    Require(previous.bits[0] == 0x20);
    Require(sigprocmask(1, nullptr, &previous) == 0 && previous.bits[0] == 0x20);
    Require(pthread_sigmask(2, &blocked, &previous) == 0 && previous.bits[0] == 0x20);
    Require(pthread_sigmask(1, nullptr, &previous) == 0 && previous.bits[0] == 0);
    const GuestSignalSet withKillAndStop{{(1u << 8) | (1u << 16) | 0x20, 0, 0, 0}};
    const GuestSignalSet noSignals{{0, 0, 0, 0}};
    Require(sigprocmask(1, &withKillAndStop, nullptr) == 0);
    Require(sigprocmask(1, nullptr, &previous) == 0 && previous.bits[0] == 0x20);
    Require(sigprocmask(3, &noSignals, nullptr) == 0);
    Require(sigprocmask(3, &withKillAndStop, nullptr) == 0);
    Require(sigprocmask(1, nullptr, &previous) == 0 && previous.bits[0] == 0x20);
    Require(sigprocmask(3, &noSignals, nullptr) == 0);
    Require(pthread_sigmask(1, &withKillAndStop, nullptr) == 0);
    Require(pthread_sigmask(1, nullptr, &previous) == 0 && previous.bits[0] == 0x20);
    Require(pthread_sigmask(3, &noSignals, nullptr) == 0);
    {
        const GuestSignalSet parentMask{{1u << 13, 0, 0, 0}};
        Require(sigprocmask(3, &parentMask, nullptr) == 0);
        MaskProbe probe;
        void* child = nullptr;
        Require(scePthreadCreate(&child, nullptr, ChildChangesMask, &probe, nullptr) == 0);
        Require(scePthreadJoin(child, nullptr) == 0);
        Require(probe.inherited.bits[0] == 1u << 13 && probe.changed.bits[0] == 0x2);
        Require(sigprocmask(1, nullptr, &previous) == 0 && previous.bits[0] == 1u << 13);
        Require(sigprocmask(3, &noSignals, nullptr) == 0);
    }
    {
        const GuestSignalSet user2{{1u << 30, 0, 0, 0}};
        const auto old = signal(31, Callback);
        Require(old != invalid);
        Require(sigprocmask(1, &user2, nullptr) == 0);
        received = 0;
        Require(raise(31) == 0 && received == 0);
        MaskProbe probe;
        void* child = nullptr;
        Require(scePthreadCreate(&child, nullptr, ChildTakesPending, &probe, nullptr) == 0);
        Require(scePthreadJoin(child, nullptr) == 0);
        Require(probe.waited == 31 && received == 0);
        Require(sigpending(&previous) == 0 && previous.bits[0] == 0);
        Require(raise(31) == 0 && received == 0);
        Require(scePthreadCreate(&child, nullptr, ChildUnblocks, &probe, nullptr) == 0);
        Require(scePthreadJoin(child, nullptr) == 0);
        Require(received == 31 && probe.afterUnblock.bits[0] == 0);
        Require(sigprocmask(1, nullptr, &previous) == 0 && previous.bits[0] == 1u << 30);
        Require(sigprocmask(3, &noSignals, nullptr) == 0);
        Require(signal(31, old) != invalid);
        received = 0;
    }

    const auto callback = reinterpret_cast<uintptr_t>(Callback);
    const auto infoCallback = reinterpret_cast<uintptr_t>(InfoCallback);
    GuestSigaction current{};
    memset(&current, 0xa5, sizeof(current));
    Require(sigaction(15, nullptr, &current) == 0);
    Require(current.handler == 0 && current.flags == 0x2 && current.mask.bits[0] == 0 && current.mask.bits[3] == 0);
    const GuestSigaction term{callback, 0, {{0x4000, 0, 0, 0x80000000u}}};
    Require(sigaction(15, &term, &current) == 0 && current.handler == 0);
    received = 0;
    Require(raise(15) == 0 && received == 15);
    Require(sigaction(15, nullptr, &current) == 0);
    Require(Same(current, term));
    const GuestSigaction defaults{0, 0, {}};
    Require(sigaction(15, &defaults, nullptr) == 0);
    Require(signal(15, Callback) == nullptr);
    Require(sigaction(15, nullptr, &current) == 0 && current.handler == callback && current.flags == 0x2);
    Require(signal(15, nullptr) == Callback);
    static constexpr int flagss2[] = {0x80, 0x100, 0x8000, 0x40 | 0x80};
    for (const int flags : flagss2) {
        const GuestSigaction undefinedFlags{callback, flags, {}};
        *__error() = 0;
        Require(sigaction(15, &undefinedFlags, nullptr) == -1 && *__error() == 22);
        Require(sigaction(15, nullptr, &current) == 0 && current.handler == 0 && current.flags == 0x2);
    }
    const GuestSigaction ignoredWithFlags{1, 0x8000, {}};
    Require(sigaction(15, &ignoredWithFlags, nullptr) == 0);
    Require(sigaction(15, &defaults, nullptr) == 0);

    const GuestSigaction crash{infoCallback, 0x40 | 0x10, {}};
    static constexpr int recordeds3[] = {10, 1, 64, 128};
    for (const int recorded : recordeds3) {
        Require(sigaction(recorded, &crash, nullptr) == 0);
        Require(sigaction(recorded, nullptr, &current) == 0);
        Require(Same(current, crash));
        Require(sigaction(recorded, &defaults, nullptr) == 0);
    }
    Require(sigaction(6, &crash, nullptr) == 0);
    Require(sigaction(6, &defaults, &current) == 0 && current.handler == infoCallback && current.flags == 0x50);
    CheckSiginfoDelivery();

    *__error() = 0;
    Require(sigaction(0, nullptr, &current) == -1 && *__error() == 22);
    *__error() = 0;
    Require(sigaction(129, nullptr, &current) == -1 && *__error() == 22);
    static constexpr int fixeds4[] = {9, 17};
    for (const int fixed : fixeds4) {
        *__error() = 0;
        Require(sigaction(fixed, &term, &current) == -1 && *__error() == 22);
        Require(sigaction(fixed, &defaults, &current) == 0 && current.handler == 0);
    }
    Require(sigaction(15, nullptr, nullptr) == 0);
    Require(signal(15, Callback) != invalid);
    GuestSignalSet termMask{{1u << 14, 0, 0, 0}};
    received = 0;
    Require(sigprocmask(1, &termMask, nullptr) == 0);
    Require(raise(15) == 0 && received == 0);
    Require(sigprocmask(2, &termMask, nullptr) == 0);
    Require(raise(15) == 0 && received == 15);
    GuestSignalSet urgMask{{1u << 15, 0, 0, 0}};
    received = 0;
    Require(sigprocmask(1, &urgMask, nullptr) == 0);
    Require(raise(15) == 0 && received == 15);
    Require(sigprocmask(2, &urgMask, nullptr) == 0);

    *__error() = 0;
    Require(sigsuspend(nullptr) == -1 && *__error() == 14);
    Require(_sigsuspend(nullptr) == -1 && *__error() == 14);
    Require(signal(30, Callback) != invalid);
    const GuestSignalSet user{{1u << 29, 0, 0, 0}};
    const GuestSignalSet empty{{0, 0, 0, 0}};
    Require(sigprocmask(3, &user, &previous) == 0);
    received = 0;
    Require(raise(30) == 0 && received == 0);
    *__error() = 0;
    Require(sigsuspend(&empty) == -1 && *__error() == 4 && received == 30);
    Require(sigprocmask(1, nullptr, &previous) == 0 && previous.bits[0] == user.bits[0]);
    Require(signal(30, MaskCallback) != invalid);
    const GuestSignalSet suspendWithKillAndStop{{(1u << 8) | (1u << 16) | (1u << 28), 0, 0, 0}};
    received = 0;
    Require(raise(30) == 0 && received == 0);
    Require(sigsuspend(&suspendWithKillAndStop) == -1 && received == 30);
    Require(maskInHandler.bits[0] == ((1u << 28) | (1u << 29)));
    Require(sigprocmask(1, nullptr, &previous) == 0 && previous.bits[0] == user.bits[0]);
    Require(signal(30, Callback) != invalid);
    received = 0;
    SuspendWait wait{&empty, 0, 0};
    void* suspender = nullptr;
    Require(scePthreadCreate(&suspender, nullptr, SuspendEntry, &wait, nullptr) == 0);
    SuspendSender sender{suspender, -1};
    void* senderThread = nullptr;
    Require(scePthreadCreate(&senderThread, nullptr, SuspendSend, &sender, nullptr) == 0);
    Require(scePthreadJoin(senderThread, nullptr) == 0 && sender.result == 0);
    Require(scePthreadJoin(suspender, nullptr) == 0);
    Require(wait.result == -1);
    Require(wait.error == 4);
    Require(received == 30);
    Require(sigprocmask(1, nullptr, &previous) == 0 && previous.bits[0] == user.bits[0]);
    Require(sigprocmask(2, &user, nullptr) == 0);
    const GuestSignalSet highBlock{{1u << 29, 1u << 7, 0, 0}};
    const GuestSignalSet suspendMask{{0, 0, 1u << 8, 0}};
    Require(sigprocmask(3, &highBlock, nullptr) == 0);
    Require(signal(73, Callback) != invalid);
    received = 0;
    SuspendWait highWait{&suspendMask, 0, 0};
    void* highSuspender = nullptr;
    Require(scePthreadCreate(&highSuspender, nullptr, SuspendEntry, &highWait, nullptr) == 0);
    SuspendSender highSender{highSuspender, -1};
    void* highSenderThread = nullptr;
    Require(scePthreadCreate(&highSenderThread, nullptr, SuspendSend, &highSender, nullptr) == 0);
    Require(scePthreadJoin(highSenderThread, nullptr) == 0 && highSender.result == 0);
    Require(scePthreadJoin(highSuspender, nullptr) == 0);
    Require(highWait.result == -1 && highWait.error == 4 && received == 30);
    Require(sigprocmask(1, nullptr, &previous) == 0 && memcmp(&previous, &highBlock, sizeof(highBlock)) == 0);
    Require(sigprocmask(3, &empty, nullptr) == 0);
    Require(signal(73, nullptr) == Callback);
    signal(30, nullptr);

    Require(alarm(0) == 0);
    Require(alarm(5) == 0);
    Require(alarm(3) == 5);
    Require(alarm(0) == 3);
    Require(alarm(0) == 0);
    const GuestSigaction ignoreAlarm{1, 0, {}};
    Require(sigaction(14, &ignoreAlarm, nullptr) == 0);
    Require(alarm(1) == 0);
    sceKernelUsleep(1500000);
    Require(alarm(0) == 0);
    static constexpr int unmappeds5[] = {1, 12, 30, 31, 32, 128};
    for (const int unmapped : unmappeds5) {
        *__error() = 0;
        Require(signal(unmapped, ignore) == nullptr);
        Require(sigaction(unmapped, nullptr, &current) == 0 && current.handler == 1 && current.flags == 0x2);
        Require(signal(unmapped, Callback) == ignore);
        Require(sigaction(unmapped, nullptr, &current) == 0 && current.handler == callback && current.flags == 0x2);
        Require(signal(unmapped, nullptr) == Callback);
    }
    static constexpr int outOfRanges6[] = {0, 129, -1};
    for (const int outOfRange : outOfRanges6) {
        *__error() = 0;
        Require(signal(outOfRange, nullptr) == invalid && *__error() == 22);
        *__error() = 0;
        Require(signal(outOfRange, Callback) == invalid && *__error() == 22);
    }
    static constexpr int fixeds7[] = {9, 17};
    for (const int fixed : fixeds7) {
        const GuestSigaction flagged{0, 0x1 | 0x4, {{0x5, 0x6, 0x7, 0x80000000u}}};
        Require(sigaction(fixed, &flagged, nullptr) == 0);
        *__error() = 0;
        Require(signal(fixed, Callback) == invalid && *__error() == 22);
        *__error() = 0;
        Require(signal(fixed, ignore) == invalid && *__error() == 22);
        *__error() = 0;
        Require(signal(fixed, invalid) == invalid && *__error() == 22);
        Require(sigaction(fixed, nullptr, &current) == 0 && current.handler == 0);
        *__error() = 12345;
        Require(signal(fixed, nullptr) == nullptr && *__error() == 12345);
        Require(sigaction(fixed, nullptr, &current) == 0 && current.handler == 0 && current.flags == 0x2 && current.mask.bits[0] == 0);
        Require(sigaction(fixed, &defaults, nullptr) == 0);
    }
    {
        const GuestSigaction masked{callback, 0x1 | 0x4, {{0x5, 0x6, 0x7, 0x80000000u}}};
        Require(sigaction(13, &masked, nullptr) == 0);
        *__error() = 12345;
        Require(signal(13, ignore) == Callback && *__error() == 12345);
        Require(sigaction(13, nullptr, &current) == 0);
        Require(current.handler == 1 && current.flags == 0x2 && current.mask.bits[0] == 0 && current.mask.bits[1] == 0 && current.mask.bits[2] == 0 && current.mask.bits[3] == 0);
        Require(sigaction(13, &masked, nullptr) == 0);
        Require(signal(13, Callback) == Callback);
        Require(sigaction(13, nullptr, &current) == 0);
        Require(current.handler == callback && current.flags == 0x2 && current.mask.bits[3] == 0);
    }
    Require(signal(13, invalid) == Callback);
    Require(sigaction(13, nullptr, &current) == 0 && current.handler == static_cast<uintptr_t>(-1) && current.flags == 0x2);
    Require(signal(13, nullptr) == invalid);
    Require(sigaction(13, nullptr, &current) == 0 && current.handler == 0);
    *__error() = 0;
    Require(sigpending(nullptr) == -1);
    Require(*__error() == 14);
    *__error() = 42;
    GuestSignalSet pendingSignals{{0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff}};
    Require(sigpending(&pendingSignals) == 0);
    Require(pendingSignals.bits[0] == 0 && pendingSignals.bits[1] == 0 && pendingSignals.bits[2] == 0 && pendingSignals.bits[3] == 0);
    Require(*__error() == 42);
    Require(signal(15, nullptr) == Callback);
    Require(signal(15, Callback) == nullptr);
    received = 0;
    Require(sigprocmask(1, &termMask, nullptr) == 0);
    Require(raise(15) == 0 && received == 0);
    pendingSignals = {{0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff}};
    Require(sigpending(&pendingSignals) == 0);
    Require(pendingSignals.bits[0] == (1u << 14) && pendingSignals.bits[1] == 0 && pendingSignals.bits[2] == 0 && pendingSignals.bits[3] == 0);
    Require(sigprocmask(2, &termMask, nullptr) == 0 && received == 15);
    Require(sigpending(&pendingSignals) == 0);
    Require(pendingSignals.bits[0] == 0 && pendingSignals.bits[1] == 0 && pendingSignals.bits[2] == 0 && pendingSignals.bits[3] == 0);
    Require(signal(15, nullptr) == Callback);

    const GuestSignalSet highSignals{{0, 1u << 7, 1u << 8, 1u << 31}};
    static constexpr int guests8[] = {40, 73, 128};
    for (const int guest : guests8) Require(signal(guest, Callback) != invalid);
    received = 0;
    GuestSignalSet previousHighSignals{};
    Require(sigprocmask(1, &highSignals, &previousHighSignals) == 0);
    Require(previousHighSignals.bits[0] == 0 && previousHighSignals.bits[1] == 0 &&
        previousHighSignals.bits[2] == 0 && previousHighSignals.bits[3] == 0);
    static constexpr int guests9[] = {40, 73, 128};
    for (const int guest : guests9) Require(raise(guest) == 0 && received == 0);
    Require(sigpending(&pendingSignals) == 0 &&
        memcmp(&pendingSignals, &highSignals, sizeof(highSignals)) == 0);
    Require(sigprocmask(2, &highSignals, &previousHighSignals) == 0);
    Require(memcmp(&previousHighSignals, &highSignals, sizeof(highSignals)) == 0);
    Require(received == 128);
    Require(sigpending(&pendingSignals) == 0 &&
        pendingSignals.bits[0] == 0 && pendingSignals.bits[1] == 0 &&
        pendingSignals.bits[2] == 0 && pendingSignals.bits[3] == 0);
    static constexpr int guests10[] = {40, 73, 128};
    for (const int guest : guests10) Require(signal(guest, nullptr) == Callback);
    static constexpr int ignoredByDefaults11[] = {16, 19, 20, 23, 28, 29};
    for (const int ignoredByDefault : ignoredByDefaults11) {
        *__error() = 0;
        received = 0;
        Require(raise(ignoredByDefault) == 0 && received == 0 && *__error() == 0);
        Require(kill(getpid(), ignoredByDefault) == 0 && *__error() == 0);
    }
    const GuestSignalSet ignoredByDefaultSet{{(1u << 15) | (1u << 19) | (1u << 22) | (1u << 27) | (1u << 28), 0, 0, 0}};
    GuestSignalSet pendingIgnored{};
    Require(sigprocmask(3, &ignoredByDefaultSet, nullptr) == 0);
    static constexpr int ignoredByDefaults12[] = {16, 20, 23, 28, 29};
    for (const int ignoredByDefault : ignoredByDefaults12) Require(raise(ignoredByDefault) == 0);
    Require(sigpending(&pendingIgnored) == 0 && pendingIgnored.bits[0] == 0);
    const GuestSignalSet noneBlocked{{0, 0, 0, 0}};
    Require(sigprocmask(3, &noneBlocked, nullptr) == 0);
    const GuestSigaction ignored{1, 0, {}};
    const GuestSigaction restored{0, 0, {}};
    const GuestSignalSet userSignal{{1u << 29, 0, 0, 0}};
    Require(sigaction(30, &ignored, nullptr) == 0);
    *__error() = 0;
    Require(raise(30) == 0 && kill(getpid(), 30) == 0 && *__error() == 0);
    Require(sigprocmask(3, &userSignal, nullptr) == 0);
    Require(raise(30) == 0);
    Require(sigpending(&pendingIgnored) == 0 && pendingIgnored.bits[0] == 0);
    Require(sigprocmask(3, &noneBlocked, nullptr) == 0);
    Require(sigaction(30, &restored, nullptr) == 0);

    const GuestSigaction caught{callback, 0, {}};
    received = 0;
    Require(sigaction(30, &caught, nullptr) == 0);
    Require(sigprocmask(3, &userSignal, nullptr) == 0);
    Require(raise(30) == 0 && received == 0);
    Require(sigpending(&pendingIgnored) == 0 && pendingIgnored.bits[0] == userSignal.bits[0]);
    Require(sigaction(30, &restored, nullptr) == 0);
    Require(sigpending(&pendingIgnored) == 0 && pendingIgnored.bits[0] == userSignal.bits[0]);
    Require(sigaction(30, &ignored, nullptr) == 0);
    Require(sigpending(&pendingIgnored) == 0 && pendingIgnored.bits[0] == 0);
    Require(sigaction(30, &caught, nullptr) == 0);
    Require(sigprocmask(3, &noneBlocked, nullptr) == 0 && received == 0);
    Require(sigprocmask(3, &userSignal, nullptr) == 0);
    Require(raise(30) == 0 && received == 0);
    Require(signal(30, ignore) == Callback);
    Require(sigpending(&pendingIgnored) == 0 && pendingIgnored.bits[0] == 0);
    Require(signal(30, Callback) == ignore);
    Require(sigprocmask(3, &noneBlocked, nullptr) == 0 && received == 0);
    Require(signal(30, nullptr) == Callback);

    const GuestSignalSet windowSignal{{1u << 27, 0, 0, 0}};
    Require(sigaction(28, &caught, nullptr) == 0);
    Require(sigprocmask(3, &windowSignal, nullptr) == 0);
    Require(raise(28) == 0 && received == 0);
    Require(sigpending(&pendingIgnored) == 0 && pendingIgnored.bits[0] == windowSignal.bits[0]);
    Require(sigaction(28, &restored, nullptr) == 0);
    Require(sigpending(&pendingIgnored) == 0 && pendingIgnored.bits[0] == 0);
    Require(sigaction(28, &caught, nullptr) == 0);
    Require(sigprocmask(3, &noneBlocked, nullptr) == 0 && received == 0);
    Require(sigaction(28, &restored, nullptr) == 0);

    const GuestSignalSet continueSignal{{1u << 18, 0, 0, 0}};
    Require(sigprocmask(3, &continueSignal, nullptr) == 0);
    Require(raise(19) == 0);
    Require(sigpending(&pendingIgnored) == 0 && pendingIgnored.bits[0] == continueSignal.bits[0]);
    Require(signal(19, nullptr) == nullptr);
    Require(sigpending(&pendingIgnored) == 0 && pendingIgnored.bits[0] == 0);
    Require(sigprocmask(3, &noneBlocked, nullptr) == 0 && received == 0);

    const GuestSignalSet highSignal{{0, 1u << 7, 0, 0}};
    Require(sigprocmask(3, &highSignal, nullptr) == 0);
    Require(raise(40) == 0);
    Require(sigpending(&pendingIgnored) == 0 && pendingIgnored.bits[1] == highSignal.bits[1]);
    Require(sigaction(40, &ignored, nullptr) == 0);
    Require(sigpending(&pendingIgnored) == 0 && pendingIgnored.bits[0] == 0 && pendingIgnored.bits[1] == 0);
    Require(sigaction(40, &restored, nullptr) == 0);
    Require(sigprocmask(3, &noneBlocked, nullptr) == 0);
    Require(_sigintr.bits[0] == 0 && _sigintr.bits[1] == 0 && _sigintr.bits[2] == 0 &&
        _sigintr.bits[3] == 0);
    GuestSigaction interruptible{};
    Require(signal(30, Callback) == nullptr);
    Require(sigaction(30, nullptr, &interruptible) == 0 && interruptible.flags == 0x2);
    _sigintr.bits[0] = 1u << 29;
    Require(signal(30, Callback) == Callback);
    Require(sigaction(30, nullptr, &interruptible) == 0 &&
        interruptible.handler == reinterpret_cast<uintptr_t>(Callback) && interruptible.flags == 0);
    signal(31, Callback);

    Require(sigaction(31, nullptr, &interruptible) == 0 && interruptible.flags == 0x2);
    _sigintr.bits[3] = 1u << 31;
    Require(signal(128, Callback) == nullptr);
    Require(sigaction(128, nullptr, &interruptible) == 0 && interruptible.flags == 0);
    _sigintr.bits[0] = 0;
    _sigintr.bits[3] = 0;
    Require(signal(30, Callback) == Callback);
    Require(sigaction(30, nullptr, &interruptible) == 0 && interruptible.flags == 0x2);
    Require(signal(30, nullptr) == Callback && signal(31, nullptr) == Callback &&
        signal(128, nullptr) == Callback);
    Require(signal(30, Callback) == nullptr);
    Require(siginterrupt(30, 1) == 0 && _sigintr.bits[0] == (1u << 29));
    Require(sigaction(30, nullptr, &interruptible) == 0 &&
        interruptible.handler == reinterpret_cast<uintptr_t>(Callback) && interruptible.flags == 0);
    Require(signal(30, Callback) == Callback);
    Require(sigaction(30, nullptr, &interruptible) == 0 && interruptible.flags == 0);
    Require(siginterrupt(30, 0) == 0 && _sigintr.bits[0] == 0);
    Require(sigaction(30, nullptr, &interruptible) == 0 &&
        interruptible.handler == reinterpret_cast<uintptr_t>(Callback) && interruptible.flags == 0x2);
    Require(siginterrupt(128, 1) == 0 && _sigintr.bits[3] == (1u << 31));
    Require(sigaction(128, nullptr, &interruptible) == 0 && interruptible.handler == 0 && interruptible.flags == 0);
    Require(siginterrupt(128, 0) == 0 && _sigintr.bits[3] == 0);
    Require(sigaction(128, nullptr, &interruptible) == 0 && interruptible.flags == 0x2);
    static constexpr int badSignals13[] = {0, -1, 129};
    for (const int badSignal : badSignals13) {
        *__error() = 0;
        Require(siginterrupt(badSignal, 1) == -1 && *__error() == 22);
    }
    Require(_sigintr.bits[0] == 0 && _sigintr.bits[3] == 0);
    Require(signal(30, nullptr) == Callback);
    Require(sigaction(128, &restored, nullptr) == 0);
}

#if defined(REJECT)
static void Reject(int kind) {
    const bool frame = kind != 1;
    const GuestSigaction action{reinterpret_cast<uintptr_t>(frame ? DeliveryFrameCallback : RejectedContextCallback), 0x40, {}};
    static constexpr int frameChanges[] = {1, 0, 0, 2, 3};
    frameChange = frameChanges[kind];
    Require(sigaction(31, &action, nullptr) == 0);
    Require(getcontext(&escape) == 0);
    Require(infoSeen.runs == 0);
    if (kind == 2) {
        const GuestSignalSet user2{{1u << 30, 0, 0, 0}};
        const GuestSignalSet none{};
        Require(sigprocmask(3, &user2, nullptr) == 0 && raise(31) == 0 && infoSeen.runs == 0);
        sigsuspend(&none);
    } else {
        raise(31);
    }
}
#endif

extern "C" [[noreturn]] void _start(void*) {
#if defined(REJECT)
    Reject(REJECT);
#else
    Everything();
#endif
    exit(0);
}
