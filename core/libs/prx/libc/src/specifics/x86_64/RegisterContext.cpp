#include <cstdint>
#include <cstdlib>

extern "C" void LibcCaptureRegisters(std::uintptr_t*);
extern "C" [[noreturn]] void LibcRestoreRegisters(const std::uintptr_t*);

#if (defined(__linux__) || defined(__APPLE__)) && defined(__x86_64__)
asm(
".text\n"
#ifdef __APPLE__
".private_extern _LibcCaptureRegisters\n"
"_LibcCaptureRegisters:\n"
#else
".hidden LibcCaptureRegisters\n"
".type LibcCaptureRegisters,@function\n"
"LibcCaptureRegisters:\n"
#endif
"movq %rax,0(%rdi)\nmovq %rdx,8(%rdi)\nmovq %rcx,16(%rdi)\nmovq %rbx,24(%rdi)\n"
"movq %rsi,32(%rdi)\nmovq %rdi,40(%rdi)\nmovq %rbp,48(%rdi)\n"
"leaq 8(%rsp),%rax\nmovq %rax,56(%rdi)\n"
"movq %r8,64(%rdi)\nmovq %r9,72(%rdi)\nmovq %r10,80(%rdi)\nmovq %r11,88(%rdi)\n"
"movq %r12,96(%rdi)\nmovq %r13,104(%rdi)\nmovq %r14,112(%rdi)\nmovq %r15,120(%rdi)\n"
"movq (%rsp),%rax\nmovq %rax,128(%rdi)\nret\n"
#ifdef __APPLE__
".private_extern _LibcRestoreRegisters\n"
"_LibcRestoreRegisters:\n"
#else
".size LibcCaptureRegisters,.-LibcCaptureRegisters\n"
".hidden LibcRestoreRegisters\n.type LibcRestoreRegisters,@function\n"
"LibcRestoreRegisters:\n"
#endif
"movq %rdi,%r10\nmovq 128(%r10),%r11\n"
"movq 0(%r10),%rax\nmovq 8(%r10),%rdx\nmovq 16(%r10),%rcx\nmovq 24(%r10),%rbx\n"
"movq 32(%r10),%rsi\nmovq 40(%r10),%rdi\nmovq 48(%r10),%rbp\n"
"movq 64(%r10),%r8\nmovq 72(%r10),%r9\nmovq 96(%r10),%r12\n"
"movq 104(%r10),%r13\nmovq 112(%r10),%r14\nmovq 120(%r10),%r15\nmovq 56(%r10),%rsp\njmp *%r11\n"
#ifndef __APPLE__
".size LibcRestoreRegisters,.-LibcRestoreRegisters\n"
#endif
);
#elif defined(__APPLE__) && defined(__x86_64__)
// The Linux sequence with Mach-O symbol spelling.
asm(
".text\n"
".private_extern _LibcCaptureRegisters\n"
"_LibcCaptureRegisters:\n"
"movq %rax,0(%rdi)\nmovq %rdx,8(%rdi)\nmovq %rcx,16(%rdi)\nmovq %rbx,24(%rdi)\n"
"movq %rsi,32(%rdi)\nmovq %rdi,40(%rdi)\nmovq %rbp,48(%rdi)\n"
"leaq 8(%rsp),%rax\nmovq %rax,56(%rdi)\n"
"movq %r8,64(%rdi)\nmovq %r9,72(%rdi)\nmovq %r10,80(%rdi)\nmovq %r11,88(%rdi)\n"
"movq %r12,96(%rdi)\nmovq %r13,104(%rdi)\nmovq %r14,112(%rdi)\nmovq %r15,120(%rdi)\n"
"movq (%rsp),%rax\nmovq %rax,128(%rdi)\nret\n"
".private_extern _LibcRestoreRegisters\n"
"_LibcRestoreRegisters:\n"
"movq %rdi,%r10\nmovq 128(%r10),%r11\n"
"movq 0(%r10),%rax\nmovq 8(%r10),%rdx\nmovq 16(%r10),%rcx\nmovq 24(%r10),%rbx\n"
"movq 32(%r10),%rsi\nmovq 40(%r10),%rdi\nmovq 48(%r10),%rbp\nmovq 56(%r10),%rsp\n"
"movq 64(%r10),%r8\nmovq 72(%r10),%r9\nmovq 96(%r10),%r12\n"
"movq 104(%r10),%r13\nmovq 112(%r10),%r14\nmovq 120(%r10),%r15\njmp *%r11\n"
);
#elif defined(__APPLE__) && defined(__aarch64__)
#include <dlfcn.h>

extern "C" bool LibcCaptureGuestCaller(std::uintptr_t* registers) {
    using Capture = bool (*)(std::uint64_t*);
    static const auto capture = reinterpret_cast<Capture>(dlsym(RTLD_DEFAULT, "aps5_guest_unwind_capture"));
    return capture != nullptr && capture(reinterpret_cast<std::uint64_t*>(registers));
}

extern "C" bool LibcStepGuestHostFrame(std::uintptr_t* registers) {
    using Step = bool (*)(std::uint64_t*);
    static const auto step = reinterpret_cast<Step>(dlsym(RTLD_DEFAULT, "aps5_guest_unwind_host_frame"));
    return step == nullptr || step(reinterpret_cast<std::uint64_t*>(registers));
}

void LibcCaptureRegisters(std::uintptr_t*) { std::abort(); }

[[noreturn]] void LibcRestoreRegisters(const std::uintptr_t* registers) {
    using Resume = void (*)(const std::uint64_t*);
    static const auto resume = reinterpret_cast<Resume>(dlsym(RTLD_DEFAULT, "aps5_guest_unwind_resume"));
    if (resume != nullptr) resume(reinterpret_cast<const std::uint64_t*>(registers));
    std::abort();
}
#else
void LibcCaptureRegisters(std::uintptr_t*) { std::abort(); }
[[noreturn]] void LibcRestoreRegisters(const std::uintptr_t*) { std::abort(); }
#endif
