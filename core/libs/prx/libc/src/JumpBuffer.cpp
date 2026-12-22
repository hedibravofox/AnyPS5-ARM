#include "prx/libc/include/JumpBuffer.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/general/AsmMacros.hpp"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#if defined(__aarch64__)
#include <dlfcn.h>
#endif

namespace JumpBuffer {
namespace {

constexpr std::size_t MaskOffset = 72;
constexpr std::size_t MaskSavedOffset = 88;
constexpr int SigBlock = 1;
constexpr int SigSetmask = 3;

std::atomic<Sigprocmask> guestSigprocmask{nullptr};

}

extern "C" {

void GuestSigprocmaskRegister_nid_no_patch(Sigprocmask sigprocmask) {
    guestSigprocmask.store(sigprocmask);
}

void APS5_VABI JumpBufferSaveMask_nid_no_patch(unsigned char* buffer) {
    const auto sigprocmask = guestSigprocmask.load();
    const std::int32_t saved = sigprocmask != nullptr && sigprocmask(SigBlock, nullptr, buffer + MaskOffset) == 0;
    std::memcpy(buffer + MaskSavedOffset, &saved, sizeof(saved));
}

void APS5_VABI JumpBufferRestoreMask_nid_no_patch(const unsigned char* buffer) {
    std::int32_t saved = 0;
    std::memcpy(&saved, buffer + MaskSavedOffset, sizeof(saved));
    const auto sigprocmask = guestSigprocmask.load();
    if (saved != 0 && sigprocmask != nullptr) sigprocmask(SigSetmask, buffer + MaskOffset, nullptr);
}

}

}

// setjmp/longjmp must capture the guest's own frame, so they are written directly in assembly with
// the guest (System V) calling convention. The saved state fits the guest's 96-byte jmp_buf:
// return address, rbx, rsp, rbp, r12-r15, MXCSR, the x87 control word and, as FreeBSD's do, the
// signal mask at 72 with the flag sigsetjmp keeps at 88, once libkernel has registered sigprocmask.

#if defined(__aarch64__)
namespace JumpBuffer {
namespace {

constexpr unsigned CapturedRax = 0, CapturedRbx = 3, CapturedRbp = 6, CapturedRsp = 7, CapturedR12 = 12, CapturedReturn = 16, CapturedCount = 17;
constexpr std::size_t FcwOffset = 64;
constexpr std::size_t MxcsrOffset = 68;
constexpr std::uint32_t MxcsrFlags = 63;

template <typename Function> Function RuntimeFunction(const char* name) {
    return reinterpret_cast<Function>(dlsym(RTLD_DEFAULT, name));
}

struct GuestRuntime {
    bool (*capture)(std::uint64_t*);
    void (*resume)(const std::uint64_t*);
    void (*fpControl)(std::uint32_t*, std::uint16_t*);
    void (*setFpControl)(std::uint32_t, std::uint16_t);
};

const GuestRuntime* Runtime() {
    static const GuestRuntime runtime{RuntimeFunction<bool (*)(std::uint64_t*)>("aps5_guest_unwind_capture"),
                                      RuntimeFunction<void (*)(const std::uint64_t*)>("aps5_guest_unwind_resume"),
                                      RuntimeFunction<void (*)(std::uint32_t*, std::uint16_t*)>("aps5_guest_fp_control"),
                                      RuntimeFunction<void (*)(std::uint32_t, std::uint16_t)>("aps5_guest_set_fp_control")};
    if (runtime.capture == nullptr || runtime.resume == nullptr || runtime.fpControl == nullptr || runtime.setFpControl == nullptr) return nullptr;
    return &runtime;
}

void Store(unsigned char* buffer, const GuestJumpState& state) {
    const std::uint64_t saved[8] = {state.returnAddress, state.rbx, state.rsp, state.rbp, state.r12, state.r13, state.r14, state.r15};
    std::memcpy(buffer, saved, sizeof(saved));
    std::memcpy(buffer + FcwOffset, &state.fcw, sizeof(state.fcw));
    std::memcpy(buffer + MxcsrOffset, &state.mxcsr, sizeof(state.mxcsr));
}

GuestJumpState Load(const unsigned char* buffer) {
    std::uint64_t saved[8] = {};
    std::memcpy(saved, buffer, sizeof(saved));
    GuestJumpState state{saved[0], saved[1], saved[2], saved[3], saved[4], saved[5], saved[6], saved[7], 0, 0};
    std::memcpy(&state.fcw, buffer + FcwOffset, sizeof(state.fcw));
    std::memcpy(&state.mxcsr, buffer + MxcsrOffset, sizeof(state.mxcsr));
    return state;
}

}

extern "C" {

bool GuestJumpCapture_nid_no_patch(GuestJumpState* state) {
    const auto* runtime = Runtime();
    std::uint64_t captured[CapturedCount] = {};
    if (runtime == nullptr || !runtime->capture(captured)) return false;
    *state = {captured[CapturedReturn], captured[CapturedRbx], captured[CapturedRsp], captured[CapturedRbp],
              captured[CapturedR12], captured[CapturedR12 + 1], captured[CapturedR12 + 2], captured[CapturedR12 + 3], 0, 0};
    runtime->fpControl(&state->mxcsr, &state->fcw);
    return true;
}

void GuestJumpResume_nid_no_patch(const GuestJumpState* state, int value) {
    const auto* runtime = Runtime();
    std::uint64_t captured[CapturedCount] = {};
    if (runtime == nullptr || !runtime->capture(captured)) return;
    captured[CapturedReturn] = state->returnAddress;
    captured[CapturedRbx] = state->rbx;
    captured[CapturedRsp] = state->rsp;
    captured[CapturedRbp] = state->rbp;
    captured[CapturedR12] = state->r12;
    captured[CapturedR12 + 1] = state->r13;
    captured[CapturedR12 + 2] = state->r14;
    captured[CapturedR12 + 3] = state->r15;
    captured[CapturedRax] = static_cast<std::uint32_t>(value == 0 ? 1 : value);
    runtime->setFpControl(state->mxcsr, state->fcw);
    runtime->resume(captured);
}

}

}

extern "C" {

int APS5_VABI setjmp_nid_postfix(std::uint64_t* buffer) {
    auto* bytes = reinterpret_cast<unsigned char*>(buffer);
    JumpBuffer::GuestJumpState state{};
    if (!JumpBuffer::GuestJumpCapture_nid_no_patch(&state)) NotImplemented_nid_no_patch(__func__);
    JumpBuffer::Store(bytes, state);
    JumpBuffer::JumpBufferSaveMask_nid_no_patch(bytes);
    return 0;
}

void APS5_VABI longjmp_nid_postfix(std::uint64_t* buffer, int value) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(buffer);
    JumpBuffer::JumpBufferRestoreMask_nid_no_patch(bytes);
    const auto state = JumpBuffer::Load(bytes);
    JumpBuffer::GuestJumpResume_nid_no_patch(&state, value);
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI _setjmp_nid_postfix(std::uint64_t* buffer) {
    auto* bytes = reinterpret_cast<unsigned char*>(buffer);
    const std::int32_t unsaved = 0;
    std::memcpy(bytes + JumpBuffer::MaskSavedOffset, &unsaved, sizeof(unsaved));
    JumpBuffer::GuestJumpState state{};
    if (!JumpBuffer::GuestJumpCapture_nid_no_patch(&state)) NotImplemented_nid_no_patch(__func__);
    JumpBuffer::Store(bytes, state);
    return 0;
}

void APS5_VABI _longjmp_nid_postfix(std::uint64_t* buffer, int value) {
    auto state = JumpBuffer::Load(reinterpret_cast<const unsigned char*>(buffer));
    JumpBuffer::GuestJumpState current{};
    if (JumpBuffer::GuestJumpCapture_nid_no_patch(&current)) {
        state.mxcsr = (state.mxcsr & ~JumpBuffer::MxcsrFlags) | (current.mxcsr & JumpBuffer::MxcsrFlags);
        JumpBuffer::GuestJumpResume_nid_no_patch(&state, value);
    }
    NotImplemented_nid_no_patch(__func__);
}

}
#else
#if defined(__APPLE__)
#define APS5_JUMP_ASM_CALL(name) "    call " APS5_ASM_SYMBOL(name) "\n"
#else
#define APS5_JUMP_ASM_CALL(name) "    call " name "@PLT\n"
#endif

asm(".text\n"
    APS5_ASM_FUNCTION("setjmp_nid_postfix")
    "    push %rdi\n"
    APS5_JUMP_ASM_CALL("JumpBufferSaveMask_nid_no_patch")
    "    pop %rdi\n"
    "    mov (%rsp), %rax\n"
    "    mov %rax, 0(%rdi)\n"
    "    mov %rbx, 8(%rdi)\n"
    "    lea 8(%rsp), %rax\n"
    "    mov %rax, 16(%rdi)\n"
    "    mov %rbp, 24(%rdi)\n"
    "    mov %r12, 32(%rdi)\n"
    "    mov %r13, 40(%rdi)\n"
    "    mov %r14, 48(%rdi)\n"
    "    mov %r15, 56(%rdi)\n"
    "    stmxcsr 68(%rdi)\n"
    "    fnstcw 64(%rdi)\n"
    "    xor %eax, %eax\n"
    "    ret\n"
    APS5_ASM_FUNCTION("longjmp_nid_postfix")
    "    mov %rdi, %rbx\n"
    "    mov %esi, %r12d\n"
    "    and $-16, %rsp\n"
    APS5_JUMP_ASM_CALL("JumpBufferRestoreMask_nid_no_patch")
    "    mov %rbx, %rdi\n"
    "    mov %r12d, %esi\n"
    "    mov %esi, %eax\n"
    "    test %eax, %eax\n"
    "    jnz 1f\n"
    "    inc %eax\n"
    "1:\n"
    "    mov 8(%rdi), %rbx\n"
    "    mov 16(%rdi), %rsp\n"
    "    mov 24(%rdi), %rbp\n"
    "    mov 32(%rdi), %r12\n"
    "    mov 40(%rdi), %r13\n"
    "    mov 48(%rdi), %r14\n"
    "    mov 56(%rdi), %r15\n"
    "    ldmxcsr 68(%rdi)\n"
    "    fldcw 64(%rdi)\n"
    "    jmp *0(%rdi)\n"
    APS5_ASM_FUNCTION("_setjmp_nid_postfix")
    "    movl $0, 88(%rdi)\n"
    "    mov (%rsp), %rax\n"
    "    mov %rax, 0(%rdi)\n"
    "    mov %rbx, 8(%rdi)\n"
    "    lea 8(%rsp), %rax\n"
    "    mov %rax, 16(%rdi)\n"
    "    mov %rbp, 24(%rdi)\n"
    "    mov %r12, 32(%rdi)\n"
    "    mov %r13, 40(%rdi)\n"
    "    mov %r14, 48(%rdi)\n"
    "    mov %r15, 56(%rdi)\n"
    "    stmxcsr 68(%rdi)\n"
    "    fnstcw 64(%rdi)\n"
    "    xor %eax, %eax\n"
    "    ret\n"
    APS5_ASM_FUNCTION("_longjmp_nid_postfix")
    "    sub $8, %rsp\n"
    "    stmxcsr (%rsp)\n"
    "    mov 68(%rdi), %eax\n"
    "    and $-64, %eax\n"
    "    mov (%rsp), %edx\n"
    "    and $63, %edx\n"
    "    or %edx, %eax\n"
    "    mov %eax, (%rsp)\n"
    "    ldmxcsr (%rsp)\n"
    "    mov %esi, %eax\n"
    "    test %eax, %eax\n"
    "    jnz 1f\n"
    "    inc %eax\n"
    "1:\n"
    "    mov 8(%rdi), %rbx\n"
    "    mov 16(%rdi), %rsp\n"
    "    mov 24(%rdi), %rbp\n"
    "    mov 32(%rdi), %r12\n"
    "    mov 40(%rdi), %r13\n"
    "    mov 48(%rdi), %r14\n"
    "    mov 56(%rdi), %r15\n"
    "    fldcw 64(%rdi)\n"
    "    jmp *0(%rdi)\n");
#endif
