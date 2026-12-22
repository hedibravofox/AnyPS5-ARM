void exit(int code);
int Dispatch(long index);
__asm__(
    ".intel_syntax noprefix\n"
    ".text\n"
    ".globl Dispatch\n"
    "Dispatch:\n"
    "    lea r8, [rip + DispatchTable]\n"
    "    xor eax, eax\n"
    "DispatchLoop:\n"
    "    mov rsi, r8\n"
    "    cmp rdi, 2\n"
    "    ja DispatchNext\n"
    "    movsxd r9, dword ptr [rsi + rdi * 4]\n"
    "    add r9, rsi\n"
    "    jmp r9\n"
    "    .byte 0xcc, 0xcc, 0xcc, 0xcc, 0xcc\n"
    "DispatchA:\n"
    "    add eax, 1\n"
    "    jmp DispatchNext\n"
    "DispatchB:\n"
    "    add eax, 10\n"
    "    jmp DispatchNext\n"
    "DispatchC:\n"
    "    add eax, 20\n"
    "DispatchNext:\n"
    "    dec rdi\n"
    "    jns DispatchLoop\n"
    "    ret\n"
    ".section .rodata\n"
    ".p2align 2\n"
    "DispatchTable:\n"
    "    .long DispatchA - DispatchTable, DispatchB - DispatchTable, DispatchC - DispatchTable\n"
    ".text\n"
    ".att_syntax prefix\n");
void _start(void* block) {
    (void)block;
    exit(Dispatch(3));
}
