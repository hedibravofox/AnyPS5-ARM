#include "prx/libc/include/general/AsmMacros.hpp"

#if defined(__aarch64__)
__asm__(".text\n.p2align 2\n" APS5_ASM_FUNCTION("_ZNK7WebCore5Frame6pageIDEv")
        "cbz x0, 1f\n"
        "ldr x0, [x0, #0xa0]\n"
        "cbz x0, 1f\n"
        APS5_ASM_TAIL_CALL("_ZNK7WebCore11FrameLoader6pageIDEv")
        "1:\n"
        "adr x0, 2f\n"
        APS5_ASM_TAIL_CALL("NKWebKitNullDelegate_nid_no_patch")
        "2:\n"
        ".asciz \"_ZNK7WebCore5Frame6pageIDEv\"\n"
        APS5_ASM_FUNCTION_END("_ZNK7WebCore5Frame6pageIDEv"));

__asm__(".text\n.p2align 2\n" APS5_ASM_FUNCTION("_ZNK7WebCore5Frame7frameIDEv")
        "cbz x0, 1f\n"
        "ldr x0, [x0, #0xa0]\n"
        "cbz x0, 1f\n"
        APS5_ASM_TAIL_CALL("_ZNK7WebCore11FrameLoader7frameIDEv")
        "1:\n"
        "adr x0, 2f\n"
        APS5_ASM_TAIL_CALL("NKWebKitNullDelegate_nid_no_patch")
        "2:\n"
        ".asciz \"_ZNK7WebCore5Frame7frameIDEv\"\n"
        APS5_ASM_FUNCTION_END("_ZNK7WebCore5Frame7frameIDEv"));

__asm__(".text\n.p2align 2\n" APS5_ASM_FUNCTION("_ZNK7WebCore8Document6pageIDEv")
        "cbz x0, 1f\n"
        "ldr x9, [x0, #0x188]\n"
        "cbz x9, 1f\n"
        "ldr x9, [x9, #0x8]\n"
        "cbz x9, 1f\n"
        "ldr x0, [x9, #0xa0]\n"
        "cbz x0, 1f\n"
        APS5_ASM_TAIL_CALL("_ZNK7WebCore11FrameLoader6pageIDEv")
        "1:\n"
        "adr x0, 2f\n"
        APS5_ASM_TAIL_CALL("NKWebKitNullDelegate_nid_no_patch")
        "2:\n"
        ".asciz \"_ZNK7WebCore8Document6pageIDEv\"\n"
        APS5_ASM_FUNCTION_END("_ZNK7WebCore8Document6pageIDEv"));

__asm__(".text\n.p2align 2\n" APS5_ASM_FUNCTION("_ZNK7WebCore9FrameView12tiledBackingEv")
        "cbz x0, 1f\n"
        "ldr x9, [x0, #0x128]\n"
        "cbz x9, 1f\n"
        "ldr x9, [x9, #0xc0]\n"
        "cbz x9, 3f\n"
        "ldr x9, [x9, #0x578]\n"
        "cbz x9, 3f\n"
        "ldr x9, [x9, #0xa0]\n"
        "cbz x9, 1f\n"
        "ldr x0, [x9, #0xe8]\n"
        "cbz x0, 3f\n"
        APS5_ASM_TAIL_CALL("_ZNK7WebCore18RenderLayerBacking12tiledBackingEv")
        "3:\n"
        "mov x0, #0\n"
        "ret\n"
        "1:\n"
        "adr x0, 2f\n"
        APS5_ASM_TAIL_CALL("NKWebKitNullDelegate_nid_no_patch")
        "2:\n"
        ".asciz \"_ZNK7WebCore9FrameView12tiledBackingEv\"\n"
        APS5_ASM_FUNCTION_END("_ZNK7WebCore9FrameView12tiledBackingEv"));
#else
__asm__(".text\n" APS5_ASM_FUNCTION("_ZNK7WebCore5Frame6pageIDEv")
        "test %rdi, %rdi\n"
        "jz 1f\n"
        "mov 0xa0(%rdi), %rdi\n"
        "test %rdi, %rdi\n"
        "jz 1f\n"
        APS5_ASM_TAIL_CALL("_ZNK7WebCore11FrameLoader6pageIDEv")
        "1:\n"
        "lea 2f(%rip), %rdi\n"
        APS5_ASM_TAIL_CALL("NKWebKitNullDelegate_nid_no_patch")
        "2:\n"
        ".asciz \"_ZNK7WebCore5Frame6pageIDEv\"\n"
        APS5_ASM_FUNCTION_END("_ZNK7WebCore5Frame6pageIDEv"));

__asm__(".text\n" APS5_ASM_FUNCTION("_ZNK7WebCore5Frame7frameIDEv")
        "test %rdi, %rdi\n"
        "jz 1f\n"
        "mov 0xa0(%rdi), %rdi\n"
        "test %rdi, %rdi\n"
        "jz 1f\n"
        APS5_ASM_TAIL_CALL("_ZNK7WebCore11FrameLoader7frameIDEv")
        "1:\n"
        "lea 2f(%rip), %rdi\n"
        APS5_ASM_TAIL_CALL("NKWebKitNullDelegate_nid_no_patch")
        "2:\n"
        ".asciz \"_ZNK7WebCore5Frame7frameIDEv\"\n"
        APS5_ASM_FUNCTION_END("_ZNK7WebCore5Frame7frameIDEv"));

__asm__(".text\n" APS5_ASM_FUNCTION("_ZNK7WebCore8Document6pageIDEv")
        "test %rdi, %rdi\n"
        "jz 1f\n"
        "mov 0x188(%rdi), %rax\n"
        "test %rax, %rax\n"
        "jz 1f\n"
        "mov 0x8(%rax), %rax\n"
        "test %rax, %rax\n"
        "jz 1f\n"
        "mov 0xa0(%rax), %rdi\n"
        "test %rdi, %rdi\n"
        "jz 1f\n"
        APS5_ASM_TAIL_CALL("_ZNK7WebCore11FrameLoader6pageIDEv")
        "1:\n"
        "lea 2f(%rip), %rdi\n"
        APS5_ASM_TAIL_CALL("NKWebKitNullDelegate_nid_no_patch")
        "2:\n"
        ".asciz \"_ZNK7WebCore8Document6pageIDEv\"\n"
        APS5_ASM_FUNCTION_END("_ZNK7WebCore8Document6pageIDEv"));

__asm__(".text\n" APS5_ASM_FUNCTION("_ZNK7WebCore9FrameView12tiledBackingEv")
        "test %rdi, %rdi\n"
        "jz 1f\n"
        "mov 0x128(%rdi), %rax\n"
        "test %rax, %rax\n"
        "jz 1f\n"
        "mov 0xc0(%rax), %rax\n"
        "test %rax, %rax\n"
        "jz 3f\n"
        "mov 0x578(%rax), %rax\n"
        "test %rax, %rax\n"
        "jz 3f\n"
        "mov 0xa0(%rax), %rax\n"
        "test %rax, %rax\n"
        "jz 1f\n"
        "mov 0xe8(%rax), %rdi\n"
        "test %rdi, %rdi\n"
        "jz 3f\n"
        APS5_ASM_TAIL_CALL("_ZNK7WebCore18RenderLayerBacking12tiledBackingEv")
        "3:\n"
        "xor %eax, %eax\n"
        "ret\n"
        "1:\n"
        "lea 2f(%rip), %rdi\n"
        APS5_ASM_TAIL_CALL("NKWebKitNullDelegate_nid_no_patch")
        "2:\n"
        ".asciz \"_ZNK7WebCore9FrameView12tiledBackingEv\"\n"
        APS5_ASM_FUNCTION_END("_ZNK7WebCore9FrameView12tiledBackingEv"));
#endif
