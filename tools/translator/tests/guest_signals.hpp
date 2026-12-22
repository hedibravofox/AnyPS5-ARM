#ifndef TOOLS_TRANSLATOR_TESTS_GUEST_SIGNALS_HPP
#define TOOLS_TRANSLATOR_TESTS_GUEST_SIGNALS_HPP

#include <stddef.h>
#include <stdint.h>

struct GuestSignalSet {
    uint32_t bits[4];
};

struct GuestSigaction {
    uintptr_t handler;
    int flags;
    GuestSignalSet mask;
};

struct UserMcontext {
    uint64_t onstack, rdi, rsi, rdx, rcx, r8, r9, rax, rbx, rbp, r10, r11, r12, r13, r14, r15;
    uint32_t trapno;
    uint16_t fs, gs;
    uint64_t addr;
    uint32_t flags;
    uint16_t es, ds;
    uint64_t err, rip, cs, rflags, rsp, ss, len, fpformat, ownedfp, lbrfrom, lbrto, aux1, aux2;
    uint64_t fpstate[104];
    uint64_t fsbase, gsbase, spare[6];
};

struct alignas(16) UserUcontext {
    uint32_t sigmask[4];
    int32_t reserved[12];
    UserMcontext mcontext;
    UserUcontext* link;
    void* stackPointer;
    uint64_t stackSize;
    int32_t stackFlags, stackAlign, flags, spare[4], tail[3];
};

static_assert(sizeof(GuestSigaction) == 32 && sizeof(UserMcontext) == 0x480 && sizeof(UserUcontext) == 0x500);

extern "C" {

int puts(const char* text);
[[noreturn]] void exit(int code);
void* memcpy(void* destination, const void* source, size_t bytes);
int memcmp(const void* left, const void* right, size_t bytes);
int* __error();

int sigaction(int signal, const GuestSigaction* action, GuestSigaction* previous);
int sigprocmask(int how, const void* set, void* previous);
int _sigprocmask(int how, const GuestSignalSet* set, GuestSignalSet* previous);
int raise(int signal);
int sigemptyset(GuestSignalSet* set);
int sigfillset(GuestSignalSet* set);
int sigaddset(GuestSignalSet* set, int signal);
int sigdelset(GuestSignalSet* set, int signal);
int sigismember(const GuestSignalSet* set, int signal);
int signalcontext(UserUcontext* context, int signal, void (*handler)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t));

[[gnu::returns_twice]] int setjmp(uint64_t* buffer);
[[noreturn]] void longjmp(uint64_t* buffer, int value);
[[gnu::returns_twice]] int _setjmp(uint64_t* buffer);
[[noreturn]] void _longjmp(uint64_t* buffer, int value);
[[gnu::returns_twice]] int sigsetjmp(uint64_t* buffer, int saveMask);
[[noreturn]] void siglongjmp(uint64_t* buffer, int value);
[[gnu::returns_twice]] int getcontext(UserUcontext* context);
int setcontext(const UserUcontext* context);

void* mmap(void* address, size_t length, int protection, int flags, int descriptor, int64_t offset);
int mprotect(void* address, size_t length, int protection);
int munmap(void* address, size_t length);
int scePthreadCreate(void** thread, void* const* attributes, void* (*entry)(void*), void* argument, const char* name);
int scePthreadJoin(void* thread, void** result);
void* scePthreadSelf();
void scePthreadYield();
int sceKernelUsleep(uint32_t microseconds);
uint64_t sceKernelGetProcessTime();
int sceKernelInstallExceptionHandler(int signal, void (*handler)(int, void*));
int sceKernelRemoveExceptionHandler(int signal);
int sceKernelRaiseException(void* thread, int signal);
int sceKernelCreateSema(void** semaphore, const char* name, uint32_t attributes, int initial, int maximum, void* options);
int sceKernelDeleteSema(void* semaphore);
int sceKernelSignalSema(void* semaphore, int count);
int sceKernelWaitSema(void* semaphore, int count, uint32_t* microseconds);
int sceKernelSyncOnAddressWait(uint32_t* address, uint32_t expected, uint32_t* microseconds, const char* name);
int sceKernelSyncOnAddressWake(uint32_t* address, uint32_t count);
int scePthreadMutexInit(void** mutex, void* const* attributes, const char* name);
int scePthreadMutexDestroy(void** mutex);
int scePthreadMutexLock(void** mutex);
int scePthreadMutexTimedlock(void** mutex, uint32_t microseconds);
int scePthreadMutexUnlock(void** mutex);
int scePthreadRwlockInit(void** lock, void* const* attributes, const char* name);
int scePthreadRwlockDestroy(void** lock);
int scePthreadRwlockWrlock(void** lock);
int scePthreadRwlockUnlock(void** lock);

}

template<typename Value>
class Atomic {
public:
    constexpr Atomic(Value initial = {}) : value(initial) {}
    Value load() const { return __atomic_load_n(&value, __ATOMIC_SEQ_CST); }
    void store(Value next) { __atomic_store_n(&value, next, __ATOMIC_SEQ_CST); }
    Value fetch_add(Value amount) { return __atomic_fetch_add(&value, amount, __ATOMIC_SEQ_CST); }

private:
    Value value;
};

[[noreturn]] inline void Failed(int line) {
    char text[] = "line 0000";
    for (int index = 8; index > 4; --index, line /= 10) text[index] = static_cast<char>('0' + line % 10);
    puts(text);
    exit(1);
}

inline void Require(bool value, int line = __builtin_LINE()) {
    if (!value) Failed(line);
}

template<typename Call>
void OnOtherThread(Call call, int line = __builtin_LINE()) {
    void* thread = nullptr;
    Require(scePthreadCreate(&thread, nullptr, [](void* argument) -> void* {
        (*static_cast<Call*>(argument))();
        return nullptr;
    }, &call, "other") == 0, line);
    Require(scePthreadJoin(thread, nullptr) == 0, line);
}

#endif
