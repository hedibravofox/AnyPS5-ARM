#include "prx/libkernel/include/Api.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestStacks.hpp"
#include "prx/libc/include/general/AsmMacros.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libkernel/System/include/UserContext.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <pthread.h>
#include <sys/mman.h>
#include <vector>

namespace {

struct GuestContext {
    std::uint64_t gpr[16];
    std::uint64_t rip;
    std::uint64_t rflags;
    alignas(16) std::uint8_t fxsave[512];
};

static_assert(offsetof(GuestContext, rip) == 128 && offsetof(GuestContext, fxsave) == 144 && sizeof(GuestContext) == 656);

enum GuestRegister : unsigned { Rax, Rcx, Rdx, Rbx, Rsp, Rbp, Rsi, Rdi, R8, R9, R10, R11, R12, R13, R14, R15 };

struct ContextRuntime {
    bool (*capture)(GuestContext*);
    void (*resume)(const GuestContext*);
    void (*start)(const GuestContext*);
    int (*codeKind)(std::uint64_t);
    void (*fiberStart)(void**, std::uint64_t);
    void (*fiberResume)(void*);
};

const ContextRuntime* Runtime() {
    static const ContextRuntime* runtime = [] () -> const ContextRuntime* {
        static ContextRuntime found {
            reinterpret_cast<bool (*)(GuestContext*)>(dlsym(RTLD_DEFAULT, "aps5_guest_context_capture")),
            reinterpret_cast<void (*)(const GuestContext*)>(dlsym(RTLD_DEFAULT, "aps5_guest_context_resume")),
            reinterpret_cast<void (*)(const GuestContext*)>(dlsym(RTLD_DEFAULT, "aps5_guest_context_start")),
            reinterpret_cast<int (*)(std::uint64_t)>(dlsym(RTLD_DEFAULT, "aps5_guest_code_kind")),
            reinterpret_cast<void (*)(void**, std::uint64_t)>(dlsym(RTLD_DEFAULT, "aps5_guest_fiber_start")),
            reinterpret_cast<void (*)(void*)>(dlsym(RTLD_DEFAULT, "aps5_guest_fiber_resume")),
        };
        if (found.capture == nullptr || found.resume == nullptr || found.start == nullptr || found.codeKind == nullptr || found.fiberStart == nullptr || found.fiberResume == nullptr) return nullptr;
        return &found;
    }();
    return runtime;
}

constexpr int GuestEfault = 14;
constexpr int GuestEinval = 22;
constexpr int GuestSigBlock = 1;
constexpr int GuestSigSetmask = 3;
constexpr std::uint64_t CarryFlag = 0x1;
constexpr std::uint32_t McontextFlagMask = 0x7;
constexpr std::uint64_t UserCodeSelector = 0x43;
constexpr std::uint64_t UserDataSelector = 0x3b;
constexpr std::uint32_t McontextHasFpxstate = 0x4;
constexpr std::uint64_t UserChangeableFlags = 0x254dd5;
constexpr std::uint64_t UserPrivilegeLevel = 3;
constexpr std::uint16_t InitialFpuControlWord = 0x37f;
constexpr std::uint32_t InitialMxcsr = 0x1f80;
constexpr std::size_t FxsaveMxcsr = 24;
constexpr std::size_t FxsaveMxcsrMask = 28;
constexpr std::uint32_t DefaultMxcsrMask = 0xffbf;
constexpr std::uint32_t DefinedMxcsrBits = 0xffff;
constexpr int GuestInsideFunction = 2;
constexpr std::size_t HostStackBytes = 8u << 20;
constexpr std::size_t SwitchFrameBytes = 160;

int Fail(int error) {
    *__error_nid_postfix() = error;
    return -1;
}

struct Coroutine {
    std::uintptr_t low = 0;
    std::uintptr_t high = 0;
    void* hostStack = nullptr;
    void* hostSp = nullptr;
    void* guestState = nullptr;
    pthread_t thread {};
    bool finished = false;
    GuestContext pending {};

    bool Contains(std::uintptr_t rsp) const { return !finished && rsp > low && rsp <= high; }
    bool Within(std::uintptr_t begin, std::uintptr_t end) const { return !finished && high > begin && high <= end && (low >= begin || low == 0); }
    bool Overlaps(std::uintptr_t begin, std::uintptr_t end) const { return !finished && (low == 0 ? Within(begin, end) : low < end && begin < high); }
};

std::mutex coroutinesLock;
std::vector<Coroutine*> coroutines;
thread_local Coroutine rootCoroutine;
thread_local Coroutine* currentCoroutine = nullptr;

Coroutine* Current() {
    if (currentCoroutine == nullptr) {
        rootCoroutine.thread = pthread_self();
        using ThreadStack = void (*)(std::size_t, std::uintptr_t*, std::size_t*);
        static const auto threadStack = reinterpret_cast<ThreadStack>(dlsym(RTLD_DEFAULT, "aps5_guest_thread_stack"));
        if (threadStack != nullptr) {
            std::size_t bytes = 0;
            threadStack(0, &rootCoroutine.low, &bytes);
            rootCoroutine.high = rootCoroutine.low + bytes;
        }
        currentCoroutine = &rootCoroutine;
    }
    return currentCoroutine;
}

Coroutine* Innermost(std::uintptr_t rsp) {
    Current();
    Coroutine* found = rootCoroutine.Contains(rsp) ? &rootCoroutine : nullptr;
    for (auto* coroutine : coroutines) {
        if (pthread_equal(coroutine->thread, pthread_self()) && coroutine->Contains(rsp) && (found == nullptr || coroutine->high < found->high)) found = coroutine;
    }
    return found;
}

void FinishWithin(std::uintptr_t low, std::uintptr_t high, const Coroutine* kept) {
    for (auto* coroutine : coroutines) {
        if (coroutine != kept && pthread_equal(coroutine->thread, pthread_self()) && coroutine->Within(low, high)) coroutine->finished = true;
    }
}

Coroutine* Owner(std::uintptr_t rsp) {
    std::lock_guard<std::mutex> guard(coroutinesLock);
    auto* owner = Innermost(rsp);
    if (owner == nullptr) {
        for (const auto* coroutine : coroutines) {
            if (coroutine->low != 0 && coroutine->Contains(rsp)) NotImplemented_nid_no_patch("setcontext: a context on a stack that another thread's context started");
        }
        return &rootCoroutine;
    }
    if (owner->low != 0) FinishWithin(owner->low, rsp, owner);
    return owner;
}

}

extern "C" {

void Aps5ContextSwitch_nid_no_patch(void** saveSp, void* nextSp);
void Aps5ContextTrampoline_nid_no_patch();

[[noreturn]] void Aps5ContextMain_nid_no_patch(void* started) {
    auto* coroutine = static_cast<Coroutine*>(started);
    const auto* runtime = Runtime();
    runtime->fiberStart(&coroutine->guestState, coroutine->pending.gpr[Rsp]);
    runtime->start(&coroutine->pending);
    NotImplemented_nid_no_patch("setcontext: the guest runtime returned from a started context");
}

}

asm(".text\n"
    ".p2align 2\n"
    APS5_ASM_FUNCTION("Aps5ContextSwitch_nid_no_patch")
    "    sub sp, sp, #160\n"
    "    stp x19, x20, [sp, #0]\n"
    "    stp x21, x22, [sp, #16]\n"
    "    stp x23, x24, [sp, #32]\n"
    "    stp x25, x26, [sp, #48]\n"
    "    stp x27, x28, [sp, #64]\n"
    "    stp x29, x30, [sp, #80]\n"
    "    stp d8, d9, [sp, #96]\n"
    "    stp d10, d11, [sp, #112]\n"
    "    stp d12, d13, [sp, #128]\n"
    "    stp d14, d15, [sp, #144]\n"
    "    mov x9, sp\n"
    "    str x9, [x0]\n"
    "    mov sp, x1\n"
    "    ldp x19, x20, [sp, #0]\n"
    "    ldp x21, x22, [sp, #16]\n"
    "    ldp x23, x24, [sp, #32]\n"
    "    ldp x25, x26, [sp, #48]\n"
    "    ldp x27, x28, [sp, #64]\n"
    "    ldp x29, x30, [sp, #80]\n"
    "    ldp d8, d9, [sp, #96]\n"
    "    ldp d10, d11, [sp, #112]\n"
    "    ldp d12, d13, [sp, #128]\n"
    "    ldp d14, d15, [sp, #144]\n"
    "    add sp, sp, #160\n"
    "    ret\n"
    ".p2align 2\n"
    APS5_ASM_FUNCTION("Aps5ContextTrampoline_nid_no_patch")
    "    mov x0, x19\n"
    "    stp xzr, xzr, [sp, #-16]!\n"
    "    mov x29, sp\n"
    "    bl " APS5_ASM_SYMBOL("Aps5ContextMain_nid_no_patch") "\n"
    "    brk #1\n");

namespace {

void* InitialFrame(Coroutine* coroutine) {
    auto top = (reinterpret_cast<std::uintptr_t>(coroutine->hostStack) + HostStackBytes) & ~std::uintptr_t(15);
    auto* frame = reinterpret_cast<std::uint64_t*>(top - SwitchFrameBytes);
    std::memset(frame, 0, SwitchFrameBytes);
    frame[0] = reinterpret_cast<std::uint64_t>(coroutine);
    frame[11] = reinterpret_cast<std::uint64_t>(&Aps5ContextTrampoline_nid_no_patch);
    return frame;
}

Coroutine* StartCoroutine(const GuestContext& target, const UserUcontext& context) {
    const auto rsp = target.gpr[Rsp];
    auto low = reinterpret_cast<std::uintptr_t>(context.stackPointer);
    auto high = low + context.stackSize;
    std::lock_guard<std::mutex> guard(coroutinesLock);
    if (low == 0 || context.stackSize == 0) {
        const auto* enclosing = Innermost(rsp);
        low = enclosing != nullptr ? enclosing->low : 0;
        high = rsp;
        FinishWithin(low != 0 ? low : rsp - 1, high, nullptr);
    } else {
        if (rsp <= low || rsp > high) NotImplemented_nid_no_patch("setcontext: a context that starts a function with its rsp outside its uc_stack");
        for (auto* existing : coroutines) {
            if (!existing->Overlaps(low, high)) continue;
            if (existing == currentCoroutine) NotImplemented_nid_no_patch("setcontext: starting a context on the stack the caller runs on");
            if (!pthread_equal(existing->thread, pthread_self())) NotImplemented_nid_no_patch("setcontext: starting a context on a stack that another thread's context started");
            existing->finished = true;
        }
    }
    Coroutine* coroutine = nullptr;
    for (auto* existing : coroutines) {
        if (existing->finished && existing != currentCoroutine && pthread_equal(existing->thread, pthread_self())) coroutine = existing;
    }
    if (coroutine == nullptr) {
        coroutine = new Coroutine();
        void* stack = mmap(nullptr, HostStackBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (stack == MAP_FAILED) NotImplemented_nid_no_patch("setcontext: no memory for a host stack");
        coroutine->hostStack = stack;
        coroutines.push_back(coroutine);
    }
    coroutine->finished = false;
    coroutine->low = low;
    coroutine->high = high;
    coroutine->thread = pthread_self();
    coroutine->pending = target;
    coroutine->hostSp = InitialFrame(coroutine);
    return coroutine;
}

[[noreturn]] void Transfer(const GuestContext& target, const UserUcontext& context);

void JumpToContext(const GuestContext* target) {
    const auto* current = Current();
    {
        std::lock_guard<std::mutex> guard(coroutinesLock);
        const auto* owner = Innermost(target->gpr[Rsp]);
        if (owner == nullptr || owner == current) return;
    }
    Transfer(*target, UserUcontext {});
}

void HandleJumps() {
    using Handle = void (*)(void (*)(const GuestContext*));
    static const auto handle = reinterpret_cast<Handle>(dlsym(RTLD_DEFAULT, "aps5_guest_context_jump_handler"));
    if (handle != nullptr) handle(&JumpToContext);
}

[[noreturn]] void Transfer(const GuestContext& target, const UserUcontext& context) {
    const auto* runtime = Runtime();
    auto* current = Current();
    const int kind = runtime->codeKind(target.rip);
    Coroutine* next = nullptr;
    if (kind == GuestInsideFunction) {
        next = Owner(target.gpr[Rsp]);
        next->pending = target;
    } else {
        HandleJumps();
        next = StartCoroutine(target, context);
    }
    if (next == current) runtime->resume(&next->pending);
    currentCoroutine = next;
    Aps5ContextSwitch_nid_no_patch(&current->hostSp, next->hostSp);
    auto* resumed = Current();
    runtime->fiberResume(resumed->guestState);
    runtime->resume(&resumed->pending);
    NotImplemented_nid_no_patch("setcontext: the guest runtime returned from a context resume");
}

void ToGuest(const UserMcontext& machine, GuestContext& target) {
    target.gpr[Rax] = machine.rax;
    target.gpr[Rcx] = machine.rcx;
    target.gpr[Rdx] = machine.rdx;
    target.gpr[Rbx] = machine.rbx;
    target.gpr[Rsp] = machine.rsp;
    target.gpr[Rbp] = machine.rbp;
    target.gpr[Rsi] = machine.rsi;
    target.gpr[Rdi] = machine.rdi;
    target.gpr[R8] = machine.r8;
    target.gpr[R9] = machine.r9;
    target.gpr[R10] = machine.r10;
    target.gpr[R11] = machine.r11;
    target.gpr[R12] = machine.r12;
    target.gpr[R13] = machine.r13;
    target.gpr[R14] = machine.r14;
    target.gpr[R15] = machine.r15;
    target.rip = machine.rip;
    target.rflags = machine.rflags;
    std::memcpy(target.fxsave, machine.fpstate, sizeof(target.fxsave));
    std::uint32_t mxcsr = 0;
    std::memcpy(&mxcsr, target.fxsave + FxsaveMxcsr, sizeof(mxcsr));
    mxcsr &= DefinedMxcsrBits;
    std::memcpy(target.fxsave + FxsaveMxcsr, &mxcsr, sizeof(mxcsr));
}

int Capture(UserUcontext* context) {
    const auto* runtime = Runtime();
    GuestContext captured {};
    if (runtime == nullptr || !runtime->capture(&captured)) NotImplemented_nid_no_patch("getcontext: a caller that is not translated guest code");
    UserUcontext saved {};
    sigprocmask_nid_postfix(GuestSigBlock, nullptr, saved.sigmask);
    auto& machine = saved.mcontext;
    machine.rdi = captured.gpr[Rdi];
    machine.rsi = captured.gpr[Rsi];
    machine.rcx = captured.gpr[Rcx];
    machine.r8 = captured.gpr[R8];
    machine.r9 = captured.gpr[R9];
    machine.rbx = captured.gpr[Rbx];
    machine.rbp = captured.gpr[Rbp];
    machine.r10 = captured.gpr[R10];
    machine.r11 = captured.gpr[R11];
    machine.r12 = captured.gpr[R12];
    machine.r13 = captured.gpr[R13];
    machine.r14 = captured.gpr[R14];
    machine.r15 = captured.gpr[R15];
    machine.rip = captured.rip;
    machine.cs = UserCodeSelector;
    machine.rflags = captured.rflags & ~CarryFlag;
    machine.rsp = captured.gpr[Rsp];
    machine.ss = UserDataSelector;
    machine.len = sizeof(UserMcontext);
    machine.fpformat = FpFormatXmm;
    machine.ownedfp = FpOwnedFpu;
    std::memcpy(machine.fpstate, captured.fxsave, sizeof(captured.fxsave));
    if (!GuestCopyOut_nid_no_patch(context, &saved, offsetof(UserUcontext, link))) return Fail(GuestEfault);
    return 0;
}

}

extern "C" {

int APS5_VABI getcontext_nid_postfix(UserUcontext* context) {
    if (context == nullptr) return Fail(GuestEinval);
    return Capture(context);
}

int APS5_VABI setcontext_nid_postfix(const UserUcontext* context) {
    if (context == nullptr) return Fail(GuestEinval);
    if (Runtime() == nullptr) NotImplemented_nid_no_patch("setcontext: a caller that is not translated guest code");
    UserUcontext local {};
    if (!GuestCopyIn_nid_no_patch(&local, context, sizeof(local))) return Fail(GuestEfault);
    const auto& machine = local.mcontext;
    if (machine.len != sizeof(UserMcontext) || (machine.flags & ~McontextFlagMask) != 0) return Fail(GuestEinval);
    GuestContext target {};
    ToGuest(machine, target);
    sigprocmask_nid_postfix(GuestSigSetmask, local.sigmask, nullptr);
    Transfer(target, local);
}

int APS5_VABI swapcontext_nid_postfix(UserUcontext* saved, const UserUcontext* next) {
    if (saved == nullptr || next == nullptr) return Fail(GuestEinval);
    if (const int error = Capture(saved)) return error;
    return setcontext_nid_postfix(next);
}

int SigreturnContext_nid_no_patch(const UserUcontext* context) {
    if (context == nullptr) return Fail(GuestEfault);
    const auto* runtime = Runtime();
    GuestContext current {};
    if (runtime == nullptr || !runtime->capture(&current)) NotImplemented_nid_no_patch("sigreturn: a caller that is not translated guest code");
    UserUcontext local {};
    if (!GuestCopyIn_nid_no_patch(&local, context, sizeof(local))) return Fail(GuestEfault);
    const auto& machine = local.mcontext;
    if ((machine.flags & ~McontextFlagMask) != 0) return Fail(GuestEinval);
    if (((machine.rflags ^ current.rflags) & ~UserChangeableFlags) != 0) return Fail(GuestEinval);
    if ((machine.cs & 3) != UserPrivilegeLevel) NotImplemented_nid_no_patch("sigreturn: a %cs that is not a user selector, for which FreeBSD raises SIGBUS");
    if ((machine.flags & McontextHasFpxstate) != 0) NotImplemented_nid_no_patch("sigreturn: an extended FPU state (_MC_HASFPXSTATE)");
    GuestContext target {};
    ToGuest(machine, target);
    std::uint32_t mxcsrMask = 0;
    std::memcpy(&mxcsrMask, current.fxsave + FxsaveMxcsrMask, sizeof(mxcsrMask));
    if (mxcsrMask == 0) mxcsrMask = DefaultMxcsrMask;
    std::uint32_t mxcsr = InitialMxcsr;
    if (machine.fpformat == FpFormatNodev) {
        std::memcpy(target.fxsave, current.fxsave, sizeof(target.fxsave));
        std::memcpy(&mxcsr, target.fxsave + FxsaveMxcsr, sizeof(mxcsr));
    } else if (machine.fpformat != FpFormatXmm) {
        return Fail(GuestEinval);
    } else if (machine.ownedfp == FpOwnedNone) {
        std::memset(target.fxsave, 0, sizeof(target.fxsave));
        std::memcpy(target.fxsave, &InitialFpuControlWord, sizeof(InitialFpuControlWord));
    } else if (machine.ownedfp == FpOwnedFpu || machine.ownedfp == FpOwnedPcb) {
        std::memcpy(&mxcsr, target.fxsave + FxsaveMxcsr, sizeof(mxcsr));
    } else {
        return Fail(GuestEinval);
    }
    mxcsr &= mxcsrMask;
    std::memcpy(target.fxsave + FxsaveMxcsr, &mxcsr, sizeof(mxcsr));
    sigprocmask_nid_postfix(GuestSigSetmask, local.sigmask, nullptr);
    Transfer(target, local);
}

}
