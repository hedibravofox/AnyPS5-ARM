#include "guest_signals.hpp"

static constexpr int SCE_KERNEL_ERROR_EINVAL = static_cast<int>(0x80020016);
static constexpr int SCE_KERNEL_ERROR_ESRCH = static_cast<int>(0x80020003);
static constexpr int SCE_KERNEL_ERROR_ETIMEDOUT = static_cast<int>(0x8002003c);

static constexpr int GUEST_SIGUSR1 = 30;
static constexpr int Repeats = 50;
static constexpr size_t R12Offset = 0xa0;
static constexpr size_t R13Offset = 0xa8;
static constexpr size_t Xmm8Offset = 0x140 + 160 + 8 * 16;
static constexpr size_t MxcsrOffset = 0x140 + 24;
static constexpr size_t FpformatOffset = 0x110;
static constexpr size_t OwnedfpOffset = 0x118;
static constexpr uint64_t MC_FPFMT_XMM = 0x10002;
static constexpr uint64_t MC_FPOWNED_FPU = 0x20001;
static constexpr uint32_t FlushToZero = 0x8000;
static constexpr uint32_t ReservedMxcsrBit = 0x10000;
static constexpr int StartingRounds = 50;
static constexpr uint64_t SpinMarker = 0x0123456789abcdefULL;
static constexpr uint64_t PatchedR12 = 0x5a5a1234abcd0001ULL;
static constexpr uint64_t PatchedXmm8 = 0x7e7e5678dcba0002ULL;

static Atomic<int> calls{0};
static Atomic<void*> handlerThread;
static Atomic<uint64_t> handlerRsp{0};
static Atomic<uintptr_t> handlerFrame{0};
static Atomic<void*> handlerSelf{nullptr};
static Atomic<bool> clobberVectors{false};
static Atomic<bool> patchContext{false};
static Atomic<uint64_t> observedR13{0};
static Atomic<uint64_t> observedXmm8{0};
static Atomic<uint32_t> observedMxcsr{0};
static Atomic<int> unexpectedFpDescriptors{0};

static void Handler(int signum, void* context) {
    Require(signum == GUEST_SIGUSR1);
    auto* bytes = static_cast<unsigned char*>(context);
    uint64_t rsp = 0;
    memcpy(&rsp, bytes + 0xf8, sizeof(rsp));
    uint64_t fpformat = 0;
    uint64_t ownedfp = 0;
    memcpy(&fpformat, bytes + FpformatOffset, sizeof(fpformat));
    memcpy(&ownedfp, bytes + OwnedfpOffset, sizeof(ownedfp));
    if (fpformat != MC_FPFMT_XMM || ownedfp != MC_FPOWNED_FPU) unexpectedFpDescriptors.fetch_add(1);
    if (patchContext.load()) {
        uint64_t value = 0;
        memcpy(&value, bytes + R13Offset, sizeof(value));
        observedR13.store(value);
        memcpy(&value, bytes + Xmm8Offset, sizeof(value));
        observedXmm8.store(value);
        uint32_t mxcsr = 0;
        memcpy(&mxcsr, bytes + MxcsrOffset, sizeof(mxcsr));
        observedMxcsr.store(mxcsr);
        mxcsr |= FlushToZero | ReservedMxcsrBit;
        memcpy(bytes + R12Offset, &PatchedR12, sizeof(PatchedR12));
        memcpy(bytes + Xmm8Offset, &PatchedXmm8, sizeof(PatchedXmm8));
        memcpy(bytes + MxcsrOffset, &mxcsr, sizeof(mxcsr));
    }
    int local = 0;
    handlerFrame.store(reinterpret_cast<uintptr_t>(&local));
    handlerRsp.store(rsp);
    handlerThread.store(scePthreadSelf());
    handlerSelf.store(scePthreadSelf());
    if (clobberVectors.load()) asm volatile("vzeroall" ::: "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15");
    calls.fetch_add(1);
}

struct SpinState {
    Atomic<uint32_t> started{0};
    uint32_t padding = 0;
    uint64_t r12 = 0;
    uint64_t xmm8 = 0;
    uint32_t mxcsr = 0;
};

static_assert(offsetof(SpinState, r12) == 8 && offsetof(SpinState, xmm8) == 16 && offsetof(SpinState, mxcsr) == 24);

extern "C" void RaiseTestSpinUntilR12(SpinState* state);
asm(".text\n"
    "    .globl RaiseTestSpinUntilR12\n"
    "RaiseTestSpinUntilR12:\n"
    "    pushq %r12\n"
    "    pushq %r13\n"
    "    subq $8, %rsp\n"
    "    stmxcsr (%rsp)\n"
    "    xorl %r12d, %r12d\n"
    "    movabsq $0x0123456789abcdef, %r13\n"
    "    movq %r13, %xmm8\n"
    "    movl $1, (%rdi)\n"
    "1:\n"
    "    pause\n"
    "    testq %r12, %r12\n"
    "    jz 1b\n"
    "    movq %r12, 8(%rdi)\n"
    "    movq %xmm8, 16(%rdi)\n"
    "    stmxcsr 24(%rdi)\n"
    "    ldmxcsr (%rsp)\n"
    "    addq $8, %rsp\n"
    "    popq %r13\n"
    "    popq %r12\n"
    "    ret\n");

struct Worker {
    Atomic<bool> started{false};
    Atomic<bool> stop{false};
    void* id = nullptr;
    void* sem = nullptr;
    int waitResult = -1;
};

static void* Busy(void* arg) {
    auto& worker = *static_cast<Worker*>(arg);
    worker.id = scePthreadSelf();
    worker.started.store(true);
    volatile uint64_t spins = 0;
    while (!worker.stop.load()) spins = spins + 1;
    return nullptr;
}

static void* Waiting(void* arg) {
    auto& worker = *static_cast<Worker*>(arg);
    worker.id = scePthreadSelf();
    worker.started.store(true);
    worker.waitResult = sceKernelWaitSema(worker.sem, 1, nullptr);
    return nullptr;
}

static constexpr int LeavingRounds = 100;
static Atomic<int> leavingRound{0};

static void* Leaving(void* arg) {
    auto& worker = *static_cast<Worker*>(arg);
    worker.id = scePthreadSelf();
    for (int round = 0; round < LeavingRounds; ++round) {
        worker.started.store(true);
        Require(sceKernelWaitSema(worker.sem, 1, nullptr) == 0);
        volatile uint64_t spins = 0;
        while (leavingRound.load() == round) spins = spins + 1;
    }
    return nullptr;
}

static Atomic<void*> spinningId;

static void* Spinning(void* arg) {
    spinningId.store(scePthreadSelf());
    RaiseTestSpinUntilR12(static_cast<SpinState*>(arg));
    return nullptr;
}

static Atomic<bool> startingRelease{false};

static void* Starting(void*) {
    while (!startingRelease.load()) scePthreadYield();
    return nullptr;
}

static Atomic<bool> finishedReturned{false};

static void* Finished(void*) {
    finishedReturned.store(true);
    return nullptr;
}

static uint32_t nestedWord = 0;
static uint32_t nestedTimeout = 0;
static Atomic<bool> nestedEntered{false};
static Atomic<int> nestedResult{0};
static Atomic<int> nestedCalls{0};

static void NestedHandler(int signum, void*) {
    Require(signum == GUEST_SIGUSR1);
    nestedEntered.store(true);
    uint32_t timeout = nestedTimeout;
    nestedResult.store(sceKernelSyncOnAddressWait(&nestedWord, 0, &timeout, "nested"));
    nestedCalls.fetch_add(1);
}

struct SemaWaiter {
    void* sem = nullptr;
    Atomic<bool> started{false};
    Atomic<bool> returned{false};
    int result = -1;
};

static void* WaitSemaOnce(void* arg) {
    auto& waiter = *static_cast<SemaWaiter*>(arg);
    waiter.started.store(true);
    waiter.result = sceKernelWaitSema(waiter.sem, 1, nullptr);
    waiter.returned.store(true);
    return nullptr;
}

static void StartSemaWaiter(void** thread, SemaWaiter& waiter, void* sem, const char* name) {
    waiter.sem = sem;
    Require(scePthreadCreate(thread, nullptr, WaitSemaOnce, &waiter, name) == 0);
    while (!waiter.started.load()) scePthreadYield();
    sceKernelUsleep(50000);
}

static void ExpectReturned(SemaWaiter& waiter) {
    for (int attempt = 0; attempt < 5000 && !waiter.returned.load(); ++attempt) sceKernelUsleep(1000);
    Require(waiter.returned.load());
    Require(waiter.result == 0);
}

static void ExpectNestedDone(int before) {
    for (int attempt = 0; attempt < 5000 && nestedCalls.load() == before; ++attempt) sceKernelUsleep(1000);
    Require(nestedCalls.load() == before + 1);
    Require(nestedResult.load() == SCE_KERNEL_ERROR_ETIMEDOUT);
}

static void NestedWaitKeepsLaterWaiters() {
    void* sem = nullptr;
    Require(sceKernelCreateSema(&sem, "nested later", 0, 0, 2, nullptr) == 0);
    SemaWaiter first;
    SemaWaiter second;
    void* firstThread = nullptr;
    void* secondThread = nullptr;
    StartSemaWaiter(&firstThread, first, sem, "nested first");
    StartSemaWaiter(&secondThread, second, sem, "nested second");
    nestedTimeout = 20000;
    const int before = nestedCalls.load();
    Require(sceKernelRaiseException(firstThread, GUEST_SIGUSR1) == 0);
    ExpectNestedDone(before);
    Require(sceKernelSignalSema(sem, 2) == 0);
    ExpectReturned(first);
    ExpectReturned(second);
    Require(scePthreadJoin(firstThread, nullptr) == 0);
    Require(scePthreadJoin(secondThread, nullptr) == 0);
    Require(sceKernelDeleteSema(sem) == 0);
}

static void NestedWaitKeepsOuterWake() {
    void* sem = nullptr;
    Require(sceKernelCreateSema(&sem, "nested outer", 0, 0, 1, nullptr) == 0);
    SemaWaiter waiter;
    void* thread = nullptr;
    StartSemaWaiter(&thread, waiter, sem, "nested outer");
    nestedTimeout = 1000000;
    nestedEntered.store(false);
    const int before = nestedCalls.load();
    Require(sceKernelRaiseException(thread, GUEST_SIGUSR1) == 0);
    while (!nestedEntered.load()) scePthreadYield();
    sceKernelUsleep(50000);
    Require(sceKernelSignalSema(sem, 1) == 0);
    ExpectNestedDone(before);
    ExpectReturned(waiter);
    Require(scePthreadJoin(thread, nullptr) == 0);
    Require(sceKernelDeleteSema(sem) == 0);
}

static constexpr int AddressRounds = 50;
static uint32_t addressWord = 0;
static uint32_t otherAddressWord = 0;
static Atomic<bool> holdingEntered{false};
static Atomic<bool> holdingRelease{false};
static Atomic<bool> holdingLeft{false};
static Atomic<void*> holdingThread;

static void HoldingHandler(int signum, void*) {
    Require(signum == GUEST_SIGUSR1);
    holdingThread.store(scePthreadSelf());
    holdingEntered.store(true);
    while (!holdingRelease.load()) scePthreadYield();
    holdingLeft.store(true);
}

static void* AddressWaking(void* arg) {
    auto& worker = *static_cast<Worker*>(arg);
    worker.id = scePthreadSelf();
    worker.started.store(true);
    while (!worker.stop.load()) Require(sceKernelSyncOnAddressWake(&addressWord, 1) >= 0);
    return nullptr;
}

static void* AddressWaiting(void* arg) {
    auto& worker = *static_cast<Worker*>(arg);
    worker.id = scePthreadSelf();
    worker.started.store(true);
    while (!worker.stop.load()) {
        uint32_t timeout = 20;
        const int result = sceKernelSyncOnAddressWait(&addressWord, 0, &timeout, "address waiting");
        Require(result == 0 || result == SCE_KERNEL_ERROR_ETIMEDOUT);
    }
    return nullptr;
}

static bool AwaitWithin(const Atomic<bool>& flag, uint64_t microseconds) {
    const auto deadline = sceKernelGetProcessTime() + microseconds;
    while (!flag.load()) {
        if (sceKernelGetProcessTime() >= deadline) return false;
        scePthreadYield();
    }
    return true;
}

static void HandlerLeavesAddressLock(void* (*entry)(void*), const char* name) {
    Worker worker;
    void* thread = nullptr;
    Require(scePthreadCreate(&thread, nullptr, entry, &worker, name) == 0);
    while (!worker.started.load()) scePthreadYield();
    for (int round = 0; round < AddressRounds; ++round) {
        holdingEntered.store(false);
        holdingLeft.store(false);
        holdingRelease.store(false);
        Require(sceKernelRaiseException(thread, GUEST_SIGUSR1) == 0);
        Require(AwaitWithin(holdingEntered, 5000000));
        Require(holdingThread.load() == worker.id);
        Atomic<bool> woke{false};
        auto wake = [&] {
            Require(sceKernelSyncOnAddressWake(&otherAddressWord, 1) == 0);
            woke.store(true);
        };
        using Wake = decltype(wake);
        void* waker = nullptr;
        Require(scePthreadCreate(&waker, nullptr, [](void* argument) -> void* {
            (*static_cast<Wake*>(argument))();
            return nullptr;
        }, &wake, "waker") == 0);
        const bool returned = AwaitWithin(woke, 500000);
        holdingRelease.store(true);
        Require(scePthreadJoin(waker, nullptr) == 0);
        Require(returned);
        Require(AwaitWithin(holdingLeft, 5000000));
    }
    worker.stop.store(true);
    Require(scePthreadJoin(thread, nullptr) == 0);
}

static uint32_t idleWord = 0;

static void* AddressIdle(void* arg) {
    auto& worker = *static_cast<Worker*>(arg);
    worker.id = scePthreadSelf();
    worker.started.store(true);
    worker.waitResult = sceKernelSyncOnAddressWait(&idleWord, 0, nullptr, "address idle");
    return nullptr;
}

static void HandlerRunsInUnboundedAddressWait() {
    Worker worker;
    void* thread = nullptr;
    Require(scePthreadCreate(&thread, nullptr, AddressIdle, &worker, "address idle") == 0);
    while (!worker.started.load()) scePthreadYield();
    sceKernelUsleep(50000);
    holdingEntered.store(false);
    holdingLeft.store(false);
    holdingRelease.store(false);
    Require(sceKernelRaiseException(thread, GUEST_SIGUSR1) == 0);
    Require(AwaitWithin(holdingEntered, 5000000));
    Require(holdingThread.load() == worker.id);
    holdingRelease.store(true);
    Require(AwaitWithin(holdingLeft, 5000000));
    __atomic_store_n(&idleWord, 1u, __ATOMIC_SEQ_CST);
    Require(sceKernelSyncOnAddressWake(&idleWord, 1) >= 0);
    Require(scePthreadJoin(thread, nullptr) == 0);
    Require(worker.waitResult == 0);
}

static void ExpectDelivery(int before, void* thread) {
    for (int attempt = 0; attempt < 5000 && calls.load() == before; ++attempt) sceKernelUsleep(1000);
    Require(calls.load() == before + 1);
    Require(handlerThread.load() == thread);
    Require(handlerRsp.load() != 0 && handlerFrame.load() < handlerRsp.load());
}

static constexpr int LockRounds = 10;
static void* guestMutex = nullptr;
static void* guestRwlock = nullptr;

static int LockMutex() { return scePthreadMutexLock(&guestMutex); }
static int TimedLockMutex() { return scePthreadMutexTimedlock(&guestMutex, 10000000); }
static int UnlockMutex() { return scePthreadMutexUnlock(&guestMutex); }
static int LockRwlock() { return scePthreadRwlockWrlock(&guestRwlock); }
static int UnlockRwlock() { return scePthreadRwlockUnlock(&guestRwlock); }

struct LockWorker {
    int (*lock)() = nullptr;
    int (*unlock)() = nullptr;
    Atomic<int> blocking{0};
    Atomic<int> acquired{0};
    Atomic<int> released{0};
    void* id = nullptr;
};

static void* LockBlocked(void* arg) {
    auto& worker = *static_cast<LockWorker*>(arg);
    worker.id = scePthreadSelf();
    for (int round = 1; round <= LockRounds; ++round) {
        while (worker.released.load() != round - 1) scePthreadYield();
        worker.blocking.store(round);
        Require(worker.lock() == 0);
        worker.acquired.store(round);
        Require(worker.unlock() == 0);
    }
    return nullptr;
}

static void ExpectDeliveryWhileLockHeld(int (*lock)(), int (*unlock)(), int before) {
    LockWorker worker;
    worker.lock = lock;
    worker.unlock = unlock;
    Require(lock() == 0);
    void* thread = nullptr;
    Require(scePthreadCreate(&thread, nullptr, LockBlocked, &worker, "lock blocked") == 0);
    for (int round = 1; round <= LockRounds; ++round) {
        while (worker.blocking.load() != round) scePthreadYield();
        sceKernelUsleep(20000);
        Require(sceKernelRaiseException(thread, GUEST_SIGUSR1) == 0);
        ExpectDelivery(before + round - 1, worker.id);
        Require(worker.acquired.load() == round - 1);
        Require(unlock() == 0);
        while (worker.acquired.load() != round) scePthreadYield();
        Require(lock() == 0);
        worker.released.store(round);
    }
    Require(unlock() == 0);
    Require(scePthreadJoin(thread, nullptr) == 0);
}

extern "C" [[noreturn]] void _start(void*) {
    Require(sceKernelRaiseException(scePthreadSelf(), 11) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelInstallExceptionHandler(GUEST_SIGUSR1, Handler) == 0);

    Require(sceKernelRaiseException(scePthreadSelf(), GUEST_SIGUSR1) == 0);
    Require(calls.load() == 1 && handlerThread.load() == scePthreadSelf());

    Worker busy;
    void* busyThread = nullptr;
    Require(scePthreadCreate(&busyThread, nullptr, Busy, &busy, "busy") == 0);
    while (!busy.started.load()) scePthreadYield();
    for (int raised = 0; raised < Repeats; ++raised) {
        Require(sceKernelRaiseException(busyThread, GUEST_SIGUSR1) == 0);
        ExpectDelivery(1 + raised, busy.id);
    }
    busy.stop.store(true);
    Require(scePthreadJoin(busyThread, nullptr) == 0);

    Worker waiting;
    Require(sceKernelCreateSema(&waiting.sem, "raise", 0, 0, 1, nullptr) == 0);
    void* waitingThread = nullptr;
    Require(scePthreadCreate(&waitingThread, nullptr, Waiting, &waiting, "waiting") == 0);
    while (!waiting.started.load()) scePthreadYield();
    sceKernelUsleep(50000);
    for (int raised = 0; raised < Repeats; ++raised) {
        Require(sceKernelRaiseException(waitingThread, GUEST_SIGUSR1) == 0);
        ExpectDelivery(1 + Repeats + raised, waiting.id);
    }
    Require(sceKernelSignalSema(waiting.sem, 1) == 0);
    Require(scePthreadJoin(waitingThread, nullptr) == 0);
    Require(waiting.waitResult == 0);
    Require(sceKernelDeleteSema(waiting.sem) == 0);

    Worker leaving;
    Require(sceKernelCreateSema(&leaving.sem, "leaving", 0, 0, 1, nullptr) == 0);
    void* leavingThread = nullptr;
    Require(scePthreadCreate(&leavingThread, nullptr, Leaving, &leaving, "leaving") == 0);
    for (int round = 0; round < LeavingRounds; ++round) {
        while (!leaving.started.load()) scePthreadYield();
        leaving.started.store(false);
        sceKernelUsleep(200);
        Require(sceKernelSignalSema(leaving.sem, 1) == 0);
        const auto offset = sceKernelGetProcessTime() + static_cast<uint64_t>(round % 16 * 8);
        while (sceKernelGetProcessTime() < offset) {}
        Require(sceKernelRaiseException(leavingThread, GUEST_SIGUSR1) == 0);
        ExpectDelivery(1 + 2 * Repeats + round, leaving.id);
        leavingRound.store(round + 1);
    }
    Require(scePthreadJoin(leavingThread, nullptr) == 0);
    Require(sceKernelDeleteSema(leaving.sem) == 0);

    SpinState spin;
    void* spinningThread = nullptr;
    Require(scePthreadCreate(&spinningThread, nullptr, Spinning, &spin, "spinning") == 0);
    while (spin.started.load() == 0) scePthreadYield();
    patchContext.store(true);
    const int spinBefore = calls.load();
    Require(sceKernelRaiseException(spinningThread, GUEST_SIGUSR1) == 0);
    ExpectDelivery(spinBefore, spinningId.load());
    Require(scePthreadJoin(spinningThread, nullptr) == 0);
    patchContext.store(false);
    Require(unexpectedFpDescriptors.load() == 0);
    Require(observedR13.load() == SpinMarker && observedXmm8.load() == SpinMarker);
    Require(spin.r12 == PatchedR12 && spin.xmm8 == PatchedXmm8);
    Require(spin.mxcsr == (observedMxcsr.load() | FlushToZero));

    for (int round = 0; round < StartingRounds; ++round) {
        const int before = calls.load();
        startingRelease.store(false);
        void* startingThread = nullptr;
        Require(scePthreadCreate(&startingThread, nullptr, Starting, nullptr, "starting") == 0);
        Require(sceKernelRaiseException(startingThread, GUEST_SIGUSR1) == 0);
        for (int attempt = 0; attempt < 5000 && calls.load() == before; ++attempt) sceKernelUsleep(1000);
        Require(calls.load() == before + 1);
        Require(handlerSelf.load() == startingThread);
        startingRelease.store(true);
        Require(scePthreadJoin(startingThread, nullptr) == 0);
    }

    const int beforeLocks = calls.load();
    Require(scePthreadMutexInit(&guestMutex, nullptr, "raise") == 0);
    ExpectDeliveryWhileLockHeld(LockMutex, UnlockMutex, beforeLocks);
    ExpectDeliveryWhileLockHeld(TimedLockMutex, UnlockMutex, beforeLocks + LockRounds);
    Require(scePthreadMutexDestroy(&guestMutex) == 0);
    Require(scePthreadRwlockInit(&guestRwlock, nullptr, "raise") == 0);
    ExpectDeliveryWhileLockHeld(LockRwlock, UnlockRwlock, beforeLocks + 2 * LockRounds);
    Require(scePthreadRwlockDestroy(&guestRwlock) == 0);

    void* finishedThread = nullptr;
    Require(scePthreadCreate(&finishedThread, nullptr, Finished, nullptr, "finished") == 0);
    while (!finishedReturned.load()) scePthreadYield();
    sceKernelUsleep(50000);
    Require(sceKernelRaiseException(finishedThread, GUEST_SIGUSR1) == SCE_KERNEL_ERROR_ESRCH);
    Require(scePthreadJoin(finishedThread, nullptr) == 0);

    Require(sceKernelRemoveExceptionHandler(GUEST_SIGUSR1) == 0);

    Require(sceKernelInstallExceptionHandler(GUEST_SIGUSR1, NestedHandler) == 0);
    NestedWaitKeepsLaterWaiters();
    NestedWaitKeepsOuterWake();
    Require(sceKernelRemoveExceptionHandler(GUEST_SIGUSR1) == 0);

    Require(sceKernelInstallExceptionHandler(GUEST_SIGUSR1, HoldingHandler) == 0);
    HandlerLeavesAddressLock(AddressWaking, "address waking");
    HandlerLeavesAddressLock(AddressWaiting, "address waiting");
    HandlerRunsInUnboundedAddressWait();
    Require(sceKernelRemoveExceptionHandler(GUEST_SIGUSR1) == 0);
    exit(0);
}
