void exit(int code);
int Dispatch(long index, int (*other)(long));
__asm__(
    ".intel_syntax noprefix\n"
    ".text\n"
    ".globl Dispatch\n"
    "Dispatch:\n"
    "    lea r8, [rip + DispatchTable]\n"
    "    test rsi, rsi\n"
    "    jne DispatchOther\n"
    "    cmp rdi, 1\n"
    "    ja DispatchDefault\n"
    "    movsxd rax, dword ptr [r8 + rdi * 4]\n"
    "    add rax, r8\n"
    "    jmp rax\n"
    "DispatchA:\n"
    "    mov eax, 1\n"
    "    ret\n"
    "DispatchB:\n"
    "    mov eax, 2\n"
    "    ret\n"
    "DispatchDefault:\n"
    "    mov eax, 4\n"
    "    ret\n"
    "DispatchOther:\n"
    "    jmp rsi\n"
    ".section .rodata\n"
    ".p2align 2\n"
    "DispatchTable:\n"
    "    .long DispatchA - DispatchTable, DispatchB - DispatchTable\n"
    ".text\n"
    ".att_syntax prefix\n");
static int Other(long index) {
    return (int)index + 5;
}
void _start(void* block) {
    (void)block;
    exit(Dispatch(0, 0) + Dispatch(1, 0) + Dispatch(2, 0) + Dispatch(3, Other));
}
