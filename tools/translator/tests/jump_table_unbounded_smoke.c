void exit(int code);
int Dispatch(long index);
__asm__(
    ".intel_syntax noprefix\n"
    ".text\n"
    ".globl Dispatch\n"
    "Dispatch:\n"
    "    lea rcx, [rip + DispatchTable]\n"
    "    movsxd rax, dword ptr [rcx + rdi * 4]\n"
    "    add rax, rcx\n"
    "    jmp rax\n"
    "DispatchFirst:\n"
    "    mov eax, 3\n"
    "    ret\n"
    "DispatchLast:\n"
    "    mov eax, 4\n"
    "    ret\n"
    ".section .rodata\n"
    ".p2align 2\n"
    "DispatchTable:\n"
    "    .rept 299\n"
    "    .long DispatchFirst - DispatchTable\n"
    "    .endr\n"
    "    .long DispatchLast - DispatchTable\n"
    "    .long 0\n"
    ".text\n"
    ".att_syntax prefix\n");
void _start(void* block) {
    (void)block;
    exit(Dispatch(0) + Dispatch(299));
}
