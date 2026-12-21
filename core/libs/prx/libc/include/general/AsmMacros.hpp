#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_GENERAL_ASMMACROS_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_GENERAL_ASMMACROS_HPP

#if defined(__APPLE__)
#define APS5_ASM_SYMBOL(name) "_" name
#define APS5_ASM_FUNCTION(name) ".globl _" name "\n_" name ":\n"
#define APS5_ASM_FUNCTION_END(name) ""
#else
#define APS5_ASM_SYMBOL(name) name
#define APS5_ASM_FUNCTION(name) ".globl " name "\n.type " name ", @function\n" name ":\n"
#define APS5_ASM_FUNCTION_END(name) ".size " name ", .-" name "\n"
#endif

#if defined(__aarch64__)
#define APS5_ASM_TAIL_CALL(name) "b " APS5_ASM_SYMBOL(name) "\n"
#else
#define APS5_ASM_TAIL_CALL(name) "jmp " APS5_ASM_SYMBOL(name) "\n"
#endif

#endif
