#include "guest_signals.hpp"

extern "C" {
int scePthreadAttrInit(void** attributes);
int scePthreadAttrDestroy(void** attributes);
int scePthreadAttrSetcreatesuspend(void** attributes);
int scePthreadResume(void* thread);
int scePthreadCancel(void* thread);
void scePthreadTestcancel();
void pthread_resume_all_np();
}

constexpr int UserSignal = 30;
constexpr uint32_t SuspendedMicroseconds = 50000;
static void* const Canceled = reinterpret_cast<void*>(uint64_t {1});
static void* const Finished = reinterpret_cast<void*>(uint64_t {7});

struct Started {
    Atomic<int> ran, returned;
};

static Atomic<int> raised;
static Atomic<void*> raisedOn;

static void* Record(void* argument) {
    static_cast<Started*>(argument)->ran.store(1);
    return Finished;
}

static void* RecordAfterRaise(void* argument) {
    static_cast<Started*>(argument)->ran.store(raised.load() == 1 ? 1 : 2);
    return Finished;
}

static void* CancelAfterResume(void* argument) {
    auto& state = *static_cast<Started*>(argument);
    state.ran.store(1);
    scePthreadTestcancel();
    state.returned.store(1);
    return Finished;
}

static void* CancelInResumeAll(void* argument) {
    auto& state = *static_cast<Started*>(argument);
    state.ran.store(1);
    Require(scePthreadCancel(scePthreadSelf()) == 0);
    pthread_resume_all_np();
    state.returned.store(1);
    return Finished;
}

static void Handler(int signal, void*) {
    Require(signal == UserSignal);
    raisedOn.store(scePthreadSelf());
    raised.fetch_add(1);
}

static void* CreateSuspended(void* (*entry)(void*), Started& state) {
    void* attributes = nullptr;
    void* thread = nullptr;
    Require(scePthreadAttrInit(&attributes) == 0 && scePthreadAttrSetcreatesuspend(&attributes) == 0);
    Require(scePthreadCreate(&thread, &attributes, entry, &state, "suspended") == 0);
    Require(scePthreadAttrDestroy(&attributes) == 0);
    Require(sceKernelUsleep(SuspendedMicroseconds) == 0 && state.ran.load() == 0);
    return thread;
}

static void* Join(void* thread) {
    void* result = nullptr;
    Require(scePthreadJoin(thread, &result) == 0);
    return result;
}

static void CheckResume() {
    Started one, first, second;
    void* thread = CreateSuspended(Record, one);
    Require(scePthreadResume(thread) == 0 && Join(thread) == Finished && one.ran.load() == 1);
    void* threads[] = {CreateSuspended(Record, first), CreateSuspended(Record, second)};
    pthread_resume_all_np();
    for (void* resumed : threads) Require(Join(resumed) == Finished);
    Require(first.ran.load() == 1 && second.ran.load() == 1);
}

static void CheckCancel() {
    Started state, all;
    void* thread = CreateSuspended(CancelAfterResume, state);
    Require(scePthreadCancel(thread) == 0 && scePthreadResume(thread) == 0);
    Require(Join(thread) == Canceled && state.ran.load() == 1 && state.returned.load() == 0);
    Require(scePthreadCreate(&thread, nullptr, CancelInResumeAll, &all, "resume_all") == 0);
    Require(Join(thread) == Canceled && all.ran.load() == 1 && all.returned.load() == 0);
}

static void CheckRaiseWaitsForResume() {
    Require(sceKernelInstallExceptionHandler(UserSignal, Handler) == 0);
    Started state;
    void* thread = CreateSuspended(RecordAfterRaise, state);
    Require(sceKernelRaiseException(thread, UserSignal) == 0);
    Require(sceKernelRaiseException(thread, UserSignal) == 0);
    Require(sceKernelUsleep(SuspendedMicroseconds) == 0 && raised.load() == 0);
    Require(scePthreadResume(thread) == 0 && Join(thread) == Finished);
    Require(raised.load() == 1 && raisedOn.load() == thread && state.ran.load() == 1);
    Require(sceKernelRemoveExceptionHandler(UserSignal) == 0);
}

extern "C" [[noreturn]] void _start(void*) {
    CheckResume();
    CheckCancel();
    CheckRaiseWaitsForResume();
    exit(0);
}
