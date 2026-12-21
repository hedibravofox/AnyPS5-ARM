#include "Unwind.cpp"
#include "Runtime.cpp"
#include "TypeInfo.cpp"
#include "ExceptionPointer.cpp"
#include "StandardExceptions.cpp"
#include "ArraySupport.cpp"
#include "GuardSupport.cpp"
#include "Personality.cpp"

#include "prx/libc/include/General.hpp"
#include "prx/libc/include/specifics/gcc/SymbolAlias.hpp"

extern "C" [[noreturn]] GCC_HIDDEN_FN void APS5_VABI LibcRuntimeAssertion(const char* file, int line, const char* function, const char* condition) {
    std::fprintf(stderr, "%s:%d: %s: Assertion '%s' failed.\n", file, line, function, condition);
    std::fflush(stderr);
    std::abort();
}

GCC_LOCAL_ALIAS(_ZSt21__glibcxx_assert_failPKciS0_S0_, LibcRuntimeAssertion);
GCC_GLOBAL_ALIAS(__cxa_free_exception, __cxa_free_exception_nid_postfix);
GCC_GLOBAL_ALIAS(_ZSt9terminatev, _ZSt9terminatev_nid_postfix);
GCC_GLOBAL_ALIAS(__cxa_call_terminate, __cxa_call_terminate_nid_postfix);
GCC_GLOBAL_ALIAS(__cxa_allocate_exception, __cxa_allocate_exception_nid_postfix);
GCC_GLOBAL_ALIAS(__cxa_throw, __cxa_throw_nid_postfix);
GCC_GLOBAL_ALIAS(__cxa_init_primary_exception, __cxa_init_primary_exception_nid_postfix);
GCC_GLOBAL_ALIAS(__cxa_begin_catch, __cxa_begin_catch_nid_postfix);
GCC_GLOBAL_ALIAS(__cxa_end_catch, __cxa_end_catch_nid_postfix);
GCC_GLOBAL_ALIAS(__cxa_rethrow, __cxa_rethrow_nid_postfix);
GCC_GLOBAL_ALIAS(__cxa_get_exception_ptr, __cxa_get_exception_ptr_nid_postfix);
GCC_GLOBAL_ALIAS(__cxa_current_exception_type, __cxa_current_exception_type_nid_postfix);
GCC_GLOBAL_ALIAS(_ZSt13set_terminatePFvvE, _ZSt13set_terminatePFvvE_nid_postfix);
GCC_GLOBAL_ALIAS(_ZSt13get_terminatev, _ZSt13get_terminatev_nid_postfix);
GCC_GLOBAL_ALIAS(_ZSt18uncaught_exceptionv, _ZSt18uncaught_exceptionv_nid_postfix);
GCC_GLOBAL_ALIAS(_ZSt19uncaught_exceptionsv, _ZSt19uncaught_exceptionsv_nid_postfix);
GCC_GLOBAL_ALIAS(_Unwind_Resume, _Unwind_Resume_nid_postfix);
GCC_GLOBAL_ALIAS(_Unwind_RaiseException, _Unwind_RaiseException_nid_postfix);
GCC_GLOBAL_ALIAS(_Unwind_Resume_or_Rethrow, _Unwind_Resume_or_Rethrow_nid_postfix);
GCC_GLOBAL_ALIAS(_Unwind_DeleteException, _Unwind_DeleteException_nid_postfix);

[[noreturn]] void APS5_VABI __cxa_call_unexpected_nid_postfix(void* exception) { __cxa_call_terminate_nid_postfix(exception); }


#ifdef __APPLE__
static_assert(LibcException::PrimaryClass == 0x414e5950432b2b00);

extern "C" void* LibcSystemUnwindResume() {
    static void* const resume = [] {
        void* found = dlsym(RTLD_DEFAULT, "_Unwind_Resume");
        if (!found) std::abort();
        return found;
    }();
    return resume;
}

#if defined(__x86_64__)
asm(R"(
    .text
    .private_extern __Unwind_Resume
    .p2align 4
__Unwind_Resume:
    movq (%rdi), %rax
    andq $-2, %rax
    movabsq $0x414e5950432b2b00, %rcx
    cmpq %rcx, %rax
    je 1f
    cmpq $0, 16(%rdi)
    jne 1f
    pushq %rdi
    callq _LibcSystemUnwindResume
    popq %rdi
    jmpq *%rax
1:
    jmp __Unwind_Resume_nid_postfix
)");
#else
asm(R"(
    .text
    .private_extern __Unwind_Resume
    .p2align 2
__Unwind_Resume:
    ldr x9, [x0]
    and x9, x9, #0xfffffffffffffffe
    movz x10, #0x2b00
    movk x10, #0x432b, lsl #16
    movk x10, #0x5950, lsl #32
    movk x10, #0x414e, lsl #48
    cmp x9, x10
    b.eq 1f
    ldr x9, [x0, #16]
    cbnz x9, 1f
    stp x29, x30, [sp, #-32]!
    mov x29, sp
    str x0, [sp, #16]
    bl _LibcSystemUnwindResume
    mov x16, x0
    ldr x0, [sp, #16]
    ldp x29, x30, [sp], #32
    br x16
1:
    b __Unwind_Resume_nid_postfix
)");
#endif
#endif
